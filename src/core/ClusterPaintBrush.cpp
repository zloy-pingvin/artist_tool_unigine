#include "ClusterPaintBrush.h"
#ifdef ARTIST_TOOL_DEV_PAGES
#include "Regression.h"
#endif
#include "ClusterInstances.h"
#include "ClusterPaintView.h"
#include "Localization.h"
#include "UndoActions.h"
#include "../common/ViewportPicking.h"

#include <UnigineEngine.h>
#include <UnigineHashSet.h>
#include <UniginePlayers.h>
#include <UnigineRender.h>
#include <UnigineWorld.h>
#include <editor/UnigineShortcutManager.h>
#include <QApplication>
#include <QAbstractButton>
#include <QButtonGroup>
#include <QJsonObject>
#include <QPointer>
#include <QRandomGenerator>
#include <QSet>
#include <QToolTip>
#include <QVariant>
#include <algorithm>
#include <cmath>
#include <cstring>
#include <random>
#include <utility>
#include <vector>

// EditorCore exports these two out-of-line methods in 2.22. The public
// viewport selection filter only describes node types, not individual nodes.
namespace world
{
class NodeExtensions
{
public:
	static UNIGINE_EDITOR_API NodeExtensions &get();
	UNIGINE_EDITOR_API Unigine::HashSet<Unigine::NodePtr> getUnselectableNodes() const;
};
}

namespace ArtistTool
{
using namespace Unigine;
using namespace Unigine::Math;
using namespace UnigineEditor;
using namespace Clusters;
namespace
{
constexpr char custom_id[] = "artist_tool_cluster_stochastic_draw";
enum PaintMode { Native = -1, Replace = 0, Single = 3 }; // ClusterEditorWidget button IDs.
using Rng = std::mt19937;
double unit(Rng &rng)
{
	return std::generate_canonical<double, 53>(rng);
}

double halton(unsigned index, unsigned base)
{
	double value = 0;
	double fraction = 1.0 / base;
	while (index)
	{
		value += (index % base) * fraction;
		index /= base;
		fraction /= base;
	}
	return value;
}

struct Stamp
{
	Vec3 center;
	vec3 normal;
	double radius;
	double halfHeight() const { return 0.5 + 0.75 * radius; }
	bool contains(const Vec3 &point) const
	{
		const Vec3 delta = point - center;
		const double h = dot(delta, Vec3(normal));
		return std::abs(h) <= halfHeight() && length2(delta) - h * h <= radius * radius;
	}
};

struct Interval
{
	Vec3 lo, hi;
	Vec3 sample(Rng &rng) const
	{
		return lo + (hi - lo) * Vec3(Scalar(unit(rng)), Scalar(unit(rng)), Scalar(unit(rng)));
	}
};

Vec3 values(const QJsonValue &value)
{
	const auto a = value.toArray();
	return Vec3(Scalar(a[0].toDouble()), Scalar(a[1].toDouble()), Scalar(a[2].toDouble()));
}
Interval interval(const QJsonObject &s, const QString &key)
{
	return {values(s[key + "_min"]), values(s[key + "_max"])};
}
Mat4 rotation(const Vec3 &v)
{
	return rotateX(v.x) * rotateY(v.y) * rotateZ(v.z);
}

struct Placement
{
	Interval local_offset, world_offset, local_rotation, world_rotation, scales;
	double uniform_min, uniform_max;
	bool scale_xyz, orient;
	explicit Placement(const QJsonObject &s)
		: local_offset(interval(s, "local_offset")), world_offset(interval(s, "world_offset")),
		  local_rotation(interval(s, "local_rotate")), world_rotation(interval(s, "world_rotate")),
		  scales(interval(s, "scale")), uniform_min(s["scale"].toArray()[0].toDouble()),
		  uniform_max(s["scale"].toArray()[1].toDouble()), scale_xyz(s["scale_type"].toInt() != 0),
		  orient(s["is_normal_orientation"].toBool())
	{
	}
	Mat4 sample(const SurfaceHit &hit, Rng &rng) const
	{
		const auto size = scale_xyz ? scales.sample(rng)
		                            : Vec3(Scalar(uniform_min + (uniform_max - uniform_min) * unit(rng)));
		const Mat4 normal = orient ? Mat4(basisFromUp(hit.normal)) : Mat4(mat4_identity);
		return translate(hit.point + world_offset.sample(rng)) * rotation(world_rotation.sample(rng)) *
		       normal * rotation(local_rotation.sample(rng)) * scale(size) *
		       translate(local_offset.sample(rng));
	}
};

using Cell = QPair<qint64, qint64>;

Cell cellOf(const Vec3 &p, double width)
{
	return {qint64(std::floor(p.x / width)), qint64(std::floor(p.y / width))};
}

struct SpacingGrid
{
	struct Disk
	{
		Vec3 center;
		double radius;
	};
	QHash<Cell, QList<Disk>> cells;
	double width{1};
	void reserveRadius(double r)
	{
		if (2 * r <= width)
			return;
		width = std::exp2(std::ceil(std::log2(2 * r)));
		const auto old = std::exchange(cells, {});
		for (const auto &bucket : old)
			for (const Disk &disk : bucket)
				cells[cellOf(disk.center, width)].append(disk);
	}
	static Disk disk(const Mat4 &world, double radius)
	{
		const auto x = world.getColumn3(0), y = world.getColumn3(1);
		// Maximum horizontal stretch of the local XY disk, including parent scale and shear.
		const double xx = double(x.x) * x.x + double(x.y) * x.y;
		const double yy = double(y.x) * y.x + double(y.y) * y.y;
		const double xy = double(x.x) * y.x + double(x.y) * y.y;
		const double stretch = std::sqrt((xx + yy + std::hypot(xx - yy, 2 * xy)) * 0.5);
		return {world.getColumn3(3), radius * stretch};
	}
	bool accept(const Disk &candidate)
	{
		reserveRadius(candidate.radius);
		const auto key = cellOf(candidate.center, width);
		for (int dx = -1; dx <= 1; ++dx)
			for (int dy = -1; dy <= 1; ++dy)
			{
				const auto it = cells.constFind({key.first + dx, key.second + dy});
				if (it == cells.cend())
					continue;
				for (const auto &other : it.value())
				{
					const double x = candidate.center.x - other.center.x,
								 y = candidate.center.y - other.center.y;
					const double sum = candidate.radius + other.radius;
					if (x * x + y * y < sum * sum)
						return false;
				}
			}
		cells[key].append(candidate);
		return true;
	}
};

// Cells retain stable instance values across strokes, never engine slot numbers.
// Spacing uses the same XY index so a tall or scaled neighbour outside the brush
// can still block a placement.
struct ClusterIndex
{
	ObjectMeshClusterPtr node;
	Mat4 world;
	double width, max_stretch{};
	int count{};
	QHash<Cell, QList<Instance>> cells;
	// Obstacles only need transforms. Compute bounds from actual pivots so
	// off-centre meshes and scaled instances still block the brush correctly.
	std::vector<mat4> pending;
	Cell first{}, last{};
	bool full{};

	ClusterIndex(const ObjectMeshClusterPtr &n, double radius, bool for_replace)
		: node(n), world(n->getWorldTransform()), width(std::max(1.0, radius)), full(for_replace)
	{
		const int size = n->getNumMeshes();
		if (!full) pending.reserve(size);
		for (int i = 0; i < size; ++i)
		{
			if (full) insert(readInstance(n, i));
			else
			{
				pending.push_back(n->getMeshTransform(i));
				include(pending.back());
			}
		}
	}
	Cell include(const mat4 &transform)
	{
		const auto disk = SpacingGrid::disk(world * Mat4(transform), 1);
		max_stretch = std::max(max_stretch, disk.radius);
		const auto cell = cellOf(disk.center, width);
		if (!count) first = last = cell;
		else
		{
			first.first = std::min(first.first, cell.first);
			first.second = std::min(first.second, cell.second);
			last.first = std::max(last.first, cell.first);
			last.second = std::max(last.second, cell.second);
		}
		++count;
		return cell;
	}
	void insert(const Instance &instance)
	{
		const auto cell = include(instance.transform);
		if (pending.empty()) cells[cell].append(instance);
		else pending.push_back(instance.transform);
	}
	void remove(const Instance &instance)
	{
		auto it = cells.find(cellOf(world * Vec3(instance.transform.getColumn3(3)), width));
		if (it == cells.end()) return;
		auto &bucket = it.value();
		for (int i = 0; i < bucket.size(); ++i)
			if (TransformKey{bucket[i].transform} == TransformKey{instance.transform} && bucket[i].overrides == instance.overrides)
			{
				bucket[i] = bucket.back();
				bucket.removeLast();
				if (bucket.isEmpty()) cells.erase(it);
				--count;
				return;
			}
	}
	template<class Visit>
	bool any(const Vec3 &center, double range, Visit visit)
	{
		const auto lo = cellOf(center - Vec3(Scalar(range)), width);
		const auto hi = cellOf(center + Vec3(Scalar(range)), width);
		if (!count || hi.first < first.first || hi.second < first.second
			|| lo.first > last.first || lo.second > last.second) return false;
		if (!pending.empty())
		{
			for (const auto &transform : pending)
			{
				const auto pivot = world * Vec3(transform.getColumn3(3));
				cells[cellOf(pivot, width)].append(Instance{transform, {}});
			}
			std::vector<mat4>().swap(pending);
		}
		const auto matches = [&](const QList<Instance> &bucket) {
			return std::any_of(bucket.cbegin(), bucket.cend(), visit);
		};
		const double cell_count = (double(hi.first) - lo.first + 1) * (double(hi.second) - lo.second + 1);
		if (cell_count > cells.size())
		{
			for (auto it = cells.cbegin(); it != cells.cend(); ++it)
				if (it.key().first >= lo.first && it.key().first <= hi.first && it.key().second >= lo.second
					&& it.key().second <= hi.second && matches(it.value())) return true;
		}
		else
			for (auto x = lo.first; x <= hi.first; ++x)
				for (auto y = lo.second; y <= hi.second; ++y)
				{
					const auto it = cells.constFind({x, y});
					if (it != cells.cend() && matches(it.value())) return true;
				}
		return false;
	}
};

struct Target
{
	ObjectMeshClusterPtr node;
	Placement placement;
	Rng rng;
	int density;
	double spacing{};
	Edit edit;
	std::shared_ptr<ClusterIndex> originals;
	std::vector<int> remove_slots;
	std::vector<Instance> remove_instances;
	Target(const ObjectMeshClusterPtr &n, const QJsonObject &settings, quint32 seed)
		: node(n), placement(settings), rng(seed ^ quint32(settings["seed"].toInt())),
		  density(settings["density"].toInt()), edit{n->getID()} {}
};

struct StampGrid
{
	// The radius is latched at the beginning of a stroke. The enclosing sphere
	// covers tilted stamps too. Only the exact cylinder test decides membership.
	QHash<Cell, QList<size_t>> cells;
	std::vector<Stamp> stamps;
	double width{1};

	void insert(const Stamp &stamp)
	{
		const double reach = std::hypot(stamp.radius, stamp.halfHeight()) * 1.00001;
		if (stamps.empty()) width = 2 * reach;
		const auto low = cellOf(stamp.center - Vec3(Scalar(reach)), width);
		const auto high = cellOf(stamp.center + Vec3(Scalar(reach)), width);
		for (auto x = low.first; x <= high.first; ++x)
			for (auto y = low.second; y <= high.second; ++y)
				cells[{x, y}].append(stamps.size());
		stamps.push_back(stamp);
	}

	bool contains(const Vec3 &point) const
	{
		const auto it = cells.constFind(cellOf(point, width));
		if (it == cells.cend()) return false;
		const auto &bucket = it.value();
		return std::any_of(bucket.crbegin(), bucket.crend(), [&](size_t i) { return stamps[i].contains(point); });
	}

	bool repeats(const Vec3 &point) const { return !stamps.empty() && compare(stamps.back().center, point); }
};

void tip(const QString &message)
{
	QToolTip::showText(QCursor::pos(), message);
}
} // namespace

struct ClusterPaintBrush::Impl
{
	QPointer<QWidget> view, radius, multiplier;
	QPointer<QButtonGroup> modes;
	ShortcutContextPtr context;
	ShortcutPtr stock, custom;
	EventConnections controls, frame;
	SurfaceFilter filter;
	int mask{-1};
	bool rounding{}, random_single{}, spacing_enabled{}, button_held{}, single_tried{};
	PaintMode mode{Native};
	std::unique_ptr<ClusterEditAction> action;
	std::vector<Target> targets;
	SpacingGrid occupied;
	struct Obstacle { std::shared_ptr<ClusterIndex> index; double radius; bool replaced; };
	std::vector<Obstacle> obstacles;
	QHash<int, std::shared_ptr<ClusterIndex>> indices;
	bool recording{}, interrupted{};

	std::shared_ptr<ClusterIndex> indexFor(const ObjectMeshClusterPtr &node, bool for_replace)
	{
		auto &index = indices[node->getID()];
		if (!index || index->node != node || (for_replace && !index->full)
			|| index->count != node->getNumMeshes() || index->world != node->getWorldTransform())
			index = std::make_shared<ClusterIndex>(node, stroke_radius, for_replace);
		return index;
	}
	void invalidate()
	{
		if (recording) return;
		indices.clear();
		if (action) interrupted = true;
	}
	bool accepts(const SpacingGrid::Disk &candidate, const Stamp *stamp)
	{
		for (const auto &obstacle : obstacles)
		{
			auto &index = *obstacle.index;
			const bool blocked = index.any(candidate.center, candidate.radius + obstacle.radius * index.max_stretch,
				[&](const Instance &instance) {
					const auto other = SpacingGrid::disk(index.world * Mat4(instance.transform), obstacle.radius);
					if (obstacle.replaced && stamp && (stamp->contains(other.center) || stamps.contains(other.center))) return false;
					return std::hypot(candidate.center.x-other.center.x, candidate.center.y-other.center.y) < candidate.radius + other.radius;
				});
			if (blocked) return false;
		}
		return occupied.accept(candidate);
	}
	StampGrid stamps;
	Vector<NodePtr> ignore;
	double stroke_radius{}, stroke_multiplier{};

	bool place(Target &target, const SurfaceHit &hit, const Mat4 &inverse_world, const Stamp *stamp)
	{
		const mat4 transform(inverse_world * target.placement.sample(hit, target.rng));
		if (target.spacing > 0 &&
			!accepts(SpacingGrid::disk(target.node->getWorldTransform() * Mat4(transform), target.spacing), stamp))
			return false;
		const int slot = target.node->addMeshTransform();
		target.node->setMeshTransform(slot, transform);
		target.edit.added.push_back({target.node->getMeshTransform(slot), {}});
		return true;
	}
	void finish()
	{
		occupied = {};
		obstacles.clear();
		interrupted = false;
		single_tried = false;
		if (action)
			for (auto &target : targets)
				if (!target.edit.added.empty() || !target.edit.removed.empty())
				{
					if (const auto index = indices.value(target.edit.id))
					{
						for (const auto &instance : target.edit.removed) index->remove(instance);
						for (const auto &instance : target.edit.added) index->insert(instance);
					}
					action->edits.push_back(std::move(target.edit));
				}
		targets.clear();
		ignore.clear();
		stamps = {};
		if (action && !action->edits.empty())
		{
			recording = true;
			// The snapshot cache can retain paint settings for our instance-only edit.
			if (view) view->setProperty("artist_tool_cluster_recording", true);
			Undo::apply(action.release());
			if (view) view->setProperty("artist_tool_cluster_recording", QVariant{});
			recording = false;
		}
		action.reset();
	}
	void begin()
	{
		if (action || mode == Native || !view || !view->isVisible() || mask < 0)
			return;
		if (!readClusterPaintValue(radius, stroke_radius) || !readClusterPaintValue(multiplier, stroke_multiplier))
			return;
		QJsonArray active;
		QString error;
		if (!captureClusterPaint(view, active, error, true))
		{
			tip(error);
			return;
		}
		filter.surface_types = mask >> 2;
		filter.only_immovable = (mask & 1) != 0;
		filter.only_intersection = (mask & 2) != 0;
		filter.look_through = true;
		filter.cluster_paint = true;
		const quint32 seed = QRandomGenerator::global()->generate();
		for (const auto &entry : world::NodeExtensions::get().getUnselectableNodes())
			ignore.append(entry.key);
		double attempts = 0;
		for (const auto &entry : active)
		{
			const auto item = entry.toObject();
			const auto node = checked_ptr_cast<ObjectMeshCluster>(World::getNodeByID(item["id"].toInt()));
			if (!isNodeAlive(node) || !node->isEnabled())
				continue;
			// An expanded cluster contains its editable meshes as child nodes.
			for (int i = 0; i < node->getNumChildren(); ++i)
				if (const auto child = checked_ptr_cast<ObjectMeshStatic>(node->getChild(i));
				    child && node->getNumMeshes() == 0 &&
				    qstrcmp(child->getMeshPath(), node->getMeshPath()) == 0)
				{
					finish();
					tip(uiText("Apply the expanded cluster before painting.",
					           "Примените редактирование кластера перед рисованием."));
					return;
				}
			const auto settings = item["settings"].toObject();
			if (mode == Replace)
			{
				attempts += std::ceil(std::pow(std::max(10.0, stroke_radius), 2) * 0.01 *
				                      settings["density"].toInt() * stroke_multiplier);
				if (!std::isfinite(attempts) || attempts > 1000000)
				{
					finish();
					tip(uiText("Reduce the radius or density for this stroke.",
					           "Уменьшите радиус или плотность кисти для этого мазка."));
					return;
				}
			}
			ignore.append(node);
			targets.emplace_back(node, settings, seed);
			targets.back().spacing = item["spacing_radius"].toDouble();
			if (mode == Replace) targets.back().originals = indexFor(node, true);
		}
		if (targets.empty())
		{
			finish();
			tip(uiText("Select a cluster to paint.", "Включите кластер для рисования."));
			return;
		}
		if (std::any_of(targets.begin(), targets.end(), [](const Target &t){ return t.spacing > 0; }))
		{
			Rng order(seed);
			std::shuffle(targets.begin(), targets.end(), order);
			QSet<int> replaced;
			if (mode == Replace)
				for (const auto &t : targets) replaced.insert(t.node->getID());
			const auto radii = clusterSpacingRadii(clusterPaintSource(view), false);
			for (auto it = radii.cbegin(); it != radii.cend(); ++it)
			{
				const auto node = checked_ptr_cast<ObjectMeshCluster>(World::getNodeByID(it.key()));
				if (!isNodeAlive(node) || !node->isEnabled()) continue;
				obstacles.push_back({indexFor(node, false), it.value(), replaced.contains(it.key())});
			}
		}
		action = std::make_unique<ClusterEditAction>(true);
	}
	bool viewportRay(Vec3 &a, Vec3 &b) const
	{
		const auto vp = ViewportManager::getLastHoveredViewportWindow();
		if (!vp || !vp->getPlayer() || vp->getWidth() <= 0 || vp->getHeight() <= 0)
			return false;
		const auto xy = vp->getMousePos();
		if (xy.x < 0 || xy.y < 0 || xy.x >= vp->getWidth() || xy.y >= vp->getHeight())
			return false;
		vp->getPlayer()->getDirectionFromScreen(a, b, xy.x, xy.y, 0, 0, vp->getWidth(), vp->getHeight());
		return true;
	}
	void draw(const Vec3 &a, const Vec3 &b)
	{
		if (!action || !World::isLoaded())
			return;
		if (interrupted)
		{
			finish();
			tip(uiText("Scene changed. Start a new stroke.", "Сцена изменилась. Начните новый мазок."));
			return;
		}
		if (mode == Single && single_tried)
			return;
		const auto hit = raycastSurface(a, b, filter, ignore);
		if (!hit.allowed || stamps.repeats(hit.point))
			return;
		if (mode == Single)
		{
			single_tried = true;
			const auto first =
				random_single ? QRandomGenerator::global()->bounded(quint32(targets.size())) : 0;
			const auto end = random_single ? first + 1 : targets.size();
			for (size_t i = first; i < end; ++i)
			{
				auto &target = targets[i];
				if (!isNodeAlive(target.node) || !target.node->isEnabled())
					continue;
				if (place(target, hit, target.node->getIWorldTransform(), nullptr))
					target.node->updateSpatialTree();
			}
			return;
		}
		const Stamp stamp{hit.point, hit.normal, stroke_radius};
		const WorldBoundSphere sphere(stamp.center, Scalar(std::hypot(stamp.radius, stamp.halfHeight())));
		const Mat4 basis(basisFromUp(hit.normal));
		const double r = std::max(10.0, stroke_radius);
		const Vec3 lift = Vec3(hit.normal) * Scalar(stamp.halfHeight());
		// Resolve every cluster before the first mutation in this stamp.
		for (auto &target : targets)
		{
			target.remove_slots.clear();
			target.remove_instances.clear();
			auto &index = *target.originals;
			index.any(stamp.center, std::hypot(stamp.radius, stamp.halfHeight()), [&](const Instance &instance) {
				const Vec3 pos = index.world * Vec3(instance.transform.getColumn3(3));
				if (stamp.contains(pos) && !stamps.contains(pos)) target.remove_instances.push_back(instance);
				return false;
			});
			const auto expected_count = qint64(index.count) + qint64(target.edit.added.size()) - qint64(target.edit.removed.size());
			if (!isNodeAlive(target.node) || !target.node->isEnabled() || target.node->getNumMeshes() != expected_count
				|| index.world != target.node->getWorldTransform()
				|| !findInstanceSlots(target.node, target.remove_instances, target.remove_slots, &sphere))
			{
				indices.clear();
				finish();
				tip(uiText("Cluster changed. Start a new stroke.", "Кластер изменился. Начните новый мазок."));
				return;
			}
		}
		for (auto &target : targets)
		{
			const auto previous_added = target.edit.added.size();
			for (int slot : target.remove_slots) target.node->removeMeshTransformFast(slot);
			target.edit.removed.insert(target.edit.removed.end(), target.remove_instances.begin(), target.remove_instances.end());
			const double expected = (r * r / 100.0) * target.density * stroke_multiplier;
			const int whole = int(std::floor(expected));
			const int count = rounding ? whole + (unit(target.rng) < expected - whole) : int(std::ceil(expected));
			const auto inverse_world = target.node->getIWorldTransform();
			// Both sequences start at a random offset per cluster and stamp. Keep
			// the stock brush's stratification for dense stands and full-square remainder.
			unsigned sequence = target.rng() % 100000;
			const int side = std::max(2, int(std::ceil(count / 2500.0)));
			const int per_cell = count / (side * side);
			const int stratified = per_cell * side * side;
			for (int i = 0; i < count; ++i)
			{
				const bool in_cell = i < stratified;
				const int cell = in_cell ? i / per_cell : 0;
				const double width = 2 * r / (in_cell ? side : 1);
				const double x = -r + (cell % side + halton(sequence, 2)) * width;
				const double y = -r + (cell / side + halton(sequence, 3)) * width;
				sequence = (sequence + 1) % 100000;
				if (x * x + y * y > stroke_radius * stroke_radius)
					continue;
				Vec3 offset(Scalar(x), Scalar(y), 0);
				for (int attempt = 0; attempt < 4; ++attempt)
				{
					const Vec3 point = hit.point + basis * offset;
					const auto ground = raycastSurface(point + lift, point - lift, filter, ignore);
					if (!ground.allowed || dot(ground.normal, hit.normal) < 0)
						break;
					if (stamps.contains(ground.point))
						break;
					if (place(target, ground, inverse_world, &stamp))
						break;
					const double angle = unit(target.rng) * 6.283185307179586;
					const double distance = std::sqrt(unit(target.rng)) * stroke_radius;
					offset = Vec3(Scalar(std::cos(angle) * distance), Scalar(std::sin(angle) * distance), 0);
				}
			}
			if (target.edit.added.size() != previous_added || !target.remove_slots.empty())
				target.node->updateSpatialTree();
		}
		stamps.insert(stamp);
	}
	void sync()
	{
		if (!stock || !custom)
			return;
		PaintMode wanted = Native;
		if (view && view->isVisible() && modes)
		{
			if ((rounding || spacing_enabled) && modes->checkedId() == Replace) wanted = Replace;
			if ((random_single || spacing_enabled) && modes->checkedId() == Single) wanted = Single;
		}
		if (wanted == mode)
			return;
		if (mode == Native && !stock->isEnabled())
			return;
		finish();
		button_held = custom->isPressed();
		mode = wanted;
		stock->setEnabled(mode == Native);
		custom->setEnabled(mode != Native);
	}
	void binding()
	{
		custom->setKey(stock->getKey());
		custom->setMouseButtonMask(stock->getMouseButtonMask());
		custom->setMouseWheel(stock->getMouseWheel());
		custom->setModifierMask(stock->getModifierMask());
		custom->setModifierMatchType(stock->getModifierMatchType());
	}
	void disable()
	{
		indices.clear();
		frame.disconnectAll();
		controls.disconnectAll();
		finish();
		if (mode != Native && stock)
			stock->setEnabled(true);
		mode = Native;
		button_held = false;
		if (context && custom)
			context->removeShortcut(custom_id);
		custom.clear();
		stock.clear();
		context.clear();
	}
};

ClusterPaintBrush::ClusterPaintBrush(QWidget *view, QWidget *radius, QWidget *multiplier,
                                     QObject *parent)
	: QObject(parent), impl_(std::make_unique<Impl>())
{
	connect(UnigineEditor::Undo::instance(), &UnigineEditor::Undo::activity, this, [this] { impl_->invalidate(); });
	impl_->view = view;
	impl_->radius = radius;
	impl_->multiplier = multiplier;
	for (auto *group : view->findChildren<QButtonGroup *>())
		if (group->button(0) && group->button(0)->toolTip().contains("Replace", Qt::CaseInsensitive))
			impl_->modes = group;
	if (impl_->modes)
		connect(impl_->modes, &QButtonGroup::idToggled, this, [this](int, bool checked) {
			if (checked) { impl_->sync(); emit modeChanged(); }
		});
}
ClusterPaintBrush::~ClusterPaintBrush()
{
	impl_->disable();
}
void ClusterPaintBrush::setMask(State mask)
{
	impl_->mask = mask;
}
bool ClusterPaintBrush::hasMask() const
{
	return impl_->mask >= 0;
}
void ClusterPaintBrush::beginStroke()
{
	impl_->begin();
}
void ClusterPaintBrush::sampleRay(const Vec3 &from, const Vec3 &to)
{
	impl_->draw(from, to);
}
void ClusterPaintBrush::endStroke()
{
	impl_->finish();
}
bool ClusterPaintBrush::isSingleMode() const
{
	return impl_->modes && impl_->modes->checkedId() == Single;
}
bool ClusterPaintBrush::setOptions(bool rounding, bool random_single, bool spacing)
{
	auto &p = *impl_;
	const bool enabled = rounding || random_single || spacing;
	if (!enabled && !p.custom)
		return true;
	p.rounding = rounding;
	p.random_single = random_single;
	p.spacing_enabled = spacing;
	if (enabled && p.custom) { p.sync(); return true; }
	p.disable();
	if (!enabled)
		return true;
	if (!p.modes || !p.radius || !p.multiplier || p.mask < 0)
		return false;
	p.context = ShortcutManager::getContext("cluster_paint_mode");
	if (!p.context)
		return false;
	p.stock = p.context->getShortcut("cluster_paint_draw");
	if (!p.stock || p.context->getShortcut(custom_id))
		return false;
	p.custom = p.context->createShortcut(custom_id);
	if (!p.custom)
		return false;
	p.custom->setEnabled(false);
	p.custom->setVisible(false);
	p.binding();
	p.stock->getEventChanged().connect(p.controls, [this] { impl_->binding(); });
	const auto sample_viewport = [this] {
		Vec3 from, to;
		if (impl_->viewportRay(from, to))
			sampleRay(from, to);
	};
	const auto press = [this, sample_viewport] {
		if (impl_->button_held)
			return;
		impl_->button_held = true;
		beginStroke();
		sample_viewport();
	};
	// The activated notification also covers clicks released between editor frames.
	p.custom->getEventPressed().connect(p.controls, press);
	p.custom->getEventDown().connect(p.controls, press);
	p.custom->getEventUp().connect(p.controls, [this] {
		impl_->button_held = false;
		endStroke();
	});
	Engine::get()->getEventEndEditorUpdate().connect(p.frame, [this, sample_viewport] {
		impl_->sync();
		if (!impl_->button_held && !impl_->action)
			return;
		if (!impl_->context->isActive() || !impl_->custom->isPressed())
		{
			impl_->button_held = false;
			impl_->finish();
		}
		else
			sample_viewport();
	});
	World::getEventPreWorldShutdown().connect(p.frame, [this] { impl_->finish(); impl_->indices.clear(); });
	p.sync();
	return true;
}
#ifdef ARTIST_TOOL_DEV_PAGES
#include "PaintBrushTests.inl"
#endif
} // namespace ArtistTool

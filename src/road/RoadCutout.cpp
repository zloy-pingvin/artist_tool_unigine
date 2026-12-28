#include "RoadCutout.h"
#include "RoadLayer.h"
#include "RoadBuilder.h"
#include "GeneratedFiles.h"
#include "Localization.h"
#include "ViewportPicking.h"
#include <UnigineEngine.h>
#include <QCryptographicHash>
#include <QDataStream>
#include <QDir>
#include <QHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSaveFile>
#include <QScopedValueRollback>
#include <UnigineLog.h>
#include <UnigineMesh.h>
#include <UnigineWorld.h>
#include <editor/UnigineActions.h>
#include <QSet>
#ifdef ARTIST_TOOL_DEV_PAGES
#include <UnigineNodes.h>
#include <QTemporaryDir>
#endif
#include <algorithm>
#include <cmath>

namespace ArtistTool
{
using namespace Unigine;
namespace
{
using namespace Unigine::Math;
using namespace Clusters;

constexpr char linkKey[] = "artist_tool_cluster_cutout";
constexpr char ownerKey[] = "artist_tool_road_cutout_owner";

#if !__has_include(<editor/UnigineWorld.h>)
// Older SDKs report activity() without the action. Keep IDs only, never
// strong references to nodes from a closed world or an unloaded layer.
// Value is true while this owner is held by Undo. Re-registering an ID
// after its layer reloads must also reset the old detached state.
QHash<int, bool> detachedOwners;
#endif

// Index the generated road, not the (potentially much larger) vegetation set.
class Footprint
{
	// Two triangles sharing the b-c diagonal.
	struct Cell { int a, b, c, d; bool slope; int strip; };
	struct Strip
	{
		int owner;
		double height;
		QVector<Vec3> vertices, samples;
		QVector<double> ground, target;
	};
	QVector<Strip> strips;
	using Key = QPair<qint64, qint64>;
	QHash<Key, QVector<Cell>> buckets;
	QVector<Cell> large;
	WorldBoundBox bounds;
	static constexpr double MIN_CHANGE = 0.10; // Ignore centimetre-scale terrain noise.
	static qint64 tile(double x) { return qint64(std::floor(x / 16.0)); }

	void add(Cell cell)
	{
		cell.strip = int(strips.size()) - 1;
		const auto &s = strips.constLast();
		const auto &v = cell.slope ? s.samples : s.vertices;
		const auto &a = v[cell.a], &b = v[cell.b], &c = v[cell.c], &d = v[cell.d];
		const auto x0 = tile(std::min({a.x,b.x,c.x,d.x})), x1 = tile(std::max({a.x,b.x,c.x,d.x}));
		const auto y0 = tile(std::min({a.y,b.y,c.y,d.y})), y1 = tile(std::max({a.y,b.y,c.y,d.y}));
		if (double(x1-x0+1) * (y1-y0+1) > 4096) { large.append(cell); return; }
		for (auto x = x0; x <= x1; ++x)
			for (auto y = y0; y <= y1; ++y)
				buckets[{x,y}].append(cell);
	}

	void addSlopes(const RoadTerrainPreview &t)
	{
		// target already includes local strength, contact and variable falloff.
		// Index only strips with a significant change on this side of the road.
		const int n = int(t.rows.size());
		const auto changed = [&](int k) { return std::abs(t.target[k] - t.ground[k]) >= MIN_CHANGE; };
		for (int i = 1; i < n + int(t.closed); ++i)
		{
			const int a = (i-1)*t.Across + t.Mid, b = (i%n)*t.Across + t.Mid;
			if (!hasGround(t.ground[a]) || !hasGround(t.ground[b])) continue;
			for (int side : {-1, 1})
				for (int j = 0; j < t.Outer; ++j)
				{
					const int x = a+j*side, y = b+j*side;
					if (changed(x) || changed(y) || changed(x+side) || changed(y+side))
						add({x, y, x+side, y+side, true});
				}
		}
	}

public:
	Footprint() = default;
	Footprint(const RoadGrid &g, double h, const RoadTerrainPreview *t = nullptr)
	{
		if (!g.isEmpty()) addRoad(0, g, h, t);
	}

	const WorldBoundBox &box() const { return bounds; }
	bool empty() const { return strips.isEmpty(); }

	// Share the Qt buffers needed for hit tests. Preview, materials and
	// terrain masks can be discarded before loading the next road.
	void addRoad(int owner, const RoadGrid &g, double h, const RoadTerrainPreview *t)
	{
		strips.append(Strip{owner,h,g.vertices});
		bounds.expand(g.vertices.constData(), int(g.vertices.size()));
		if (t && !t->target.isEmpty())
		{
			auto &s = strips.last();
			s.samples = t->samples;
			s.ground = t->ground;
			s.target = t->target;
			bounds.expand(s.samples.constData(), int(s.samples.size()));
			addSlopes(*t);
		}
		int start = 0;
		for (int i = 0; i + 1 < g.stations; ++i)
		{
			if (start + 1 < g.piece_starts.size() && g.piece_starts[start+1] == i) ++start;
			const int row = i - g.piece_starts.value(start);
			for (int j = 0; j < g.columns; ++j)
			{
				const int a = g.index(i,j), b = a+1, c = g.index(i+1,j), d = c+1;
				if ((row ^ j) & 1) add({a,b,c,d,false});
				else add({b,a,d,c,false});
			}
		}
	}

	// Generate only needs the first hit. A batch collects every road at a junction.
	bool contains(const Vec3 &p, QList<int> *owners = nullptr) const
	{
		if (owners) owners->clear();
		const auto test = [&](const Cell &cell) {
			const auto &s = strips[cell.strip];
			if (owners && owners->contains(s.owner)) return false;
			const auto &vertices = cell.slope ? s.samples : s.vertices;
			const auto hit = [&](int x, int y, int z) {
				const auto &a = vertices[x], &b = vertices[y], &c = vertices[z];
				const auto crossXY = [](const Vec3 &v, const Vec3 &w) { return double(v.x) * w.y - double(v.y) * w.x; };
				const double area = crossXY(b-a, c-a);
				if (std::abs(area) <= 1e-12) return false;
				const double u = crossXY(p-a, c-a) / area, v = crossXY(b-a, p-a) / area;
				if (u < 0 || v < 0 || u + v > 1) return false;
				if (!cell.slope)
					return std::abs(p.z - a.z - u * (b.z-a.z) - v * (c.z-a.z)) <= s.height;

				// Cluster pivots stay at the original height even on deep cuts.
				// Never interpolate through a hole or remove another level above it.
				const auto &g = s.ground;
				if (!hasGround(g[x]) || !hasGround(g[y]) || !hasGround(g[z])) return false;
				const auto at = [&](const QVector<double> &h) { return h[x]+u*(h[y]-h[x])+v*(h[z]-h[x]); };
				const double before = at(g);
				return std::abs(p.z - before) <= s.height && std::abs(at(s.target) - before) >= MIN_CHANGE;
			};
			if (!hit(cell.a,cell.b,cell.c) && !hit(cell.d,cell.c,cell.b)) return false;
			if (!owners) return true;
			owners->append(s.owner);
			return false;
		};
		const auto it = buckets.constFind({tile(p.x),tile(p.y)});
		return (it != buckets.cend() && std::any_of(it->cbegin(), it->cend(), test))
			|| std::any_of(large.cbegin(), large.cend(), test) || (owners && !owners->isEmpty());
	}
};

struct Hidden
{
	Instance instance;
	QList<int> roads;
};

// Immutable snapshots. Node Data carries the digest and a compact lookup index.
// UNIGINE clears its own .binary_nodes_data/<guid> on every save.
QByteArray digest(const QByteArray &bytes)
{
	return QCryptographicHash::hash(bytes, QCryptographicHash::Sha256).toHex();
}

bool store(const QDir &dir, const std::vector<Hidden> &items, QByteArray &link)
{
	if (items.empty()) { link.clear(); return true; }
	QByteArray bytes;
	QDataStream out(&bytes, QIODevice::WriteOnly);
	out.setVersion(QDataStream::Qt_6_0);
	out << quint32(0x41544301) << quint32(items.size());
	for (const auto &item : items)
	{
		out.setFloatingPointPrecision(QDataStream::SinglePrecision);
		for (int i = 0; i < 16; ++i)
			if (i % 4 != 3) out << item.instance.transform.mat[i];
		out << quint32(item.roads.size());
		for (int road : item.roads) out << qint32(road);
		out.setFloatingPointPrecision(QDataStream::DoublePrecision);
		out << quint32(item.instance.overrides.size());
		for (const auto &param : item.instance.overrides)
			out << qint32(param.surface) << QByteArray(param.parameter.makeString().get()) << qint32(param.type) << param.value;
	}
	if (out.status() != QDataStream::Ok || !dir.mkpath(".")) return false;
	link = digest(bytes);
	const QString path = dir.filePath(QString::fromLatin1(link) + ".bin");
	QFile previous(path);
	if (previous.exists()) return previous.open(QIODevice::ReadOnly) && previous.readAll() == bytes;
	QSaveFile file(path);
	return file.open(QIODevice::WriteOnly) && file.write(bytes) == bytes.size() && file.commit();
}

bool load(const QDir &dir, const QByteArray &link, std::vector<Hidden> &items)
{
	if (link.isEmpty()) return true;
	if (link.size() != 64 || QByteArray::fromHex(link).toHex() != link) return false;
	QFile file(dir.filePath(QString::fromLatin1(link) + ".bin"));
	if (!file.open(QIODevice::ReadOnly)) return false;
	const QByteArray bytes = file.readAll();
	if (digest(bytes) != link) return false;
	QDataStream in(bytes);
	in.setVersion(QDataStream::Qt_6_0);
	quint32 magic{}, count{};
	in >> magic >> count;
	if (magic != 0x41544301 || count > bytes.size()/60) return false;
	items.reserve(count);
	for (quint32 n = 0; n < count; ++n)
	{
		Hidden &item = items.emplace_back();
		auto &m = item.instance.transform;
		m = mat4_identity;
		in.setFloatingPointPrecision(QDataStream::SinglePrecision);
		for (int i = 0; i < 16; ++i)
			if (i % 4 != 3) in >> m.mat[i];
		quint32 owners{}, params{};
		in >> owners;
		if (!owners || owners > in.device()->bytesAvailable()/4) return false;
		for (quint32 j = 0; j < owners; ++j) { qint32 road{}; in >> road; item.roads.append(road); }
		in.setFloatingPointPrecision(QDataStream::DoublePrecision);
		in >> params;
		if (params > in.device()->bytesAvailable()/20) return false;
		for (quint32 j = 0; j < params; ++j)
		{
			qint32 surface{}, type{};
			QByteArray guid;
			double value{};
			in >> surface >> guid >> type >> value;
			const auto id = guidOf(QString::fromLatin1(guid));
			if (!id.isValid() || type < 0 || type > CustomParameterLayout::TYPE_UINT || surface < 0) return false;
			item.instance.overrides.append({surface, id, CustomParameterLayout::TYPE(type), value});
		}
	}
	return in.status() == QDataStream::Ok && in.atEnd();
}

// The cluster layer can be saved independently of the road. Bind the small
// index to the exact snapshot, and fall back to reading legacy .bin files.
constexpr char indexKey[] = "artist_tool_cluster_cutout_index";
QByteArray makeIndex(const QByteArray &link, const std::vector<Hidden> &items)
{
	if (items.empty()) return {};
	QSet<int> owners;
	WorldBoundBox bounds;
	for (const auto &item : items)
	{
		for (int owner : item.roads) owners.insert(owner);
		bounds.expand(Vec3(item.instance.transform.getColumn3(3)));
	}
	QJsonArray ids, limits;
	auto sorted = owners.values();
	std::sort(sorted.begin(), sorted.end());
	for (int id : sorted) ids.append(id);
	for (const auto &point : {bounds.minimum, bounds.maximum})
		for (double v : {point.x, point.y, point.z}) limits.append(v);
	return QJsonDocument(QJsonObject{{"link", QString::fromLatin1(link)}, {"roads", ids}, {"bounds", limits}})
		.toJson(QJsonDocument::Compact);
}

bool overlaps(const WorldBoundBox &a, const WorldBoundBox &b)
{
	return !a.isValid() || !b.isValid() || (a.maximum.x >= b.minimum.x && a.minimum.x <= b.maximum.x
		&& a.maximum.y >= b.minimum.y && a.minimum.y <= b.maximum.y);
}

bool hiddenNearby(const QJsonArray &bounds, const Mat4 &world, const WorldBoundBox &road)
{
	if (bounds.size() != 6) return true;
	for (const auto v : bounds) if (!v.isDouble()) return true;
	WorldBoundBox box;
	for (int i = 0; i < 8; ++i)
		box.expand(world * Vec3(bounds[(i & 1) ? 3 : 0].toDouble(), bounds[(i & 2) ? 4 : 1].toDouble(),
			bounds[(i & 4) ? 5 : 2].toDouble()));
	return overlaps(box, road);
}

bool visibleNearby(const ObjectMeshClusterPtr &cluster, const WorldBoundBox &road)
{
	if (!cluster->getNumMeshes()) return false;
	if (overlaps(cluster->getWorldBoundBox(), road)) return true;
	// Render bounds can miss the pivot of an offset mesh. Never force-load
	// an asset just to optimize the query.
	const auto mesh = cluster->getMeshCurrentRAM();
	if (!mesh) return true;
	const auto box = mesh->getBoundBox();
	return !box.isValid() || box.minimum.x > 0 || box.minimum.y > 0 || box.minimum.z > 0
		|| box.maximum.x < 0 || box.maximum.y < 0 || box.maximum.z < 0;
}

// Only Orphans infers deletion from missing nodes. RestoreAll deliberately
// releases every owner, without requiring the road layers to be loaded.
struct RoadOwners
{
	enum Mode { Single, Orphans, Recut, RestoreAll };
	int id{};
	Mode mode = Single;
	bool freeze_disabled = false;
	mutable QHash<int, bool> missing;

	bool matches(int candidate) const
	{
		if (mode == Single) return id == candidate;
		if (mode == RestoreAll) return true;
		if (mode == Recut) return false;
		if (!missing.contains(candidate))
			missing.insert(candidate, !isNodeAlive(World::getNodeByID(candidate)));
		return missing.value(candidate);
	}
};

bool verifySnapshot(const QDir &dir, const QByteArray &link, const std::vector<Hidden> &items)
{
	std::vector<Hidden> saved;
	return load(dir, link, saved) && saved.size() == items.size()
		&& std::equal(items.begin(), items.end(), saved.begin(), [](const Hidden &a, const Hidden &b) {
			return a.roads == b.roads && TransformKey{a.instance.transform} == TransformKey{b.instance.transform}
				&& a.instance.overrides == b.instance.overrides;
		});
}

bool plan(RoadCutout &result, const RoadOwners &owner, const Footprint &footprint,
	const Vector<NodePtr> &nodes, const QDir &dir)
{
	const auto &road = footprint.box();
	const bool cutting = !footprint.empty();
	const bool recut = owner.mode == RoadOwners::Recut;
	const bool restore_all = owner.mode == RoadOwners::RestoreAll;
	auto action = std::make_unique<ClusterEditAction>(false);
	action->metadata = std::make_unique<SetNodeDataAction>();
	for (const auto &node : nodes)
	{
		const auto cluster = checked_ptr_cast<ObjectMeshCluster>(node);
		if (!isNodeAlive(cluster) || isEditorInternal(cluster) || cluster->getPossessor() || !cluster->isSaveToWorldEnabled()) continue;
		// During generation disabled clusters are frozen, including their
		// existing cutouts. Explicit release must still be able to restore them.
		if ((cutting || owner.freeze_disabled) && !cluster->isEnabled()) continue;
		const bool visible = cutting && visibleNearby(cluster, road);
		const QByteArray oldLink(cluster->getData(linkKey));
		if (restore_all && oldLink.isEmpty() && !QByteArray(cluster->getData(indexKey)).isEmpty())
		{
			result.error = uiText("Missing cutout archive link for %1. No clusters changed.",
				"У кластера %1 потеряна ссылка на архив. Кластеры не изменены.").arg(cluster->getName());
			return false;
		}
		if (!visible && oldLink.isEmpty()) continue;
		const auto world = cluster->getWorldTransform();
		const auto inside = [&](const mat4 &local, QList<int> *hits = nullptr) {
			if (!footprint.contains(world * Vec3(local.getColumn3(3)), recut ? hits : nullptr)) return false;
			if (hits && !recut) hits->append(owner.id);
			return true;
		};
		// Hidden instances can acquire another owner even when no visible tree is hit.
		const auto index = restore_all ? QJsonObject() : QJsonDocument::fromJson(QByteArray(cluster->getData(indexKey))).object();
		const auto owners = index.value("roads").toArray();
		const bool indexed = !owners.isEmpty() && index.value("link").toString().toLatin1() == oldLink;
		const bool owned = indexed && std::any_of(owners.begin(), owners.end(),
			[&](const QJsonValue &v) { return owner.matches(v.toInt()); });
		const bool nearby = cutting && indexed && hiddenNearby(index.value("bounds").toArray(), world, road);
		if (indexed && !owned && !nearby && !visible) continue;
		std::vector<Hidden> snapshot;
		if (!load(dir, oldLink, snapshot))
		{
			// A broad-phase hit alone is not a dependency: a single sparse
			// cluster may cover the whole map. Never overwrite an unreadable link.
			bool affects = restore_all || owned || nearby || (recut && !indexed);
			if (!affects && visible)
				for (int i = 0; i < cluster->getNumMeshes() && !affects; ++i)
					affects = inside(cluster->getMeshTransform(i));
			if (!affects)
			{
				if (indexed) continue;
				result.warnings.append(uiText("Cannot check legacy cutout for %1 (%2.bin).",
					"Не удалось проверить старое вырезание для %1 (%2.bin).")
					.arg(cluster->getName()).arg(QString::fromLatin1(oldLink)));
				continue;
			}
			result.error = uiText("Missing or damaged cutout for %1: %2.bin. No clusters changed.",
				"Нет файла вырезания для %1 или он повреждён: %2.bin. Кластеры не изменены.")
				.arg(cluster->getName()).arg(QString::fromLatin1(oldLink));
			return false;
		}
		Edit edit{cluster->getID()};
		bool changed = false;
		// A merge may bring back visible copies, or a previous Generate may
		// already have archived them twice. Merge owners before releasing any.
		std::vector<Hidden> hidden;
		hidden.reserve(snapshot.size());
		QMultiHash<TransformKey, size_t> archived;
		archived.reserve(snapshot.size());
		const auto mergeOwners = [](QList<int> &roads, const QList<int> &owners) {
			const auto before = roads.size();
			for (int id : owners)
				if (!roads.contains(id)) roads.append(id);
			return roads.size() != before;
		};
		const auto archive = [&](Instance instance, QList<int> roads) {
			const TransformKey key{instance.transform};
			for (auto it = archived.constFind(key); it != archived.cend() && it.key() == key; ++it)
			{
				auto &item = hidden[it.value()];
				if (!item.instance.sameOverrides(instance)) continue;
				mergeOwners(item.roads, roads);
				return false;
			}
			archived.insert(key, hidden.size());
			hidden.push_back({std::move(instance), std::move(roads)});
			return true;
		};
		for (auto &item : snapshot)
			if (!archive(std::move(item.instance), std::move(item.roads))) changed = true;

		bool releasing = false;
		for (auto &item : hidden)
		{
			QList<int> hits;
			if (cutting && inside(item.instance.transform, &hits))
				changed |= mergeOwners(item.roads, hits);
			// Recut must retain all previous owners, including unloaded layers.
			else if (!recut && item.roads.removeIf([&](int id) { return owner.matches(id); }))
			{
				changed = true;
				releasing |= item.roads.isEmpty();
			}
		}

		QSet<size_t> already_visible;
		if (visible || releasing)
		{
			const int count = cluster->getNumMeshes();
			for (int i = 0; i < count; ++i)
			{
				const auto transform = cluster->getMeshTransform(i);
				QList<int> hits;
				if (visible && inside(transform, &hits))
				{
					// Keep every removed slot for Undo, including exact duplicates.
					edit.removed.push_back(readInstance(cluster, i));
					if (archive(edit.removed.back(), std::move(hits))) changed = true;
					else ++result.duplicates;
				}
				else if (releasing)
				{
					const TransformKey key{transform};
					auto it = archived.constFind(key);
					if (it == archived.cend()) continue;
					const auto instance = readInstance(cluster, i);
					for (; it != archived.cend() && it.key() == key; ++it)
						if (hidden[it.value()].instance.sameOverrides(instance))
							already_visible.insert(it.value());
				}
			}
		}
		if (releasing)
		{
			for (size_t j = 0; j < hidden.size(); ++j)
				if (hidden[j].roads.isEmpty())
				{
					if (already_visible.contains(j)) ++result.already_visible;
					else edit.added.push_back(std::move(hidden[j].instance));
				}
			hidden.erase(std::remove_if(hidden.begin(), hidden.end(),
				[](const Hidden &item) { return item.roads.isEmpty(); }), hidden.end());
		}
		if (!changed && edit.removed.empty())
		{
			if (owner.mode == RoadOwners::Single && !indexed && !hidden.empty() && std::any_of(hidden.begin(), hidden.end(),
				[&](const Hidden &item) { return item.roads.contains(owner.id); }))
				action->metadata->set(cluster, indexKey, makeIndex(oldLink, hidden));
			continue;
		}
		QByteArray link = oldLink;
		if (changed && (!store(dir, hidden, link) || !verifySnapshot(dir, link, hidden)))
		{
			result.error = uiText("Cannot save or verify the cutout in %1. No clusters changed.",
				"Не удалось сохранить или проверить вырезание в %1. Кластеры не изменены.").arg(dir.absolutePath());
			return false;
		}
		action->metadata->set(cluster, linkKey, link);
		action->metadata->set(cluster, indexKey, makeIndex(link, hidden));
		result.removed += int(edit.removed.size());
		result.restored += int(edit.added.size());
		if (!edit.removed.empty() || !edit.added.empty()) action->edits.push_back(std::move(edit));
	}

	result.action = std::move(action);
	return true;
}

bool planClusters(RoadCutout &result, const RoadOwners &owner, const Footprint &footprint)
{
#ifdef ARTIST_TOOL_DEV_PAGES
	if (result.fixture)
		return plan(result, owner, footprint, result.fixture->clusters, QDir(result.fixture->directory));
#endif
	Vector<NodePtr> nodes;
	if (owner.mode != RoadOwners::Recut || !footprint.empty()) World::getNodesByType(Node::OBJECT_MESH_CLUSTER, nodes);
	QDir data(QString::fromUtf8(Engine::get()->getDataPath()));
	return plan(result, owner, footprint, nodes, QDir(data.absoluteFilePath("../tools/artist_tool/cutouts")));
}

// A bit that was already set by the artist is never owned by us. For each
// bit added by the tool, remember every road that still needs it.
constexpr char clutterKey[] = "artist_tool_clutter_roads";
class ClutterMasks final : public TrackedEditorAction
{
public:
	struct Change { int id, before, after; };
	QVector<Change> changes;
	bool validate() override
	{
		for (const auto &change : changes)
			if (!isNodeAlive(checked_ptr_cast<ObjectMeshClutter>(World::getNodeByID(change.id)))) return false;
		return true;
	}
	void apply() override { put(true); }
	void undo() override { put(false); }
	void redo() override { put(true); }

private:
	void put(bool after)
	{
		for (const auto &change : changes)
			if (auto node = checked_ptr_cast<ObjectMeshClutter>(World::getNodeByID(change.id)))
			{
				const int changed = change.before ^ change.after;
				const int bits = after ? change.after : change.before;
				node->setCutoutIntersectionMask((node->getCutoutIntersectionMask() & ~changed) | (bits & changed));
			}
	}
};

void planClutter(RoadCutout &result, const RoadOwners &owner, const RoadGrid *grid, int bit, const Vector<NodePtr> &nodes)
{
	WorldBoundBox box;
	if (grid) box.expand(grid->vertices.constData(), int(grid->vertices.size()));
	auto masks = std::make_unique<ClutterMasks>();
	for (const auto &node : nodes)
	{
		auto clutter = checked_ptr_cast<ObjectMeshClutter>(node);
		if (!isNodeAlive(clutter) || isEditorInternal(clutter) || clutter->getPossessor() || !clutter->isSaveToWorldEnabled()) continue;
		if (!grid && !clutter->hasData(clutterKey)) continue;
		const bool wanted = grid && clutter->isEnabled() && clutter->getIntersection() && !clutter->getCutoutInverse()
			&& overlaps(clutter->getWorldBoundBox(), box);
		if (wanted) ++result.clutters;
		const int before = clutter->getCutoutIntersectionMask();
		int after = before;
		const auto old = QJsonDocument::fromJson(QByteArray(clutter->getData(clutterKey))).object();
		auto owners = old;
		for (int b = 0; b < 32; ++b)
		{
			const int flag = int(1u << b);
			const QString key = QString::number(b);
			auto roads = owners.value(key).toArray();
			if (wanted && bit == b)
			{
				if (roads.isEmpty() && (before & flag)) continue;
				if (!roads.contains(owner.id)) roads.append(owner.id);
				after |= flag;
			} else
			{
				const auto count = roads.size();
				for (int i = int(count) - 1; i >= 0; --i)
					if (owner.matches(roads.at(i).toInt())) roads.removeAt(i);
				if (count == roads.size()) continue;
				if (roads.isEmpty()) after &= ~flag;
			}
			if (roads.isEmpty()) owners.remove(key);
			else owners.insert(key, roads);
		}
		if (owners != old)
			result.action->metadata->set(clutter, clutterKey, owners.isEmpty() ? QByteArray() : QJsonDocument(owners).toJson(QJsonDocument::Compact));
		if (before != after)
		{
			masks->changes.append({clutter->getID(), before, after});
			if (owner.mode == RoadOwners::Orphans) ++result.clutters;
		}
	}
	if (!masks->changes.isEmpty()) result.masks = std::move(masks);
}
} // namespace

void configureCutoutDecal(const DecalMeshPtr &proxy, Math::Vec3 pivot, float height, int bit)
{
	pivot.z += height;
	proxy->setWorldTransform(Math::translate(pivot));
	proxy->setRadius(2 * height);
	proxy->setViewportMask(0);
	proxy->setGrassInteractionEnabled(false);
	proxy->setClutterInteractionEnabled(true);
	// The mask setter registers a new decal only when interaction is already
	// enabled. Regeneration leaves the clutter's own mask unchanged.
	proxy->setIntersectionMask(int(1u << bit));
}

bool RoadCutout::active(const NodePtr &root)
{
	return root && root->hasData(ownerKey) && QByteArray(root->getData(ownerKey)) == QByteArray::number(root->getID());
}

void RoadCutout::trackOwner(const NodePtr &root)
{
#if !__has_include(<editor/UnigineWorld.h>)
	if (root) detachedOwners.insert(root->getID(),false);
#else
	Q_UNUSED(root);
#endif
}

bool RoadCutout::prepare(const NodePtr &root, const RoadGrid *grid, const RoadSettings *settings,
	const RoadTerrainPreview *auto_terrain)
{
	if (settings) trackOwner(root);
	const RoadOwners owner{root ? root->getID() : 0, root ? RoadOwners::Single : RoadOwners::Orphans, settings && settings->cut_clusters};
	Footprint footprint;
	if (grid && settings && settings->cut_clusters)
		footprint.addRoad(owner.id, *grid, settings->cut_height, auto_terrain);
	if (!planClusters(*this, owner, footprint)) return false;
	if (root && (grid || active(root)))
		action->metadata->set(root, ownerKey, grid ? QByteArray::number(root->getID()) : QByteArray());
	Vector<NodePtr> clutters;
#ifdef ARTIST_TOOL_DEV_PAGES
	if (fixture) clutters = fixture->clutters;
	else
#endif
		World::getNodesByType(Node::OBJECT_MESH_CLUTTER, clutters);
	planClutter(*this, owner, settings && settings->cut_clutter ? grid : nullptr, settings ? settings->cut_bit : 0, clutters);
	return true;
}

bool RoadCutout::prepareRecut(int &roads)
{
	roads = 0;
	Footprint footprint;
	// Never switch the active editor's selection or touch generated pieces.
	RoadBuilder reader;
	QString reason;
	reader.on_message = [&](int, const QString &text) { reason = text; };
	for (const auto &road : reader.findRoads())
	{
#ifdef ARTIST_TOOL_DEV_PAGES
		if (fixture && !fixture->roads.contains(road.id)) continue;
#endif
		const auto root = World::getNodeByID(road.id);
		if (!isNodeAlive(root) || !root->isEnabled() || road.points < 2) continue;
		// Detach on every exit. A normal road switch or destructor restores
		// hidden mesh pieces, which belong to the live viewport, not this reader.
		const QScopedValueRollback<NodePtr> detach(reader.root_);
		reader.settings_.cut_clusters = false; // No inherited page settings for a road without valid JSON.
		reader.set_road(root, false);
		const auto &settings = reader.settings_;
		if (!settings.cut_clusters) continue;
		reason.clear();
		if (!reader.prepare_generation_grid())
		{
			error = uiText("Cannot compute the cutout for %1. %2 No clusters changed.",
				"Не удалось вычислить вырезание для %1. %2 Кластеры не изменены.").arg(road.name, reason);
			return false;
		}
		if (reader.cutout_.isEmpty()) continue;
		footprint.addRoad(road.id, reader.cutout_, settings.cut_height,
			settings.usesTerrainLayer() && settings.terrain_mode == TerrainMode::Auto ? &reader.terrain_ : nullptr);
		++roads;
	}
	return planClusters(*this, {0, RoadOwners::Recut}, footprint);
}

bool RoadCutout::prepareRestoreAll()
{
	return planClusters(*this, {0, RoadOwners::RestoreAll}, {});
}

namespace
{
// Editor transactions call all child actions even if one of them cannot be
// replayed. Keep the road together and resolve every cluster before touching
// the files, nodes or clutter flags in either direction.
class RoadEdit final : public TrackedEditorAction
{
public:
	explicit RoadEdit(RoadCutout &cut)
		: clusters(std::move(cut.action)), masks(std::move(cut.masks)), geometry(std::move(cut.geometry)) {}

	bool finish()
	{
		if (!ready() || !clusters->replay(false))
		{
			geometry.undo();
			return false;
		}
		if (masks) masks->apply();
		applied = true;
		return true;
	}
	void apply() override { redo(); }
	void undo() override
	{
		if (!applied || !ready() || !clusters->replay(true, [this] { return geometry.files.restore(false); })) return;
		if (masks) masks->undo();
		geometry.restoreNodes(false);
		applied = false;
	}
	void redo() override
	{
		if (applied || !ready() || !clusters->replay(false, [this] { return geometry.files.restore(true); })) return;
		geometry.restoreNodes(true);
		if (masks) masks->redo();
		applied = true;
	}
private:
	bool ready() const
	{
		if ((!masks || masks->validate()) && geometry.ready()) return true;
		Log::warning("Artist Tool: road edit skipped because a node is unavailable.\n");
		return false;
	}
	bool applied{};
	std::unique_ptr<Clusters::ClusterEditAction> clusters;
	std::unique_ptr<TrackedEditorAction> masks;
	GenerationAction geometry;
};
}

bool RoadCutout::commit()
{
	for (const auto &warning : warnings) Log::warning("Artist Tool: %s\n", warning.toUtf8().constData());
	if (geometry.empty() && !masks && action->edits.empty() && action->metadata->isEmpty()) return true;
	auto edit = std::make_unique<RoadEdit>(*this);
	if (!edit->finish())
	{
		error = uiText("Vegetation changed. Road edit cancelled.", "Растительность изменилась. Правка дороги отменена.");
		return false;
	}
	::UnigineEditor::Undo::push(edit.release());
	return true;
}

void watchRoadRemovals(QObject *context, EventConnections &connections)
{
	using namespace ::UnigineEditor;
	const auto restore = [](const Vector<NodePtr> &removed) {
		for (const NodePtr &node : removed)
		{
			RoadCutout cut;
#ifdef ARTIST_TOOL_DEV_PAGES
			cut.fixture = RoadCutout::removalFixture;
			if (cut.fixture && !cut.fixture->roads.contains(node->getID())) continue;
#endif
			if (!cut.prepare(node))
			{
				Log::error("Artist Tool: %s Undo deletion and restore the archive.\n", cut.error.toUtf8().constData());
				// Delete has already removed the node. Track its terrain independently
				// of the unavailable cluster archive, in the same editor transaction.
				if (RoadLayer::hasBinding(node) && !RoadLayer::deferRemoval(node))
					Log::error("Artist Tool: cannot schedule terrain cleanup. Undo deletion.\n");
				continue;
			}
			RoadLayer::Plan layer;
			if (!layer.prepare(node))
			{
				const bool deferred = RoadLayer::deferRemoval(node,&cut);
				Log::error("Artist Tool: %s %s\n",layer.error.toUtf8().constData(),deferred
					? "Terrain cleanup deferred until the next Generate on this LMap." : "Undo the deletion and retry.");
				if (!deferred) continue;
			}
			else layer.apply(cut);
			if (!cut.commit())
			{
				Log::error("Artist Tool: %s\n", cut.error.toUtf8().constData());
				if (RoadLayer::hasBinding(node)) RoadLayer::deferRemoval(node);
			}
		}
	};
#if __has_include(<editor/UnigineWorld.h>)
	Q_UNUSED(connections);
	QObject::connect(Undo::instance(), &Undo::activity, context, [restore](const Action *step) {
		const auto *removed = dynamic_cast<const RemoveNodesAction *>(step);
		if (!removed) return;
		auto pending = removed->getNodes();
		Vector<NodePtr> roads;
		for (int i = 0; i < pending.size(); ++i)
		{
			const NodePtr node = pending[i];
			if (!node || node.isDeleted() || isNodeAlive(node)) continue;
			if (node->getType() == Node::NODE_LAYER || node->getType() == Node::NODE_REFERENCE) continue;
			for (int j = 0; j < node->getNumChildren(); ++j) pending.append(node->getChild(j));
			if (RoadCutout::active(node) || RoadLayer::hasBinding(node)) roads.append(node);
		}
		restore(roads);
	});
#else
	const auto remember = [](const NodePtr &node) {
		if (node && node->getType() == Node::NODE_DUMMY
			&& (RoadCutout::active(node) || RoadLayer::hasBinding(node)) && isNodeAlive(node))
			RoadCutout::trackOwner(node);
	};
	detachedOwners.clear();
	if (Unigine::World::isLoaded())
	{
		Vector<NodePtr> nodes;
		Unigine::World::getNodesByType(Node::NODE_DUMMY,nodes);
		for (const auto &node : nodes) remember(node);
	}
	Node::getEventNodeLoad().connect(connections, remember);
	Unigine::World::getEventPreWorldClear().connect(connections, [](const char *) {
		detachedOwners.clear();
	});
	// RemoveNodeMemo releases the subtree to Undo and detaches its top node
	// before activity(). A disable, reparent or layer unload is not a deletion.
	QObject::connect(Undo::instance(), &Undo::activity, context, [restore,restoring=false]() mutable {
		if (restoring || detachedOwners.isEmpty() || !Unigine::World::isLoaded()) return;
		Vector<NodePtr> roads;
		for (auto it = detachedOwners.begin(); it != detachedOwners.end();)
		{
			const auto node = Unigine::World::getNodeByID(it.key());
			if (!node || node.isDeleted())
			{
				it = detachedOwners.erase(it);
				continue;
			}
			bool &detached = it.value();
			++it;
			if (node->isShowInEditorEnabledSelf() || isNodeAlive(node))
			{
				detached = false;
				continue;
			}
			if (detached) continue;
			detached = true;
			if (!RoadCutout::active(node) && !RoadLayer::hasBinding(node)) continue;
			auto top = node;
			while (top->getParent() && top->getType() != Node::NODE_LAYER && top->getType() != Node::NODE_REFERENCE)
				top = top->getParent();
			if (top->getType() == Node::NODE_LAYER || top->getType() == Node::NODE_REFERENCE) continue;
			if (top->hasData("unigine_editor_undo_tag") && !top->isEnabledSelf() && !top->isSaveToWorldEnabledSelf())
				roads.append(node);
		}
		// Each restore calls Undo::push, which emits activity synchronously.
		// All transitions in this transaction have already been collected.
		if (roads.empty()) return;
		QScopedValueRollback<bool> guard(restoring,true);
		restore(roads);
	});
#endif
}
#ifdef ARTIST_TOOL_DEV_PAGES
// Exercise the real cluster API without touching scene nodes or editor history.
void testRoadCutout()
{
	using namespace Unigine::Math;
	QTemporaryDir temp;
	if (!temp.isValid()) { Log::error("Cutout test: no temporary directory\n"); return; }
	auto a = NodeDummy::create(), b = NodeDummy::create();
	auto cluster = ObjectMeshCluster::create();
	auto clutter = ObjectMeshClutter::create();
	cluster->setSaveToWorldEnabled(true);
	clutter->setSaveToWorldEnabled(true);
	clutter->setIntersection(true);
	clutter->setCutoutIntersectionMask(4);
	Vector<NodePtr> clusters, clutters;
	clusters.append(cluster);
	clutters.append(clutter);
	auto add = [&](float x, float z) {
		mat4 transform = mat4_identity;
		transform.setColumn3(3, vec3(x, 0, z));
		cluster->setMeshTransform(cluster->addMeshTransform(), transform);
	};
	RoadGrid grid;
	grid.columns = 1;
	grid.stations = 2;
	grid.vertices = {Vec3(-1,-1,0), Vec3(1,-1,0), Vec3(-1,1,0), Vec3(1,1,0)};
	auto step = [&](RoadCutout &cut, const NodePtr &road, const RoadGrid *shape, int bit = 7, double height = 2.) {
		if (!plan(cut, {road->getID()}, shape ? Footprint(*shape, height) : Footprint(), clusters, QDir(temp.path()))) return false;
		planClutter(cut, {road->getID()}, shape, bit, clutters);
		cut.action->apply();
		if (cut.masks) cut.masks->apply();
		return true;
	};
	const char *result = [&]() -> const char * {
		auto clear = [&]() {
			for (int i=cluster->getNumMeshes()-1;i>=0;--i) cluster->removeMeshTransform(i);
		};
		add(0,-3); add(0,0); add(0,3);
		cluster->updateSpatialTree();
		RoadCutout low, high, restore;
		if (!step(low,a,&grid) || low.removed != 1 || cluster->getNumMeshes()!=2) return "CUT-04 low";
		for (int i=0;i<2;++i)
			if (std::abs(cluster->getMeshTransform(i).getColumn3(3).z)!=3) return "CUT-04 survivors";
		if (!step(high,a,&grid,7,4.) || cluster->getNumMeshes()!=0
			|| !step(restore,a,nullptr) || restore.restored!=3 || cluster->getNumMeshes()!=3) return "CUT-04 high";
		clear();
		for (float x : {0.f,1.5f,2.5f,3.5f}) add(x,0);
		cluster->updateSpatialTree();
		for (int margin : {1,0,-1,-2})
		{
			RoadGrid width=grid;
			for (auto &point:width.vertices) point.x*=2;
			const bool active=width.applyCutMargin(margin);
			if (std::abs(width.vertices[1].x-width.vertices[0].x-(4+2*margin))>1.e-5) return "CUT-03 width";
			RoadCutout cut, release;
			if (active!=(margin>-2) || !step(cut,a,active?&width:nullptr) || cluster->getNumMeshes()!=2-margin)
				return "CUT-03 count";
			for(int i=0;i<cluster->getNumMeshes();++i)
				if (cluster->getMeshTransform(i).getColumn3(3).x<2+margin) return "CUT-03 edge";
			if (!step(release,a,nullptr) || cluster->getNumMeshes()!=4) return "CUT-03 restore";
		}
		clear();
		add(0,0);
		cluster->updateSpatialTree();
		for(bool reverse : {false,true})
		{
			RoadCutout one, two, switched, release1, release2;
			if (!step(one,a,&grid) || !step(two,b,&grid) || cluster->getNumMeshes()!=0) return "CUT-06 owners";
			if (!step(switched,a,&grid,8) || clutter->getCutoutIntersectionMask()!=(4|128|256)) return "CUT-09 change";
			if (!step(release1,reverse?b:a,nullptr) || release1.restored || cluster->getNumMeshes()!=0)
				return "CUT-06 still hidden";
			if (clutter->getCutoutIntersectionMask()!=(4|(reverse?256:128))) return "CUT-09 remaining";
			if (!step(release2,reverse?a:b,nullptr) || release2.restored!=1 || cluster->getNumMeshes()!=1)
				return "CUT-06 restore";
			if (clutter->getCutoutIntersectionMask()!=4) return "CUT-09 release";
		}
		RoadCutout manual, released;
		if (!step(manual,a,&grid,2) || !step(released,a,nullptr) || clutter->getCutoutIntersectionMask()!=4)
			return "CUT-09 manual";
		// Releasing an existing archive writes an empty key. A subsequent Undo
		// must restore that empty key, whereas a first-ever cut must remove it.
		if (!cluster->hasData(linkKey) || !QByteArray(cluster->getData(linkKey)).isEmpty()) return "empty archive link";
		RoadCutout recut_empty;
		if (!step(recut_empty,a,&grid,2) || recut_empty.removed!=1) return "recut empty link";
		recut_empty.action->undo();
		if (!cluster->hasData(linkKey) || !QByteArray(cluster->getData(linkKey)).isEmpty() || cluster->getNumMeshes()!=1)
			return "undo to empty link";
		clear();
		cluster->removeData(linkKey);
		cluster->removeData(indexKey);
		clutter->removeData(clutterKey);
		add(0,0); add(5,0); add(0,8);
		cluster->updateSpatialTree();
		Log::message("Artist Tool cutout cases: CUT-03 CUT-04 CUT-06 CUT-09 PASS\n");
		// A deep cut on one side, with the opposite shoulder unchanged.
		RoadTerrainPreview slope;
		slope.prepare({Vec3(0,-1,0),Vec3(0,1,0)}, {0,1}, {1,1}, {1,1}, {0,0}, {false,false}, false);
		for (int k : slope.pending) slope.ground[k] = std::abs(slope.samples[k].y);
		slope.pending.clear();
		RoadSmoothing filter{1,50,100,0,3,1};
		slope.configure({filter,filter}, TerrainMode::Auto);
		for (int k : slope.pending)
			slope.ground[k] = std::abs(slope.samples[k].y) + (slope.samples[k].x > 0 ? 4.0 : 0.0);
		slope.finish();
		const Footprint graded(grid, 2, &slope);
		if (!graded.contains(Vec3(2,0,4)) || graded.contains(Vec3(2,0,8))
			|| graded.contains(Vec3(-2,0,0)) || graded.contains(Vec3(3.99,0,4))
			|| Footprint(grid, 2).contains(Vec3(2,0,4))) return "selective terrain cut";
		// Sloped, widening road with uneven station spacing. Each hatch must
		// stay on one side and between the road edge and the outer boundary.
		RoadGrid road;
		road.columns = 1;
		road.stations = 3;
		road.vertices = {Vec3(-2,0,0), Vec3(2,0,0), Vec3(-2.2,2,1), Vec3(2.2,2,1), Vec3(-3,10,5), Vec3(3,10,5)};
		RoadGrid mask = road;
		if (!mask.applyCutMargin(5)) return "positive margin";
		const auto ribbon = mask.clutterRibbon(2, false);
		if (ribbon.numTriangles() != 2 || ribbon.vertices != QVector<Vec3>{mask.vertices[0], mask.vertices[1],
			mask.vertices[4], mask.vertices[5]}) return "clutter ribbon ends";
		RoadGrid bend = mask;
		bend.vertices[3].x += 1;
		if (bend.clutterRibbon(2, false).stations != 3) return "clutter ribbon bend";
		bend = mask;
		bend.vertices[2].z += 0.1;
		if (bend.clutterRibbon(0.1, false).stations != 3) return "clutter ribbon height";
		RoadGrid strip;
		strip.columns = 2;
		strip.stations = 6;
		for (int y = 0; y < strip.stations; ++y)
			for (int x : {-2, 0, 2}) strip.vertices.append(Vec3(x,y,0));
		const auto reduced = strip.clutterRibbon(2, false);
		if (reduced.columns != 1 || reduced.stations != 4 || reduced.vertices.size() != 8
			|| reduced.vertices.last() != strip.vertices.last()) return "clutter ribbon density";
		strip.stations = 5;
		strip.vertices.resize(15);
		for (int j = 0; j <= strip.columns; ++j) strip.vertices[strip.index(4, j)] = strip.vertices[j];
		if (strip.clutterRibbon(2, true).stations != 5) return "clutter ribbon seam";
		RoadMarginPreview preview;
		preview.build(road, mask, 5, false);
		if (preview.outline.size() != 8 || preview.inner_edges.size() != 4 || preview.hatching.isEmpty()) return "margin outline";
		for (const auto &line : preview.hatching)
		{
			if (line.first.x * line.second.x <= 0) return "hatching crosses road";
			for (const auto &p : {line.first, line.second})
			{
				const double offset = std::abs(p.x) - (2 + 0.1 * p.y);
				if (offset < -1e-5 || offset > 5.00001 || std::abs(p.z - 0.5 * p.y) > 1e-5) return "margin bounds";
			}
		}
		// Two shallow bends are skipped by the decal. The outline and
		// section marks follow its rows, but hatching stops at the road.
		RoadGrid curve;
		curve.columns = 2;
		curve.stations = 6;
		for (int i = 0; i < curve.stations; ++i)
		{
			const double shift = (i == 1 || i == 3) ? 0.15 : 0.0;
			for (int x : {-2, 0, 2}) curve.vertices.append(Vec3(x + shift, 5 * i, 0));
		}
		for (double margin : {2.0, 0.05, -0.25, -0.05})
		{
			RoadGrid adjusted = curve;
			if (!adjusted.applyCutMargin(margin)) return "margin width";
			QVector<int> rows;
			const auto decal = adjusted.clutterRibbon(2, false, &rows, margin);
			preview.build(curve, adjusted, margin, false, rows);
			const auto expected = margin > 0 ? QVector<int>{0, 2, 4, 5}
				: margin < -0.1 ? QVector<int>{0, 1, 2, 3, 5} : QVector<int>{0, 1, 2, 3, 4, 5};
			if (rows != expected || preview.outline.size() != 2 * rows.size() + 2
				|| preview.sections.size() != 2 * (rows.size() - 2)
				|| preview.inner_edges.size() != 10 || preview.hatching.isEmpty()) return "margin decal rows";
			if (margin < 0 && Footprint(decal, 2).contains(Vec3(-1.90, 5, 0))) return "clutter outside road";
			for (int edge : {0, 1})
			{
				const auto vertex = [&](int row) { return decal.vertices[decal.index(row, edge)]; };
				for (int i = 1; i < decal.stations; ++i)
				{
					if (!preview.outline.contains({vertex(i-1), vertex(i)})) return "margin decal edge";
					if (i + 1 < decal.stations && !preview.sections.contains(
						{curve.vertices[curve.index(rows[i], 2 * edge)], vertex(i)})) return "margin decal section";
				}
			}
			for (const auto &line : preview.hatching)
				for (const auto &p : {line.first, line.second})
				{
					const double shift = p.y < 20 ? 0.15 * (1 - std::abs(std::fmod(p.y, 10.0) / 5 - 1)) : 0.0;
					const double chord = margin > 0 ? 0 : (margin < -0.1 && p.y > 15 ? 0.015 * (25 - p.y) : shift);
					const double side = margin > 0 ? 1 : -1;
					if (side * (std::abs(p.x - shift) - 2) < -1e-5 || side * (std::abs(p.x - chord) - 2 - margin) > 1e-5)
						return "margin decal hatch";
				}
		}
		RoadGrid taper;
		taper.columns = 1;
		taper.stations = 3;
		taper.vertices = {Vec3(-4,0,0), Vec3(4,0,0), Vec3(-1,10,0), Vec3(1,10,0), Vec3(-4,20,0), Vec3(4,20,0)};
		taper.piece_starts = {0, 1};
		taper.insertCutTransitions(-2);
		if (taper.stations != 5 || taper.piece_starts != QVector<int>{0, 2}) return "taper stations";
		const auto full = taper;
		if (!taper.applyCutMargin(-2)) return "taper collapsed";
		QVector<int> taper_rows;
		const auto tapered = taper.clutterRibbon(2, false, &taper_rows, -2);
		preview.build(full, taper, -2, false, taper_rows);
		if (preview.hatching.isEmpty()) return "taper preview";
		for (const auto *shape : {static_cast<const RoadGrid *>(&taper), &tapered})
		{
			const Footprint area(*shape, 2);
			if (area.contains(Vec3(0.25,8,0)) || area.contains(Vec3(0.25,12,0))
				|| area.contains(Vec3(0.6,5,0)) || !area.contains(Vec3(0.4,5,0))) return "taper footprint";
		}
		// Inset past several internal columns, including a narrow colour edge.
		// The new edges must take the interpolated heights of the road.
		RoadGrid bank;
		bank.columns = 6;
		bank.stations = 2;
		for (int y : {0, 10})
			for (double x : {-4.0, -3.9, -2.0, 0.0, 2.0, 3.9, 4.0})
				bank.vertices.append(Vec3(x, y, x * 0.5));
		RoadGrid inset = bank;
		if (!inset.applyCutMargin(-3)) return "inset width";
		for (const auto &p : inset.vertices)
			if (std::abs(p.x) > 1.00001 || std::abs(p.z - p.x * 0.5) > 1e-5) return "inset columns";
		const Footprint footprint(inset, 0.1);
		if (!footprint.contains(Vec3(0.9, 5, 0.45)) || footprint.contains(Vec3(1.1, 5, 0.55)))
			return "inset cluster";
		const auto narrow = inset.clutterRibbon(2, false);
		if (narrow.vertices.first().x != -1 || narrow.vertices.last().x != 1) return "inset clutter";
		for (double margin : {-4.0, -1000.0})
		{
			RoadGrid collapsed = bank;
			if (collapsed.applyCutMargin(margin)) return "inverted cutout";
			for (const auto &v : collapsed.vertices)
				if (v.x != 0 || v.z != 0) return "collapsed columns";
		}
		preview.build(road, road, 0, false);
		if (!preview.outline.isEmpty() || !preview.inner_edges.isEmpty() || !preview.sections.isEmpty()
			|| !preview.hatching.isEmpty()) return "zero margin";
		RoadCutout first, second, moved, remove_b, remove_a;
		if (!step(first, a, &grid) || first.removed != 1 || cluster->getNumMeshes() != 2
			|| clutter->getCutoutIntersectionMask() != 132) return "first cut";
		const QByteArray link(cluster->getData(linkKey));
		if (link.size() != 64) return "link";
		first.masks->undo();
		first.action->undo();
		if (cluster->getNumMeshes() != 3 || cluster->hasData(linkKey) || clutter->getCutoutIntersectionMask() != 4) return "undo";
		first.action->redo();
		first.masks->redo();
		if (cluster->getNumMeshes() != 2 || cluster->getData(linkKey) != link) return "redo";
		// The road layer need not carry an owner marker for release.
		const QDir snapshots(temp.path());
		RoadCutout unrelated, missing;
		if (!plan(unrelated, {b->getID()}, {}, clusters, QDir(temp.filePath("missing")))
			|| plan(missing, {a->getID()}, {}, clusters, QDir(temp.filePath("missing")))) return "owner index";
		cluster->setEnabled(false);
		RoadGrid elsewhere = grid;
		for (auto &point : elsewhere.vertices) point.x += 5;
		RoadCutout frozen;
		if (!plan(frozen, {a->getID()}, Footprint(elsewhere, 2), clusters, snapshots)
			|| frozen.removed || frozen.restored || !frozen.action->metadata->isEmpty()) return "disabled owner";
		cluster->setEnabled(true);
		add(12,0);
		cluster->updateSpatialTree();
		if (!step(second, b, &grid) || second.removed || second.restored) return "overlap";
		for (auto &point : grid.vertices) point.x += 5;
		if (!step(moved, a, &grid) || moved.removed != 1 || moved.restored || cluster->getNumMeshes() != 2) return "move";
		if (!step(remove_b, b, nullptr) || remove_b.restored != 1) return "remove B";
		if (!step(remove_a, a, nullptr) || remove_a.restored != 1 || cluster->getNumMeshes() != 4
			|| clutter->getCutoutIntersectionMask() != 4) return "remove A";
		cluster->setEnabled(false);
		RoadCutout disabled;
		if (!step(disabled, a, &grid) || disabled.removed) return "disabled cluster";
		cluster->setEnabled(true);
		RoadCutout initial;
		Footprint one;
		one.addRoad(a->getID(), grid, 2, nullptr);
		const RoadOwners all{0, RoadOwners::Recut};
		if (!plan(initial, all, one, clusters, snapshots) || initial.removed != 1
			|| !initial.action->replay(false) || cluster->getNumMeshes() != 3) return "recut fresh";
		const QByteArray original(cluster->getData(linkKey));
		// Recut must add B even when A already hid every instance at the junction.
		Footprint junction;
		junction.addRoad(a->getID(), grid, 2, nullptr);
		junction.addRoad(b->getID(), grid, 2, nullptr);
		RoadCutout claim, release;
		if (!plan(claim, all, junction, clusters, snapshots) || claim.removed
			|| !claim.action->replay(false) || !plan(release, {a->getID()}, {}, clusters, snapshots)
			|| release.restored || !claim.action->replay(true)) return "hidden junction owner";

		// The artist's cluster returned one archived instance plus new
		// paint. Both roads overlap. Undo must recover the exact merged state.
		add(5,0);
		add(5.5f,0);
		add(5.5f,0);
		cluster->updateSpatialTree();
		RoadCutout generate, after_generate;
		if (!plan(generate, {a->getID()}, one, clusters, snapshots) || generate.duplicates != 2
			|| !generate.action->replay(false)
			|| !plan(after_generate, {a->getID()}, {}, clusters, snapshots) || after_generate.restored != 2
			|| !generate.action->replay(true)) return "generate merged cluster";
		RoadCutout recut, repeat, broken, release_a, release_b;
		if (plan(broken, all, junction, clusters, QDir(temp.filePath("missing"))) || cluster->getNumMeshes() != 6)
			return "recut missing archive";
		if (!plan(recut, all, junction, clusters, snapshots) || recut.removed != 3 || recut.duplicates != 2 || recut.restored
			|| !recut.action->replay(false) || cluster->getNumMeshes() != 3) return "recut merged cluster";
		const QByteArray merged(cluster->getData(linkKey));
		std::vector<Hidden> checked;
		if (!load(snapshots, merged, checked) || checked.size() != 2
			|| checked[0].roads != QList<int>{a->getID(), b->getID()} || checked[1].roads != checked[0].roads)
			return "recut duplicate or missing owner";
		if (!plan(repeat, all, junction, clusters, snapshots) || repeat.removed || !repeat.action->metadata->isEmpty()
			|| !repeat.action->edits.empty()) return "recut twice";
		if (!recut.action->replay(true) || cluster->getNumMeshes() != 6 || cluster->getData(linkKey) != original
			|| !recut.action->replay(false) || cluster->getData(linkKey) != merged) return "recut undo redo";
		if (!step(release_a, a, nullptr) || release_a.restored || !step(release_b, b, nullptr)
			|| release_b.restored != 2 || cluster->getNumMeshes() != 5) return "recut restore once";
		// Thousands of instances with distinct local transforms, including
		// the fourth column. A missing version must never decode as empty.
		std::vector<Hidden> batch(10000), loaded;
		for (int i = 0; i < int(batch.size()); ++i)
		{
			batch[i].instance.transform = mat4_identity;
			batch[i].instance.transform.setColumn3(3, vec3(float(i), 2.5f, -7));
			batch[i].roads = {a->getID(), b->getID()};
		}
		QByteArray version;
		const QDir dir(temp.path());
		if (!store(dir, batch, version) || !load(dir, version, loaded) || loaded.size() != batch.size()) return "storage";
		for (int i = 0; i < int(batch.size()); ++i)
			if (!(TransformKey{batch[i].instance.transform} == TransformKey{loaded[i].instance.transform})
				|| batch[i].roads != loaded[i].roads) return "roundtrip";
		if (load(dir, QByteArray(64, '0'), loaded)) return "missing file";
		return "PASS";
	}();
	Log::message("Artist Tool cutout test: %s\n", result);

	// Generate replaces the decal each time. Only the first Generate changes
	// the clutter mask. Test a four-metre road with margins 0 -> -1 -> 5 -> 0.
	const auto make_proxy = [](float margin) {
		const float half = 2;
		const auto mesh = Mesh::create();
		mesh->addSurface("test");
		RoadGrid strip;
		strip.columns = 2;
		strip.stations = 3;
		for (float y : {-12.f, 0.f, 12.f})
			for (float x : {-half, 0.f, half}) strip.vertices.append(Vec3(x,y,0));
		strip.applyCutMargin(margin);
		const auto ribbon = strip.clutterRibbon(2, false);
		for (const auto &vertex : ribbon.vertices)
		{
			const vec3 p(vertex);
			mesh->addVertex(p);
			mesh->addTexCoord0(vec2(p.x, p.y), 0);
		}
		for (int i : {0,1,3,3,2,0}) mesh->addIndex(i);
		mesh->createNormals(0);
		mesh->createTangents(0);
		mesh->createBounds(0);
		mesh->createCollisionData(0);
		auto decal = DecalMesh::create();
		decal->setMeshProceduralMode(ObjectMeshStatic::PROCEDURAL_MODE_DYNAMIC, 0);
		decal->applyMoveMeshProceduralForce(mesh, 0);
		configureCutoutDecal(decal, Vec3(4,4,10000), 2, 7);
		World::updateSpatial();
		return decal;
	};
	clutter->setSizeX(8);
	clutter->setSizeY(8);
	clutter->setWorldTransform(translate(Vec3(0,0,10000)));
	World::updateSpatial();
	const auto count = [&]() {
		// In one console callback, invalidate() only marks cells dirty. The
		// synchronous generator skips existing cells, so rebuild the test grid.
		clutter->setStep(2);
		clutter->setStep(1);
		clutter->createClutterTransforms();
		Vector<mat4> transforms;
		clutter->getClutterTransforms(transforms);
		return transforms.size();
	};
	const int before = count();
	auto proxy = make_proxy(0);
	clutter->setCutoutIntersectionMask(132);
	const int narrow = count();
	proxy->setEnabled(false);
	proxy.deleteLater();
	proxy = make_proxy(-1);
	const int inset_count = count();
	proxy->setEnabled(false);
	proxy.deleteLater();
	proxy = make_proxy(5);
	const int wide = count();
	proxy->setEnabled(false);
	proxy.deleteLater();
	proxy = make_proxy(0);
	const int reset = count();
	proxy->setWorldTransform(translate(Vec3(4,4,10012)));
	World::updateSpatial();
	const int after = count();
	Log::message("Artist Tool clutter test: %s (%d / %d / %d / %d / %d / %d)\n",
		narrow > 0 && narrow < inset_count && inset_count < before && wide == 0 && reset == narrow && after == before ? "PASS" : "FAIL",
		before, narrow, inset_count, wide, reset, after);
	proxy.deleteLater();
	cluster.deleteLater();
	clutter.deleteLater();
	a.deleteLater();
	b.deleteLater();
}
#endif
} // namespace ArtistTool

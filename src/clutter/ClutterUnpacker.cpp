#include "ClutterUnpacker.h"
#include "ClusterInstances.h"
#include "ViewportPicking.h"
#include "Localization.h"
#include "UndoActions.h"

#include <editor/UnigineActions.h>
#include <editor/UnigineSelection.h>
#include <editor/UnigineSelector.h>
#include <editor/UnigineUndo.h>

#include <UnigineEngine.h>
#include <UnigineFileSystem.h>
#include <UnigineLog.h>
#include <UnigineNodes.h>
#include <UnigineObjects.h>
#include <UniginePtr.h>
#include <UnigineRender.h>
#include <UnigineString.h>
#include <UnigineWorld.h>

#include <UnigineXml.h>
#include <QVector>

#include <cmath>

using namespace Unigine;

namespace ArtistTool
{

namespace
{

// Frames to wait in each bake phase. Spawning takes as many frames as the cells need at
// the rate that keeps a frame within a budget (see start of the bake), up to this many.
constexpr long long MAX_SPAWN_FRAMES = 3000;
constexpr int FLUSH_FRAMES = 2;

QByteArray clutter_state(const WorldClutterPtr &node)
{
	const auto xml = Xml::create("node");
	return node->saveWorld(xml) ? QByteArray(xml->getSubTree().get()) : QByteArray();
}

QString node_name(const NodePtr &node)
{
	return QString::fromUtf8(node->getName());
}

// The created nodes refer to their files by GUID, the way the editor does it: such a
// reference survives renaming and moving the asset. A clutter may hold a plain path.
String guid_path(const char *path)
{
	if (!path || !*path || FileSystem::isGUIDPath(path))
		return String(path);

	const UGUID guid = FileSystem::getGUID(path);
	return guid.isValid() ? FileSystem::guidToPath(guid) : String(path);
}

} // namespace

ClutterUnpacker::ClutterUnpacker(QObject *parent)
	: QObject(parent)
{
	dispatch_.setSingleShot(true);
	connect(&dispatch_, &QTimer::timeout, this, [this] {
		if (bake_.phase == BakeState::PHASE_FINISH) finish_world_clutter_bake();
		else if (bake_.phase == BakeState::PHASE_IDLE) process_next();
	});
}

ClutterUnpacker::~ClutterUnpacker()
{
	// No signals from the destructor: only put the clutter being baked back.
	if (bake_.phase != BakeState::PHASE_IDLE)
		restore_bake_state();
}

bool ClutterUnpacker::isSupported(const NodePtr &node)
{
	// Alive in the scene: a node removed in the editor (or by an undo) is kept for the
	// undo history, it is not unpacked.
	if (!isNodeAlive(node))
		return false;

	switch (node->getType())
	{
		case Node::WORLD_CLUTTER:
		case Node::OBJECT_MESH_CLUTTER:
		case Node::OBJECT_MESH_CLUSTER:
			return true;
		default:
			return false;
	}
}

QString ClutterUnpacker::typeLabel(const NodePtr &node)
{
	switch (node->getType())
	{
		case Node::WORLD_CLUTTER:       return QString::fromUtf8("World Clutter");
		case Node::OBJECT_MESH_CLUTTER: return QString::fromUtf8("Mesh Clutter");
		case Node::OBJECT_MESH_CLUSTER: return QString::fromUtf8("Mesh Cluster");
		default:                        return QString::fromUtf8(node->getTypeName());
	}
}

QString ClutterUnpacker::contentLabel(const NodePtr &node)
{
	switch (node->getType())
	{
		case Node::WORLD_CLUTTER:
		{
			const int refs = checked_ptr_cast<WorldClutter>(node)->getNumReferences();
			return refs == 1 ? uiText("1 asset", "1 ассет") : uiText("%1 assets", "ассетов: %1").arg(refs);
		}
		case Node::OBJECT_MESH_CLUSTER:
		{
			const int meshes = checked_ptr_cast<ObjectMeshCluster>(node)->getNumMeshes();
			return meshes == 1 ? uiText("1 mesh", "1 меш") : uiText("%1 meshes", "мешей: %1").arg(meshes);
		}
		default:
			// Generating the transforms just to count them is too expensive here.
			return uiText("generated", "генерируется");
	}
}

void ClutterUnpacker::start(const Vector<NodePtr> &nodes, const UnpackOptions &options)
{
	if (busy_)
		return;

	queue_.clear();
	for (const NodePtr &node : nodes)
	{
		if (isSupported(node))
			queue_.append(node);
	}

	if (queue_.empty())
	{
		emit message(MSG_WARNING, uiText(
			"Nothing to unpack: select a World Clutter, Mesh Clutter or Mesh Cluster node.",
			"Распаковывать нечего: выделите ноду World Clutter, Mesh Clutter или Mesh Cluster."));
		return;
	}

	options_ = options;
	results_.clear();
	next_ = 0;
	succeeded_ = 0;
	failed_ = 0;
	instances_ = 0;
	++batch_;
	busy_ = true;
	dispatch_.start(0);
	emit started(queue_.size());
}

void ClutterUnpacker::cancel()
{
	if (!busy_)
		return;

	if (bake_.phase != BakeState::PHASE_IDLE)
		restore_bake_state();

	finish_all(true);
}

void ClutterUnpacker::process_next()
{
	if (!busy_)
		return;

	if (next_ >= queue_.size())
	{
		finish_all(false);
		return;
	}

	const NodePtr node = queue_[next_++];
	if (!isSupported(node))
	{
		emit message(MSG_ERROR, uiText("A queued node no longer exists, skipped.", "Нода из очереди больше не существует, пропущена."));
		node_done(false, 0);
		return;
	}

	report_progress(0.0f, uiText("Unpacking '%1'...", "Распаковка '%1'...").arg(node_name(node)));

	switch (node->getType())
	{
		case Node::WORLD_CLUTTER:
			// Asynchronous: node_done() is called when the bake finishes.
			if (!begin_world_clutter_bake(node))
				node_done(false, 0);
			break;
		case Node::OBJECT_MESH_CLUTTER:
		case Node::OBJECT_MESH_CLUSTER:
		{
			const auto batch = batch_;
			const int count = unpack_mesh_instances(node);
			if (busy_ && batch == batch_) node_done(count > 0, count);
			break;
		}
		default:
			node_done(false, 0);
			break;
	}
}

void ClutterUnpacker::node_done(bool ok, int instances)
{
	if (ok)
	{
		++succeeded_;
		instances_ += instances;
	} else
		++failed_;

	dispatch_.start(0);
}

void ClutterUnpacker::finish_all(bool canceled)
{
	dispatch_.stop();
	busy_ = false;

	// The results still in the scene (one may have been undone meanwhile).
	Vector<NodePtr> alive;
	for (const NodePtr &result : results_)
	{
		if (isNodeAlive(result))
			alive.append(result);
	}
	if (options_.select_result && alive.size())
	{
		::UnigineEditor::SelectionAction::applySelection(
			new ::UnigineEditor::SelectorNodes(alive));
	}

	queue_.clear();
	results_.clear();

	emit finished(succeeded_, failed_, instances_, canceled);
}

void ClutterUnpacker::report_progress(float current_fraction, const QString &status)
{
	const int total = Math::max(queue_.size(), 1);
	const float done = float(Math::max(next_ - 1, 0)) + Math::clamp(current_fraction, 0.0f, 1.0f);
	emit progress(Math::ftoi(done * 100.0f / float(total)), status);
}

bool ClutterUnpacker::confirm_count(const NodePtr &node, int instances)
{
	if (options_.confirm_threshold <= 0 || instances <= options_.confirm_threshold || !confirm_)
		return true;

	const QString name = node_name(node);
	if (confirm_(name, instances))
		return true;

	emit message(MSG_WARNING, uiText("'%1' skipped (%2 instances).", "'%1' пропущен (экземпляров: %2).")
		.arg(name).arg(instances));
	return false;
}

////////////////////////////////////////////////////////////////////////////////
// ObjectMeshClutter / ObjectMeshCluster (synchronous).
////////////////////////////////////////////////////////////////////////////////
int ClutterUnpacker::unpack_mesh_instances(const NodePtr &node)
{
	const auto cluster = checked_ptr_cast<ObjectMeshCluster>(node);
	const auto clutter = checked_ptr_cast<ObjectMeshClutter>(node);
	Vector<Math::Mat4> transforms;
	if (clutter)
	{
		clutter->createClutterTransforms();
		clutter->getClutterWorldTransforms(transforms);
	}
	const int count = cluster ? cluster->getNumMeshes() : transforms.size();
	if (!count)
	{
		emit message(MSG_ERROR, uiText("'%1' has no instances to unpack.", "В '%1' нет экземпляров для распаковки.")
			.arg(node_name(node)));
		return 0;
	}
	const auto batch = batch_;
	if (!confirm_count(node, count) || !busy_ || batch != batch_ || !isNodeAlive(node) || (cluster && cluster->getNumMeshes() != count))
		return 0;

	// One configured template, cloned per instance.
	const auto mesh = guid_path(cluster ? cluster->getMeshPath() : clutter->getMeshPath());
	const auto instance_template = ObjectMeshStatic::create(mesh.get());
	if (!Clusters::copySurfaces(checked_ptr_cast<Object>(node), instance_template))
	{
		if (instance_template) instance_template.deleteLater();
		emit message(MSG_ERROR, uiText("Cannot transfer mesh surfaces. Source kept.", "Не удалось перенести поверхности меша. Исходная нода сохранена."));
		return 0;
	}
	instance_template->setName(node->getName());

	const auto world = node->getWorldTransform();
	NodePtr root = make_root(node);
	for (int i = 0; i < count; ++i)
	{
		const auto instance = checked_ptr_cast<Object>(instance_template->clone());
		if (!instance)
		{
			instance_template.deleteLater();
			root.deleteLater();
			emit message(MSG_ERROR, uiText("Cannot clone mesh. Source kept.", "Не удалось создать копию меша. Исходная нода сохранена."));
			return 0;
		}
		instance->setWorldParent(root);
		if (cluster)
		{
			const auto data = Clusters::readInstance(cluster, i);
			if (!Clusters::applyOverrides(instance, data))
			{
				instance_template.deleteLater();
				root.deleteLater();
				emit message(MSG_ERROR, uiText("Cannot transfer instance settings. Source kept.", "Не удалось перенести параметры экземпляра. Исходная нода сохранена."));
				return 0;
			}
			instance->setWorldTransform(world * Math::Mat4(data.transform));
		}
		else
			instance->setWorldTransform(transforms[i]);
	}
	instance_template.deleteLater();

	commit_result(node, root);

	emit message(MSG_SUCCESS, uiText("'%1' -> '%2': %3 meshes.", "'%1' -> '%2': мешей: %3.")
		.arg(node_name(node), node_name(root)).arg(count));
	return count;
}

////////////////////////////////////////////////////////////////////////////////
// WorldClutter (asynchronous bake).
//
// WorldClutter exposes only its scatter parameters, generation happens inside the
// engine, per cell, lazily, around the camera. So instead of reimplementing the
// scatter we drive the engine's own generation and read the result:
//   1. force the whole area to spawn (streaming, spawn rate, visible distance);
//   2. disable the clutter - this moves every active instance into its recycle
//      pool, disabled but with the transform intact, where getNodes() can see it;
//   3. recreate a NodeReference per captured instance.
////////////////////////////////////////////////////////////////////////////////
bool ClutterUnpacker::begin_world_clutter_bake(const NodePtr &node)
{
	WorldClutterPtr clutter = checked_ptr_cast<WorldClutter>(node);
	if (!clutter)
		return false;

	if (clutter->getNumReferences() == 0)
	{
		emit message(MSG_ERROR, uiText("'%1' has no node references assigned.", "В '%1' не назначено ни одной node reference.")
			.arg(node_name(node)));
		return false;
	}
	if (!clutter->isEnabled())
	{
		emit message(MSG_ERROR, uiText(
			"'%1' is disabled (or its parent is) - enable it to unpack.",
			"'%1' выключен (или выключен его родитель) - включите его, чтобы распаковать.")
			.arg(node_name(node)));
		return false;
	}

	// The engine looks the whole grid over for every cell it spawns in a frame (spawn rate
	// x cells), so the cells are spawned at a rate that keeps a frame within a budget, over
	// as many frames as that takes. A grid that would take too long is not unpacked: done
	// in a fixed number of frames, it would hang the editor or leave cells unspawned (and
	// the source would still be disabled or deleted as if all was there).
	const float step = Math::max(clutter->getStep(), 0.001f);
	const long long csx = Math::max(1, Math::ftoi(Math::ceil(clutter->getSizeX() / step)));
	const long long csy = Math::max(1, Math::ftoi(Math::ceil(clutter->getSizeY() / step)));
	const long long cells_total = csx * csy;
	const long long per_frame_budget = 20000000;
	const long long spawn_rate = qBound(1LL, per_frame_budget / qMax(1LL, cells_total), qMin(cells_total, 200000LL));
	const long long spawn_frames = (cells_total + spawn_rate - 1) / spawn_rate + 10;
	if (spawn_frames > MAX_SPAWN_FRAMES)
	{
		emit message(MSG_ERROR, uiText(
			"'%1' has too many cells (%2) to unpack at once: make its Step larger, or its size smaller.",
			"В '%1' слишком много ячеек (%2), чтобы распаковать за раз: увеличьте его Step или уменьшите размер.")
			.arg(node_name(node)).arg(cells_total));
		return false;
	}

	// Saving a layer bypasses world-save callbacks. Run the bake on a temporary
	// world-root copy, so neither the source nor its layer ever sees bake settings.
	// Snapshot the source, not the temporary copy whose spawn settings change.
	const auto original = clutter_state(clutter);
	if (original.isEmpty())
	{
		emit message(MSG_ERROR, uiText("Cannot read the clutter settings.", "Не удалось прочитать настройки клаттера."));
		return false;
	}
	const auto copy = checked_ptr_cast<WorldClutter>(clutter->clone());
	if (!copy)
	{
		emit message(MSG_ERROR, uiText("Cannot clone the clutter for baking.", "Не удалось создать копию клаттера для распаковки."));
		return false;
	}
	copy->setShowInEditorEnabledRecursive(false);
	copy->setSaveToWorldEnabledRecursive(false);
	copy->setWorldTransform(clutter->getWorldTransform());
	for (int i = 0; i < copy->getNumChildren(); ++i)
		copy->getChild(i)->setEnabled(false);

	bake_ = BakeState{};
	bake_.source = clutter;
	bake_.source_state = original;
	bake_.source_transform = clutter->getWorldTransform();
	bake_.clutter = copy;
	bake_.spawn_frames = int(spawn_frames);
	bake_.saved_force_streaming = Render::isForceStreaming();
	bake_.phase = BakeState::PHASE_SPAWN;

	const Math::Vec3 camera_position = attach_bake_camera(node);

	// The spawn radius is measured from the camera, so size the visible distance to
	// reach the whole clutter from it. The user's camera is covered as well, in case
	// a viewport could not be switched to the bake camera.
	const float scale = Math::max(Render::getDistanceScale(), 0.01f);
	const Math::Vec3 clutter_position = clutter->getWorldPosition();
	const double cam_dist = Math::max(Math::length(camera_position - clutter_position),
		Math::length(Renderer::getCameraPosition() - clutter_position));
	const float reach = (float(cam_dist) + clutter->getSizeX() + clutter->getSizeY() + 1000.0f) / scale;

	Render::setForceStreaming(true);
	copy->setSpawnRate(int(spawn_rate));
	copy->setVisibleDistance(reach);

	Engine::get()->getEventEndWorldUpdate().connect(bake_connections_, this,
		&ClutterUnpacker::bake_tick);
	Log::message("ArtistTool: baking world clutter '%s' (references: %d)\n",
		node->getName(), clutter->getNumReferences());
	return true;
}

// The engine spawns clutter cells only for clutters inside a rendered frustum. Rather
// than move the user's camera, switch every editor viewport to a temporary camera
// that looks straight down at the clutter; detach_bake_camera() switches them back.
Math::Vec3 ClutterUnpacker::attach_bake_camera(const NodePtr &node)
{
	using ::UnigineEditor::ViewportManager;
	using ::UnigineEditor::ViewportWindowPtr;

	// Just above the top of the clutter bounds, at their center.
	Math::Vec3 position = node->getWorldPosition();
	const Math::WorldBoundBox bounds = node->getWorldBoundBox();
	const Math::Vec3 center = Math::Vec3(bounds.getCenter());
	if (std::isfinite(center.x) && std::isfinite(center.y) && std::isfinite(bounds.maximum.z))
	{
		position = center;
		position.z = bounds.maximum.z;
	}
	position.z += 2.0f;

	// A player with no rotation looks along its -Z axis, i.e. straight down.
	PlayerDummyPtr camera = PlayerDummy::create();
	camera->setName("artist_tool_bake_camera");
	camera->setShowInEditorEnabled(false);
	camera->setSaveToWorldEnabled(false);
	camera->setWorldPosition(position);
	bake_.camera = camera;

	Vector<ViewportWindowPtr> viewports;
	ViewportManager::getViewports(viewports);
	for (const ViewportWindowPtr &viewport : viewports)
	{
		PlayerPtr player = viewport->getPlayer();
		if (!player)
			continue;

		bake_.saved_cameras.append({viewport, player});
		viewport->setPlayer(camera);
	}

	return position;
}

void ClutterUnpacker::detach_bake_camera()
{
	for (const BakeState::SavedCamera &saved : bake_.saved_cameras)
	{
		if (saved.viewport && !saved.player.isDeleted())
			saved.viewport->setPlayer(saved.player);
	}
	bake_.saved_cameras.clear();

	if (bake_.camera)
	{
		bake_.camera.deleteLater();
		bake_.camera = PlayerPtr();
	}
}

void ClutterUnpacker::bake_tick()
{
	if (bake_.phase == BakeState::PHASE_IDLE || bake_.phase == BakeState::PHASE_FINISH)
		return;

	if (!isNodeAlive(bake_.source) || !isNodeAlive(bake_.clutter))
	{
		restore_bake_state();
		emit message(MSG_ERROR, uiText("The clutter was removed during the bake.", "Клаттер был удалён во время распаковки."));
		node_done(false, 0);
		return;
	}

	++bake_.frames;

	const int total_frames = bake_.spawn_frames + FLUSH_FRAMES;
	const QString status = uiText("Baking '%1'...", "Генерация '%1'...").arg(node_name(bake_.clutter));

	switch (bake_.phase)
	{
		case BakeState::PHASE_SPAWN:
			report_progress(float(bake_.frames) / float(total_frames), status);
			if (bake_.frames >= bake_.spawn_frames)
			{
				// getNodes() can only see a clutter's RECYCLE POOL, not its active cell
				// nodes. Snapshot the pre-existing (stale) pool first, so that only the
				// instances flushed by the disable below are captured.
				const int id = bake_.clutter->getID();
				Vector<NodePtr> nodes;
				World::getNodes(nodes, true, true);
				for (const NodePtr &n : nodes)
				{
					NodePtr possessor = n->getPossessor();
					if (possessor && possessor->getID() == id)
						bake_.stale_ids.append(n->getID());
				}

				bake_.clutter->setEnabled(false);
				bake_.phase = BakeState::PHASE_FLUSH;
				bake_.frames = 0;
			}
			break;

		case BakeState::PHASE_FLUSH:
			report_progress(float(bake_.spawn_frames + bake_.frames) / float(total_frames), status);
			if (bake_.frames >= FLUSH_FRAMES)
			{
				// Build the result from the Qt event loop rather than from inside the
				// engine update: it registers undo actions and may show a dialog.
				bake_.phase = BakeState::PHASE_FINISH;
				bake_connections_.disconnectAll();
				dispatch_.start(0);
			}
			break;

		default:
			break;
	}
}

void ClutterUnpacker::finish_world_clutter_bake()
{
	if (!busy_ || bake_.phase != BakeState::PHASE_FINISH)
		return;

	if (!isNodeAlive(bake_.source) || !isNodeAlive(bake_.clutter))
	{
		restore_bake_state();
		emit message(MSG_ERROR, uiText("The clutter was removed during the bake.", "Клаттер был удалён во время распаковки."));
		node_done(false, 0);
		return;
	}

	WorldClutterPtr clutter = bake_.source;
	const int clutter_id = bake_.clutter->getID();

	// The clutter is disabled, so all its instances are in the recycle pool now.
	// Capture pool nodes owned by THIS clutter (possessor filter = isolation +
	// instance roots), excluding the pre-existing stale ones.
	struct Captured
	{
		String name;
		Math::Mat4 transform;
	};
	Vector<Captured> captured;
	{
		Vector<NodePtr> nodes;
		World::getNodes(nodes, true, true);
		for (const NodePtr &n : nodes)
		{
			NodePtr possessor = n->getPossessor();
			if (!possessor || possessor->getID() != clutter_id)
				continue;
			if (bake_.stale_ids.contains(n->getID()))
				continue;
			captured.append({n->getName(), n->getWorldTransform()});
		}
	}

	if (captured.empty())
	{
		restore_bake_state();
		emit message(MSG_ERROR, uiText(
			"'%1': the clutter generated no nodes. Check that it shows nodes in the "
			"viewport (density, mask, assets).",
			"'%1': клаттер не создал ни одной ноды. Проверьте, что он показывает ноды во "
			"вьюпорте (плотность, маска, ассеты).").arg(node_name(clutter)));
		node_done(false, 0);
		return;
	}

	const auto batch = batch_;
	const bool confirmed = confirm_count(clutter, captured.size());
	if (!busy_ || batch != batch_) return;
	if (!confirmed || !isNodeAlive(clutter) || !clutter->isEnabled()
		|| clutter->getWorldTransform() != bake_.source_transform || clutter_state(clutter) != bake_.source_state)
	{
		restore_bake_state();
		if (confirmed)
			emit message(MSG_WARNING, uiText("The clutter changed during unpacking. Skipped.",
				"Клаттер изменился во время распаковки. Пропущен."));
		node_done(false, 0);
		return;
	}

	// Map each reference's content-root name -> (asset path, inverse content-local
	// transform). The clutter places the content root at
	// clutter * scatter * content_local, so a NodeReference must be placed at
	// captured * inverse(content_local) for its content to land at the same spot.
	Vector<String> ref_names;
	Vector<String> ref_paths;
	Vector<Math::Mat4> ref_icontent;
	for (int r = 0, n = clutter->getNumReferences(); r < n; ++r)
	{
		const char *path = clutter->getReferenceName(r);
		NodeReferencePtr tmp = NodeReference::create(path);
		NodePtr content = tmp->getReference();
		ref_names.append(content ? String(content->getName()) : String());
		ref_paths.append(guid_path(path));
		ref_icontent.append(content ? Math::inverse(content->getTransform()) : Math::Mat4());
		tmp.deleteLater();
	}

	// The instances are told apart by the name of the root node of their asset. An
	// instance that matches no asset, or two assets whose root nodes are named the
	// same, would be unpacked as a wrong asset: then nothing is unpacked, and the
	// clutter stays as it was.
	QVector<int> matches;
	int unmatched = 0;
	int ambiguous_a = -1;
	int ambiguous_b = -1;
	for (const Captured &c : captured)
	{
		int idx = -1;
		for (int k = 0; k < ref_names.size(); ++k)
		{
			if (ref_names[k] != c.name)
				continue;
			if (idx < 0)
				idx = k;
			// the same asset twice (other probabilities) is not ambiguous
			else if (ambiguous_a < 0 && ref_paths[k] != ref_paths[idx])
			{
				ambiguous_a = idx;
				ambiguous_b = k;
			}
		}
		if (idx < 0)
			++unmatched;
		matches.append(idx);
	}
	if (ambiguous_a >= 0)
	{
		restore_bake_state();
		emit message(MSG_ERROR, uiText(
			"'%1': node references %2 and %3 have root nodes of the same name ('%4'), their "
			"instances can not be told apart. Nothing was unpacked: rename the root node of one "
			"of the assets.",
			"'%1': у node reference %2 и %3 корневые ноды называются одинаково ('%4'), их "
			"экземпляры не различить. Ничего не распаковано: переименуйте корневую ноду одного "
			"из ассетов.")
			.arg(node_name(clutter)).arg(ambiguous_a + 1).arg(ambiguous_b + 1)
			.arg(QString::fromUtf8(ref_names[ambiguous_a].get())));
		node_done(false, 0);
		return;
	}
	if (unmatched)
	{
		restore_bake_state();
		emit message(MSG_ERROR, uiText(
			"'%1': %2 instances could not be matched to an asset by the name of its root node. "
			"Nothing was unpacked.",
			"'%1': экземпляры (%2) не удалось сопоставить с ассетом по имени корневой ноды. "
			"Ничего не распаковано.").arg(node_name(clutter)).arg(unmatched));
		node_done(false, 0);
		return;
	}

	// Build the hierarchy: root -> (per-asset group) -> instances.
	NodePtr root = make_root(clutter);
	Vector<NodeDummyPtr> groups;
	groups.resize(ref_paths.size());
	for (int i = 0; i < captured.size(); ++i)
	{
		const Captured &c = captured[i];
		const int idx = matches[i];

		NodePtr parent = root;
		if (options_.group_by_asset)
		{
			if (!groups[idx])
			{
				// Name the group after the node reference used under it (its content
				// root name); fall back to the asset file name if that is empty.
				const String group_name = ref_names[idx].empty()
					? String(String::filename(ref_paths[idx].get()))
					: ref_names[idx];

				NodeDummyPtr group = NodeDummy::create();
				group->setName(group_name.get());
				group->setWorldParent(root);
				group->setWorldTransform(clutter->getWorldTransform());
				groups[idx] = group;
			}
			parent = groups[idx];
		}

		NodeReferencePtr ref = NodeReference::create(ref_paths[idx].get());
		ref->setWorldParent(parent);
		ref->setWorldTransform(c.transform * ref_icontent[idx]);
		ref->setName(c.name.get());
	}

	restore_bake_state();
	commit_result(clutter, root);

	emit message(MSG_SUCCESS, uiText("'%1' -> '%2': %3 node references.", "'%1' -> '%2': node reference: %3.")
		.arg(node_name(clutter), node_name(root)).arg(captured.size()));

	node_done(true, captured.size());
}

void ClutterUnpacker::restore_bake_state()
{
	if (bake_.phase == BakeState::PHASE_IDLE)
		return;
	bake_connections_.disconnectAll();
	detach_bake_camera();
	if (bake_.clutter && !bake_.clutter.isDeleted())
		bake_.clutter.deleteLater();
	Render::setForceStreaming(bake_.saved_force_streaming);

	bake_ = BakeState{};
}

////////////////////////////////////////////////////////////////////////////////
// Result.
////////////////////////////////////////////////////////////////////////////////
NodePtr ClutterUnpacker::make_root(const NodePtr &source) const
{
	const String name = String(source->getName()) + options_.suffix.toUtf8().constData();

	NodeDummyPtr root = NodeDummy::create();
	root->setName(name.get());
	root->setWorldTransform(source->getWorldTransform());
	return root;
}

void ClutterUnpacker::commit_result(const NodePtr &source, const NodePtr &root)
{
	// A source inside the content of a node reference (at any depth: the reference
	// possesses only the root of its content) lives in a hierarchy that is not saved with
	// the world: the result goes to the world root, and the source is left as it is.
	bool in_reference = false;
	for (NodePtr n = source; n && !in_reference; n = n->getParent())
		in_reference = bool(n->getPossessor());
	if (options_.keep_parent && !in_reference)
	{
		// Right below the source: in its parent, or in the world root list if the
		// source has no parent.
		if (NodePtr parent = source->getParent())
		{
			root->setWorldParent(parent);
			parent->setChildIndex(root, parent->getChildIndex(source) + 1);
		} else
			World::setRootNodeIndex(root, World::getRootNodeIndex(source) + 1);
	}

	// Make the generated hierarchy visible in the World Hierarchy and saveable with
	// the world (the user still decides when to actually save the world).
	root->setShowInEditorEnabledRecursive(true);
	root->setSaveToWorldEnabledRecursive(true);

	auto mode = in_reference ? UnpackOptions::SOURCE_KEEP : options_.source_mode;
	if (mode == UnpackOptions::SOURCE_DELETE)
	{
		const auto object = checked_ptr_cast<Object>(source);
		if (source->getType() == Node::OBJECT_MESH_CLUSTER && !QByteArray(source->getData("artist_tool_cluster_cutout")).isEmpty())
		{
			mode = UnpackOptions::SOURCE_DISABLE;
			emit message(MSG_WARNING, uiText(
				"Cluster '%1' has road cutouts. Source disabled to keep its recovery archive.",
				"В кластере '%1' есть вырезы дорог. Исходная нода отключена для сохранения связи с архивом.").arg(node_name(source)));
		}
		else if (source->getNumChildren() || source->getNumProperties() || (object && object->getBody()))
		{
			mode = UnpackOptions::SOURCE_DISABLE;
			emit message(MSG_WARNING, uiText(
				"Source '%1' disabled to preserve its children, properties or physics body.",
				"Исходная нода '%1' отключена, чтобы сохранить дочерние ноды, свойства или физическое тело.").arg(node_name(source)));
		}
	}

	// Nodes created via ::create() exist in the engine world, but are unknown to the
	// editor until a CreateNodesAction is applied. One transaction = one Ctrl+Z.
	using namespace ::UnigineEditor;
	Undo::begin();
	Undo::apply(new CreateNodesAction(root));
	// Right below the source after Ctrl+Z and Ctrl+Y too.
	if (options_.keep_parent && !in_reference)
	{
		ArtistTool::SetNodeOrderAction *order = new ArtistTool::SetNodeOrderAction;
		order->add(root);
		Undo::apply(order);
	}
	switch (mode)
	{
		case UnpackOptions::SOURCE_DISABLE:
			Undo::apply(new EnableNodeAction(source, false));
			break;
		case UnpackOptions::SOURCE_DELETE:
			Undo::apply(new RemoveNodesAction(source));
			break;
		default:
			break;
	}
	Undo::commit();

	results_.append(root);
}

} // namespace ArtistTool

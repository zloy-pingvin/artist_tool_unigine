#include "UndoActions.h"
#include "GeneratedFiles.h"

#include <editor/UnigineActions.h>
#include <editor/UnigineAssetManager.h>
#if __has_include(<editor/UnigineWorld.h>)
#include <editor/UnigineWorld.h>
#endif

#include <UnigineDecals.h>
#include <UnigineLog.h>
#include <UnigineMaterials.h>
#include <UnigineObjects.h>
#include <UnigineRender.h>
#include <UnigineWorld.h>

#include <vector>
#include <QFile>
#include <QJsonDocument>
#include <QSaveFile>
#include <QObject>

#include <algorithm>

using namespace Unigine;
using ::UnigineEditor::Undo;

namespace ArtistTool
{

namespace
{
class MoveCurveOutputAction final : public TrackedEditorAction
{
public:
	MoveCurveOutputAction(const Vector<NodePtr> &nodes, const NodePtr &group)
		: move_(nodes, group)
	{
		for (const auto &node : nodes)
			ids_.append(node->getID());
	}

	void apply() override { move_.apply(); refreshTree(); }
	void undo() override { move_.undo(); refreshTree(); }
	void redo() override { move_.redo(); refreshTree(); }

private:
	void refreshTree() const
	{
		// 2.22 defers reparenting in the tree until Model::flush(), but erases
		// parents immediately. Invalidate the old rows while both parents exist.
		// Leave runtime visibility, world saving and originally hidden rows alone.
		for (int id : ids_)
		{
			const NodePtr node = World::getNodeByID(id);
			if (!node || !node->isShowInEditorEnabledSelf())
				continue;
			node->setShowInEditorEnabled(false);
			node->setShowInEditorEnabled(true);
		}
	}

	::UnigineEditor::ReparentNodesAction move_;
	QVector<int> ids_;
};

class SetWorldDataAction final : public TrackedEditorAction
{
public:
	SetWorldDataAction(const char *key, const QByteArray &before, const QByteArray &after)
		: key_(key), before_(before), after_(after) {}

	void apply() override { put(after_); }
	void undo() override { put(before_); }
	void redo() override { put(after_); }

private:
	void put(const QByteArray &value) const
	{
		if (value.isEmpty()) World::removeData(key_);
		else World::setData(key_,value.constData());
	}

	const char *key_;
	QByteArray before_, after_;
};
}

TrackedEditorAction *moveCurveOutput(const Vector<NodePtr> &nodes, const NodePtr &group)
{
	return new MoveCurveOutputAction(nodes, group);
}

TrackedEditorAction *worldDataChange(const char *key, const QByteArray &value)
{
	if (!World::isLoaded()) return nullptr;
	const QByteArray before(World::getData(key));
	return before == value ? nullptr : new SetWorldDataAction(key, before, value);
}

void markEditorWorldModified()
{
#if __has_include(<editor/UnigineWorld.h>)
	::UnigineEditor::World::markWorldModified();
#else
	// Older SDKs expose the notification through Undo instead.
	emit Undo::instance()->worldModified();
#endif
}

namespace
{

NodePtr node_of(int id)
{
	const NodePtr node = World::getNodeByID(id);
	return node && !node.isDeleted() ? node : NodePtr();
}

} // namespace

////////////////////////////////////////////////////////////////////////////////
// SetNodeDataAction
////////////////////////////////////////////////////////////////////////////////
void SetNodeDataAction::saveSettings(const NodePtr &node, const char *name, const QJsonObject &settings,
	QByteArray &saved, bool undoable, bool merge)
{
	const QByteArray bytes = QJsonDocument(settings).toJson(QJsonDocument::Compact);
	if (!undoable)
	{
		saved = bytes;
		node->setData(name, saved.constData());
		return;
	}

	// Optional settings disappear from the JSON when reset. Include those keys too.
	QJsonObject previous = QJsonDocument::fromJson(saved).object();
	QStringList changed;
	for (auto it = settings.constBegin(); it != settings.constEnd(); ++it)
		if (previous.take(it.key()) != it.value())
			changed.append(it.key());
	changed.append(previous.keys());
	changed.sort();

	saved = bytes;
	auto *action = new SetNodeDataAction;
	action->merge_key_ = changed.join(QLatin1Char(','));
	action->set(node, name, saved);
	push(action, merge);
}

void SetNodeDataAction::set(const NodePtr &node, const char *name, const QByteArray &value)
{
	if (!node)
		return;
	const QPair<int, QByteArray> key(node->getID(), QByteArray(name));
	const auto found = positions_.constFind(key);
	if (found != positions_.cend())
	{
		(*entries_)[found.value()].after = value;
		return;
	}
	positions_.insert(key, entries_->size());
	Entry entry;
	entry.node = key.first;
	entry.name = key.second;
	// A missing key and a stored empty string have different meanings to hasData().
	if (node->hasData(name))
		entry.before = QByteArray(node->getData(name));
	entry.after = value;
	entries_->append(entry);
}

bool SetNodeDataAction::isEmpty() const
{
	for (const Entry &entry : *entries_)
	{
		if (entry.before != entry.after)
			return false;
	}
	return true;
}

bool SetNodeDataAction::matches(bool after) const
{
	for (const Entry &entry : *entries_)
	{
		const auto node = node_of(entry.node);
		if (!node || QByteArray(node->getData(entry.name.constData())) != (after ? entry.after : entry.before))
			return false;
	}
	return true;
}

void SetNodeDataAction::put(bool after) const
{
	for (const Entry &entry : *entries_)
	{
		if (const NodePtr node = node_of(entry.node))
		{
			if (!after && entry.before.isNull())
				node->removeData(entry.name.constData());
			else
				node->setData(entry.name.constData(), (after ? entry.after : entry.before).constData());
		}
	}
}

void SetNodeDataAction::apply()
{
	positions_.clear(); // The ordered entries alone are needed for Undo/Redo.
	put(true);
}

void SetNodeDataAction::undo()
{
	put(false);
}

void SetNodeDataAction::redo()
{
	put(true);
}

void SetNodeDataAction::push(SetNodeDataAction *action, bool merge)
{
	static EditSeries<Entry> series;
	if (action->isEmpty())
	{
		delete action;
		return;
	}

	// The same data of the same nodes as the last step, right after it: that step
	// gets the new values.
	const auto previous = merge ? series.previous(action->merge_key_) : nullptr;
	if (previous && previous->size() == action->entries_->size())
	{
		bool same = true;
		for (int i = 0; i < previous->size() && same; ++i)
			same = (*previous)[i].node == (*action->entries_)[i].node && (*previous)[i].name == (*action->entries_)[i].name;
		if (same)
		{
			for (int i = 0; i < previous->size(); ++i)
				(*previous)[i].after = (*action->entries_)[i].after;
			action->apply();
			delete action;
			series.continued();
			return;
		}
	}

	series.start(action, action->entries_, action->merge_key_);
}

////////////////////////////////////////////////////////////////////////////////
// SetMaterialsAction
////////////////////////////////////////////////////////////////////////////////
UGUID SetMaterialsAction::materialOf(const NodePtr &node, int surface)
{
	MaterialPtr material;
	if (node->getType() == Node::DECAL_MESH)
		material = checked_ptr_cast<DecalMesh>(node)->getMaterial();
	else if (node->getType() == Node::OBJECT_MESH_STATIC)
	{
		ObjectMeshStaticPtr object = checked_ptr_cast<ObjectMeshStatic>(node);
		const int index = surface < 0 ? 0 : surface;
		if (index < object->getNumSurfaces())
			material = object->getMaterial(index);
	}
	return material ? material->getGUID() : UGUID();
}

void SetMaterialsAction::setMaterial(const NodePtr &node, const UGUID &guid, int surface)
{
	const MaterialPtr material = Materials::findMaterialByGUID(guid);
	if (!material)
		return;
	if (node->getType() == Node::DECAL_MESH)
		checked_ptr_cast<DecalMesh>(node)->setMaterial(material);
	else if (node->getType() == Node::OBJECT_MESH_STATIC)
	{
		ObjectMeshStaticPtr object = checked_ptr_cast<ObjectMeshStatic>(node);
		if (surface < 0)
			object->setMaterial(material, "*");
		else if (surface < object->getNumSurfaces())
			object->setMaterial(material, surface);
	}
}

void SetMaterialsAction::set(const NodePtr &node, const UGUID &material)
{
	if (!node)
		return;
	Entry entry;
	entry.node = node->getID();
	// Every surface of a mesh has its own material to come back to.
	const int surfaces = node->getType() == Node::OBJECT_MESH_STATIC ? checked_ptr_cast<ObjectMeshStatic>(node)->getNumSurfaces() : 1;
	for (int s = 0; s < surfaces; ++s)
		entry.before.append(materialOf(node, node->getType() == Node::OBJECT_MESH_STATIC ? s : -1));
	entry.after = material;
	entries_.append(entry);
}

void SetMaterialsAction::put(bool after) const
{
	for (const Entry &entry : entries_)
	{
		const NodePtr node = node_of(entry.node);
		if (!node)
			continue;
		if (after)
			setMaterial(node, entry.after);
		else if (node->getType() == Node::OBJECT_MESH_STATIC)
		{
			for (int s = 0; s < entry.before.size(); ++s)
				setMaterial(node, entry.before[s], s);
		} else if (!entry.before.isEmpty())
			setMaterial(node, entry.before[0]);
	}
}

void SetMaterialsAction::apply()
{
	put(true);
}

void SetMaterialsAction::undo()
{
	put(false);
}

void SetMaterialsAction::redo()
{
	put(true);
}

////////////////////////////////////////////////////////////////////////////////
// MeshFileHistory
////////////////////////////////////////////////////////////////////////////////
namespace
{

// False: not read. An empty file is not the same: what is kept here is written back over the file.
bool read_file(const QString &file, QByteArray &bytes)
{
	QFile in(dataPath() + file);
	if (!in.open(QIODevice::ReadOnly))
		return false;
	bytes = in.readAll();
	return in.error() == QFileDevice::NoError && bytes.size() == in.size();
}

} // namespace

bool MeshFileHistory::before(const QString &file)
{
	Entry entry;
	entry.file = file;
	entry.guid = ::UnigineEditor::AssetManager::getAssetGUIDFromPath(file.toUtf8().constData());
	if (!read_file(file, entry.before))
		return false;
	entries_.append(entry);
	return true;
}

bool MeshFileHistory::after(const QString &file)
{
	return !entries_.isEmpty() && entries_.last().file == file && read_file(file, entries_.last().after);
}

bool MeshFileHistory::restore(bool after, bool failed_generation) const
{
	// Stage every file alongside its destination. No target is touched until
	// all identities, bytes and write permissions have been checked.
	std::vector<std::unique_ptr<QSaveFile>> staged;
	QStringList paths;
	for (const Entry &entry : entries_)
	{
		QString file = entry.file;
		if (entry.guid.isValid())
		{
			const String path = ::UnigineEditor::AssetManager::getAssetPathFromGUID(entry.guid);
			if (path.empty())
			{
				Log::error("Artist Tools: missing mesh %s, edit skipped.\n", entry.file.toUtf8().constData());
				return false;
			}
			file = QString::fromUtf8(path.get());
		}
		QByteArray current;
		if (!failed_generation && (!read_file(file, current) || current != (after ? entry.before : entry.after)))
		{
			Log::error("Artist Tools: external change in %s, edit skipped.\n", file.toUtf8().constData());
			return false;
		}
		const auto &bytes = after ? entry.after : entry.before;
		auto out = std::make_unique<QSaveFile>(dataPath() + file);
		if (!out->open(QIODevice::WriteOnly) || out->write(bytes) != bytes.size() || !out->flush())
		{
			Log::error("Artist Tools: cannot stage %s.\n",file.toUtf8().constData());
			return false;
		}
		staged.emplace_back(std::move(out));
		paths.append(file);
	}

	for (int i = 0; i < paths.size(); ++i)
	{
		if (staged[i]->commit()) continue;
		Log::error("Artist Tools: cannot replace %s.\n",paths[i].toUtf8().constData());
		if (!failed_generation)
			for (int j = i-1; j >= 0; --j)
			{
				QSaveFile undo(dataPath()+paths[j]);
				const auto &old = after ? entries_[j].before : entries_[j].after;
				if (!undo.open(QIODevice::WriteOnly) || undo.write(old) != old.size() || !undo.commit())
					Log::error("Artist Tools: rollback failed for %s.\n",paths[j].toUtf8().constData());
			}
		return false;
	}
	for (const auto &file : paths) Render::reloadResource(file.toUtf8().constData());
	return true;
}

////////////////////////////////////////////////////////////////////////////////
// SetPiecesAction
////////////////////////////////////////////////////////////////////////////////
PieceState PieceState::of(const NodePtr &node)
{
	PieceState state;
	state.name = node->getName();
	if (node->getType() == Node::DECAL_MESH)
	{
		DecalMeshPtr decal = checked_ptr_cast<DecalMesh>(node);
		state.mesh = decal->getMeshPath();
		state.radius = decal->getRadius();
		Surface surface;
		const MaterialPtr material = decal->getMaterial();
		surface.material = material ? material->getGUID() : UGUID();
		surface.max_visible = decal->getMaxVisibleDistance();
		surface.max_fade = decal->getMaxFadeDistance();
		state.surfaces.append(surface);
	} else if (node->getType() == Node::OBJECT_MESH_STATIC)
	{
		ObjectMeshStaticPtr object = checked_ptr_cast<ObjectMeshStatic>(node);
		state.mesh = object->getMeshPath();
		for (int s = 0; s < object->getNumSurfaces(); ++s)
		{
			Surface surface;
			surface.name = object->getSurfaceName(s);
			const MaterialPtr material = object->getMaterial(s);
			surface.material = material ? material->getGUID() : UGUID();
			surface.min_visible = object->getMinVisibleDistance(s);
			surface.max_visible = object->getMaxVisibleDistance(s);
			surface.min_fade = object->getMinFadeDistance(s);
			surface.max_fade = object->getMaxFadeDistance(s);
			surface.viewport_mask = object->getViewportMask(s);
			surface.shadow_mask = object->getShadowMask(s);
			surface.cast_shadow = object->getCastShadow(s);
			surface.cast_world_shadow = object->getCastWorldShadow(s);
			state.surfaces.append(surface);
		}
	}
	return state;
}

const PieceState::Surface *PieceState::surface(const char *name) const
{
	for (const Surface &surface : surfaces)
	{
		if (surface.name == name)
			return &surface;
	}
	return nullptr;
}

void PieceState::putSurface(const NodePtr &node, int surface, const Surface &settings)
{
	if (node->getType() != Node::OBJECT_MESH_STATIC)
		return;
	ObjectMeshStaticPtr object = checked_ptr_cast<ObjectMeshStatic>(node);
	if (surface < 0 || surface >= object->getNumSurfaces())
		return;
	if (const MaterialPtr material = Materials::findMaterialByGUID(settings.material))
		object->setMaterial(material, surface);
	object->setMinVisibleDistance(settings.min_visible, surface);
	object->setMaxVisibleDistance(settings.max_visible, surface);
	object->setMinFadeDistance(settings.min_fade, surface);
	object->setMaxFadeDistance(settings.max_fade, surface);
	object->setViewportMask(settings.viewport_mask, surface);
	object->setShadowMask(settings.shadow_mask, surface);
	object->setCastShadow(settings.cast_shadow, surface);
	object->setCastWorldShadow(settings.cast_world_shadow, surface);
}

void PieceState::put(const NodePtr &node) const
{
	node->setName(name.constData());
	if (node->getType() == Node::DECAL_MESH)
	{
		DecalMeshPtr decal = checked_ptr_cast<DecalMesh>(node);
		if (mesh != decal->getMeshPath())
			decal->setMeshPath(mesh.constData());
		decal->setRadius(radius);
		if (!surfaces.isEmpty())
		{
			if (const MaterialPtr material = Materials::findMaterialByGUID(surfaces[0].material))
				decal->setMaterial(material);
			decal->setMaxVisibleDistance(surfaces[0].max_visible);
			decal->setMaxFadeDistance(surfaces[0].max_fade);
		}
	} else if (node->getType() == Node::OBJECT_MESH_STATIC)
	{
		ObjectMeshStaticPtr object = checked_ptr_cast<ObjectMeshStatic>(node);
		if (mesh != object->getMeshPath())
			object->setMeshPath(mesh.constData());
		for (int s = 0; s < object->getNumSurfaces(); ++s)
		{
			if (const Surface *settings = surface(object->getSurfaceName(s)))
				putSurface(node, s, *settings);
		}
	}
}

void SetPiecesAction::add(const NodePtr &node, const PieceState &before)
{
	if (!node)
		return;
	Entry entry;
	entry.node = node->getID();
	entry.before = before;
	entry.after = PieceState::of(node);
	entries_.append(entry);
}

void SetPiecesAction::put(bool after) const
{
	for (const Entry &entry : entries_)
	{
		if (const NodePtr node = node_of(entry.node))
			(after ? entry.after : entry.before).put(node);
	}
}

void SetPiecesAction::undo()
{
	put(false);
}

void SetPiecesAction::redo()
{
	put(true);
}

////////////////////////////////////////////////////////////////////////////////
// SetBodiesAction
////////////////////////////////////////////////////////////////////////////////
void SetBodiesAction::set(const ObjectPtr &object, const BodyPtr &body)
{
	if (!object)
		return;
	Entry entry;
	entry.node = object->getID();
	entry.before = object->getBody();
	entry.after = body;
	entry.after_enabled = !entry.after || entry.after->isEnabledSelf();
	entry.before_enabled = !entry.before || entry.before->isEnabledSelf();
	entries_.append(entry);
}

void SetBodiesAction::put(bool after)
{
	for (const Entry &entry : entries_)
	{
		const ObjectPtr object = checked_ptr_cast<Object>(node_of(entry.node));
		if (!object)
			continue;
		const BodyPtr &to = after ? entry.after : entry.before;
		const BodyPtr &from = after ? entry.before : entry.after;
		if (to)
		{
			if (to.isDeleted())
				continue;
			to->setEnabled(after ? entry.after_enabled : entry.before_enabled);
		}
		object->setBody(to, true);
		if (from && !from.isDeleted())
			from->setEnabled(false);
	}
}

void SetNodeOrderAction::add(const NodePtr &node)
{
	if (!node)
		return;
	Entry entry;
	entry.node = node->getID();
	entry.root = !node->getParent();
	entry.index = entry.root ? World::getRootNodeIndex(node) : node->getParent()->getChildIndex(node);
	entries_.append(entry);
}

void SetNodeOrderAction::redo()
{
	// From the first place to the last: every node put in its place leaves the places
	// of the ones before it as they are.
	QVector<Entry> entries = entries_;
	std::sort(entries.begin(), entries.end(), [](const Entry &a, const Entry &b) { return a.index < b.index; });
	for (const Entry &entry : entries)
	{
		const NodePtr node = node_of(entry.node);
		if (!node)
			continue;
		if (entry.root)
			World::setRootNodeIndex(node, entry.index);
		else if (const NodePtr parent = node->getParent())
			parent->setChildIndex(node, entry.index);
	}
}

} // namespace ArtistTool

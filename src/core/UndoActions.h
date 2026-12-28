#pragma once

#include <editor/UnigineUndo.h>

#include <UnigineGUID.h>
#include <UnigineNode.h>
#include <UnigineObjects.h>
#include <UniginePhysics.h>
#include <UnigineProperties.h>
#include <UnigineWorld.h>

#include <QByteArray>
#include <QElapsedTimer>
#include <QHash>
#include <QObject>
#include <QJsonObject>
#include <QString>
#include <QVector>

#include <memory>

// Steps of the undo history of the editor for what its own actions do not cover: the
// data kept in nodes (the settings of a road, the values of its points) and the
// materials of nodes.
//
// The plugin clears the editor history in shutdown() before unloading its DLL.
namespace ArtistTool
{

// Every action with code in this plugin must leave the history before unload.
class TrackedEditorAction : public ::UnigineEditor::Action
{
public:
	TrackedEditorAction() = default;
	TrackedEditorAction(const TrackedEditorAction &) = delete;
	TrackedEditorAction &operator=(const TrackedEditorAction &) = delete;
};

// Marks changes made outside an undo action, on both old and new Editor SDKs.
void markEditorWorldModified();
TrackedEditorAction *worldDataChange(const char *key, const QByteArray &value);
// For Remove Curve, where the previous parent disappears in the same undo step.
TrackedEditorAction *moveCurveOutput(const Unigine::Vector<Unigine::NodePtr> &nodes, const Unigine::NodePtr &group);

// Every other editor action (including Undo or Redo) closes a series.
template<class Entry>
class EditSeries final : public QObject
{
public:
	EditSeries()
	{
		using ::UnigineEditor::Undo;
		connect(Undo::instance(), &Undo::activity, this, [this]() { if (!pushing_) last_.reset(); });
	}

	std::shared_ptr<QVector<Entry>> previous(const QString &key = {}) const
	{
		return key == key_ && age_.isValid() && age_.elapsed() < 1500 ? last_.lock() : nullptr;
	}
	void continued()
	{
		age_.start();
		markEditorWorldModified();
	}
	void start(TrackedEditorAction *step, const std::shared_ptr<QVector<Entry>> &entries, const QString &key = {})
	{
		key_ = key;
		last_ = entries;
		pushing_ = true;
		::UnigineEditor::Undo::apply(step);
		pushing_ = false;
		age_.start();
	}
private:
	std::weak_ptr<QVector<Entry>> last_;
	QString key_;
	QElapsedTimer age_;
	bool pushing_{};
};

// Values in the data of nodes, changed as one step. The nodes are found by their IDs,
// so the step still works after they were removed and brought back by other steps.
class SetNodeDataAction final : public TrackedEditorAction
{
public:
	// The value the data 'name' of the node is to get; what it has now is kept for undo.
	void set(const Unigine::NodePtr &node, const char *name, const QByteArray &value);
	bool isEmpty() const;
	bool matches(bool after) const;
	// Merge consecutive edits to the same settings, including resets to defaults.
	static void saveSettings(const Unigine::NodePtr &node, const char *name, const QJsonObject &settings,
		QByteArray &saved, bool undoable, bool merge = true);

	void apply() override;
	void undo() override;
	void redo() override;

	// Applies the action as a step of the history and takes it over; an action that
	// changes nothing is dropped. With 'merge', a change of the same data of the same
	// nodes right after the previous one - a value dragged in a field, typed digit by
	// digit - joins that step instead, so that one Ctrl+Z takes it all back.
	static void push(SetNodeDataAction *action, bool merge = true);

private:
	struct Entry
	{
		int node{0};
		QByteArray name;
		QByteArray before;
		QByteArray after;
	};
	void put(bool after) const;

	// Shared with push(), which tells by it whether the last step is still there.
	std::shared_ptr<QVector<Entry>> entries_ = std::make_shared<QVector<Entry>>();
	QHash<QPair<int, QByteArray>, qsizetype> positions_;
	QString merge_key_;
};

// The materials of nodes (meshes and decals) changed as one step.
class SetMaterialsAction final : public TrackedEditorAction
{
public:
	// The material all the surfaces of the node are to get; the ones every surface has
	// now are kept for undo.
	void set(const Unigine::NodePtr &node, const Unigine::UGUID &material);
	bool isEmpty() const { return entries_.isEmpty(); }

	void apply() override;
	void undo() override;
	void redo() override;

	// The material of a surface of the node (-1 - of the first one), and giving one to
	// a surface (-1 - to all of them).
	static Unigine::UGUID materialOf(const Unigine::NodePtr &node, int surface = -1);
	static void setMaterial(const Unigine::NodePtr &node, const Unigine::UGUID &material, int surface = -1);

private:
	struct Entry
	{
		int node{0};
		QVector<Unigine::UGUID> before;
		Unigine::UGUID after;
	};
	void put(bool after) const;

	QVector<Entry> entries_;
};

// The physical bodies of objects changed as one step, the way the Physics tab of the editor
// does it: a body taken off stays whole with the step, turned off, and comes back on undo.
// The engine deletes it with the last pointer to it, so with the step.
class SetBodiesAction final : public TrackedEditorAction
{
public:
	// The body the object is to get, null - none; the one it has now is kept for undo.
	void set(const Unigine::ObjectPtr &object, const Unigine::BodyPtr &body);
	bool isEmpty() const { return entries_.isEmpty(); }

	void apply() override { put(true); }
	void undo() override { put(false); }
	void redo() override { put(true); }

private:
	struct Entry
	{
		int node{0};
		Unigine::BodyPtr before;
		Unigine::BodyPtr after;
		bool before_enabled{true};
		bool after_enabled{true};
	};
	void put(bool after);

	QVector<Entry> entries_;
};

// Files of the project overwritten, as one step: undo writes back what they had and
// the engine reloads them. Files are not created or removed by it: an asset removed
// and made again would get another GUID, and what refers to it would lose it.
class MeshFileHistory
{
public:
	// For existing files, bracket each overwrite with before()/after().
	// Abort if the original or replacement cannot be captured.
	bool before(const QString &file);
	// Call after the file is written: what it has now is kept for redo. False: it could not be read.
	bool after(const QString &file);
	bool isEmpty() const { return entries_.isEmpty(); }

	// Undo/Redo must validate the entire set before changing any scene state.
	bool restore(bool after, bool failed_generation = false) const;

private:
	struct Entry
	{
		QString file;
		// The asset is found by it when the step is undone or redone: the file may
		// have been moved or renamed since.
		Unigine::UGUID guid;
		QByteArray before;
		QByteArray after;
	};
	QVector<Entry> entries_;
};

// What a road piece has of its own: its name, its mesh and the settings of its
// surfaces (a decal: its material, depth and distances).
struct PieceState
{
	struct Surface
	{
		QByteArray name;
		Unigine::UGUID material;
		float min_visible{0.0f};
		float max_visible{0.0f};
		float min_fade{0.0f};
		float max_fade{0.0f};
		int viewport_mask{0};
		int shadow_mask{0};
		bool cast_shadow{false};
		bool cast_world_shadow{false};
		// The rest of what a surface starts without when its mesh is written anew with
		// another surface name; read by ofAll() only, given back by putExtras().
		bool has_extras{false};
		bool enabled{true};
		bool intersection{false};
		int intersection_mask{0};
		bool collision{false};
		int collision_mask{0};
		bool physics_intersection{false};
		int physics_intersection_mask{0};
		// The property of the surface; invalid - none. One inherited for the surface is
		// kept as the property it comes from.
		Unigine::UGUID property;
	};
	QByteArray name;
	QByteArray mesh;
	QVector<Surface> surfaces;
	float radius{0.0f};

	static PieceState of(const Unigine::NodePtr &node);
	// of() with the rest of what the surfaces have (Surface::has_extras).
	static PieceState ofAll(const Unigine::NodePtr &node)
	{
		PieceState state = of(node);
		if (node->getType() != Unigine::Node::OBJECT_MESH_STATIC)
			return state;
		const Unigine::ObjectPtr object = Unigine::checked_ptr_cast<Unigine::Object>(node);
		for (int s = 0; s < state.surfaces.size(); ++s)
		{
			Surface &surface = state.surfaces[s];
			surface.has_extras = true;
			surface.enabled = object->isEnabled(s);
			surface.intersection = object->getIntersection(s);
			surface.intersection_mask = object->getIntersectionMask(s);
			surface.collision = object->getCollision(s);
			surface.collision_mask = object->getCollisionMask(s);
			surface.physics_intersection = object->getPhysicsIntersection(s);
			surface.physics_intersection_mask = object->getPhysicsIntersectionMask(s);
			Unigine::PropertyPtr property = object->getSurfaceProperty(s);
			if (property && object->isSurfacePropertyInherited(s))
				property = property->getParent();
			surface.property = property ? property->getGUID() : Unigine::UGUID();
		}
		return state;
	}
	// The surface of that name, or nullptr.
	const Surface *surface(const char *name) const;
	// Gives a surface of the mesh node the settings.
	static void putSurface(const Unigine::NodePtr &node, int surface, const Surface &settings);
	// Gives a surface of the mesh node the rest of the settings, if they were read. A
	// surface that has a property keeps it: it has not lost it, and it may be its own
	// inherited one.
	static void putExtras(const Unigine::NodePtr &node, int surface, const Surface &settings)
	{
		if (!settings.has_extras || node->getType() != Unigine::Node::OBJECT_MESH_STATIC)
			return;
		const Unigine::ObjectPtr object = Unigine::checked_ptr_cast<Unigine::Object>(node);
		if (surface < 0 || surface >= object->getNumSurfaces())
			return;
		object->setEnabled(settings.enabled, surface);
		object->setIntersection(settings.intersection, surface);
		object->setIntersectionMask(settings.intersection_mask, surface);
		object->setCollision(settings.collision, surface);
		object->setCollisionMask(settings.collision_mask, surface);
		object->setPhysicsIntersection(settings.physics_intersection, surface);
		object->setPhysicsIntersectionMask(settings.physics_intersection_mask, surface);
		if (settings.property.isValid() && !object->getSurfaceProperty(surface)
			&& Unigine::Properties::findPropertyByGUID(settings.property))
			object->setSurfaceProperty(settings.property, surface);
	}
	// Gives the node all of it: the mesh first, then its surfaces by their names.
	void put(const Unigine::NodePtr &node) const;
};

// Road pieces changed in place by a Generate, as one step: undo gives them back the
// mesh, the name and the surface settings they had.
class SetPiecesAction final : public TrackedEditorAction
{
public:
	// 'before' - what the node had before it was changed; what it has now is kept for
	// redo.
	void add(const Unigine::NodePtr &node, const PieceState &before);
	bool isEmpty() const { return entries_.isEmpty(); }

	// The pieces are changed already when the step is applied.
	void apply() override {}
	void undo() override;
	void redo() override;

private:
	struct Entry
	{
		int node{0};
		PieceState before;
		PieceState after;
	};
	void put(bool after) const;

	QVector<Entry> entries_;
};

// The rest of what the surfaces of road pieces had (PieceState::putExtras()), for a step with
// a SetPiecesAction, which does not give it back: its files are written back first and the
// surfaces of another name start without it. So one such action goes into the step before
// that one, for when the step is undone, and one after it, for when it is redone.
class SetPieceExtrasAction final : public TrackedEditorAction
{
public:
	enum When
	{
		ON_UNDO = 0,
		ON_REDO,
	};

	explicit SetPieceExtrasAction(When when)
		: when_(when)
	{
	}

	// What the node is to have then; PieceState::ofAll().
	void add(const Unigine::NodePtr &node, const PieceState &state)
	{
		if (node)
			entries_.append(Entry{node->getID(), state});
	}

	void apply() override {}
	void undo() override
	{
		if (when_ == ON_UNDO)
			put();
	}
	void redo() override
	{
		if (when_ == ON_REDO)
			put();
	}

private:
	struct Entry
	{
		int node{0};
		PieceState state;
	};
	void put() const
	{
		for (const Entry &entry : entries_)
		{
			const Unigine::NodePtr node = Unigine::World::getNodeByID(entry.node);
			if (!node || node->getType() != Unigine::Node::OBJECT_MESH_STATIC)
				continue;
			const Unigine::ObjectPtr object = Unigine::checked_ptr_cast<Unigine::Object>(node);
			for (int s = 0; s < object->getNumSurfaces(); ++s)
			{
				if (const PieceState::Surface *settings = entry.state.surface(object->getSurfaceName(s)))
					PieceState::putExtras(node, s, *settings);
			}
		}
	}

	When when_;
	QVector<Entry> entries_;
};

// Where new nodes stand among the children of their parent (or among the root nodes of
// the world), applied right after their CreateNodesAction in the same step: the redo of
// that action puts every node last, and a point put between two points of a curve would
// come back at its end.
class SetNodeOrderAction final : public TrackedEditorAction
{
public:
	// The node, where it stands now.
	void add(const Unigine::NodePtr &node);
	bool isEmpty() const { return entries_.isEmpty(); }

	// The nodes stand there already when the step is applied; the undo of the step
	// removes them.
	void apply() override {}
	void undo() override {}
	void redo() override;

private:
	struct Entry
	{
		int node{0};
		int index{0};
		bool root{false};
	};
	QVector<Entry> entries_;
};

} // namespace ArtistTool

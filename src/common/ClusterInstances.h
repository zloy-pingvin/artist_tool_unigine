#pragma once

#include "UndoActions.h"
#include <UnigineRender.h>
#include <cstring>
#include <functional>
#include <vector>

namespace ArtistTool::Clusters
{
struct Override
{
	int surface;
	Unigine::UGUID parameter;
	Unigine::CustomParameterLayout::TYPE type;
	double value;
};
struct Instance
{
	Unigine::Math::mat4 transform;
	QList<Override> overrides;
	bool sameOverrides(const Instance &other) const;
};
bool operator==(const Override &a, const Override &b);
Instance readInstance(const Unigine::ObjectMeshClusterPtr &node, int index);
bool applyOverrides(const Unigine::ObjectPtr &object, const Instance &instance);
bool canClusterMesh(const Unigine::ObjectMeshStaticPtr &mesh);
bool sameSurfaces(const Unigine::ObjectPtr &a, const Unigine::ObjectPtr &b);
bool copySurfaces(const Unigine::ObjectPtr &from, const Unigine::ObjectPtr &to);
bool findInstanceSlots(const Unigine::ObjectMeshClusterPtr &node, const std::vector<Instance> &instances,
                       std::vector<int> &found, const Unigine::Math::WorldBoundSphere *sphere = nullptr);

// Rebuilding the cluster's spatial tree permutes the slots. Compare the local
// transform as stored by the engine and distinguish coincident instances by overrides.
struct TransformKey
{
	Unigine::Math::mat4 value;
	bool operator==(const TransformKey &other) const
	{
		return std::memcmp(value.mat, other.value.mat, sizeof(value.mat)) == 0;
	}
	friend size_t qHash(const TransformKey &key, size_t seed = 0)
	{
		return qHashBits(key.value.mat, sizeof(key.value.mat), seed);
	}
};

struct Edit
{
	int id;
	std::vector<Instance> removed, added;
};

// A brush stroke is already applied. A road prepares the edit before committing
// the meshes, and changes the storage links only if all instances match.
class ClusterEditAction final : public TrackedEditorAction
{
public:
	explicit ClusterEditAction(bool applied) : applied_(applied) {}
	std::vector<Edit> edits;
	std::unique_ptr<SetNodeDataAction> metadata;
	void apply() override { replay(false); }
	void undo() override { replay(true); }
	void redo() override { replay(false); }

	bool replay(bool reverse, const std::function<bool()> &before_change = {});

private:
	bool applied_;
};
} // namespace ArtistTool::Clusters

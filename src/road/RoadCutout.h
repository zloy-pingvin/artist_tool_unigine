#pragma once

#include "ClusterInstances.h"
#include "GeneratedFiles.h"
#include <UnigineDecals.h>
#include <UnigineEvent.h>
#include <QStringList>
#ifdef ARTIST_TOOL_DEV_PAGES
#include <QSet>
#endif

namespace ArtistTool
{
#ifdef ARTIST_TOOL_DEV_PAGES
void testRoadCutout();
// Restrict a test generation or recut to its own vegetation and archive.
// The scope belongs to one builder. It never redirects live editor operations.
struct CutoutFixture
{
	QString directory;
	Unigine::Vector<Unigine::NodePtr> clusters, clutters;
	QSet<int> roads;
};
#endif
void watchRoadRemovals(QObject *context, Unigine::EventConnections &connections);
struct RoadGrid;
struct RoadTerrainPreview;
struct RoadSettings;
void configureCutoutDecal(const Unigine::DecalMeshPtr &proxy, Unigine::Math::Vec3 pivot, float height, int bit);
inline constexpr char cutoutDecalKey[] = "artist_tool_cutout_decal";

// Prepare before writing meshes. Only the Undo step changes nodes in the world.
struct RoadCutout
{
#ifdef ARTIST_TOOL_DEV_PAGES
	const CutoutFixture *fixture{};
	// Scoped to a synchronous hierarchy command on disposable editor nodes.
	static inline const CutoutFixture *removalFixture{};
#endif
	std::unique_ptr<Clusters::ClusterEditAction> action;
	std::unique_ptr<TrackedEditorAction> masks;
	QString error;
	QStringList warnings;
	int removed{}, restored{}, clutters{}, duplicates{}, already_visible{};

	static bool active(const Unigine::NodePtr &root);
	static void trackOwner(const Unigine::NodePtr &root);
	// Add cuts across loaded roads, without releasing any existing owner.
	bool prepareRecut(int &roads);
	// Like Recut, this only touches loaded clusters and their archive links.
	bool prepareRestoreAll();
	// An empty root is reserved for explicit repair with all layers loaded.
	bool prepare(const Unigine::NodePtr &root, const RoadGrid *grid = nullptr, const RoadSettings *settings = nullptr,
		const RoadTerrainPreview *auto_terrain = nullptr);
	// Retain the geometry actions until all vegetation edits can be committed.
	GenerationAction geometry;
	bool commit();
};
}

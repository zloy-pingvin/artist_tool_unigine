#pragma once

#include <UnigineObjects.h>

#include <QString>

// The collision shapes of a world, made in bulk. Every function is one step of the undo
// history of the editor. Nothing here keeps a node: the page asks anew each time.
namespace ArtistTool
{

// What came of an operation, for the page to show.
struct CollisionReport
{
	enum Level
	{
		MSG_INFO = 0,
		MSG_SUCCESS,
		MSG_WARNING,
		MSG_ERROR,
	};
	Level level{MSG_INFO};
	QString text;
};

namespace CollisionShapes
{

// Shapes for the copies of a Mesh Cluster or a Mesh Clutter: every copy gets the shapes of
// the .node file, its scale put into their sizes.
bool isCopiesNode(const Unigine::NodePtr &node);
CollisionReport createCopyShapes(const Unigine::NodePtr &node, const char *shapes_file);
CollisionReport removeCopyShapes(const Unigine::NodePtr &node);

// A body knows no scale. A normalized copy of a node stands next to it, not scaled, the node
// itself off: a copy of every part that has shapes, and one dummy object that holds all the
// shapes with the scale put into their sizes. Named "<node>_norm_shapes".
Unigine::NodePtr normalizedCopy(const Unigine::NodePtr &node);
// Makes the copy, or makes it anew if there is one.
CollisionReport createNormalizedCopy(const Unigine::NodePtr &node);
CollisionReport removeNormalizedCopy(const Unigine::NodePtr &node);

// A level built of blocks: for the objects under the node "build", by the names of their
// surfaces ("box", "capsule", "cylinder"), shapes are made in the child "collisions", in dummy
// objects by the cells of a grid of steps x steps.
Unigine::NodePtr blocksRoot();
Unigine::NodePtr blocksCollisions(const Unigine::NodePtr &root);
CollisionReport createBlockShapes(const Unigine::NodePtr &root, int steps);
CollisionReport removeBlockShapes(const Unigine::NodePtr &root);

// All the Mesh Clusters of the world: the shapes of a body go to dummy children by the cells
// of a grid with the given step, and back.
Unigine::Vector<Unigine::ObjectMeshClusterPtr> worldClusters();
CollisionReport splitClusters(float step, const Unigine::Vector<Unigine::ObjectMeshClusterPtr> &clusters = worldClusters());
CollisionReport uniteClusters(const Unigine::Vector<Unigine::ObjectMeshClusterPtr> &clusters = worldClusters());

} // namespace CollisionShapes

} // namespace ArtistTool

#pragma once

#include <editor/UnigineViewportManager.h>

#include <UnigineMathLib.h>
#include <UnigineNode.h>
#include <UnigineObjects.h>
#include <UnigineVector.h>

#include <QPointF>

class QObject;
class QWidget;

// What the tools that work with the mouse in an editor viewport have in common:
// finding the viewport under the mouse and the surface point under it.
namespace ArtistTool
{

// Kinds of objects a tool may put things on (the set of the Cluster Paint filter).
struct SurfaceFilter
{
	enum Type
	{
		MESH_STATIC = 1 << 0,
		MESH_SKINNED = 1 << 1,
		MESH_DYNAMIC = 1 << 2,
		MESH_CLUSTER = 1 << 3,
		MESH_CLUTTER = 1 << 4,
		TERRAIN = 1 << 5,
		WATER = 1 << 6,
		CLOUDS = 1 << 7,
		ALL = (1 << 8) - 1,
	};

	int surface_types{ALL};
	bool only_immovable{false};
	// Only surfaces with the Intersection flag and a non-zero Intersection Mask.
	bool only_intersection{false};
	// What the filter does not let through is looked through: the ray goes on to what
	// is behind it (a road laid onto the terrain under the rocks). Off: it blocks the
	// ray, and the hit is "not allowed".
	bool look_through{false};
	// Match Cluster Paint's geometry queries for a brush projected onto a surface.
	bool cluster_paint{false};
};

// The kind of an object in the filter (SurfaceFilter::Type); 0 if the filter does not know it.
int surfaceFilterType(const Unigine::ObjectPtr &object);

// Whether a camera draws the surface: it is enabled, the viewport mask of the camera sees it
// (a mesh that only casts the shadow is not seen), and 'distance' (see surfaceDrawDistance())
// is within its visibility and fade distances.
bool isSurfaceDrawn(const Unigine::ObjectPtr &object, int surface, float distance, int viewport_mask);
// The distance to the object that counts for its surfaces being drawn from 'camera'.
float surfaceDrawDistance(const Unigine::ObjectPtr &object, const Unigine::Math::Vec3 &camera);

// Point of the surface a ray has hit.
struct SurfaceHit
{
	bool found{false};
	// Whether the filter lets an object be placed there.
	bool allowed{false};
	double distance{0.0};
	Unigine::Math::Vec3 point;
	Unigine::Math::vec3 normal{0.0f, 0.0f, 1.0f};
	// What was hit.
	Unigine::ObjectPtr object;
	// Its surface that was hit.
	int surface{-1};
};

// Editor viewports are widgets of the "ViewportWindowScene" class. Other render
// windows (asset previews etc.) are not taken for a viewport.
bool isViewportWidget(const QWidget *widget);
// The viewport widget the object is or is inside of; null if it is not in one.
QWidget *findViewportWidget(QObject *watched);
// The editor viewport shown in the widget.
::UnigineEditor::ViewportWindowPtr matchViewport(const QWidget *widget);
// The render area inside the viewport, if available.
const QWidget *viewportSceneWidget(const QWidget *viewport);
// A point of the viewport widget in the pixels of the picture rendered inside it, a little
// smaller than the widget: the coordinates getWidth() and getHeight() of its viewport go with.
QPointF viewportScenePosition(const QWidget *viewport, const QPointF &position);
// World ray under a point of the viewport widget. False if there is no camera.
bool screenRay(const QWidget *viewport, const QPointF &position, Unigine::Math::Vec3 &p0, Unigine::Math::Vec3 &p1);

// The size, in world units, of something that takes the given fraction of the height
// of the editor viewport when it is at 'point'. Lets a helper keep the same size on
// the screen: it shrinks as the camera comes closer and grows as it moves away.
float viewportSizeAt(const Unigine::Math::Vec3 &point, float fraction);
// The size, in world units, of one pixel of the editor viewport at 'point'.
float viewportPixelSizeAt(const Unigine::Math::Vec3 &point);
// The distance from the camera of the editor viewport to 'point', in units.
float viewportDistanceTo(const Unigine::Math::Vec3 &point);
// The position of the camera of the editor viewport.
Unigine::Math::Vec3 viewportCameraPosition();
// Where the camera of the editor viewport is and where it looks. False if there is no camera.
bool viewportCameraView(Unigine::Math::Vec3 &position, Unigine::Math::vec3 &direction);

// Editor helpers (gizmos, asset previews) live under nodes named "UnigineEditor.*".
bool isEditorInternal(const Unigine::NodePtr &node);
// Whether the node is in the world: not deleted, and not removed by the editor. A node
// the editor removes (Delete, or the undo of its creation) is not deleted but kept for
// the undo, out of the world, marked with "unigine_editor_undo_tag" - it or one of its
// parents.
bool isNodeAlive(const Unigine::NodePtr &node);
// Whether the node is 'root' itself, one of its children or a part of the content of
// a node reference found among them.
bool isInside(const Unigine::NodePtr &node, const Unigine::NodePtr &root);

// The closest geometry along the world ray p0 -> p1 and whether an object may be
// placed on it. Everything visible is tested - what is filtered out blocks the ray
// rather than lets it through, so the hit is "not allowed" while the ray ends on
// such an object, unless the filter looks through it (SurfaceFilter::look_through).
// The nodes of 'ignore', with everything inside them, are skipped.
// A ray aimed from the camera of a viewport (screenRay()) does not see the surfaces that
// camera does not draw. Any other ray (down to the ground...) sees all the enabled ones,
// so that what it finds does not depend on where the camera is.
SurfaceHit raycastSurface(const Unigine::Math::Vec3 &p0, const Unigine::Math::Vec3 &p1,
	const SurfaceFilter &filter, const Unigine::Vector<Unigine::NodePtr> &ignore);

// Rotation that turns the Z axis to 'up'; identity for a vertical 'up'.
Unigine::Math::mat4 basisFromUp(const Unigine::Math::vec3 &up);

} // namespace ArtistTool

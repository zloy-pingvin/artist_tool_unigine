#include "ShapeScale.h"

#include <UnigineStreams.h>

#include <cmath>

using namespace Unigine;
using namespace Unigine::Math;

namespace ArtistTool
{

namespace
{

// A scale this close to 1 leaves a hull as it is.
const float SAME_SIZE = 0.001f;
// The points of a hull are all on it already, so the new hull only has to find them again. On the
// meshes of the project 0.0001 gives the volume within 0.003% (0.001: 0.23%). No tolerance helps with
// what is refused: a flat quad or a hull too small has no volume for the engine (bench, lab14 - lab16).
const float HULL_ERROR = 0.0001f;

// The public API gives no points of a hull. The state of a ShapeConvex starts with them: their count,
// then three floats each (ShapeConvex::saveState). What does not look like that is not read.
bool read_hull_points(const ShapePtr &shape, std::vector<vec3> &points)
{
	const BlobPtr blob = Blob::create();
	if (!shape->saveState(blob))
		return false;
	blob->seekSet(0);
	const int count = blob->readInt();
	if (count < 4 || count > 65535 || size_t(count) * 3 * sizeof(float) + sizeof(int) > blob->getSize())
		return false;
	std::vector<float> values(size_t(count) * 3);
	blob->readFloatArray(values.data(), count * 3);
	points.resize(count);
	for (int i = 0; i < count; ++i)
	{
		points[i] = vec3(values[i * 3], values[i * 3 + 1], values[i * 3 + 2]);
		if (!std::isfinite(points[i].x) || !std::isfinite(points[i].y) || !std::isfinite(points[i].z))
			return false;
	}
	return true;
}

} // namespace

ScaleBaker::~ScaleBaker()
{
	if (mesh_)
		mesh_.deleteLater();
}

ShapePtr ScaleBaker::bake(const ShapePtr &source, const mat4 &in_transform, mat4 &out_transform)
{
	orthonormalize(out_transform, in_transform);
	const vec3 size(out_transform.m00 * in_transform.m00 + out_transform.m10 * in_transform.m10
			+ out_transform.m20 * in_transform.m20,
		out_transform.m01 * in_transform.m01 + out_transform.m11 * in_transform.m11
			+ out_transform.m21 * in_transform.m21,
		out_transform.m02 * in_transform.m02 + out_transform.m12 * in_transform.m12
			+ out_transform.m22 * in_transform.m22);

	const ShapePtr shape = source->clone();
	switch (shape->getType())
	{
		case Shape::SHAPE_SPHERE:
		{
			const ShapeSpherePtr sphere = checked_ptr_cast<ShapeSphere>(shape);
			sphere->setRadius(sphere->getRadius() * size.max());
			break;
		}
		case Shape::SHAPE_CAPSULE:
		{
			const ShapeCapsulePtr capsule = checked_ptr_cast<ShapeCapsule>(shape);
			capsule->setRadius(capsule->getRadius() * size.maxXY());
			capsule->setHeight(capsule->getHeight() * size.z);
			break;
		}
		case Shape::SHAPE_CYLINDER:
		{
			const ShapeCylinderPtr cylinder = checked_ptr_cast<ShapeCylinder>(shape);
			cylinder->setRadius(cylinder->getRadius() * size.maxXY());
			cylinder->setHeight(cylinder->getHeight() * size.z);
			break;
		}
		case Shape::SHAPE_BOX:
		{
			const ShapeBoxPtr box = checked_ptr_cast<ShapeBox>(shape);
			box->setSize(box->getSize() * size);
			break;
		}
		case Shape::SHAPE_CONVEX:
		{
			if (std::abs(size.x - 1.0f) < SAME_SIZE && std::abs(size.y - 1.0f) < SAME_SIZE && std::abs(size.z - 1.0f) < SAME_SIZE)
				break;
			if (scale_hull(source, shape, size))
				break;
			// A hull that could not be made is gone from the clone.
			shape.deleteLater();
			++unscaled_;
			return source->clone();
		}
		default:
			break;
	}
	return shape;
}

bool ScaleBaker::scale_hull(const ShapePtr &source, const ShapePtr &shape, const vec3 &size)
{
	auto found = points_.find(source->getID());
	if (found == points_.end())
	{
		std::vector<vec3> points;
		if (!read_hull_points(source, points))
			points.clear();
		found = points_.emplace(source->getID(), std::move(points)).first;
	}
	if (found->second.empty())
		return false;

	// A hull is made only from an object, so the points go through a hidden dynamic mesh: surface 0
	// is all its vertices.
	if (!mesh_)
	{
		mesh_ = ObjectMeshDynamic::create();
		mesh_->setName("artist_tool_collisions_source");
		mesh_->setShowInEditorEnabled(false);
		mesh_->setSaveToWorldEnabled(false);
		mesh_->addSurface("source");
		mesh_->setEnabled(false);
	}
	mesh_->clearVertex();
	mesh_->allocateVertex(int(found->second.size()));
	for (const vec3 &point : found->second)
		mesh_->addVertex(point * size);
	return checked_ptr_cast<ShapeConvex>(shape)->setObject(mesh_, 0, HULL_ERROR) != 0;
}

} // namespace ArtistTool

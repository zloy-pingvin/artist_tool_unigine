#pragma once

#include <UnigineMathLib.h>
#include <UnigineObjects.h>
#include <UniginePhysics.h>

#include <map>
#include <vector>

namespace ArtistTool
{

// A body knows no scale. For a shape that stands under a scaled matrix this makes a clone in which
// the scale has gone into the sizes, and a matrix without it. One baker goes for one operation: it
// keeps what it has read from the shapes, and a temporary node for making hulls.
class ScaleBaker
{
public:
	ScaleBaker() = default;
	~ScaleBaker();
	ScaleBaker(const ScaleBaker &) = delete;
	ScaleBaker &operator=(const ScaleBaker &) = delete;

	// The clone of 'source' for 'in_transform', and in 'out_transform' where it stands.
	Unigine::ShapePtr bake(const Unigine::ShapePtr &source, const Unigine::Math::mat4 &in_transform,
		Unigine::Math::mat4 &out_transform);

	// How many Convex shapes kept their size: the engine sees no volume in the new hull.
	int unscaled() const { return unscaled_; }

private:
	bool scale_hull(const Unigine::ShapePtr &source, const Unigine::ShapePtr &shape, const Unigine::Math::vec3 &size);

	Unigine::ObjectMeshDynamicPtr mesh_;
	std::map<int, std::vector<Unigine::Math::vec3>> points_;
	int unscaled_{0};
};

} // namespace ArtistTool

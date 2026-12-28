#pragma once

#include <QString>

#include <vector>

// What the Albedo page counts with: the brightness rules, the color math and the table
// of measured albedo of real materials.
//
// Every value is 0-255 sRGB, the way a paint program and its color picker show it.
namespace ArtistTool
{
namespace Albedo
{

// The ranges of the Allegorithmic (Substance) PBR Guide, the ones its PBR Validate checks.
struct Limits
{
	float plain_min;
	float plain_max;
	float metal_min;
};

// Tolerant: 30-240, metals from 180. Strict: 50-240, metals from 180.
Limits limits(bool strict);

// Water and wet surfaces are dark on purpose: a non-metal smoother than this is not checked.
const float WET_ROUGHNESS = 0.2f;

float toLinear(float srgb01);
float toSrgb(float linear01);
// Brightness of a color given in 0-255 sRGB: its luminance, back in 0-255 sRGB.
float brightness(float r, float g, float b);

enum Verdict
{
	VERDICT_OK,
	VERDICT_TOO_DARK,
	VERDICT_TOO_BRIGHT,
};
Verdict check(float brightness, bool metal, const Limits &limits);

enum Group
{
	// In the order the page shows them.
	GROUP_NATURE,
	GROUP_WOOD,
	GROUP_SKIN,
	GROUP_METAL,
	GROUP_BUILDING,
	GROUP_MANMADE,
};
QString groupName(Group group);

// A real material: the brightness the sources give it (a range when they differ or give
// one) and a color to compare with.
struct Reference
{
	Group group;
	const char *name;
	const char *name_ru;
	// Brightness, 0-255 sRGB.
	int low, high;
	int r, g, b;
	bool metal;
	// False: only the brightness is known (the color is a gray).
	bool has_color;
	// Each source with its numbers, a line per source.
	const char *sources;
	// The same in Russian, for Russian tooltips.
	const char *sources_ru = nullptr;

	// The name in the language of the captions.
	QString label() const;
};

const std::vector<Reference> &references();

} // namespace Albedo
} // namespace ArtistTool

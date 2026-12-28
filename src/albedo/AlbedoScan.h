#pragma once

#include "AlbedoData.h"

#include <UnigineEvent.h>
#include <UnigineMaterial.h>

#include <QColor>
#include <QString>

#include <vector>

namespace ArtistTool
{
#ifdef ARTIST_TOOL_DEV_PAGES
class Regression;
#endif
namespace Albedo
{

// The name of a material as the Asset Browser shows it. A material changed right on an
// object has no file of its own: the one it came from is named.
QString materialName(const Unigine::MaterialPtr &material);

enum Status
{
	STATUS_BAD,
	STATUS_WARN,
	STATUS_SKIPPED,
	STATUS_OK,
};

// How the albedo of one material looks against the rules.
struct Report
{
	QString name;
	QString texture;
	Status status{STATUS_OK};
	QString verdict;
	// 0-255 sRGB.
	float brightness{0.0f};
	QColor average;
	float metal_share{0.0f};
	float dark_share{0.0f};
	float bright_share{0.0f};
	std::vector<int> node_ids;
};

// Every material on the objects the viewport camera sees (in the frame, within the
// view distance, a LOD drawn - not tested for being hidden behind something), read
// from its textures. False when there is no viewport camera.
bool checkViewport(const Limits &limits, std::vector<Report> &reports);

// The viewport highlight: a post material that paints the wrong albedo with stripes,
// red - too bright, blue - too dark. It is a setting of the render, so it would be
// saved with the world: it is taken off while the world is saved.
class Highlight
{
public:
	Highlight();
	~Highlight();

	// False when its material is not found.
	bool setEnabled(bool enabled);
	bool isEnabled() const { return enabled_; }
	void setLimits(const Limits &limits);
	// Water and wet surfaces (glossy non-metals) are not painted.
	void setSkipWet(bool skip);

private:
#ifdef ARTIST_TOOL_DEV_PAGES
	friend class ArtistTool::Regression;
#endif
	void apply(bool on);

	bool enabled_{false};
	Limits limits_;
	bool skip_wet_{true};
	Unigine::MaterialPtr material_;
	Unigine::EventConnections world_connections_;
};

} // namespace Albedo
} // namespace ArtistTool

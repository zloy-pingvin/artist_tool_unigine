#pragma once

#include "RoadTerrain.h"
#include "UndoActions.h"
#include <functional>
#include <QPointF>
#include <QSizeF>

class QComboBox;
namespace ArtistTool
{
struct RoadCutout;
namespace RoadLayer
{
inline constexpr char worldKey[] = "artist_tool_road_default_lmap";
QString worldDefault();
bool hasBinding(const Unigine::NodePtr &root);
bool deferRemoval(const Unigine::NodePtr &root, RoadCutout *cut = nullptr);
struct NewMapSize
{
	QSizeF metres;
	QSize native;
	QSize resolution(int longest_side) const; // Zero matches the base texel density.
};
NewMapSize estimate(const QPointF &anchor);
QString texelSizeText(double x, double y);
void fillPicker(QComboBox *picker, const QString &selected);
bool prepareSelection(QComboBox *picker, const QString &id, SetNodeDataAction &adopt);
void withoutPrevious(const Unigine::NodePtr &root, const QString &selected, const std::function<void()> &fetch);
void shutdown();

// A plan is built before any mesh file is written. Its pixel edits and its
// bindings participate in the same Generate action as the decal.
struct Plan
{
	~Plan();
	QString uncommitted_path;
	QString error, guid;
	Unigine::LandscapeLayerMapPtr created;
	std::unique_ptr<SetNodeDataAction> metadata;
	std::unique_ptr<TrackedEditorAction> pixels, deferred_change;
	int blocks{};

	bool prepare(const Unigine::NodePtr &root, const RoadTerrainPreview *profile = nullptr,
		const QString &selected = {}, const QString &folder = {}, int new_map_resolution = 0, const Unigine::NodePtr &successor = {});
	void apply(RoadCutout &cut, std::function<void(bool)> done = {});
};
}
}

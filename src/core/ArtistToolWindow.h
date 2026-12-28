#pragma once

#include <QWidget>

#include <memory>

class BakerWindow;
class QCheckBox;

namespace ArtistTool
{

class TabRows;
class ClusterPaintPresets;
class AssetBrowserJump;
class AssetLocator;
class AlbedoOptions;
class ColorMeasurePage;
class PbrValidatorPage;
class ClutterUnpackPage;
class CollisionsPage;
class IconBrowserPage;
class MeasurePage;
class ObjectPlacerPage;
class PathPlacerPage;
class PhysicsDropPage;
class RoadBuilderPage;
class UiGalleryPage;
class WireBuilderPage;

// Main tool window of the plugin: one tab per artist tool, plus the Debug tab with
// rarely needed switches of the tools and the reference pages (UI Gallery, Icons).
//
// The reference pages are for developing the plugin and are only in the working
// build: the build for the store (ArtistToolStore=true, see the project file) does
// not define ARTIST_TOOL_DEV_PAGES and does not compile their sources at all.
class ArtistToolWindow final : public QWidget
{
public:
	ArtistToolWindow(ClusterPaintPresets &presets, AssetLocator &locator, AssetBrowserJump &jump, QWidget *parent = nullptr);

	// Stops everything that is still running; called before the plugin unloads.
	void shutdown();

	ColorMeasurePage *colorMeasurePage() const { return color_measure_page_; }

protected:
	// Closing the window puts the "Place on" filter of the Object Placer back to its
	// default, whichever tab is open.
	void hideEvent(QHideEvent *event) override;

private:
	QWidget *build_debug_page(ClusterPaintPresets &presets, AssetLocator &locator, AssetBrowserJump &jump);
	QWidget *build_about_label();
	// Asks, then puts every setting of every page back to its default.
	void reset_all_settings();

	TabRows *tabs_{nullptr};
	QCheckBox *old_curve_{nullptr};
	QCheckBox *cluster_presets_enabled_{nullptr};
	QCheckBox *cluster_reset_on_close_{nullptr};
	QCheckBox *show_node_asset_{nullptr};
	QCheckBox *select_dialog_folder_{nullptr};
	::BakerWindow *baker_page_{nullptr};
	ClutterUnpackPage *clutter_unpack_page_{nullptr};
	ObjectPlacerPage *object_placer_page_{nullptr};
	PathPlacerPage *path_placer_page_{nullptr};
	RoadBuilderPage *road_builder_page_{nullptr};
	WireBuilderPage *wire_builder_page_{nullptr};
	MeasurePage *measure_page_{nullptr};
	PhysicsDropPage *physics_drop_page_{nullptr};
	CollisionsPage *collisions_page_{nullptr};
	std::shared_ptr<AlbedoOptions> albedo_options_;
	ColorMeasurePage *color_measure_page_{nullptr};
	PbrValidatorPage *pbr_validator_page_{nullptr};
	UiGalleryPage *ui_gallery_page_{nullptr};
	IconBrowserPage *icon_browser_page_{nullptr};
};

} // namespace ArtistTool

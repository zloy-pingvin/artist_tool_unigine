#pragma once

#include <QWidget>
#include <UnigineEvent.h>

#include <memory>

class QCheckBox;
class QLabel;
class QTreeWidget;
class QTreeWidgetItem;

namespace ArtistTool
{

class AlbedoOptions;

namespace Albedo
{
class Highlight;
}

// PBR Validator, a page of the Measure tab: checks the albedo against the rules of the
// Substance PBR Guide (tolerant or strict).
//  - the highlight paints the wrong albedo right in the viewport, red - too bright,
//    blue - too dark;
//  - Check Visible lists the materials on the screen, the worst first; a double click
//    flies to their objects one by one.
class PbrValidatorPage final : public QWidget
{
public:
	explicit PbrValidatorPage(const std::shared_ptr<AlbedoOptions> &options, QWidget *parent = nullptr);
	~PbrValidatorPage() override;

	// The window of the plugin is closed: the highlight is turned off.
	void windowClosed();
	// Called before the plugin unloads.
	void stop();

private:
#ifdef ARTIST_TOOL_DEV_PAGES
	friend class Regression;
#endif
	void check_visible();
	void clear_report();
	// The camera flies to the next object of the material, the nearest first, and it is
	// selected.
	void fly_to_next(QTreeWidgetItem *item);
	void select_objects(QTreeWidgetItem *item);

	std::shared_ptr<AlbedoOptions> options_;
	int listener_{0};
	std::unique_ptr<Albedo::Highlight> highlight_;
	QCheckBox *highlight_box_{nullptr};
	QCheckBox *skip_wet_box_{nullptr};
	QLabel *summary_{nullptr};
	QTreeWidget *materials_{nullptr};
	bool checked_once_{false};
	Unigine::EventConnections world_connections_;
	quint64 report_generation_{0};
};

} // namespace ArtistTool

#pragma once

#include "AlbedoPicker.h"

#include <QStringList>
#include <QWidget>

#include <memory>

class QLabel;
class QLineEdit;
class QPushButton;
class QToolButton;
class QTreeWidget;
class QVBoxLayout;

namespace ArtistTool
{

class AlbedoOptions;

// Color Measure, a page of the Measure tab: the albedo pipette and the measured albedo of
// real materials to compare with. The pipette reads what the engine has drawn - the
// albedo without light - under a click in a viewport (the button: one click; C held over
// a viewport: while it is held). The references show how much the picked albedo is
// brighter or darker than each of them, the close ones marked.
class ColorMeasurePage final : public QWidget
{
public:
	explicit ColorMeasurePage(const std::shared_ptr<AlbedoOptions> &options, QWidget *parent = nullptr);
	~ColorMeasurePage() override;

	// The pipette at a pixel of the viewport, the result in the log too (the console
	// command artist_tool_albedo_pick).
	void pickAt(double x, double y, int radius);
	void resetSettings();
	// Called before the plugin unloads.
	void stop();

protected:
	void showEvent(QShowEvent *event) override;
	void hideEvent(QHideEvent *event) override;

private:
#ifdef ARTIST_TOOL_DEV_PAGES
	friend class Regression;
#endif
	QWidget *build_pipette_group();
	QWidget *build_result_group();
	QWidget *build_reference_group();
	QWidget *build_pinned_panel();
	QVBoxLayout *build_hotkeys();
	QTreeWidget *make_reference_tree();
	void show_sample(const AlbedoPicker::Sample &sample);
	void update_texts();
	void update_references();
	// Shows only the rows whose name holds the text of the search, the branches with them open.
	void filter_references();
	// The folded and open branches the user left, kept between sessions.
	void apply_expanded();
	void save_expanded();
	// A material of the list beside the result, to compare with: -1 none.
	void pin(int index);
	void update_pinned();

	std::shared_ptr<AlbedoOptions> options_;
	int listener_{0};
	AlbedoPicker *picker_{nullptr};
	AlbedoPicker::Sample sample_;

	QPushButton *pipette_button_{nullptr};
	QToolButton *point_button_{nullptr};
	QToolButton *average_button_{nullptr};

	// The result: a swatch and rows of a name and a value.
	enum ResultRow
	{
		ROW_COLOR,
		ROW_BRIGHTNESS,
		ROW_KIND,
		ROW_VERDICT,
		ROW_UNDER,
		ROW_SAMPLE,
		ROW_COUNT,
	};
	QLabel *swatch_{nullptr};
	QLabel *result_hint_{nullptr};
	QLabel *result_names_[ROW_COUNT]{};
	QLabel *result_values_[ROW_COUNT]{};

	QLineEdit *search_{nullptr};
	QTreeWidget *references_{nullptr};
	// The keys of the open branches: "group:<n>" or the English name of a general row.
	QStringList expanded_;
	// Set while the page itself folds or opens branches: not a choice of the user to keep.
	bool quiet_expansion_{false};
	// A double click opens a general row: the pin its first click made is taken back.
	int pinned_before_click_{-1};

	// The pinned material, beside the result: its swatch and rows of a name and a value.
	enum PinnedRow
	{
		PIN_NAME,
		PIN_BRIGHTNESS,
		PIN_DIFFERENCE,
		PIN_RGB,
		PIN_COUNT,
	};
	int pinned_{-1};
	QLabel *pinned_swatch_{nullptr};
	QLabel *pinned_hint_{nullptr};
	QToolButton *unpin_button_{nullptr};
	QLabel *pinned_names_[PIN_COUNT]{};
	QLabel *pinned_values_[PIN_COUNT]{};
};

} // namespace ArtistTool

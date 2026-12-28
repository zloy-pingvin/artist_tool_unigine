#pragma once

#include "Localization.h"
#include "RoadBuilder.h"

#include <QHash>
#include <QPointer>
#include <QString>
#include <QWidget>

#include <functional>

class QButtonGroup;
class QCheckBox;
class QComboBox;
class QDial;
class QDoubleSpinBox;
class QGridLayout;
class QLabel;
class QListWidget;
class QPushButton;
class QSpinBox;
class QToolButton;
class QTimer;

namespace ArtistTool
{

class AssetField;
class RoadPresetBar;
class RoadSurfaceEditor;
class SurfaceFilterButton;

// "Road" tool page: the current road (create, add points, smooth / corner points,
// closed loop), the shape of its grid, the texture coordinates, what it is made into
// and Generate.
class RoadBuilderPage final : public QWidget
{
public:
	explicit RoadBuilderPage(QWidget *parent = nullptr, bool standalone = false);
	~RoadBuilderPage() override;

	// Stops adding points and the drawing of the road.
	void stop();
	// Forgets the remembered conveniences of the page (the overlay, Snap After
	// Release). The settings of the roads are kept in the roads themselves.
	void resetSettings();

protected:
	// The tool draws the road only while its page is shown.
	void showEvent(QShowEvent *event) override;
	void hideEvent(QHideEvent *event) override;
	// Keeps the mouse wheel from changing values while the page is being scrolled.
	bool eventFilter(QObject *watched, QEvent *event) override;

private:
#ifdef ARTIST_TOOL_DEV_PAGES
	friend class Regression;
#endif
	const bool standalone_;
	void build_ui();
	QWidget *build_road_group();
	QWidget *build_shape_group();
	QWidget *build_ground_block();
	QWidget *build_texture_group();
	QWidget *build_color_group();
	QWidget *build_output_group();
	QWidget *build_terrain_group(bool points);
	void refresh_terrain();
	void refresh_resolution(bool force = false);
	QToolButton *add_number_field(QGridLayout *grid, int row, int side, QWidget *label, QWidget *field,
		const std::function<void()> &reset, QVector<QWidget *> *group = nullptr);
	QWidget *build_bend_block();
	// The two axes of the bent meshes can not be the same: the other one takes the
	// axis the picked one has left.
	void apply_bend_axes(bool forward_picked);
	// Puts Side Offset, Roll and Max Piece Length where they go for a bent mesh (next
	// to its checkboxes, with no empty places) or for a grid.
	void arrange_shape(bool bent);
	// The rows of the list of the bent meshes, made anew if the list has changed.
	void refresh_bend_list();
	QDoubleSpinBox *make_spin_box(double minimum, double maximum, double step, int decimals,
		const QString &tooltip);

	QToolButton *makePointReset(QDoubleSpinBox *field);

	void load_settings();
	void save_settings() const;

	RoadSettings read_settings() const;
	void apply_settings();
	void refresh();
	// The vertex color views in "In the viewport" only while the road has the colors.
	void refresh_view_items(bool colors);
	int current_road_row() const;
	void rescan_roads();
	void refresh_roads(bool rescan_if_missing = true);
	void browse_folder();
	void generate();
	void syncOverlay();
	void makeOverlay(QWidget *viewport);
	void layoutOverlay(const QWidget *scene);
	QToolButton *overlay_enabled_{};
	QTimer *overlay_timer_{};
	QPointer<QWidget> overlay_;
	QPointer<QLabel> overlay_keys_;
	QVector<std::function<void()>> overlay_sync_;
	int previous_view_{-1};
	bool overlay_active_{};

	Localization loc_;
	RoadBuilder *builder_{nullptr};
	RoadPresetBar *presets_{nullptr};
	QString message_;
	// Set while the controls are being filled from the tool, so that they do not
	// write the same values back.
	bool updating_{false};
	// The settings revision of the tool the fields last showed (see
	// RoadBuilder::getSettingsRevision()).
	int shown_revision_{-1};

	QLabel *road_label_{nullptr};
	QListWidget *roads_list_{nullptr};
	QToolButton *previous_road_{nullptr};
	QToolButton *next_road_{nullptr};
	QVector<RoadInfo> roads_;
	int missing_road_id_{0};
	int shown_road_id_{0};
	QPushButton *new_road_button_{nullptr};
	QPushButton *add_points_button_{nullptr};
	QToolButton *smooth_button_{nullptr};
	QToolButton *corner_button_{nullptr};
	QToolButton *subdivide_button_{nullptr};
	QToolButton *on_ground_button_{nullptr};
	QToolButton *off_ground_button_{nullptr};
	QDoubleSpinBox *roll_{nullptr};
	// The width of the selected points.
	QDoubleSpinBox *point_width_{nullptr};
	// Number fields that keep a narrow width of their own, see eventFilter().
	QVector<QWidget *> narrow_fields_;
	QCheckBox *closed_{nullptr};
	QCheckBox *cut_clusters_{nullptr};
	QCheckBox *cut_clutter_{nullptr};
	QSpinBox *cut_bit_{nullptr};
	QDoubleSpinBox *cut_margin_{nullptr};
	QDoubleSpinBox *cut_height_{nullptr};
	QVector<QWidget *> cut_shared_fields_, cut_clutter_fields_;
	QPushButton *reset_settings_button_{nullptr};
	// Clone the current road, remove its curve only, remove it all.
	QToolButton *clone_road_button_{nullptr};
	QToolButton *remove_curve_button_{nullptr};
	QToolButton *remove_road_button_{nullptr};
	// The parent of the new roads.

	QDoubleSpinBox *width_{nullptr};
	QSpinBox *columns_{nullptr};
	QDoubleSpinBox *step_{nullptr};
	QDoubleSpinBox *max_angle_{nullptr};
	QDoubleSpinBox *inner_round_{nullptr};
	QDoubleSpinBox *road_roll_{nullptr};
	QDoubleSpinBox *side_offset_{nullptr};
	// The grid of Shape and the label, field and reset button of every field in it.
	QGridLayout *shape_layout_{nullptr};
	// The grid under the "More" header, folded by default.
	QGridLayout *shape_more_layout_{nullptr};
	QGridLayout *texture_layout_{nullptr};
	QGridLayout *cut_layout_{nullptr};
	QGridLayout *result_layout_{nullptr};
	QGridLayout *distance_layout_{nullptr};
	QToolButton *shape_more_header_{nullptr};
	QToolButton *texture_header_{nullptr};
	QToolButton *mask_header_{nullptr};
	QToolButton *distance_header_{nullptr};
	QHash<QWidget *, QVector<QWidget *>> shape_fields_;
	int shape_bent_{-1};
	QCheckBox *snap_to_ground_{nullptr};
	QPushButton *refresh_ground_{nullptr};
	QCheckBox *snap_after_release_{nullptr};
	// The row under Snap To Ground, shown only while it is on and a mesh is made.
	SurfaceFilterButton *ground_filter_{nullptr};

	QDoubleSpinBox *uv_length_{nullptr};
	QDoubleSpinBox *uv_width_{nullptr};
	QDial *uv_rotation_{nullptr};

	// Vertex Color: the checkbox and the rows of the channels, shown while it is on.
	QCheckBox *vertex_colors_{nullptr};
	QWidget *color_rows_{nullptr};
	QDoubleSpinBox *color_edge_{nullptr};
	QDoubleSpinBox *color_start_fade_{nullptr};
	QDoubleSpinBox *color_end_fade_{nullptr};
	QButtonGroup *color_green_{nullptr};
	QDoubleSpinBox *color_noise_size_{nullptr};
	QDoubleSpinBox *color_noise_clip_{nullptr};

	QButtonGroup *output_{nullptr};
	// The rows of the decal settings, shown only for a decal.
	QVector<QWidget *> decal_rows_;
	QDoubleSpinBox *decal_depth_{nullptr};
	// Lift Above Ground: the lift of a decal, or the offset from the ground of a mesh.
	QDoubleSpinBox *decal_lift_{nullptr};
	// The output whose lift the field shows.
	int lift_output_{-1};
	QVector<QWidget *> lift_row_;
	QDoubleSpinBox *decal_visible_distance_{nullptr};
	QDoubleSpinBox *decal_fade_distance_{nullptr};
	QDoubleSpinBox *piece_length_{nullptr};
	AssetField *material_field_{nullptr};
	// The rows of the material, hidden for a bent mesh: it has the materials of its asset.
	QVector<QWidget *> material_rows_;
	// The bent mesh: its rows, shown only for it.
	QVector<QWidget *> bend_rows_;
	QButtonGroup *bend_forward_{nullptr};
	QButtonGroup *bend_up_{nullptr};
	QCheckBox *bend_merge_{nullptr};
	QDoubleSpinBox *bend_mesh_angle_{nullptr};
	// The list of the bent meshes, a row per mesh: its fields are filled from the
	// settings; the rows are made anew only when the list itself changes.
	struct BendPartRow
	{
		QComboBox *role{nullptr};
		QSpinBox *count{nullptr};
		QDoubleSpinBox *scale[3]{};
		QDoubleSpinBox *length{nullptr};
		QToolButton *length_reset{nullptr};
	};
	QVector<BendPartRow> bend_part_rows_;
	QGridLayout *bend_list_{nullptr};
	QLabel *bend_empty_label_{nullptr};
	QPushButton *bend_clear_button_{nullptr};
	QString bend_signature_;
	// What only a road of a grid has (its shape, its texture, its colors, the ground
	// under it): hidden for a bent mesh, which follows the curve itself.
	QVector<QWidget *> grid_only_widgets_;
	AssetField *folder_field_{nullptr};

	// What is drawn over the road in the viewport (RoadView).
	struct SmoothingFields
	{
		QWidget *group{};
		QGridLayout *layout{};
		struct Field
		{
			double RoadSmoothing::*member;
			QWidget *label;
			QDoubleSpinBox *spin;
			QToolButton *reset;
		};
		QVector<Field> fields;
		QLabel *falloff_label{};
		bool adaptive{true};
	};
	SmoothingFields terrain_fields_, point_terrain_fields_;
	QToolButton *terrain_header_{};
	QToolButton *surface_header_{};
	RoadSurfaceEditor *surface_editor_{};
	QComboBox *terrain_mode_{}, *terrain_layer_{};
	QWidget *layer_row_{}, *resolution_row_{};
	QComboBox *resolution_{};
	QLabel *layer_title_{}, *resolution_title_{}, *map_size_{};
	std::optional<QPointF> map_anchor_;
	int resolution_road_{};
	QCheckBox *terrain_override_{};
	QPushButton *terrain_refresh_{};
	QLabel *terrain_stats_{}, *terrain_legend_{};
	QComboBox *view_{nullptr};
	// The view the user picked: a vertex color one is kept while the road has no colors
	// (the grid is shown then) and comes back with them.
	int wanted_view_{0};
	bool view_items_changing_{false};
	QCheckBox *hide_outdated_{nullptr};
	QLabel *stats_label_{nullptr};
	QPushButton *generate_button_{nullptr};
	QLabel *status_label_{nullptr};
	QHash<QString, QToolButton *> sections_;
};

} // namespace ArtistTool

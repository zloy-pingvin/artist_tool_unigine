#pragma once

#include "RoadTerrain.h"
#include <QSet>
#include <QWidget>

class QButtonGroup;
class QCheckBox;
class QComboBox;
class QDoubleSpinBox;
class QSpinBox;
class QSlider;
class QPushButton;
class QLabel;
class QToolButton;

namespace ArtistTool
{
class RoadBuilder;

class RoadSurfaceEditor final : public QWidget
{
public:
	explicit RoadSurfaceEditor(RoadBuilder *builder);
	void refresh();
	void resetView();

private:
#ifdef ARTIST_TOOL_DEV_PAGES
	friend class Regression;
#endif
	bool eventFilter(QObject *watched, QEvent *event) override;
	void paint();
	QRectF plot() const;
	QPointF screen(QPointF p) const;
	void movePoint(double x, double cm);
	void insertPoint(double x, double cm);
	void selectBox(const QRectF &box);
	void setCorner(bool sharp);
	void mirrorSide(bool enabled);
	void copyCurves(bool all);
	void pasteCurves();
	void clearCurve(bool restore_defaults);
	QSet<int> affectedPoints() const;
	void removePoint();
	void refreshMasks();
	void apply();

	RoadBuilder *builder_;
	QButtonGroup *layers_;
	const QStringList layer_names_;
	RoadSurface surface_;
	QVector<RoadSurface::Curve> clipboard_; // One curve or the full Base/G/B set.
	RoadSurface::Curve &curve() { return surface_.curves[layer_]; }
	int layer_{}, selected_{2}, road_{-1};
	QSet<int> group_;
	QPointF press_, cursor_;
	bool box_pending_{}, boxing_{};
	double extent_m_{0.01}, half_{2};
	bool dragging_{}, continuing_drag_{};
	QPointF grab_;
	QCheckBox *enabled_, *mirror_, *capture_masks_;
	QWidget *body_, *canvas_;
	QLabel *opacity_label_, *help_;
	QSpinBox *opacity_;
	QComboBox *height_scale_;
	double height_zoom_{1.};
	QDoubleSpinBox *position_, *height_;
	QPushButton *remove_, *flat_, *capture_;
	QPushButton *smooth_, *corner_;
	QToolButton *mask_header_, *reset_;
	struct MaskRow
	{
		QWidget *row;
		QLabel *name, *strip;
		bool mixed{};
		QSlider *weight;
		QLabel *percent;
	};
	std::array<MaskRow,RoadSurface::MaskCount> mask_rows_{};
};
}

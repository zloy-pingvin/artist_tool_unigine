#pragma once

#include <UnigineMathLib.h>
#include <QJsonObject>
#include <QMap>
#include <QPointF>
#include <QSet>
#include <QVector>
#include <array>
#include <utility>

namespace ArtistTool
{
// A finite sentinel also works in builds with fast floating-point optimizations.
inline constexpr double NO_GROUND = -1.e300;
inline bool hasGround(double height) { return height > NO_GROUND * 0.5; }

enum class TerrainMode { Off, Auto, Full };

struct RoadSurface
{
	// X is a fraction of half the road width, Y is a height in centimetres.
	struct Knot
	{
		QPointF pos;
		bool corner;
		QMap<int,int> masks; // Detail value in percent. Only IDs used by the road are written.
		Knot(double x, double cm, bool sharp = false) : pos(x,cm), corner(sharp) {}
		bool operator==(const Knot &other) const { return pos == other.pos && corner == other.corner && masks == other.masks; }
	};
	using Curve = QVector<Knot>;
	static constexpr int MaxKnots = 65;
	static constexpr double MinGap = .015;
	using MaskSamples = QMap<int,QVector<int>>; // Nonzero channels, one percentage per height sample.
	static Curve capture(const QVector<double> &heights, double half_width, const Curve &previous, const MaskSamples *masks = nullptr);
	static Knot interpolatedKnot(const Curve &curve, double x, double cm);
	using Values = std::array<double,3>;
	bool enabled{};
	std::array<Curve, 3> curves;
	int green{100}, blue{100};
	bool active(int layer) const { return layer == 0 || (layer == 1 ? green : blue) > 0; }
	RoadSurface();
	QJsonObject json() const;
	static RoadSurface read(const QJsonObject &json);
	static std::pair<QPointF,QPointF> handles(const Curve &curve, int span, double half_width);
	static double evaluate(const Curve &curve, double x, double half_width);
	static constexpr int MaskCount = 20;
	static QSet<int> assignedMasks(const Curve &curve);
	static double maskAt(const Curve &curve, int channel, double x);
	struct Mask
	{
		quint8 value{}, opacity{};
	};
	Values blendWeights(const Unigine::Math::vec4 &mask) const;
};

struct RoadSmoothing
{
	double distance{20.0}; // Full length of the smoothing window, metres.
	double sensitivity{50.0};
	double strength{100.0};
	double offset{1.0}; // Horizontal distance from the road edge to full influence.
	double falloff{3.0}; // Maximum in Auto, fixed width in Full.
	double base_falloff{1.0};

	QJsonObject json() const;
	static RoadSmoothing read(const QJsonObject &json);
	static RoadSmoothing blend(const RoadSmoothing &a, const RoadSmoothing &b, double t);
};

struct TerrainRow
{
	int span;
	double blend;
	double contact;
	RoadSmoothing smoothing;
	double right_x{}, right_y{};
	double amount{}, center_height{};
	double left_falloff{}, right_falloff{};
	double along{};
	double falloff(int side) const { return side < 0 ? left_falloff : right_falloff; }
};

// This buffer belongs exclusively to the viewport. No render mesh, node or
// LandscapeLayerMap refers to it. Equal XY spacing keeps slopes meaningful.
struct RoadTerrainPreview
{
	// Each side has two core strips and four strips of fading influence.
	// Keep the true road edge separate: a signed offset can cross it.
	static constexpr int Core = 2;
	static constexpr int Outer = Core + 4;
	static constexpr int RoadEdge = Outer + 1;
	static constexpr int Mid = RoadEdge;
	static constexpr int Across = Mid * 2 + 1;
	bool closed{};
	double step{};
	QVector<int> pending; // Centreline and both road edges first, then the transition strips.
	QVector<TerrainRow> rows;
	QVector<Unigine::Math::Vec3> samples; // XY and bank height relative to centre
	QVector<double> opacity;
	QVector<double> ground;
	QVector<double> target;
	// Optional transverse samples follow the regular smoothing grid.
	static constexpr int BaseSamples = 33;
	static constexpr int MaxSamples = BaseSamples + 3*(RoadSurface::MaxKnots-2);
	QVector<double> surfaceX; // Normalized columns shared by the preview and LMap.
	int surfaceCount() const { return int(surfaceX.size()); }
	QVector<double> relief;
	QMap<int,QVector<RoadSurface::Mask>> masks;
	int surfaceStart(int row) const { return int(rows.size()) * Across + row * surfaceCount(); }
	void layoutSurface(const RoadSurface *profile);
	static int interval(const QVector<double> &columns, double x, double &fraction);
	double displacement(int row, double x) const;
	double max_cut{}, max_fill{};
	int valid_rows{};

	void prepare(const QVector<Unigine::Math::Vec3> &curve, const QVector<int> &point_indices,
		const QVector<double> &left, const QVector<double> &right, const QVector<double> &roll,
		const QVector<bool> &off_ground, bool loop);
	void configure(const QVector<RoadSmoothing> &points, TerrainMode mode);
	void finish();
	double halfWidth(int mid, int side) const;
	int nearest(const Unigine::Math::Vec3 &position, int span) const;
	double project(int section, const Unigine::Math::Vec3 &position, double ground_height) const;
	void draw() const;

private:
	void limit_inner_falloff();
	void layout_shoulders();
};
}

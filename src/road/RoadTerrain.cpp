#include "RoadTerrain.h"
#include <UnigineVisualizer.h>
#include <QJsonArray>

#include <algorithm>
#include <cmath>

namespace ArtistTool
{
using namespace Unigine;
namespace
{
constexpr double PI_VALUE = 3.141592653589793;
constexpr int MAX_ROWS = 8192;
constexpr double SPACING = 0.5;
// Includes the hard edge when the artist sets Falloff to zero.
double shoulderOpacity(double distance, double full, double fade)
{
	if (distance <= full) return 1.;
	if (fade <= 0.) return 0.;
	return 1. - Math::smoothstep(full, full + fade, distance);
}

// A level stretch of centreline between two breaks can still have steep
// shoulders. Fill short dips only up to the weaker of the two surrounding
// bends. Always read the original scores so a fill cannot propagate.
double bridgeBends(const QVector<double> &bends, int i, int span, bool closed)
{
	const int n = int(bends.size());
	int left = i, right = i;
	double best = bends[i];
	// Only advancing the lower end can increase the minimum. The span is
	// the total separation of the two ends, not a radius on each side.
	for (int k = 0; k < span; ++k)
	{
		if (bends[left] <= bends[right])
		{
			if (!closed && left == 0) break;
			left = left ? left - 1 : n - 1;
		} else
		{
			if (!closed && right + 1 == n) break;
			right = right + 1 == n ? 0 : right + 1;
		}
		const double floor = std::min(bends[left], bends[right]);
		if (floor < 0) break; // Gap in terrain, On Curve or zero strength.
		best = std::max(best, floor);
	}
	return best;
}
}

RoadSurface::RoadSurface()
{
	for (auto &curve : curves)
		curve = {{-1,0},{-.65,0},{-.4,-5},{-.18,0},{0,1},{.18,0},{.4,-5},{.65,0},{1,0}};
	curves[1][2].pos.setY(-10);
	curves[1][6].pos.setY(-10);
	curves[2][2].pos.setY(-15);
	curves[2][6].pos.setY(-15);
}

QJsonObject RoadSurface::json() const
{
	QJsonArray layers;
	for (const auto &curve : curves)
	{
		QJsonArray knots;
		for (const auto &p : curve)
		{
			QJsonArray pair{p.pos.x(),p.pos.y()};
			if (p.corner || !p.masks.isEmpty()) pair.append(p.corner);
			if (!p.masks.isEmpty())
			{
				QJsonObject masks;
				for (auto it=p.masks.cbegin(); it!=p.masks.cend(); ++it)
					masks.insert(QString::number(it.key()),it.value());
				pair.append(masks);
			}
			knots.append(pair);
		}
		layers.append(knots);
	}
	return {{"enabled",enabled},{"curves",layers},{"green",green},{"blue",blue}};
}

RoadSurface RoadSurface::read(const QJsonObject &json)
{
	RoadSurface result;
	const auto layers = json.value("curves").toArray();
	if (layers.size() != 3) return {};
	for (int i = 0; i < 3; ++i)
	{
		const auto knots = layers[i].toArray();
		if (knots.size() < 2 || knots.size() > MaxKnots) return {};
		auto &curve = result.curves[i];
		curve.clear();
		for (const auto &k : knots)
		{
			const auto xy = k.toArray();
			if (xy.size()<2 || xy.size()>4 || !xy[0].isDouble() || !xy[1].isDouble()
				|| (xy.size()>2 && !xy[2].isBool())) return {};
			const double x = xy[0].toDouble(), y = xy[1].toDouble();
			if (!(x >= -1 && x <= 1 && y >= -100 && y <= 100)
				|| (!curve.isEmpty() && x <= curve.last().pos.x())) return {};
			curve.append({x,y,xy.size() >= 3 && xy[2].toBool()});
			if (xy.size()==4)
			{
				if (!xy[3].isObject()) return {};
				const auto masks = xy[3].toObject();
				for (auto it=masks.begin(); it!=masks.end(); ++it)
				{
					bool ok = false;
					const int id=it.key().toInt(&ok), weight=it.value().toInt(-1);
					if (!ok || id<0 || id>=MaskCount || weight<0 || weight>100) return {};
					curve.last().masks.insert(id,weight);
				}
			}
		}
		if (curve.first().pos.x() != -1 || curve.last().pos.x() != 1
			|| curve.first().pos.y() != 0 || curve.last().pos.y() != 0) return {};
	}
	result.enabled = json.value("enabled").toBool();
	result.green = std::clamp(json.value("green").toInt(),0,100);
	result.blue = std::clamp(json.value("blue").toInt(),0,100);
	return result;
}

std::pair<QPointF,QPointF> RoadSurface::handles(const Curve &curve, int span, double half_width)
{
	const QPointF delta = curve[span+1].pos-curve[span].pos;
	const double scale = half_width*100.; // Convert the normalized X to centimetres.
	const double reach = std::hypot(delta.x()*scale,delta.y())/3.;
	const auto tangent = [&](int i) -> QPointF {
		if (curve[i].corner) return delta/3.;
		double slope = 0.;
		if (i > 0 && i+1 < curve.size())
		{
			// A shared monotone tangent through unevenly spaced samples.
			// Only extrema, plateaus and the two verges need a horizontal tangent.
			const auto left = curve[i].pos-curve[i-1].pos;
			const auto right = curve[i+1].pos-curve[i].pos;
			if (left.y()*right.y() > 0.)
			{
				const double a = 2.*right.x()+left.x(), b = 2.*left.x()+right.x();
				slope = (a+b)/(a*left.x()/left.y()+b*right.x()/right.y());
			}
		}
		// Limit both coordinates together to keep the direction and prevent
		// loops or an overshoot even on a very short, steep span.
		double dx = std::min(reach/std::hypot(scale,slope),delta.x()*.5);
		if (slope != 0.) dx = std::min(dx,.5*std::abs(delta.y()/slope));
		return {dx,dx*slope};
	};
	return {curve[span].pos+tangent(span),curve[span+1].pos-tangent(span+1)};
}

double RoadSurface::evaluate(const Curve &curve, double x, double half_width)
{
	if (x <= -1 || x >= 1) return 0;
	const auto it = std::lower_bound(curve.begin(),curve.end(),x,[](const Knot &p,double t){ return p.pos.x() < t; });
	const auto &a = (it-1)->pos, &b = it->pos;
	if (b.y() == a.y() || x == b.x()) return b.y();
	const auto [p,q] = handles(curve,int(it-curve.begin())-1,half_width);
	const auto u = [&](double value){ return float((value-a.x())/(b.x()-a.x())); };
	const double dy = b.y()-a.y();
	const float times[]{0.f,u(p.x()),u(q.x()),1.f};
	const double values[]{0.,(p.y()-a.y())/dy,(q.y()-a.y())/dy,1.};
	return a.y()+dy*Math::bezier(times,values,u(x));
}

QSet<int> RoadSurface::assignedMasks(const Curve &curve)
{
	// A zero weight still overrides the terrain. Count each mask once per curve.
	QSet<int> ids;
	for (const auto &point : curve)
		for (auto it=point.masks.cbegin(); it!=point.masks.cend(); ++it)
			ids.insert(it.key());
	return ids;
}

double RoadSurface::maskAt(const Curve &curve, int channel, double x)
{
	if (x <= -1) return curve.first().masks.value(channel);
	if (x >= 1) return curve.last().masks.value(channel);
	// Knots added by height-only capture have no paint keys. Keep the
	// original interpolation span instead of splitting its smoothstep.
	auto b = std::lower_bound(curve.begin(),curve.end(),x,[](const Knot &p,double t){ return p.pos.x() < t; });
	auto left = b-1;
	while (left != curve.begin() && !left->masks.contains(channel)) --left;
	while (b+1 != curve.end() && !b->masks.contains(channel)) ++b;
	const auto &a = *left;
	const double f = (x-a.pos.x())/(b->pos.x()-a.pos.x());
	return Math::lerp(double(a.masks.value(channel)),double(b->masks.value(channel)),
		a.corner && b->corner ? f : Math::smoothstep(f));
}

RoadSurface::Knot RoadSurface::interpolatedKnot(const Curve &curve, double x, double cm)
{
	Knot knot(x,cm);
	for (int id : assignedMasks(curve)) knot.masks.insert(id,qRound(maskAt(curve,id,x)));
	return knot;
}

RoadSurface::Curve RoadSurface::capture(const QVector<double> &heights, double half_width, const Curve &previous,
	const MaskSamples *masks)
{
	const int last = int(heights.size())-1;
	if (last < 2) return {};
	// Remove the cross slope. Both graph edges are fixed at zero.
	QVector<double> cm(heights.size());
	for (int i=0; i<=last; ++i)
	{
		if (!hasGround(heights[i])) return {};
		const double z = (heights[i]-Math::lerp(heights.first(),heights.last(),double(i)/last))*100.;
		if (!(std::abs(z) <= 100.)) return {};
		cm[i] = std::round(z*10.)*.1;
	}
	const auto sample = [&](int i) {
		const double x = 2.*i/last-1.;
		if (!masks) return Knot(x,cm[i]);
		Knot knot(x,cm[i]);
		for (auto it=masks->cbegin(); it!=masks->cend(); ++it)
			knot.masks.insert(it.key(),it.value()[i]);
		return knot;
	};
	Curve result{sample(0),sample(last)};
	if (masks)
	{
		// A narrow painted strip can have no corresponding height change.
		// Keep at least one peak per channel before distributing the rest of the knots.
		for (const auto &weights : *masks)
		{
			const int peak = int(std::max_element(weights.begin(),weights.end())-weights.begin());
			const auto knot = sample(peak);
			const auto at = std::lower_bound(result.cbegin(),result.cend(),knot.pos.x(),
				[](const Knot &p,double x){ return p.pos.x()<x; });
			if (at->pos.x()!=knot.pos.x()) result.insert(int(at-result.cbegin()),knot);
		}
	}
	// In height-only mode even zero weights between painted knots define the mask's shape.
	else if (std::any_of(previous.begin(),previous.end(),[](const Knot &k){ return !k.masks.isEmpty(); }))
	{
		result = previous;
		for (auto &k : result)
		{
			const double t = (k.pos.x()+1.)*.5*last;
			const int i = std::min(int(t),last-1);
			k.pos.setY(Math::lerp(cm[i],cm[i+1],t-i));
		}
	}
	// Fit both interpolants, targeting 3 mm vertically and 3 percentage points of mask weight.
	while (result.size() < MaxKnots)
	{
		double worst = 1.;
		int best = -1, insert = 1, span = 1;
		for (int i=1; i<last; ++i)
		{
			const double x = 2.*i/last-1.;
			while (result[span].pos.x()<x) ++span;
			if (x-result[span-1].pos.x()<MinGap || result[span].pos.x()-x<MinGap) continue;
			double error = std::abs(evaluate(result,x,half_width)-cm[i])/.3;
			if (masks)
				for (auto it=masks->cbegin(); it!=masks->cend(); ++it)
				{
					const int weight = it.value()[i];
					const double diff = std::abs(maskAt(result,it.key(),x)-weight);
					error = std::max(error,diff/(weight == 0 ? .49 : 3.));
				}
			if (error > worst) { worst = error; best = i; insert = span; }
		}
		if (best < 0) break;
		result.insert(insert,sample(best));
	}
	if (result.size()==2) result.insert(1,sample(last/2));
	return result;
}

RoadSurface::Values RoadSurface::blendWeights(const Math::vec4 &mask) const
{
	// G over Base, then B over both. The same weights drive relief and all materials.
	const double g = std::clamp(double(mask.y)*green/100.,0.,1.);
	const double b = std::clamp(double(mask.z)*blue/100.,0.,1.);
	return {(1.-g)*(1.-b),g*(1.-b),b};
}

QJsonObject RoadSmoothing::json() const
{
	return {{"distance", distance}, {"sensitivity", sensitivity}, {"strength", strength},
		{"offset", offset}, {"falloff", falloff}, {"base_falloff", base_falloff}};
}

RoadSmoothing RoadSmoothing::read(const QJsonObject &json)
{
	RoadSmoothing v;
	v.distance = std::clamp(json.value("distance").toDouble(v.distance), 2.0, 100.0);
	v.sensitivity = std::clamp(json.value("sensitivity").toDouble(v.sensitivity), 0.0, 100.0);
	v.strength = std::clamp(json.value("strength").toDouble(v.strength), 0.0, 100.0);
	v.offset = std::clamp(json.value("offset").toDouble(v.offset), -100.0, 100.0);
	v.falloff = std::clamp(json.value("falloff").toDouble(v.falloff), 0.0, 100.0);
	v.base_falloff = std::clamp(json.value("base_falloff").toDouble(v.base_falloff), 0.0, v.falloff);
	return v;
}

RoadSmoothing RoadSmoothing::blend(const RoadSmoothing &a, const RoadSmoothing &b, double t)
{
	return {Math::lerp(a.distance, b.distance, t), Math::lerp(a.sensitivity, b.sensitivity, t), Math::lerp(a.strength, b.strength, t),
		Math::lerp(a.offset, b.offset, t), Math::lerp(a.falloff, b.falloff, t), Math::lerp(a.base_falloff, b.base_falloff, t)};
}

void RoadTerrainPreview::prepare(const QVector<Math::Vec3> &curve, const QVector<int> &point_indices,
	const QVector<double> &left, const QVector<double> &right, const QVector<double> &roll,
	const QVector<bool> &off_ground, bool loop)
{
	*this = {};
	if (curve.size() < 2 || point_indices.size() < 2 || left.size() < 2) return;
	QVector<double> distance(curve.size());
	for (int i = 1; i < curve.size(); ++i)
	{
		const auto delta = curve[i] - curve[i - 1];
		distance[i] = distance[i - 1] + std::hypot(double(delta.x), double(delta.y));
	}
	const double length = distance.last();
	if (length < 0.01) return;
	closed = loop;
	const int intervals = int(std::clamp(std::ceil(length / SPACING), 3.0, double(MAX_ROWS - 1)));
	const int count = intervals + (closed ? 0 : 1);
	step = length / intervals;
	rows.reserve(count);
	samples.resize(count * Across);
	ground.fill(NO_GROUND, samples.size());
	pending.reserve(3 * count);
	int k = 0, span = 0;
	for (int i = 0; i < count; ++i)
	{
		const double s = i * step;
		while (k + 2 < curve.size() && distance[k + 1] <= s) ++k;
		while (span + 2 < point_indices.size() && point_indices[span + 1] <= k) ++span;
		const double t = std::clamp((s - distance[k]) / std::max(1e-9, distance[k + 1] - distance[k]), 0.0, 1.0);
		const double start = distance[point_indices[span]];
		const double u = Math::smoothstep(0., std::max(1e-9, distance[point_indices[span + 1]] - start), s - start);
		const int next = (span + 1) % int(left.size());
		const double contact = Math::lerp(off_ground[span] ? 0.0 : 1.0, off_ground[next] ? 0.0 : 1.0, u);
		rows.append({span, u, contact, {}});
		rows.last().along = std::clamp((s-start)/std::max(1e-9,distance[point_indices[span+1]]-start),0.,1.);
		pending.append(i * Across + Mid);
		samples[i * Across + Mid] = curve[k] + (curve[k + 1] - curve[k]) * Math::Scalar(t);
	}

	// Bank about the offset centreline. The render mesh's lift and decal
	// projection depth do not belong in a proposed terrain height.
	for (int i = 0; i < count; ++i)
	{
		const int prev = i ? i - 1 : (closed ? count - 1 : 0);
		const int next = i + 1 < count ? i + 1 : (closed ? 0 : i);
		const auto d = samples[next * Across + Mid] - samples[prev * Across + Mid];
		const double scale = std::hypot(double(d.x), double(d.y));
		const int a = rows[i].span, b = (a + 1) % int(left.size());
		const double t = rows[i].blend;
		const double angle = Math::lerp(roll[a], roll[b], t) * PI_VALUE / 180.0;
		auto &row = rows[i];
		row.right_x = scale > 1.e-9 ? d.y / scale : 1.0;
		row.right_y = scale > 1.e-9 ? -d.x / scale : 0.0;
		auto &center = samples[i * Across + Mid];
		center.z = 0;
		for (int side : {-1, 1})
		{
			const auto &width = side < 0 ? left : right;
			const double offset = side * Math::lerp(width[a], width[b], t);
			const double horizontal = std::cos(angle) * offset;
			const int edge = i * Across + Mid + side * RoadEdge;
			pending.append(edge);
			samples[edge] = Math::Vec3(center.x + row.right_x * horizontal,
				center.y + row.right_y * horizontal, -std::sin(angle) * offset);
		}
	}
}

double RoadTerrainPreview::halfWidth(int mid, int side) const
{
	const auto &center = samples[mid], &edge = samples[mid + side * RoadEdge];
	return std::hypot(double(edge.x - center.x), double(edge.y - center.y));
}

// A sustained steep grade scores zero. Compare uphill/downhill angles over
// two metres on each side so single noisy height texels do not dominate.
void RoadTerrainPreview::configure(const QVector<RoadSmoothing> &points, TerrainMode mode)
{
	valid_rows = 0;
	target.clear();
	const int n = int(rows.size());
	if (n < 3) return;
	if (mode == TerrainMode::Off)
	{
		// Profile only: displace the measured ground inside the road edges.
		// The same rows may have held a wider or narrower smoothing pass.
		for (int i = 0; i < n; ++i)
		{
			auto &row = rows[i];
			row.smoothing.offset = 0.;
			row.left_falloff = row.right_falloff = 0.;
			row.amount = 0.;
			row.center_height = ground[i * Across + Mid];
			if (hasGround(row.center_height)) ++valid_rows;
		}
		layout_shoulders();
		return;
	}
	if (points.isEmpty()) return;
	const auto index = [&](int i) { return (i + n) % n; };
	const auto z = [&](int i) { return ground[index(i) * Across + Mid]; };
	QVector<double> turns(n);
	const int probe = std::clamp(int(std::round(2.0 / std::max(step, 0.01))), 1, (n - 1) / 2);
	for (int i = 0; i < n; ++i)
	{
		if (!hasGround(z(i))) continue;
		++valid_rows;
		int r = 0;
		while (r < probe && (closed || (i > r && i + r + 1 < n))
			&& hasGround(z(i - r - 1)) && hasGround(z(i + r + 1))) ++r;
		if (r == 0) continue;
		const double before = std::atan2(z(i) - z(i - r), step * r);
		const double after = std::atan2(z(i + r) - z(i), step * r);
		turns[i] = std::abs(after - before) * 180.0 / PI_VALUE;
	}

	QVector<double> bends(n, -1.0);
	for (int i = 0; i < n; ++i)
	{
		auto &row = rows[i];
		row.smoothing = RoadSmoothing::blend(points[row.span], points[(row.span + 1) % points.size()], row.blend);
		const auto &p = row.smoothing;
		row.amount = 0;
		if (!hasGround(z(i)) || row.contact <= 0 || p.strength <= 0) continue;
		// Symmetric raised-cosine window. Extend by reflection around the
		// endpoint height to preserve the end height and any constant slope.
		const double radius = std::min(p.distance * 0.5 / step, closed ? n * 0.5 : double(n - 1));
		const auto sample = [&](int k) {
			if (closed || (k >= 0 && k < n)) return z(k);
			const int end = k < 0 ? 0 : n - 1;
			const double other = z(2 * end - k);
			return hasGround(other) && hasGround(z(end)) ? 2 * z(end) - other : NO_GROUND;
		};
		double sum = 0, weights = 1, bend = turns[i];
		for (int r = 1; r < radius; ++r)
		{
			const double a = sample(i - r), b = sample(i + r);
			if (!hasGround(a) || !hasGround(b)) break;
			const double u = r / radius;
			const double w = 0.5 + 0.5 * std::cos(PI_VALUE * u);
			sum += w * (a + b - 2 * z(i));
			weights += 2 * w;
			// Spread a detected break along its transition, without wrapping
			// past an open end or transferring across a hole.
			const double influence = 1 - Math::smoothstep(0.45, 1., u);
			if (closed || i >= r) bend = std::max(bend, turns[index(i - r)] * influence);
			if (closed || i + r < n) bend = std::max(bend, turns[index(i + r)] * influence);
		}
		// A level centreline can run right through a bank. Compare both
		// measured verges with the intended cross slope, including roll.
		if (mode == TerrainMode::Auto)
		{
			const int mid = i * Across + Mid;
			for (int side : {-1, 1})
			{
				const int k = mid + side * RoadEdge;
				if (!hasGround(ground[k])) continue;
				const auto &edge = samples[k];
				const double width = halfWidth(mid, side);
				const double rise = std::abs(ground[k] - z(i) - edge.z) - 0.08;
				if (rise > 0 && width > 1.e-6)
					bend = std::max(bend, std::atan2(rise, std::max(1.,width)) * 180.0 / PI_VALUE);
			}
		}
		bends[i] = bend;
		row.center_height = z(i) + sum / weights;
	}

	// Feather the automatic response along the road before computing either
	// height or width. Preserve peaks and apply local strength/contact last.
	QVector<double> gain(n, -1.);
	for (int i = 0; i < n; ++i)
	{
		if (bends[i] < 0) continue;
		const auto &p = rows[i].smoothing;
		if (mode == TerrainMode::Auto)
		{
			const int span = std::min(int(std::min(5.0, p.distance * 0.5) / step), closed ? n / 2 : n - 1);
			const double bend = bridgeBends(bends, i, span, closed);
			const double threshold = Math::lerp(12.0, 1.0, p.sensitivity / 100.0);
			gain[i] = Math::smoothstep(0.5 * threshold, 1.5 * threshold, bend);
		} else gain[i] = 1.;
	}
	for (int i = 0; i < n; ++i)
	{
		auto &row = rows[i];
		const auto &p = row.smoothing;
		double response = gain[i];
		if (mode == TerrainMode::Auto && response >= 0 && response < 1)
		{
			const double radius = std::clamp(p.distance * 0.5, 2., 6.);
			for (int dir : {-1, 1})
				for (int r = 1; r * step < radius && r < n; ++r)
				{
					const int j = i + dir * r;
					if (!closed && (j < 0 || j >= n)) break;
					const double neighbour = gain[index(j)];
					if (neighbour < 0) break;
					response = std::max(response, neighbour * (1. - Math::smoothstep(r * step / radius)));
				}
		}
		row.amount = row.contact * std::max(0.,response) * p.strength / 100;
		row.left_falloff = row.right_falloff = mode == TerrainMode::Auto
			? Math::lerp(p.base_falloff, p.falloff, row.amount) : p.falloff;
	}
	limit_inner_falloff();
	layout_shoulders();
}

void RoadTerrainPreview::limit_inner_falloff()
{
	// An inner offset folds as soon as two successive cross sections
	// reach their intersection. Ease into the available space on that side
	// only. The opposite verge and the full-weight road remain unchanged.
	const int n = int(rows.size());
	QVector<double> widths;
	widths.reserve(n);
	double widest = 0;
	for (const auto &row : rows)
	{
		widths.append(row.right_falloff);
		widest = std::max(widest, row.right_falloff);
	}
	const auto limit = [&](int i, double reach) {
		const int side = reach < 0 ? -1 : 1;
		const int mid = i * Across + Mid;
		const double width = halfWidth(mid, side);
		const double core = std::max(0., width + rows[i].smoothing.offset);
		const double available = std::max(0., std::abs(reach) - core - 0.10);
		if (available >= widest) return;
		const double taper = std::clamp(width, 2., 6.);
		const int span = std::min(int(taper / step), closed ? (n - 1) / 2 : n - 1);
		for (int k = -span; k <= span; ++k)
		{
			if (!closed && (i+k < 0 || i+k >= n)) continue;
			const int j = (i+k+n) % n;
			auto &row = rows[j];
			const double requested = widths[j];
			double &fade = side < 0 ? row.left_falloff : row.right_falloff;
			if (requested > available)
				fade = std::min(fade, Math::lerp(available, requested, Math::smoothstep(0., taper, std::abs(k)*step)));
		}
	};
	for (int i = 0; i < (closed ? n : n-1); ++i)
	{
		const int j = (i+1) % n;
		const auto &a = rows[i], &b = rows[j];
		const double cross = a.right_x*b.right_y - a.right_y*b.right_x;
		if (std::abs(cross) < 1.e-9) continue;
		const auto &p = samples[i*Across+Mid], &q = samples[j*Across+Mid];
		const double dx = q.x-p.x, dy = q.y-p.y;
		limit(i, (dx*b.right_y - dy*b.right_x) / cross);
		limit(j, (dx*a.right_y - dy*a.right_x) / cross);
	}
}

// Re-sample only when the lateral footprint changes. Filter-only edits reuse
// the measured ground. Each strip samples the actual landscape at its own XY.
void RoadTerrainPreview::layout_shoulders()
{
	const bool first = opacity.isEmpty();
	if (first) opacity.fill(1.0, samples.size());
	for (int i = 0; i < rows.size(); ++i)
	{
		const auto &row = rows[i];
		const auto &p = row.smoothing;
		const int mid = i * Across + Mid;
		const auto &center = samples[mid];
		for (int side : {-1, 1})
		{
			const int edge_index = mid + side * RoadEdge;
			const double fade = row.falloff(side);
			const auto &edge = samples[edge_index];
			const double width = halfWidth(mid, side);
			const double full = std::max(0.0, width + p.offset);
			opacity[edge_index] = shoulderOpacity(width, full, fade);
			for (int j = 1; j <= Outer; ++j)
			{
				const int k = mid + j * side;
				if (fade == 0. && p.offset == 0. && j >= Core)
				{
					samples[k] = edge;
					ground[k] = ground[edge_index];
					opacity[k] = 1.;
					continue;
				}
				const double distance = j <= Core ? full * j / Core
					: full + fade * (j - Core) / (Outer - Core);
				// Continue the shoulder at edge height rather than extrapolating
				// a steep bank indefinitely. Inset samples follow the road roll.
				const double bank = edge.z * std::min(1.0, distance / std::max(width, 1.e-9));
				const Math::Vec3 position(center.x + side * row.right_x * distance,
					center.y + side * row.right_y * distance, bank);
				if (first || samples[k].x != position.x || samples[k].y != position.y)
					pending.append(k);
				samples[k] = position;
				opacity[k] = shoulderOpacity(distance, full, fade);
			}
		}
	}
}

void RoadTerrainPreview::layoutSurface(const RoadSurface *profile)
{
	masks.clear();
	if (!profile) { relief.clear(); return; }
	// Keep every active knot, including narrow grooves between grid lines.
	QVector<double> columns;
	columns.reserve(MaxSamples);
	for (int j=0; j<BaseSamples; ++j) columns.append(2.*j/(BaseSamples-1)-1.);
	for (int k=0; k<3; ++k)
		if (profile->active(k))
			for (const auto &point : profile->curves[k]) columns.append(point.pos.x());
	std::sort(columns.begin(),columns.end());
	columns.erase(std::unique(columns.begin(),columns.end()),columns.end());
	const int count = int(columns.size());
	relief.resize(rows.size()*count);
	if (columns == surfaceX) return;

	// Moving a knot horizontally only invalidates that column of heights.
	const int start = surfaceStart(0);
	const int old_count = surfaceCount();
	QVector<int> reuse(count,-1);
	for (int j=0; j<count; ++j) reuse[j] = int(surfaceX.indexOf(columns[j]));
	const auto old = old_count ? ground.mid(start) : QVector<double>{};
	surfaceX = std::move(columns);
	samples.resize(start+relief.size());
	ground.resize(samples.size());
	for (int i = 0; i < rows.size(); ++i)
	{
		const int mid = i*Across+Mid;
		const auto &center = samples[mid];
		for (int j = 0; j < count; ++j)
		{
			const int k = surfaceStart(i)+j;
			const double x = surfaceX[j];
			const int edge = mid+(x < 0 ? -RoadEdge : RoadEdge);
			samples[k] = center+(samples[edge]-center)*Math::Scalar(std::abs(x));
			if (x == 0 || std::abs(x) == 1) ground[k] = ground[x == 0 ? mid : edge];
			else if (reuse[j] >= 0) ground[k] = old[i*old_count+reuse[j]];
			// With no offset the two half-width samples are already queued
			// by layout_shoulders(). Copy them once the batch has completed.
			else if (std::abs(x)==.5 && rows[i].smoothing.offset==0.) continue;
			else pending.append(k);
		}
	}
}

int RoadTerrainPreview::interval(const QVector<double> &columns, double x, double &fraction)
{
	const int j = std::clamp(int(std::upper_bound(columns.cbegin(),columns.cend(),x)-columns.cbegin())-1,0,int(columns.size())-2);
	fraction = (x-columns[j])/(columns[j+1]-columns[j]);
	return j;
}

double RoadTerrainPreview::displacement(int row, double x) const
{
	if (relief.isEmpty() || std::abs(x) >= 1.) return 0.;
	double t;
	const int k = row*surfaceCount()+interval(surfaceX,x,t);
	return Math::lerp(relief[k],relief[k+1],t);
}

void RoadTerrainPreview::finish()
{
	max_cut = max_fill = 0;
	if (!relief.isEmpty())
	{
		const int left = int(surfaceX.indexOf(-.5)), right = int(surfaceX.indexOf(.5));
		for (int i=0; i<rows.size(); ++i)
		{
			if (rows[i].smoothing.offset!=0.) continue;
			const int mid = i*Across+Mid;
			ground[surfaceStart(i)+left] = ground[mid-1];
			ground[surfaceStart(i)+right] = ground[mid+1];
		}
	}
	target = ground;
	for (int i = 0; i < rows.size(); ++i)
	{
		const auto &row = rows[i];
		if ((row.amount <= 0 && relief.isEmpty()) || !hasGround(ground[i*Across+Mid])) continue;
		for (int j = 0; j < Across + (relief.isEmpty() ? 0 : surfaceCount()); ++j)
		{
			const int k = j < Across ? i*Across+j : surfaceStart(i)+j-Across;
			if (!hasGround(ground[k])) continue;
			const double delta = relief.isEmpty()
				? (row.center_height + samples[k].z - ground[k]) * row.amount * opacity[k]
				: project(i,samples[k],ground[k])-ground[k];
			target[k] = ground[k] + delta;
			max_cut = std::max(max_cut, -delta);
			max_fill = std::max(max_fill, delta);
		}
	}
}

// Locate a decal station on its own span, including the end at a closed seam.
int RoadTerrainPreview::nearest(const Math::Vec3 &position, int span) const
{
	int best = -1;
	double distance = 1.e300;
	auto it = std::lower_bound(rows.begin(),rows.end(),span,[](const TerrainRow &r,int s) { return r.span < s; });
	for (int i = std::max(0,int(it-rows.begin())-1); i < rows.size(); ++i)
	{
		const auto &p = samples[i*Across+Mid];
		const double d = std::hypot(double(p.x-position.x),double(p.y-position.y));
		if (d < distance) { best = i; distance = d; }
		if (rows[i].span > span) break;
	}
	return best;
}

double RoadTerrainPreview::project(int section, const Math::Vec3 &position, double ground_height) const
{
	const auto &row = rows[section];
	if (row.amount <= 0 && relief.isEmpty()) return ground_height;
	const int mid = section*Across+Mid;
	const auto &center = samples[mid];
	const double x = (position.x-center.x)*row.right_x+(position.y-center.y)*row.right_y;
	const int side = x < 0 ? -1 : 1;
	const double width = halfWidth(mid, side);
	const double full = std::max(0.,width+row.smoothing.offset);
	const double fade = shoulderOpacity(std::abs(x), full, row.falloff(side));
	const double bank = samples[mid+side*RoadEdge].z * std::min(1.,std::abs(x)/std::max(width,1.e-9));
	return Math::lerp(ground_height, row.center_height + bank, row.amount * fade)
		+ displacement(section,x/std::max(width,1.e-9))*fade;
}

void RoadTerrainPreview::draw() const
{
	if (target.isEmpty() || !valid_rows) return;
	const Math::vec4 original(1.0f, 1.0f, 1.0f, 0.95f);
	const Math::vec4 edge(0.1f, 0.82f, 1.0f, 1.0f);
	const Math::vec4 grid(0.2f, 0.72f, 1.0f, 0.54f);
	const Math::vec4 full(0.06f, 1.0f, 0.72f, 1.0f);
	const Math::vec4 outer(0.79f, 0.42f, 1.0f, 1.0f);
	const Math::vec4 transition(0.57f, 0.53f, 1.0f, 0.52f);
	const Math::vec4 cut(1.0f, 0.41f, 0.04f, 0.95f);
	const Math::vec4 fill(0.22f, 1.0f, 0.32f, 0.95f);
	const auto at = [&](int k, double z) {
		return Math::Vec3(samples[k].x, samples[k].y, Math::Scalar(z));
	};
	const auto line = [](const Math::Vec3 &a, const Math::Vec3 &b, const Math::vec4 &color) {
		Visualizer::renderLine3D(a, b, color, 0.0f, false);
	};
	// Keep the full measurement density for the filter. Limit the number
	// of debug primitives on long roads, and never connect across a hole.
	const int n = int(rows.size());
	const int end = closed ? n : n - 1;
	const int stride = std::max(1, (end + 599) / 600);
	int previous = -1;
	bool gap[Across] = {};
	for (int i = 0; i <= end; ++i)
	{
		const int row = (i % n) * Across;
		const auto &section = rows[i % n];
		// A hole in the verge must not hide the rest of the road.
		for (int j = 0; j < Across; ++j)
			gap[j] |= !hasGround(ground[row + j]) || !hasGround(ground[row + Mid]);
		if (i % stride && i != end) continue;

		const bool cross_section = previous < 0 || i == end || (i / stride) % 4 == 0;
		const auto pos = [&](int k) { return at(k, target[k]); };
		if (!relief.isEmpty() && cross_section && hasGround(ground[row+Mid]))
		{
			const int first = surfaceStart(i%n);
			for (int k = first+1; k < first+surfaceCount(); ++k)
				if (hasGround(ground[k-1]) && hasGround(ground[k]))
					line(pos(k-1),pos(k),edge);
		}
		for (int j = 0; j < Across; ++j)
		{
			const int band = std::abs(j - Mid);
			const int current = row + j;
			if (!hasGround(ground[current]) || !hasGround(ground[row + Mid])) continue;
			const bool is_edge = band == RoadEdge;
			const bool fading = band > Core && !is_edge;
			const int inward = j < Mid ? 1 : -1;
			const int prev = previous + j;
			const bool connected = previous >= 0 && !gap[j];
			if (connected)
			{
				const auto &last = rows[previous / Across];
				const bool duplicate = (fading && section.falloff(-inward) == 0 && last.falloff(-inward) == 0)
					|| (is_edge && section.smoothing.offset == 0 && last.smoothing.offset == 0);
				if (!duplicate)
				{
					const auto &color = (is_edge || band == 0) ? edge : band == Core ? full
						: band == Outer ? outer : fading ? transition : grid;
					line(pos(prev), pos(current), color);
				}
				if (band == 0 && ((i / stride) & 1))
					line(at(prev, ground[prev]), at(current, ground[current]), original);
			}
			// RoadEdge is an independent reference, not another strip beyond
			// the falloff. It can sit on either side of the full-weight line.
			if (is_edge || (fading && section.falloff(-inward) == 0)) continue;
			if (band > 0 && hasGround(ground[current + inward]))
			{
				if (cross_section && (relief.isEmpty() || fading))
					line(pos(current + inward), pos(current), fading ? transition : grid);
				if (connected && !gap[j + inward])
				{
					const auto change = [&](int k) { return target[k] - ground[k]; };
					const double delta = (change(prev) + change(prev + inward)
						+ change(current) + change(current + inward)) * 0.25;
					if (std::abs(delta) > 0.02)
						line(pos(prev + inward), pos(current), delta > 0 ? fill : cut);
				}
			}
			if (cross_section && (band == Core || band == 0))
			{
				const double delta = target[current] - ground[current];
				if (std::abs(delta) > 0.02)
					line(at(current, ground[current]), pos(current), delta > 0 ? fill : cut);
			}
		}
		previous = row;
		for (int j = 0; j < Across; ++j)
			gap[j] = !hasGround(ground[row + j]) || !hasGround(ground[row + Mid]);
	}
}
} // namespace ArtistTool

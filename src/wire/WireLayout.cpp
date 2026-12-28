#include "WireBuilder.h"

#include <algorithm>
#include <array>
#include <cmath>

using namespace Unigine;

namespace ArtistTool
{

// Plan the entire curve before moving any existing poles. A false result
// leaves the current layout in the world untouched.
bool WireBuilder::layout_poles(const CurvePoints &points, QVector<PoleSlot> &places) const
{
	const int count = points.count();
	if (count > MAX_POLES) return false;
	places.reserve(count);

	// A pole at every point; with a spacing, also between the points, as many as fit the
	// span best, evenly along it.
	QVector<bool> corners;
	for (int i = 0; i < count; ++i)
	{
		places.append(PoleSlot{points.positions[i], points.direction(i), -1, i, i});
		corners.append(points.corners[i]);
		if (!settings_.pole_every || i >= points.spans())
			continue;

		constexpr int samples = 64;
		std::array<Math::Vec3, samples + 1> along;
		std::array<double, samples + 1> lengths;
		for (int k = 0; k <= samples; ++k)
		{
			along[k] = points.spanPoint(i, double(k) / double(samples));
			lengths[k] = k ? lengths[k-1] + double(Math::length(along[k] - along[k-1])) : 0.;
		}
		const double divisions = std::round(lengths.back() / double(settings_.pole_spacing));
		// Reserve space for every remaining control point, including the end.
		if (!std::isfinite(divisions) || divisions > MAX_POLES - places.size() - (count - i - 1) + 1)
			return false;
		const int parts = qMax(1, int(divisions));
		for (int j = 1; j < parts; ++j)
		{
			const double target = lengths.back() * double(j) / double(parts);
			int k = int(std::upper_bound(lengths.begin(), lengths.end(), target) - lengths.begin()) - 1;
			k = qBound(0, k, samples - 1);
			const double piece = lengths[k + 1] - lengths[k];
			const double t = piece > 1e-12 ? (target - lengths[k]) / piece : 0.0;
			places.append(PoleSlot{along[k] + (along[k + 1] - along[k]) * Math::Scalar(t), unitOrZero(along[k + 1] - along[k]), -1, -1, i});
			corners.append(false);
		}
	}

	// The asset of every pole: the start one first, the end one last (an open line), the
	// corner one at the corner points, the pattern ones in turn everywhere else. A role
	// with no asset of its own takes the pattern.
	const QVector<WirePolePart> &parts = settings_.pole_parts;
	if (parts.isEmpty())
		return true;
	QVector<int> by_role[WIRE_POLE_INSULATOR + 1];
	for (int k = 0; k < parts.size(); ++k)
		by_role[parts[k].role].append(k);
	if (by_role[WIRE_POLE_PATTERN].isEmpty())
	{
		for (int k = 0; k < parts.size() && by_role[WIRE_POLE_PATTERN].isEmpty(); ++k)
		{
			if (parts[k].role != WIRE_POLE_INSULATOR)
				by_role[WIRE_POLE_PATTERN].append(k);
		}
	}
	// Only insulators: they stand at the points of the curve, in turn.
	if (by_role[WIRE_POLE_PATTERN].isEmpty())
		by_role[WIRE_POLE_PATTERN] = by_role[WIRE_POLE_INSULATOR];
	int next_pattern = 0;
	for (int s = 0; s < places.size(); ++s)
	{
		WirePoleRole role = WIRE_POLE_PATTERN;
		if (!points.closed && s == 0 && !by_role[WIRE_POLE_START].isEmpty())
			role = WIRE_POLE_START;
		else if (!points.closed && s == places.size() - 1 && !by_role[WIRE_POLE_END].isEmpty())
			role = WIRE_POLE_END;
		else if (corners[s] && !by_role[WIRE_POLE_CORNER].isEmpty())
			role = WIRE_POLE_CORNER;
		if (role == WIRE_POLE_PATTERN)
			places[s].part = by_role[role][next_pattern++ % by_role[role].size()];
		else
			places[s].part = by_role[role].first();
	}
	return true;
}

} // namespace ArtistTool

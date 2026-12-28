#include "RoadBuilder.h"

#include <algorithm>
#include <cmath>

namespace ArtistTool
{
using namespace Unigine;
namespace
{
Math::Vec3 level(const Math::Vec3 &v)
{
	return Math::Vec3(v.x, v.y, 0.0);
}
}

// A clipped taper must end where the two inset edges meet, even if Step
// Along put the next station much farther away. Only expand the mask copy.
void RoadGrid::insertCutTransitions(double margin)
{
	if (margin >= 0 || isEmpty()) return;
	const auto width = [&](int row) {
		return double(Math::length(level(vertices[index(row, columns)] - vertices[index(row, 0)])));
	};
	const double threshold = -2 * margin;
	QVector<Math::Vec3> expanded;
	int piece = 0;
	double a = width(0);
	for (int i = 1; i < stations; ++i)
	{
		const double b = width(i);
		if ((a > threshold && b < threshold) || (a < threshold && b > threshold))
		{
			if (expanded.isEmpty())
			{
				expanded.reserve(vertices.size() + columns + 1);
				for (int k = 0; k < index(i, 0); ++k) expanded.append(vertices[k]);
			}
			const auto t = Math::Scalar((threshold - a) / (b - a));
			for (int j = 0; j <= columns; ++j)
			{
				const auto &from = vertices[index(i - 1, j)];
				expanded.append(from + (vertices[index(i, j)] - from) * t);
			}
		}
		while (piece < piece_starts.size() && piece_starts[piece] < i) ++piece;
		if (piece < piece_starts.size() && piece_starts[piece] == i)
		{
			if (!expanded.isEmpty()) piece_starts[piece] = int(expanded.size()) / (columns + 1);
			++piece;
		}
		if (!expanded.isEmpty())
			for (int j = 0; j <= columns; ++j) expanded.append(vertices[index(i, j)]);
		a = b;
	}
	if (!expanded.isEmpty())
	{
		vertices.swap(expanded);
		stations = int(vertices.size()) / (columns + 1);
	}
}

RoadGrid RoadGrid::clutterRibbon(double height, bool closed, QVector<int> *source_rows, double margin) const
{
	if (source_rows) source_rows->clear();
	RoadGrid ribbon;
	if (isEmpty()) return ribbon;
	ribbon.columns = 1;
	ribbon.vertices.reserve(2 * stations);
	const auto at = [&](int row, int edge) -> const Math::Vec3 & { return vertices[index(row, edge)]; };

	// Merge at most two segments. Check both edges in 3D so a bend, a
	// change of width or a crest can keep its own cross section.
	const auto can_skip = [&](int row) {
		const double width = Math::length(at(row, columns) - at(row, 0));
		if (width <= 1e-6) return false; // Preserve a gap where the cutout closes.
		// Do not bridge the tip of a taper or overshoot a small inward offset.
		if (margin < 0 && (Math::length(at(row - 1, columns) - at(row - 1, 0)) <= 1e-6
			|| Math::length(at(row + 1, columns) - at(row + 1, 0)) <= 1e-6)) return false;
		const double tolerance = std::min({0.20, width * 0.05, height * 0.25, margin < 0 ? -margin * 0.5 : 0.20});
		for (int edge : {0, columns})
		{
			const auto delta = at(row, edge) - at(row - 1, edge);
			const auto chord = at(row + 1, edge) - at(row - 1, edge);
			const auto along = Math::dot(delta, chord);
			const auto squared = Math::dot(chord, chord);
			if (along <= 0 || along >= squared) return false;
			if (Math::length(delta - chord * (along / squared)) > tolerance) return false;
		}
		return true;
	};
	// A closed grid repeats its first row at the seam. Keep at least
	// three segments even on a very short loop.
	const bool simplify = !closed || stations >= 6;
	for (int i = 0; i < stations; ++i)
	{
		if (simplify && i > 0 && i + 1 < stations && can_skip(i)) ++i;
		if (source_rows) source_rows->append(i);
		ribbon.vertices.append(at(i, 0));
		ribbon.vertices.append(at(i, columns));
		++ribbon.stations;
	}
	return ribbon;
}

bool RoadGrid::applyCutMargin(double margin)
{
	if (isEmpty() || margin == 0) return !isEmpty();
	bool has_width = false;
	QVector<double> offsets(columns + 1);
	for (int i = 0; i < stations; ++i)
	{
		auto *row = vertices.data() + index(i, 0);
		const auto across = level(row[columns] - row[0]);
		const auto direction = unitOrZero(across);
		if (margin > 0)
		{
			const auto extra = direction * Math::Scalar(margin);
			row[0] -= extra;
			row[columns] += extra;
			continue;
		}

		// Trim the whole cross section, including the extra vertex-colour
		// columns. Keep the terrain heights of the remaining interior vertices.
		const double width = Math::length(across);
		const double inset = qMin(-margin, width * 0.5);
		for (int j = 0; j <= columns; ++j)
			offsets[j] = Math::dot(row[j] - row[0], direction);
		const auto sample = [&](double distance) {
			int j = 1;
			while (j < columns && offsets[j] < distance) ++j;
			const double step = offsets[j] - offsets[j - 1];
			const double t = step > 1e-9 ? qBound(0.0, (distance - offsets[j - 1]) / step, 1.0) : 0.0;
			return row[j - 1] + (row[j] - row[j - 1]) * Math::Scalar(t);
		};
		const auto left = sample(inset);
		if (width - 2 * inset <= 1e-6)
		{
			std::fill(row, row + columns + 1, left);
			continue;
		}
		has_width = true;
		const auto right = sample(width - inset);
		for (int j = 0; j <= columns; ++j)
		{
			if (offsets[j] <= inset) row[j] = left;
			else if (offsets[j] >= width - inset) row[j] = right;
		}
	}
	return margin > 0 || has_width;
}

void RoadMarginPreview::build(const RoadGrid &road, const RoadGrid &mask, double margin, bool closed,
	const QVector<int> &ribbon_rows)
{
	outline.clear();
	inner_edges.clear();
	sections.clear();
	hatching.clear();
	if (margin == 0 || road.isEmpty()) return;

	// Use distance along each shoulder, not row numbers: changing Step or
	// inserting more rows in a bend must not bunch up the diagonal lines.
	QVector<double> distance(road.stations);
	QVector<Math::Vec3> outer(road.stations);
	for (int edge : {0, road.columns})
	{
		const auto inner = [&](int row) { return road.vertices[road.index(row, edge)]; };
		// The outer boundary follows the decal. Keep the full road edge for
		// hatching, projecting skipped rows onto the straight decal segment.
		for (int i = 0; i < road.stations; ++i)
			outer[i] = mask.vertices[mask.index(i, edge)];
		// A negative margin can be wider than the road. Base the pattern
		// on the visible strip so even a fully closed cutout stays readable.
		double strip_width = margin;
		if (margin < 0)
			for (int i = 0; i < road.stations; ++i)
				strip_width = qMax(strip_width, double(Math::length(level(outer[i] - inner(i)))));
		const int count = ribbon_rows.isEmpty() ? road.stations : int(ribbon_rows.size());
		int previous_row = 0;
		for (int k = 1; k < count; ++k)
		{
			const int end = ribbon_rows.isEmpty() ? k : ribbon_rows[k];
			outline.append({outer[previous_row], outer[end]});
			if (!ribbon_rows.isEmpty() && (closed || k + 1 < count))
				sections.append({inner(end), outer[end]});
			const auto chord = outer[end] - outer[previous_row];
			for (int i = previous_row + 1; i < end; ++i)
			{
				// clutterRibbon only skips a row if its projection is inside the chord.
				const auto t = Math::dot(outer[i] - outer[previous_row], chord) / Math::dot(chord, chord);
				outer[i] = outer[previous_row] + chord * t;
			}
			previous_row = end;
		}
		for (int i = 1; i < road.stations; ++i)
		{
			inner_edges.append({inner(i - 1), inner(i)});
			distance[i] = distance[i - 1] + 0.5 * (Math::length(inner(i) - inner(i - 1))
				+ Math::length(outer[i] - outer[i - 1]));
		}
		if (!closed)
		{
			for (int end : {0, road.stations - 1})
				outline.append({inner(end), outer[end]});
		}

		const double length = distance.last();
		if (length < 1e-6) continue;
		// An integer number of intervals closes the pattern at the seam.
		const double run = qMin(strip_width, length);
		if (run < 1e-8) continue;
		const double intervals = std::clamp(length / qMax(0.65, run * 0.55), 1.0, 1600.0);
		const double spacing = length / qRound(intervals);
		for (int i = 1; i < road.stations; ++i)
		{
			const double from = distance[i - 1], to = distance[i];
			if (to - from < 1e-8) continue;
			// On a narrow strip a simplified chord can cross the road edge.
			// Stop the hatch where the road edge crosses that chord.
			double begin = from, finish = to;
			if (!ribbon_rows.isEmpty())
			{
				const auto direction = outer[i] - outer[i - 1];
				const auto side = [&](int row) {
					const auto offset = inner(row) - outer[row];
					return ((edge == 0) == (margin > 0) ? 1.0 : -1.0) * (direction.y * offset.x - direction.x * offset.y);
				};
				const double a = side(i - 1), b = side(i);
				if (a <= 0 && b <= 0) continue;
				if (a < 0) begin = from + (to - from) * a / (a - b);
				if (b < 0) finish = from + (to - from) * a / (a - b);
			}
			// Clip each stroke to this row interval. Adjacent segments meet at
			// the same fraction of the margin, including on tilted roads.
			const int first = int(std::ceil((from - 0.5 * run) / spacing - 0.5));
			const int last = int(std::floor((to + 0.5 * run) / spacing - 0.5));
			for (int k = first; k <= last; ++k)
			{
				const double start = (k + 0.5) * spacing - 0.5 * run;
				const double a = qMax(begin, start), b = qMin(finish, start + run);
				if (b - a < 1e-8) continue;
				const auto point = [&](double s) {
					const auto along = Math::Scalar((s - from) / (to - from));
					const auto across = Math::Scalar(std::clamp((s - start) / run, 0.0, 1.0));
					const auto at = [&](int row) { return inner(row) + (outer[row] - inner(row)) * across; };
					const auto previous = at(i - 1);
					return previous + (at(i) - previous) * along;
				};
				hatching.append({point(a), point(b)});
			}
		}
	}
}

void RoadBuilder::rebuild_cutout()
{
	if (!settings_.cut_clusters && !settings_.cut_clutter)
		return;
	RoadGrid &grid = cutout_;
	if (settings_.output == ROAD_OUTPUT_BENT)
	{
		grid.columns = 1;
		grid.stations = int(bend_.distances.size());
		for (double distance : bend_.distances)
		{
			const BendFrame frame = bend_frame(distance);
			const Math::Vec3 right(frame.right * frame.width);
			grid.vertices.append(frame.position - right * Math::Scalar(bend_.left_extent));
			grid.vertices.append(frame.position + right * Math::Scalar(bend_.right_extent));
		}
	} else
		grid = grid_;
	grid.insertCutTransitions(settings_.cut_margin);
	const RoadGrid original = grid;
	const bool has_width = grid.applyCutMargin(settings_.cut_margin);
	// Preview and Generate share the same simplification, including rows
	// retained for a sharp bend or a change in elevation.
	QVector<int> ribbon_rows;
	if (settings_.cut_clutter && has_width)
		clutter_ribbon_ = grid.clutterRibbon(settings_.cut_height, settings_.closed, &ribbon_rows, settings_.cut_margin);
	margin_preview_.build(original, grid, settings_.cut_margin, settings_.closed, ribbon_rows);
	if (!has_width) grid = RoadGrid();
}

} // namespace ArtistTool

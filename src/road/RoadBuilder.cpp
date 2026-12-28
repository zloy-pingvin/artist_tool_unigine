#include "RoadBuilder.h"
#include "CurveParent.h"
#include "MeasureTool.h"
#include "RoadCutout.h"
#include "RoadLayer.h"
#include "UiHelpers.h"
#include "Localization.h"
#include "RoadBuilderData.h"
#include "NodeData.h"
#include "PlaceableAsset.h"
#include "UndoActions.h"

#include <editor/UnigineActions.h>
#include <editor/UnigineAssetManager.h>
#include <editor/UnigineSelection.h>
#include <editor/UnigineSelector.h>
#include <editor/UnigineUndo.h>

#include <UnigineDecals.h>
#include <UnigineEngine.h>
#include <UnigineFileSystem.h>
#include <UnigineMaterials.h>
#include <UnigineMesh.h>
#include <UnigineNodes.h>
#include <UnigineObjects.h>
#include <UnigineRender.h>
#include <UnigineWorld.h>

#include <QApplication>
#include <QCryptographicHash>
#include <QCursor>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QKeyEvent>
#include <QMouseEvent>
#include <QPointer>
#include <QSet>
#include <QWidget>

#include <algorithm>
#include <cmath>
#include <limits>
#include <memory>

using namespace Unigine;
using ::UnigineEditor::AssetManager;
using ::UnigineEditor::Selection;
using ::UnigineEditor::SelectorNodes;

namespace ArtistTool
{
using namespace RoadDetail;

namespace
{

// The width of a point of the road, a multiplier of Width. None - 1.
constexpr char POINT_WIDTH_DATA[] = "artist_tool_width";

// The roles of the meshes of a bent road in the settings.
const char *const BEND_ROLE_KEYS[3] = {"pattern", "start", "end"};

RoadBendPart bend_part_from_json(const QJsonObject &item)
{
	RoadBendPart part;
	part.source = item.value("source").toString();
	part.source_kind = item.value("kind").toInt();
	part.source_name = item.value("name").toString();
	const QString role = item.value("role").toString();
	for (int r = 0; r < 3; ++r)
	{
		if (role == QString::fromUtf8(BEND_ROLE_KEYS[r]))
			part.role = RoadBendRole(r);
	}
	part.scale = Math::vec3(float(item.value("scale_x").toDouble(1.0)), float(item.value("scale_y").toDouble(1.0)),
		float(item.value("scale_z").toDouble(1.0)));
	part.length = float(item.value("length").toDouble(1.0));
	part.auto_length = item.value("auto_length").toBool(true);
	part.count = item.value("count").toInt(1);
	return part;
}

// Every span of the curve is measured on a polyline of this many pieces.
const int DENSE_SUBDIVISIONS = 64;
// Even so each visible span includes its exact Subdivide midpoint.
const int CURVE_DRAW_STEPS = 24;

// How far above and below the curve the ground is searched for.
const double SNAP_UP = 5.0;
const double SNAP_DOWN = 100.0;

const float MIN_WIDTH = 0.01f;
const int MAX_COLUMNS = 64;
const float MIN_STEP = 0.05f;
const float MIN_ANGLE = 0.5f;
// The most heights of the ground kept; then they are measured anew.
const int MAX_GROUND_CACHE = 2000000;
// A mesh decal of more triangles than this gets slow to draw; a decal road is cut
// into pieces of at most this many.
const int MAX_DECAL_TRIANGLES = 10000;
const double MIN_POINT_WIDTH = 0.01;
const double MAX_POINT_WIDTH = 100.0;
// The most quads the vertex colors are drawn with in the viewport in a frame.
const int MAX_COLOR_VIEW_QUADS = 20000;

// A ray finds the ground from above the point down, so what it finds depends on the
// height of the point too (one level of a bridge or another); the Landscape Terrain
// has one height at a place whatever the height of the point is.
GroundKey ground_key(const Math::Vec3 &point, bool with_height)
{
	return qMakePair(qMakePair(qint64(std::llround(double(point.x) * 1000.0)), qint64(std::llround(double(point.y) * 1000.0))),
		with_height ? qint64(std::llround(double(point.z) * 1000.0)) : qint64(0));
}
// A grid with more rows than this is not built: it would be too heavy to draw and to
// put on the ground every time a point moves.
const int MAX_STATIONS = 20000;
// At a corner the edges of the road meet at an angle; the farthest the outer corner
// may stick out, in half widths of the road.
const double MITER_LIMIT = 3.0;

bool is_road_root(const NodePtr &node)
{
	// A line of wires drawn as a curve has a "path" and a "mesh" too; it has the data of
	// the Wires tool.
	return node->findChild(CURVE_PATH_NODE_NAME) >= 0 && node->findChild(MESH_NODE_NAME) >= 0
		&& !node->hasData("artist_tool_wire")
		&& (node->hasData(SETTINGS_DATA) || node->hasData(STATE_DATA) || node->hasData(OWNER_DATA));
}

// The root of the road the node is a part of.
NodePtr find_road_root(const NodePtr &node)
{
	for (NodePtr n = node; n; n = n->getParent())
	{
		if (is_road_root(n))
			return n;
	}
	return NodePtr();
}

double point_width(const NodePtr &point)
{
	const char *data = point->getData(POINT_WIDTH_DATA);
	bool ok = false;
	const double width = QByteArray(data).toDouble(&ok);
	return ok ? Math::clamp(width, MIN_POINT_WIDTH, MAX_POINT_WIDTH) : 1.0;
}

// A number of a transform as the world file keeps it (World::saveTransform()): what the
// node has after the world is saved and opened again.
Math::Scalar saved_number(Math::Scalar value)
{
#if defined(USE_DOUBLE) || defined(UNIGINE_DOUBLE)
	const int digits = 12;
#else
	const int digits = 8;
#endif
	return Math::Scalar(QByteArray::number(double(value), 'g', digits).toDouble());
}

// The transform of the node relative to its parent, as the world file keeps it.
Math::Mat4 saved_local_transform(const NodePtr &node)
{
	Math::Mat4 transform = node->getTransform();
	for (int column = 0; column < 4; ++column)
	{
		const Math::Vec3 v(transform.getColumn3(column));
		transform.setColumn3(column, Math::Vec3(saved_number(v.x), saved_number(v.y), saved_number(v.z)));
	}
	return transform;
}

// The same in the world: made of those of the node and of all its parents.
Math::Mat4 saved_world_transform(const NodePtr &node)
{
	Math::Mat4 transform = saved_local_transform(node);
	for (NodePtr n = node->getParent(); n; n = n->getParent())
		transform = saved_local_transform(n) * transform;
	return transform;
}

// The points turned as one step of the undo history: turns of the same points right after
// one another (a value dragged in the Roll field, typed digit by digit) join it, the way
// SetNodeDataAction::push() joins changes of data.
class TurnPointsAction final : public TrackedEditorAction
{
public:
	struct Entry
	{
		int node{0};
		Math::Mat4 before;
		Math::Mat4 after;
	};

	explicit TurnPointsAction(const QVector<Entry> &entries)
		: entries_(std::make_shared<QVector<Entry>>(entries))
	{
	}

	void apply() override { put(*entries_, true); }
	void undo() override { put(*entries_, false); }
	void redo() override { put(*entries_, true); }

	static void push(const QVector<Entry> &entries)
	{
		static EditSeries<Entry> series;
		const auto previous = series.previous();
		if (previous && previous->size() == entries.size())
		{
			bool same = true;
			for (int i = 0; i < entries.size() && same; ++i)
				same = (*previous)[i].node == entries[i].node;
			if (same)
			{
				for (int i = 0; i < entries.size(); ++i)
					(*previous)[i].after = entries[i].after;
				put(*previous, true);
				series.continued();
				return;
			}
		}

		TurnPointsAction *action = new TurnPointsAction(entries);
		series.start(action, action->entries_);
	}

private:
	static void put(const QVector<Entry> &entries, bool after)
	{
		// By the action of the editor, not kept as a step: it also tells the editor of the
		// new transform (the Parameters window, the manipulator).
		for (const Entry &entry : entries)
		{
			if (const NodePtr node = World::getNodeByID(entry.node))
				::UnigineEditor::SetNodeTransformAction(node, after ? entry.after : entry.before).apply();
		}
	}

	// Shared with push(), which tells by it whether the last step is still there.
	std::shared_ptr<QVector<Entry>> entries_;
};

// The side of the road to the right of the direction it goes in, level.
Math::Vec3 right_of(const Math::Vec3 &direction)
{
	return unitOrZero(Math::Vec3(direction.y, -direction.x, 0.0));
}

Math::Vec3 level(const Math::Vec3 &v)
{
	return Math::Vec3(v.x, v.y, 0.0);
}

RoadSettings limited(RoadSettings settings)
{
	settings.width = qMax(settings.width, MIN_WIDTH);
	settings.cut_bit = qBound(0, settings.cut_bit, 31);
	settings.cut_margin = qBound(-1000.0f, settings.cut_margin, 1000.0f);
	settings.cut_height = qBound(0.01f, settings.cut_height, 1000.0f);
	settings.columns = qBound(1, settings.columns, MAX_COLUMNS);
	settings.step = qMax(settings.step, MIN_STEP);
	settings.max_angle = qBound(MIN_ANGLE, settings.max_angle, 90.0f);
	settings.uv_length = qMax(settings.uv_length, 0.001f);
	settings.piece_length = qMax(settings.piece_length, 0.0f);
	settings.decal_depth = qMax(settings.decal_depth, 0.01f);
	settings.decal_lift = qMax(settings.decal_lift, 0.0f);
	settings.decal_visible_distance = qMax(settings.decal_visible_distance, 0.0f);
	settings.decal_fade_distance = qMax(settings.decal_fade_distance, 0.0f);
	settings.inner_round = qMax(settings.inner_round, 0.0f);
	settings.roll = qBound(-90.0f, settings.roll, 90.0f);
	settings.color_edge = qMax(settings.color_edge, 0.0f);
	settings.color_start_fade = qMax(settings.color_start_fade, 0.0f);
	settings.color_end_fade = qMax(settings.color_end_fade, 0.0f);
	settings.color_green = RoadGreenMode(qBound(int(ROAD_GREEN_POINT_TO_POINT), int(settings.color_green), int(ROAD_GREEN_TO_MIDDLE)));
	settings.color_noise_size = qMax(settings.color_noise_size, 0.0f);
	settings.color_noise_clip = std::clamp(settings.color_noise_clip, 0.0f, 100.0f);
	settings.bend_mesh_angle = qBound(0.0f, settings.bend_mesh_angle, 90.0f);
	settings.bend_forward = AxisDirection(qBound(int(AXIS_X_POSITIVE), int(settings.bend_forward), int(AXIS_Z_NEGATIVE)));
	settings.bend_up = AxisDirection(qBound(int(AXIS_X_POSITIVE), int(settings.bend_up), int(AXIS_Z_NEGATIVE)));
	// One start and one end at most (the first ones), the start first in the list, the
	// end last, the pattern in its order between them.
	bool has_start = false;
	bool has_end = false;
	QVector<RoadBendPart> starts;
	QVector<RoadBendPart> patterns;
	QVector<RoadBendPart> ends;
	for (RoadBendPart part : settings.bend_parts)
	{
		for (int axis = 0; axis < 3; ++axis)
			part.scale[axis] = qMax(part.scale[axis], 0.001f);
		part.length = qMax(part.length, 0.0f);
		part.count = qBound(1, part.count, 999);
		if (part.role == ROAD_BEND_START && has_start)
			part.role = ROAD_BEND_PATTERN;
		if (part.role == ROAD_BEND_END && has_end)
			part.role = ROAD_BEND_PATTERN;
		if (part.role == ROAD_BEND_START)
		{
			has_start = true;
			starts.append(part);
		} else if (part.role == ROAD_BEND_END)
		{
			has_end = true;
			ends.append(part);
		} else
			patterns.append(part);
	}
	settings.bend_parts = starts + patterns + ends;
	settings.ground.look_through = true;
	return settings;
}

////////////////////////////////////////////////////////////////////////////////
// The grid.
////////////////////////////////////////////////////////////////////////////////

// The curve measured: a dense polyline, the length along it to every sample, and
// how much it has turned up to every sample, in degrees. The turn is counted within
// the spans only: the bend at a corner point is not spread over the rows around it.
struct Measured
{
	QVector<Math::Vec3> samples;
	QVector<double> distances;
	QVector<double> turns;
	// The sample every point of the curve is at, the end of the last span included.
	QVector<int> point_samples;
};

Measured measure(const CurvePoints &points)
{
	Measured m;
	const int spans = points.spans();
	m.samples.reserve(spans * DENSE_SUBDIVISIONS + 1);
	m.samples.append(points.positions[0]);
	m.distances.append(0.0);
	m.turns.append(0.0);
	m.point_samples.append(0);
	for (int span = 0; span < spans; ++span)
	{
		Math::Vec3 previous_direction(0.0, 0.0, 0.0);
		for (int s = 1; s <= DENSE_SUBDIVISIONS; ++s)
		{
			const Math::Vec3 p = points.spanPoint(span, double(s) / DENSE_SUBDIVISIONS);
			const Math::Vec3 step = p - m.samples.last();
			const Math::Vec3 direction = unitOrZero(step);
			double turn = 0.0;
			if (s > 1 && Math::length2(previous_direction) > 0.0 && Math::length2(direction) > 0.0)
				turn = std::acos(Math::clamp(double(Math::dot(previous_direction, direction)), -1.0, 1.0)) * Math::Consts::RAD2DEG_D;
			if (Math::length2(direction) > 0.0)
				previous_direction = direction;

			m.samples.append(p);
			m.distances.append(m.distances.last() + double(Math::length(step)));
			m.turns.append(m.turns.last() + turn);
		}
		m.point_samples.append(int(m.samples.size()) - 1);
	}
	return m;
}

// The curve moved to the side by 'offset' (positive - to the right), as a curve of its
// own: every sample goes out square to the curve, at a bend along its bisector and
// farther, so that the moved curve keeps its distance on both sides of the bend; the
// lengths and the turns are measured along the moved curve.
void offset_measured(Measured &m, double offset, bool closed)
{
	const int count = int(m.samples.size());
	if (count < 2 || std::abs(offset) < 1e-9)
		return;

	QVector<Math::Vec3> moved(count);
	for (int k = 0; k < count; ++k)
	{
		int previous = k - 1;
		int next = k + 1;
		if (closed)
		{
			if (previous < 0)
				previous = count - 2;
			if (next >= count)
				next = 1;
		} else
		{
			previous = qMax(previous, 0);
			next = qMin(next, count - 1);
		}
		Math::Vec3 right_in = right_of(m.samples[k] - m.samples[previous]);
		Math::Vec3 right_out = right_of(m.samples[next] - m.samples[k]);
		if (Math::length2(right_in) == 0.0)
			right_in = right_out;
		if (Math::length2(right_out) == 0.0)
			right_out = right_in;
		Math::Vec3 right = unitOrZero(right_in + right_out);
		if (Math::length2(right) == 0.0)
			right = right_in;
		const double scale = 1.0 / qMax(double(Math::dot(right, right_in)), 1.0 / MITER_LIMIT);
		moved[k] = m.samples[k] + right * Math::Scalar(offset * scale);
	}

	// On the inner side of a bend the moved curve crosses itself: the samples before
	// the bend go on past the place where the two sides meet, those after it start
	// before that place, and the curve makes a little loop there. The loop is cut: every
	// sample of it goes to the place where the curve crosses itself (they keep their
	// count, so the points of the curve keep their samples).
	const double reach = std::abs(offset) * 4.0 + 1e-6;
	const auto cross_2d = [](const Math::Vec3 &a, const Math::Vec3 &b) { return double(a.x * b.y - a.y * b.x); };
	for (int i = 0; i + 1 < count; ++i)
	{
		const Math::Vec3 a0 = moved[i];
		const Math::Vec3 a1 = moved[i + 1];
		const Math::Vec3 da = a1 - a0;
		for (int j = i + 2; j + 1 < count && m.distances[j] - m.distances[i + 1] < reach; ++j)
		{
			const Math::Vec3 b0 = moved[j];
			const Math::Vec3 db = moved[j + 1] - b0;
			const double denominator = cross_2d(da, db);
			if (std::abs(denominator) < 1e-12)
				continue;
			const Math::Vec3 ab = b0 - a0;
			const double s = cross_2d(ab, db) / denominator;
			const double t = cross_2d(ab, da) / denominator;
			if (s < 0.0 || s > 1.0 || t < 0.0 || t > 1.0)
				continue;
			const Math::Vec3 meet = a0 + da * Math::Scalar(s);
			const Math::Vec3 meet_b = b0 + db * Math::Scalar(t);
			const Math::Vec3 place(meet.x, meet.y, (meet.z + meet_b.z) * Math::Scalar(0.5));
			for (int k = i + 1; k <= j; ++k)
				moved[k] = place;
			i = j - 1;
			break;
		}
	}

	m.samples = moved;
	m.distances[0] = 0.0;
	m.turns[0] = 0.0;
	const int spans = int(m.point_samples.size()) - 1;
	for (int span = 0; span < spans; ++span)
	{
		Math::Vec3 previous_direction(0.0, 0.0, 0.0);
		for (int k = m.point_samples[span] + 1; k <= m.point_samples[span + 1]; ++k)
		{
			const Math::Vec3 step = m.samples[k] - m.samples[k - 1];
			const Math::Vec3 direction = unitOrZero(step);
			double turn = 0.0;
			if (Math::length2(previous_direction) > 0.0 && Math::length2(direction) > 0.0)
				turn = std::acos(Math::clamp(double(Math::dot(previous_direction, direction)), -1.0, 1.0)) * Math::Consts::RAD2DEG_D;
			if (Math::length2(direction) > 0.0)
				previous_direction = direction;
			m.distances[k] = m.distances[k - 1] + double(Math::length(step));
			m.turns[k] = m.turns[k - 1] + turn;
		}
	}
}

// The direction of the dense polyline at its sample 'k', from the piece that leaves
// it (incoming = false) or the one that comes to it (incoming = true), within the
// samples [first, last] of one span.
Math::Vec3 piece_direction(const Measured &m, int k, bool incoming, int first, int last)
{
	if (incoming)
	{
		for (int i = k; i > first; --i)
		{
			const Math::Vec3 d = unitOrZero(m.samples[i] - m.samples[i - 1]);
			if (Math::length2(d) > 0.0)
				return d;
		}
	}
	for (int i = k; i < last; ++i)
	{
		const Math::Vec3 d = unitOrZero(m.samples[i + 1] - m.samples[i]);
		if (Math::length2(d) > 0.0)
			return d;
	}
	for (int i = k; i > first; --i)
	{
		const Math::Vec3 d = unitOrZero(m.samples[i] - m.samples[i - 1]);
		if (Math::length2(d) > 0.0)
			return d;
	}
	return Math::Vec3(0.0, 1.0, 0.0);
}

// A row of the grid: where it crosses the curve and the directions the curve comes to
// it and leaves it in (different at a corner).
struct Station
{
	Math::Vec3 position;
	Math::Vec3 incoming;
	Math::Vec3 outgoing;
	double distance{0.0};
	// How much the row lies on the ground: 1 - on it, 0 - at the height of the curve.
	// A point of the curve marked "off the ground" has 0, the rows between two points
	// go smoothly from the one to the other.
	double ground{1.0};
	// How much the road leans to the side about the curve there, in degrees: from
	// the roll of one point of the curve to that of the next one.
	double roll{0.0};
	// The width there, a multiplier of Width; from one point to the next the same way.
	double width{1.0};
	// The span of the curve the row is on (from its point 'span' to the next one) and
	// how far along it, by length: 0 - at the point, 1 - at the next one.
	int span{0};
	double along{0.0};
};

// The values of the points of the curve the rows take between them.
struct PointValues
{
	QVector<double> widths;
};

// The rows along the curve. Every span gets rows of its own, spread by a measure that
// grows with the length and with the turn of the curve: on a straight the rows are
// 'step' apart, on a bend they come closer so that the road turns by at most
// 'max_angle' from one row to the next. Every point of the curve gets a row.
QVector<Station> place_stations(const Measured &m, const CurvePoints &points, const PointValues &values, float step,
	float max_angle, bool *too_many)
{
	QVector<Station> stations;
	*too_many = false;
	const int spans = int(m.point_samples.size()) - 1;

	// How many rows every span needs.
	QVector<int> counts(spans, 0);
	int total = 1;
	for (int span = 0; span < spans; ++span)
	{
		const int first = m.point_samples[span];
		const int last = m.point_samples[span + 1];
		const double length = m.distances[last] - m.distances[first];
		if (length < 1e-6)
			continue;
		const double need = length / double(step) + (m.turns[last] - m.turns[first]) / double(max_angle);
		counts[span] = qMax(1, int(std::ceil(need - 1e-6)));
		total += counts[span];
		if (total > MAX_STATIONS)
		{
			*too_many = true;
			return stations;
		}
	}

	for (int span = 0; span < spans; ++span)
	{
		if (counts[span] == 0)
			continue;
		const int first = m.point_samples[span];
		const int last = m.point_samples[span + 1];

		// The measure of every sample of the span, and the rows at equal steps of it.
		const auto need_at = [&](int k) {
			return (m.distances[k] - m.distances[first]) / double(step) + (m.turns[k] - m.turns[first]) / double(max_angle);
		};
		const double span_need = need_at(last);
		int k = first;
		for (int row = 0; row < counts[span]; ++row)
		{
			const double target = span_need * double(row) / double(counts[span]);
			while (k + 1 < last && need_at(k + 1) < target)
				++k;
			const double a = need_at(k);
			const double b = need_at(k + 1);
			const double t = row == 0 || b - a < 1e-12 ? 0.0 : Math::clamp((target - a) / (b - a), 0.0, 1.0);

			Station station;
			station.position = m.samples[k] + (m.samples[k + 1] - m.samples[k]) * Math::Scalar(t);
			station.distance = m.distances[k] + (m.distances[k + 1] - m.distances[k]) * t;
			station.outgoing = piece_direction(m, k, false, first, last);
			station.incoming = station.outgoing;
			{
				const double from = points.off_ground[span] ? 0.0 : 1.0;
				const double to = points.off_ground[(span + 1) % points.count()] ? 0.0 : 1.0;
				const double length = m.distances[last] - m.distances[first];
				const double f = length > 1e-9 ? Math::clamp((station.distance - m.distances[first]) / length, 0.0, 1.0) : 0.0;
				station.span = span;
				station.along = f;
				const double smooth = f * f * (3.0 - 2.0 * f);
				station.ground = from + (to - from) * smooth;
				const int next = (span + 1) % points.count();
				station.roll = points.rolls[span] + (points.rolls[next] - points.rolls[span]) * smooth;
				station.width = values.widths[span] + (values.widths[next] - values.widths[span]) * smooth;
			}
			if (row == 0)
			{
				// The row at a point of the curve: the curve comes from the previous span.
				// A span of no length (two points in one place) gives no direction.
				const int previous = span > 0 ? span - 1 : spans - 1;
				if ((span > 0 || points.closed) && counts[previous] > 0)
				{
					station.incoming = piece_direction(m, m.point_samples[previous + 1], true,
						m.point_samples[previous], m.point_samples[previous + 1]);
				}
			}
			stations.append(station);
		}
	}

	// The last row, at the end of the curve. On a closed curve it is the first one
	// again: the same place and the same directions, so the road closes without a gap.
	Station end;
	end.position = m.samples.last();
	end.distance = m.distances.last();
	end.span = qMax(0, spans - 1);
	end.along = 1.0;
	if (points.closed && !stations.isEmpty())
	{
		end.position = stations.first().position;
		end.incoming = stations.first().incoming;
		end.outgoing = stations.first().outgoing;
		end.ground = stations.first().ground;
		end.roll = stations.first().roll;
		end.width = stations.first().width;
	} else
	{
		end.ground = points.off_ground.last() ? 0.0 : 1.0;
		end.roll = points.rolls.last();
		end.width = values.widths.last();
		const int first = m.point_samples[spans > 0 ? spans - 1 : 0];
		end.incoming = piece_direction(m, int(m.samples.size()) - 1, true, first, int(m.samples.size()) - 1);
		end.outgoing = end.incoming;
		if (!stations.isEmpty())
			stations.first().incoming = stations.first().outgoing;
	}
	stations.append(end);
	return stations;
}

// The road is cut into pieces of the same length, none longer than 'piece_length', at
// rows only. Where no row is close enough to a cut for the pieces to keep within that
// length (long straight rows, a large Step), a row is put there: between two rows the
// road is straight, so the new one changes nothing in its shape.
// Puts a row at 'target' along the road, unless there is one within 'room' of it.
// Between two rows the road is straight, so the new one changes nothing in its shape.
void insert_station(QVector<Station> &stations, double target, double room)
{
	if (stations.size() < 2 || stations.size() >= MAX_STATIONS)
		return;
	int next = 1;
	while (next < stations.size() - 1 && stations[next].distance < target)
		++next;
	const Station &a = stations[next - 1];
	const Station &b = stations[next];
	if (std::abs(a.distance - target) <= room + 1e-9 || std::abs(b.distance - target) <= room + 1e-9)
		return;
	const double t = Math::clamp((target - a.distance) / qMax(b.distance - a.distance, 1e-12), 0.0, 1.0);
	Station station;
	station.position = a.position + (b.position - a.position) * Math::Scalar(t);
	station.distance = target;
	station.outgoing = unitOrZero(b.position - a.position);
	if (Math::length2(station.outgoing) == 0.0)
		station.outgoing = a.outgoing;
	station.incoming = station.outgoing;
	station.ground = a.ground + (b.ground - a.ground) * t;
	station.roll = a.roll + (b.roll - a.roll) * t;
	station.width = a.width + (b.width - a.width) * t;
	// The next row may be at the start of the next span: it is the end of this one.
	station.span = a.span;
	const double b_along = b.span == a.span ? b.along : 1.0;
	station.along = a.along + (b_along - a.along) * t;
	stations.insert(next, station);
}

void add_cut_stations(QVector<Station> &stations, double piece_length)
{
	if (piece_length <= 0.0 || stations.size() < 2)
		return;
	const double length = stations.last().distance;
	if (length <= piece_length)
		return;
	const int pieces = int(std::ceil(length / piece_length));
	// How far a cut may be from its place: the pieces are length / pieces long, and
	// the room left to piece_length is shared by the two cuts of a piece.
	const double room = qMax(0.0, (piece_length - length / double(pieces)) * 0.5);
	for (int p = 1; p < pieces; ++p)
		insert_station(stations, length * double(p) / double(pieces), room);
}

// The rows the vertex colors need: where the fades at the ends of the road stop, and
// the middle of every span for a green channel that is 0 there.
void add_color_stations(QVector<Station> &stations, const RoadSettings &settings, bool closed)
{
	if (stations.size() < 2)
		return;
	const double length = stations.last().distance;
	// A closed road has no ends.
	if (!closed)
	{
		if (settings.color_start_fade > 0.0f && double(settings.color_start_fade) < length)
			insert_station(stations, double(settings.color_start_fade), 0.01);
		if (settings.color_end_fade > 0.0f && double(settings.color_end_fade) < length)
			insert_station(stations, length - double(settings.color_end_fade), 0.01);
	}
	if (settings.color_green == ROAD_GREEN_TO_MIDDLE)
	{
		// The rows at the points are the first ones of their spans.
		QVector<QPair<double, double>> spans;
		for (int i = 0; i + 1 < stations.size(); ++i)
		{
			if (i == 0 || stations[i].span != stations[i - 1].span)
				spans.append({stations[i].distance, 0.0});
			spans.last().second = stations[i + 1].distance;
		}
		for (const auto &span : spans)
			insert_station(stations, (span.first + span.second) * 0.5, 0.01);
	}
}

// A random number 0..1 for a whole number pair.
double hash_noise(qint64 x, qint64 y)
{
	quint64 h = quint64(x) * 0x9E3779B97F4A7C15ULL;
	h ^= quint64(y) * 0xC2B2AE3D27D4EB4FULL;
	h ^= h >> 29;
	h *= 0xBF58476D1CE4E5B9ULL;
	h ^= h >> 32;
	return double(h >> 11) * (1.0 / 9007199254740992.0);
}

// A random number 0..1 for a place on the ground: the same place always gets the same one,
// so the noise does not change where the road is not changed. With a 'size' the numbers
// are on a grid of cells that big and blended smoothly between them: spots of that size.
double place_noise(const Math::Vec3 &position, double size)
{
	if (size <= 1e-6)
		return hash_noise(std::llround(double(position.x) * 100.0), std::llround(double(position.y) * 100.0));
	const double x = double(position.x) / size;
	const double y = double(position.y) / size;
	const double cell_x = std::floor(x);
	const double cell_y = std::floor(y);
	const qint64 ix = qint64(cell_x);
	const qint64 iy = qint64(cell_y);
	const auto smooth = [](double t) { return t * t * (3.0 - 2.0 * t); };
	const double fx = smooth(x - cell_x);
	const double fy = smooth(y - cell_y);
	const double bottom = hash_noise(ix, iy) + (hash_noise(ix + 1, iy) - hash_noise(ix, iy)) * fx;
	const double top = hash_noise(ix, iy + 1) + (hash_noise(ix + 1, iy + 1) - hash_noise(ix, iy + 1)) * fx;
	// Blending pulls the values to the middle: stretched back to about the whole 0..1.
	const double value = bottom + (top - bottom) * fy;
	return Math::clamp(0.5 + (value - 0.5) * 1.6, 0.0, 1.0);
}

Math::Vec3 quadratic_bezier(const Math::Vec3 &p0, const Math::Vec3 &p1, const Math::Vec3 &p2, double t)
{
	const Math::Scalar k0 = Math::Scalar(t);
	const Math::Scalar k1 = Math::Scalar(1.0 - t);
	return p0 * (k1 * k1) + p1 * (Math::Scalar(2.0) * k0 * k1) + p2 * (k0 * k0);
}

// One edge of the road, a vertex per row. On the inner side of a tight bend the edge
// gets sharp: it makes a point where the bend is about as tight as half the road, and
// where it is tighter it goes back against the way the road goes and would fold over
// itself. Such a place is found - the vertices that go back, and the ones where the
// edge turns around less than 'round_length' - together with 'round_length' of the
// road before and after it, and that part of the edge is laid anew along a smooth
// arc. The arc leaves the edge and comes back to it along the edge itself, so there
// is no break where it starts and ends. The vertices are spread along the arc as the
// rows are spread along the road.
void round_edge(QVector<Math::Vec3> &edge, const QVector<Math::Vec3> &forwards, const QVector<double> &distances,
	double round_length)
{
	const int count = int(edge.size());
	if (count < 3)
		return;

	// The edge without its folds: a vertex that goes back stays where the edge was last
	// going forward.
	QVector<bool> sharp(count, false);
	for (int i = 1; i < count; ++i)
	{
		const double progress = double(Math::dot(level(edge[i] - edge[i - 1]), forwards[i]));
		if (progress < 1e-4)
		{
			edge[i] = edge[i - 1];
			sharp[i] = true;
		}
	}

	// The points: the edge turns around a radius smaller than round_length there.
	if (round_length > 0.0)
	{
		for (int i = 1; i + 1 < count; ++i)
		{
			const Math::Vec3 in = level(edge[i] - edge[i - 1]);
			const Math::Vec3 out = level(edge[i + 1] - edge[i]);
			const double in_length = double(Math::length(in));
			const double out_length = double(Math::length(out));
			if (in_length < 1e-9 || out_length < 1e-9)
				continue;
			const double cosine = Math::clamp(double(Math::dot(in, out)) / (in_length * out_length), -1.0, 1.0);
			const double turn = std::acos(cosine);
			// Only the inner side of a bend, where the edge is shorter than the middle
			// of the road: the outer corner of a corner point stays sharp.
			const bool inner = in_length + out_length < distances[i + 1] - distances[i - 1];
			if (inner && turn > 1e-3 && (in_length + out_length) * 0.5 / turn < round_length)
				sharp[i] = true;
		}
	}

	// The direction of the edge where it is fine, from the vertex 'i' back (or on).
	const auto direction_at = [&](int i, bool back) {
		for (int k = i; back ? k > 0 : k + 1 < count; back ? --k : ++k)
		{
			const Math::Vec3 d = unitOrZero(level(back ? edge[k] - edge[k - 1] : edge[k + 1] - edge[k]));
			if (Math::length2(d) > 0.0)
				return d;
		}
		return Math::Vec3(0.0, 0.0, 0.0);
	};

	const int ARC_SAMPLES = 32;
	int previous_end = 0;
	for (int i = 1; i < count; ++i)
	{
		if (!sharp[i])
			continue;

		// The sharp place, with the sharp places close after it: they make one arc.
		const int place_start = i;
		int place_end = i;
		for (int k = i + 1; k < count && distances[k] - distances[place_end] <= round_length; ++k)
		{
			if (sharp[k])
				place_end = k;
		}

		// The arc takes in some of the edge on both sides.
		int first = place_start - 1;
		while (first > previous_end && distances[place_start] - distances[first - 1] <= round_length)
			--first;
		int last = place_end;
		while (last + 1 < count && distances[last + 1] - distances[place_end] <= round_length)
			++last;
		if (last == place_end && last + 1 < count)
			++last;

		// The arc is pulled towards where the edge before it and the edge after it, kept
		// straight, would meet. If they do not meet ahead of the arc (the edge is nearly
		// straight there, or too short to tell), towards the sharpest place itself.
		const Math::Vec3 a = edge[first];
		const Math::Vec3 b = edge[last];
		Math::Vec3 corner = edge[place_start - 1];
		const Math::Vec3 da = direction_at(first, true);
		const Math::Vec3 db = direction_at(last, false);
		const double denominator = double(da.x * db.y - da.y * db.x);
		if (first > 0 && last + 1 < count && std::abs(denominator) > 1e-6)
		{
			const Math::Vec3 ab = level(b - a);
			const double s = double(ab.x * db.y - ab.y * db.x) / denominator;
			const double t = double(ab.x * da.y - ab.y * da.x) / denominator;
			const double chord = double(Math::length(ab));
			if (s > 0.0 && t < 0.0 && s < chord * 4.0 && -t < chord * 4.0)
			{
				corner = a + da * Math::Scalar(s);
				corner.z = (a.z + b.z) * Math::Scalar(0.5);
			}
		}

		// The arc measured, to spread the vertices along it by length.
		Math::Vec3 samples[ARC_SAMPLES + 1];
		double lengths[ARC_SAMPLES + 1];
		samples[0] = a;
		lengths[0] = 0.0;
		for (int k = 1; k <= ARC_SAMPLES; ++k)
		{
			samples[k] = quadratic_bezier(a, corner, b, double(k) / ARC_SAMPLES);
			lengths[k] = lengths[k - 1] + double(Math::length(samples[k] - samples[k - 1]));
		}

		const double road_span = distances[last] - distances[first];
		int k = 0;
		for (int v = first + 1; v < last; ++v)
		{
			const double wanted = road_span > 1e-9 ? lengths[ARC_SAMPLES] * (distances[v] - distances[first]) / road_span : 0.0;
			while (k + 1 < ARC_SAMPLES && lengths[k + 1] < wanted)
				++k;
			const double piece = lengths[k + 1] - lengths[k];
			const double t = piece > 1e-12 ? Math::clamp((wanted - lengths[k]) / piece, 0.0, 1.0) : 0.0;
			edge[v] = samples[k] + (samples[k + 1] - samples[k]) * Math::Scalar(t);
		}

		previous_end = last;
		i = last;
	}
}

} // namespace

const CurveParent RoadBuilder::curveParent{"artist_tool_road_parent",find_road_root};

RoadBuilder::RoadBuilder(QObject *parent)
	: QObject(parent)
{
	editor_.setSelectNewPoints(true);
	editor_.on_subdivide = [this](const NodePtr &a, const NodePtr &b, const NodePtr &point) {
		if (a->hasData(POINT_WIDTH_DATA) || b->hasData(POINT_WIDTH_DATA))
		{
			const double width = (point_width(a) + point_width(b)) * 0.5;
			point->setData(POINT_WIDTH_DATA, QByteArray::number(width, 'g', 6).constData());
		}
		if (QByteArray(a->getData(POINT_TERRAIN_DATA)).isEmpty()
			&& QByteArray(b->getData(POINT_TERRAIN_DATA)).isEmpty()) return;
		const auto mid = RoadSmoothing::blend(point_smoothing(a, settings_.smoothing),
			point_smoothing(b, settings_.smoothing), 0.5);
		point->setData(POINT_TERRAIN_DATA, smoothing_data(mid).constData());
	};
	editor_.on_changed = [this]() { notify_changed(); };
	editor_.on_message = [this](int level, const QString &text) { report(level, text); };
}

RoadBuilder::~RoadBuilder()
{
	on_changed = nullptr;
	on_message = nullptr;
	on_roads_changed = nullptr;
	shutdown();
	remove_preview();
	show_hidden_pieces();
	editor_.on_changed = nullptr;
	editor_.on_message = nullptr;
}

void RoadBuilder::shutdown()
{
	// A new line left without points is kept in the world, not removed: removing it is
	// a step of the undo history, and the plugin resets the history right after it has
	// shut down - a step pushed while it shuts down crashes the editor.
	discard_if_empty_ = false;
	editor_.cancelDrag();
	setActive(false);
}

void RoadBuilder::setActive(bool active)
{
	if (active_ == active)
		return;

	active_ = active;
	if (active_)
	{
		CurveEditor::recoverManipulators();
		// The road is drawn with the Visualizer, once per frame.
		requestVisualizer();
		Engine::get()->getEventEndWorldUpdate().connect(connections_, this, &RoadBuilder::update);
		// Limit the mask override to the draw, outside editor commands and saves.
		// Never change render properties in a rendering callback.
		Engine::get()->getEventEndUpdate().connect(connections_, this, &RoadBuilder::update_hidden_pieces);
		Engine::get()->getEventBeginWorldSwap().connect(connections_, [this]() { hidden_pieces_.restore(); });
		// The meshes to bend are read again when an asset they are made of is saved,
		// reimported, moved or removed.
		AssetManager::getEventAssetChanged().connect(connections_, [this](const char *path) { bend_asset_changed(path); });
		AssetManager::getEventAssetRemoved().connect(connections_, [this](const char *path) { bend_asset_changed(path); });
		AssetManager::getEventAssetMoved().connect(connections_, [this](const char *from, const char *) { bend_asset_changed(from); });
		// Recover pieces left hidden by older versions, including copied roads.
		World::getEventPreWorldSave().connect(connections_, [this](const char *) {
			show_hidden_pieces();
			// Also the pieces of roads the tool does not know now: a copy made while they
			// were hidden carries them hidden.
			for (const int type : {int(Node::OBJECT_MESH_STATIC), int(Node::DECAL_MESH)})
			{
				Vector<NodePtr> nodes;
				World::getNodesByType(type, nodes);
				for (const NodePtr &node : nodes)
				{
					// Not a piece the editor keeps for its undo: it would be drawn out of the
					// world. It is shown when it is back.
					if (node->hasData(HIDDEN_DATA) && isNodeAlive(node))
					{
						node->setEnabled(true);
						node->removeData(HIDDEN_DATA);
					}
				}
			}
		});
		// Clicks on the points of the road are taken all the time the tool is active.
		qApp->installEventFilter(this);
		// The ground and the asset to bend may have changed while the tool was off.
		ground_cache_.clear();
		bend_sources_.clear();
		bend_errors_.clear();
		grid_state_.clear();
		updateFromSelection();
	} else
	{
		capture_release_ = false;
		setAddingPoints(false);
		editor_.reset();
		remove_preview();
		show_hidden_pieces();
		qApp->removeEventFilter(this);
		connections_.disconnectAll();
		releaseVisualizer();
	}
}

void RoadBuilder::updateFromSelection()
{
	if (const SelectorNodes *selector = Selection::getSelectorNodes())
	{
		for (const NodePtr &node : selector->getNodes())
		{
			if (NodePtr root = find_road_root(node))
			{
				set_road(root);
				break;
			}
		}
	}
	notify_changed();
}

void RoadBuilder::set_road(const NodePtr &root, bool build_preview)
{
	if (hasRoad() && root_->getID() == root->getID())
		return;

	setAddingPoints(false);
	show_hidden_pieces();
	root_ = root;
	editor_.setRoot(root_);
	show_hidden_pieces();
	// The heights were measured with the other road looked through.
	ground_cache_.clear();
	load_settings();
	editor_.setClosed(settings_.closed);
	grid_state_.clear();
	if (build_preview) rebuild_grid();
}

QVector<RoadInfo> RoadBuilder::findRoads() const
{
	Vector<NodePtr> nodes;
	World::getNodes(nodes, false, false);

	QVector<RoadInfo> roads;
	for (const NodePtr &node : nodes)
	{
		if (!node || !is_road_root(node) || isEditorInternal(node))
			continue;

		RoadInfo info;
		info.id = node->getID();
		info.name = QString::fromUtf8(node->getName());
		info.points = findChildNode(node, CURVE_PATH_NODE_NAME)->getNumChildren();
		info.pieces = findChildNode(node, MESH_NODE_NAME)->getNumChildren();
		roads.append(info);
	}

	std::stable_sort(roads.begin(), roads.end(), [](const RoadInfo &a, const RoadInfo &b) {
		return a.name.compare(b.name, Qt::CaseInsensitive) < 0;
	});
	return roads;
}

bool RoadBuilder::selectRoad(int root_id)
{
	const NodePtr root = World::getNodeByID(root_id);
	if (!root || root.isDeleted() || !is_road_root(root))
		return false;

	set_road(root);

	Vector<NodePtr> nodes;
	nodes.append(root);
	::UnigineEditor::SelectionAction::applySelection(new SelectorNodes(nodes));

	report(MSG_INFO, QString());
	notify_changed();
	return true;
}

Vector<NodePtr> RoadBuilder::focusNodes() const
{
	Vector<NodePtr> points;
	const auto path = editor_.getPathNode();
	if (hasRoad() && isNodeAlive(path))
		for (int i = 0; i < path->getNumChildren(); ++i)
			points.append(path->getChild(i));
	return points;
}

bool RoadBuilder::getSelectedPointsRoll(double &roll) const
{
	const NodePtr path = editor_.getPathNode();
	const Vector<NodePtr> selected = editor_.getSelectedPoints();
	if (!path || selected.empty())
		return false;
	const CurvePoints points = editor_.getPoints();
	for (int i = 0; i < points.count(); ++i)
	{
		if (path->getChild(i)->getID() == selected[0]->getID())
		{
			roll = points.rolls[i];
			return true;
		}
	}
	return false;
}

void RoadBuilder::setSelectedPointsRoll(double roll)
{
	const NodePtr path = editor_.getPathNode();
	const Vector<NodePtr> selected = editor_.getSelectedPoints();
	if (!path || selected.empty())
		return;

	// The point is turned about the way the curve goes through it; it keeps its place
	// and its scale. One undo step for all of them.
	const CurvePoints points = editor_.getPoints();
	QVector<TurnPointsAction::Entry> turns;
	for (int i = 0; i < points.count(); ++i)
	{
		const NodePtr point = path->getChild(i);
		bool is_selected = false;
		for (const NodePtr &node : selected)
			is_selected = is_selected || node->getID() == point->getID();
		if (!is_selected)
			continue;

		const Math::Vec3 forward = unitOrZero(level(points.direction(i)));
		if (Math::length2(forward) == 0.0)
			continue;
		TurnPointsAction::Entry turn;
		turn.node = point->getID();
		turn.before = point->getWorldTransform();
		turn.after = Math::translate(point->getWorldPosition())
			* Math::Mat4(curvePointBasis(forward, roll) * Math::scale(point->getWorldScale()));
		if (turn.before != turn.after)
			turns.append(turn);
	}
	if (!turns.isEmpty())
		TurnPointsAction::push(turns);
	notify_changed();
}

RoadBuilder::GroundState RoadBuilder::getSelectedPointsGround() const
{
	int off = 0;
	int on = 0;
	editor_.countSelectedPointsFlag(CURVE_OFF_GROUND_DATA, off, on);
	if (off && on)
		return GROUND_MIXED;
	if (off)
		return GROUND_OFF;
	return on ? GROUND_ON : GROUND_NONE;
}

bool RoadBuilder::getSelectedPointsWidth(double &scale) const
{
	const Vector<NodePtr> selected = editor_.getSelectedPoints();
	if (selected.empty())
		return false;
	scale = point_width(selected[0]);
	return true;
}

void RoadBuilder::setSelectedPointsWidth(double scale)
{
	scale = Math::clamp(scale, MIN_POINT_WIDTH, MAX_POINT_WIDTH);
	SetNodeDataAction *action = new SetNodeDataAction;
	for (const NodePtr &point : editor_.getSelectedPoints())
		action->set(point, POINT_WIDTH_DATA, QByteArray::number(scale, 'g', 6));
	SetNodeDataAction::push(action);
	notify_changed();
}

float RoadBuilder::defaultPieceLength(RoadOutput output)
{
	return output == ROAD_OUTPUT_BENT ? 50.0f : RoadSettings().piece_length;
}

int RoadBuilder::maxDecalTriangles()
{
	return MAX_DECAL_TRIANGLES;
}

int RoadBuilder::getRoadId() const
{
	return hasRoad() ? root_->getID() : 0;
}

bool RoadBuilder::hasRoad() const
{
	return isNodeAlive(root_) && editor_.getPathNode() && mesh_node();
}

QString RoadBuilder::getRoadName() const
{
	return hasRoad() ? QString::fromUtf8(root_->getName()) : QString();
}

int RoadBuilder::getNumPoints() const
{
	const NodePtr path = editor_.getPathNode();
	return path ? path->getNumChildren() : 0;
}

int RoadBuilder::getNumPieces() const
{
	const NodePtr mesh = mesh_node();
	return mesh ? mesh->getNumChildren() : 0;
}

NodePtr RoadBuilder::mesh_node() const
{
	return root_ && !root_.isDeleted() ? findChildNode(root_, MESH_NODE_NAME) : NodePtr();
}

QString RoadBuilder::unique_road_name(const QString &base) const
{
	QSet<QString> names;
	for (const RoadInfo &road : findRoads())
		names.insert(road.name);
	QString name = base;
	for (int i = 2; names.contains(name); ++i)
		name = QString::fromUtf8("%1_%2").arg(base).arg(i);
	return name;
}

void RoadBuilder::forget_removed_road(const NodePtr &root)
{
	if (hasRoad() && root_->getID() == root->getID())
	{
		root_ = NodePtr();
		editor_.setRoot(NodePtr());
		grid_ = RoadGrid();
		bend_ = RoadBend();
		grid_state_.clear();
		remove_preview();
	}
	removed_root_ = root;
	removed_root_frames_ = 0;
	notify_changed();
}

bool RoadBuilder::cloneRoad()
{
	if (!hasRoad())
		return false;
	setAddingPoints(false);
	// A new road left without points has just been removed by that.
	if (!hasRoad())
		return false;
	show_hidden_pieces();

	// The points and the settings; the mesh is the copy's own, made by its Generate.
	const NodePtr source = root_;
	NodeDummyPtr root = NodeDummy::create();
	QSet<QString> names;
	for (const RoadInfo &road : findRoads())
		names.insert(road.name);
	root->setName(copyName(QString::fromUtf8(source->getName()), names).toUtf8().constData());
	root->setWorldTransform(source->getWorldTransform());
	if (const char *data = source->getData(SETTINGS_DATA))
		root->setData(SETTINGS_DATA, data);
	NodeDummyPtr path = NodeDummy::create();
	path->setName(CURVE_PATH_NODE_NAME);
	path->setWorldParent(root);
	const NodePtr source_path = editor_.getPathNode();
	path->setWorldTransform(source_path->getWorldTransform());
	for (int i = 0, num = source_path->getNumChildren(); i < num; ++i)
	{
		NodePtr point = source_path->getChild(i)->clone();
		point->setWorldParent(path);
		point->setWorldTransform(source_path->getChild(i)->getWorldTransform());
	}
	NodeDummyPtr mesh = NodeDummy::create();
	mesh->setName(MESH_NODE_NAME);
	mesh->setWorldParent(root);
	// Into the parent of the new roads, or next to the road.
	if (const NodePtr parent = curveParent.node(source->getParent()))
		root->setWorldParent(parent);
	root->setShowInEditorEnabledRecursive(true);
	root->setSaveToWorldEnabledRecursive(true);
	::UnigineEditor::Undo::apply(new ::UnigineEditor::CreateNodesAction(root));

	selectRoad(root->getID());
	if (on_roads_changed)
		on_roads_changed();
	report(MSG_INFO, uiText("The road is copied to %1: its points and settings, no mesh yet.",
		"Дорога скопирована в %1: точки и настройки, меша пока нет.").arg(getRoadName()));
	return true;
}

bool RoadBuilder::removeRoadCurve()
{
	if (!hasRoad())
		return false;
	setAddingPoints(false);
	// A new road left without points has just been removed by that.
	if (!hasRoad())
		return false;
	show_hidden_pieces();

	RoadCutout cut;
#ifdef ARTIST_TOOL_DEV_PAGES
	cut.fixture = cutout_fixture_;
#endif
	if (!cut.prepare(root_))
	{
		report(MSG_ERROR, cut.error);
		return false;
	}
	// The pieces go to a node of the name of the road, where the road was; the road
	// itself with its curve is removed. One undo step.
	const NodePtr root = root_;
	const NodePtr holder = mesh_node();
	Vector<NodePtr> pieces;
	for (int i = 0, num = holder->getNumChildren(); i < num; ++i)
		pieces.append(holder->getChild(i));

	using namespace ::UnigineEditor;
	RoadLayer::Plan layer;
	NodeDummyPtr group;
	if (!pieces.empty()) group = NodeDummy::create();
	if (!layer.prepare(root, nullptr, {}, {}, 0, group))
	{
		if (group) group.deleteLater();
		report(MSG_ERROR, layer.error);
		return false;
	}
	if (group)
	{
		group->setName(root->getName());
		if (const NodePtr parent = root->getParent())
			group->setWorldParent(parent);
		group->setWorldTransform(root->getWorldTransform());
		group->setShowInEditorEnabled(true);
		group->setSaveToWorldEnabled(true);
		cut.geometry.add(new CreateNodesAction(group));
		cut.geometry.add(moveCurveOutput(pieces, group));
	}
	layer.apply(cut);
	cut.geometry.add(new RemoveNodesAction(root));
	if (!cut.commit()) { report(MSG_ERROR, cut.error); return false; }

	forget_removed_road(root);
	report(MSG_INFO, pieces.empty() ? uiText("The road is removed; it had no mesh.", "Дорога удалена; меша у неё не было.")
		: uiText("The curve is removed; the mesh stays as ordinary nodes.", "Кривая удалена; меш остался обычными нодами."));
	return true;
}

bool RoadBuilder::removeRoad(bool files)
{
	if (!hasRoad())
		return false;
	setAddingPoints(false);
	// A new road left without points has just been removed by that.
	if (!hasRoad())
		return false;
	show_hidden_pieces();

	const NodePtr root = root_;
	// Only the files of this road: a copy made by the editor has the list of the
	// original.
	// Only its own files, and not those something else in the world still has as its mesh.
	const QStringList generated = files ? ownGeneratedFiles(root, ROAD_GENERATED_DATA) : QStringList();
	RoadCutout cut;
#ifdef ARTIST_TOOL_DEV_PAGES
	cut.fixture = cutout_fixture_;
#endif
	if (!cut.prepare(root))
	{
		report(MSG_ERROR, cut.error);
		return false;
	}
	RoadLayer::Plan layer;
	if (!layer.prepare(root)) { report(MSG_ERROR, layer.error); return false; }
	layer.apply(cut);
	cut.geometry.add(new ::UnigineEditor::RemoveNodesAction(root));
	if (!cut.commit()) { report(MSG_ERROR, cut.error); return false; }
	forget_removed_road(root);

	int removed = 0;
	if (files)
	{
		for (const QString &file : generated)
		{
			if (AssetManager::isAsset(file.toUtf8().constData()) && AssetManager::removeAssetSync(file.toUtf8().constData()))
				++removed;
		}
	}
	report(MSG_INFO, files ? uiText("The road is removed with its mesh and %1 mesh files.", "Дорога удалена вместе с мешем и файлами мешей: %1.").arg(removed)
		: uiText("The road is removed with its mesh.", "Дорога удалена вместе с мешем."));
	return true;
}

void RoadBuilder::createRoad(const RoadSettings &start_settings)
{
	// An old road displays Off for compatibility. Only inherit an explicit
	// mode when starting a new road from it.
	const bool legacy = hasRoad() && !QJsonDocument::fromJson(saved_settings_).object().contains("terrain_mode");
	setAddingPoints(false);

	// A name no other road has, so that the files of the roads do not mix.
	const QString name = unique_road_name(QString::fromUtf8(ROOT_NODE_NAME));

	NodeDummyPtr root = NodeDummy::create();
	root->setName(name.toUtf8().constData());
	NodeDummyPtr path = NodeDummy::create();
	path->setName(CURVE_PATH_NODE_NAME);
	path->setWorldParent(root);
	NodeDummyPtr mesh = NodeDummy::create();
	mesh->setName(MESH_NODE_NAME);
	mesh->setWorldParent(root);
	if (const NodePtr parent = curveParent.node())
		root->setWorldParent(parent);

	root->setShowInEditorEnabledRecursive(true);
	root->setSaveToWorldEnabledRecursive(true);
	::UnigineEditor::Undo::apply(new ::UnigineEditor::CreateNodesAction(root));

	// Keep the full starting settings, including the preset's output folder.
	// Generate chooses a unique file name for the new road in that folder.
	root_ = root;
	settings_ = limited(start_settings);
	surface_signature_.clear();
	if (legacy) settings_.terrain_mode = TerrainMode::Auto;
	editor_.setRoot(root_);
	editor_.setClosed(settings_.closed);
	editor_.setSurfaceFilter(settings_.ground);
	save_settings(false);
	grid_state_.clear();
	rebuild_grid();
	discard_if_empty_ = true;

	Vector<NodePtr> selection;
	selection.append(root);
	::UnigineEditor::SelectionAction::applySelection(new SelectorNodes(selection));

	notify_changed();
}

void RoadBuilder::setAddingPoints(bool adding)
{
	setProfileCapture(-1);
	if (adding && !hasRoad())
	{
		report(MSG_WARNING, uiText("Create a road or select an existing one first.", "Сначала создайте дорогу или выделите существующую."));
		adding = false;
	}
	if (editor_.isAddingPoints() == adding)
		return;

	editor_.setAddingPoints(adding);

	// A road made by New Road is not kept if adding points to it is over before it
	// got a single one.
	if (!adding && discard_if_empty_)
	{
		discard_if_empty_ = false;
		if (hasRoad() && getNumPoints() == 0)
		{
			const NodePtr root = root_;
			root_ = NodePtr();
			editor_.setRoot(NodePtr());
			grid_ = RoadGrid();
			grid_state_.clear();
			::UnigineEditor::Undo::apply(new ::UnigineEditor::RemoveNodesAction(root));
			removed_root_ = root;
			removed_root_frames_ = 0;
			report(MSG_INFO, uiText("The new road got no points and was removed.",
				"У новой дороги не появилось ни одной точки - она удалена."));
		}
	}
	notify_changed();
}

void RoadBuilder::setSettings(const RoadSettings &new_settings, bool merge)
{
	// Made into something else with the default length of the pieces: the default of
	// the new output.
	RoadSettings settings = new_settings;
	if (settings.output != settings_.output && settings.piece_length == defaultPieceLength(settings_.output))
		settings.piece_length = defaultPieceLength(settings.output);
	update_settings(limited(settings));
	if (hasRoad())
		save_settings(true,merge);
	notify_changed();
}

void RoadSettings::resolveTerrainLayer()
{
	if (output == ROAD_OUTPUT_TERRAIN && terrain_layer.isEmpty() && !new_terrain_layer)
		terrain_layer = RoadLayer::worldDefault();
}

void RoadBuilder::update_settings(const RoadSettings &settings, SetPiecesAction *pieces)
{
	setProfileCapture(-1);
	const SurfaceFilter old_ground = settings_.ground;
	const bool decal_changed = settings.decal_depth != settings_.decal_depth
		|| settings.decal_visible_distance != settings_.decal_visible_distance
		|| settings.decal_fade_distance != settings_.decal_fade_distance;
	settings_ = settings;
	settings_.resolveTerrainLayer();
	surface_signature_.clear();
	terrain_filter_dirty_ = true;
	// The decals that are there get them at once: no Generate is needed.
	if (decal_changed && hasRoad())
		apply_decal_settings(pieces);
	editor_.setClosed(settings_.closed);
	editor_.setSurfaceFilter(settings_.ground);
	// Other surfaces to lie on: the heights found so far are not those.
	if (old_ground.surface_types != settings_.ground.surface_types || old_ground.only_immovable != settings_.ground.only_immovable
		|| old_ground.only_intersection != settings_.ground.only_intersection)
		ground_cache_.clear();
}

void RoadBuilder::resetSettings()
{
	RoadSettings settings;
	settings.closed = settings_.closed;
	settings.material = settings_.material;
	settings.folder = settings_.folder;
	settings.terrain_layer = settings_.terrain_layer;
	settings.new_terrain_layer = settings_.new_terrain_layer;
	// What the road is made into and of, too.
	settings.output = settings_.output;
	settings.piece_length = defaultPieceLength(settings.output);
	settings.bend_parts = settings_.bend_parts;
	settings.bend_forward = settings_.bend_forward;
	settings.bend_up = settings_.bend_up;
	settings.bend_merge_materials = settings_.bend_merge_materials;
	settings.bend_mesh_angle = settings_.bend_mesh_angle;
	setSettings(settings);
	report(MSG_INFO, QString());
}

////////////////////////////////////////////////////////////////////////////////
// Settings, kept in the data of the root node as JSON.
////////////////////////////////////////////////////////////////////////////////
namespace
{
RoadSettings settings_from_json(const QJsonObject &json)
{
	const RoadSettings defaults;
	RoadSettings settings;
	settings.width = float(json.value("width").toDouble(defaults.width));
	settings.columns = json.value("columns").toInt(defaults.columns);
	settings.step = float(json.value("step").toDouble(defaults.step));
	settings.max_angle = float(json.value("max_angle").toDouble(defaults.max_angle));
	settings.closed = json.value("closed").toBool(defaults.closed);
	settings.terrain_mode = TerrainMode(std::clamp(json.value("terrain_mode").toInt(0), 0, int(TerrainMode::Full)));
	settings.terrain_layer = json.value("terrain_layer").toString();
	settings.new_terrain_layer = settings.terrain_layer.isEmpty() && json.value("new_terrain_layer").toBool();
	settings.smoothing = RoadSmoothing::read(json.value("smoothing").toObject());
	settings.surface = RoadSurface::read(json.value("surface").toObject());
	settings.cut_height = json.value("cut_height").toDouble(defaults.cut_height);
	settings.cut_margin = json.value("cut_margin").toDouble(defaults.cut_margin);
	settings.cut_bit = json.value("cut_bit").toInt(defaults.cut_bit);
	settings.cut_clutter = json.value("cut_clutter").toBool(defaults.cut_clutter);
	settings.cut_clusters = json.value("cut_clusters").toBool(defaults.cut_clusters);
	settings.snap_to_ground = json.value("snap_to_ground").toBool(defaults.snap_to_ground);
	settings.ground_offset = float(json.value("ground_offset").toDouble(defaults.ground_offset));
	settings.uv_length = float(json.value("uv_length").toDouble(defaults.uv_length));
	settings.uv_width = float(json.value("uv_width").toDouble(defaults.uv_width));
	settings.uv_rotation = float(json.value("uv_rotation").toDouble(defaults.uv_rotation));
	settings.piece_length = float(json.value("piece_length").toDouble(defaults.piece_length));
	settings.output = RoadOutput(qBound(int(ROAD_OUTPUT_MESH), json.value("output").toInt(defaults.output), int(ROAD_OUTPUT_TERRAIN)));
	settings.bend_forward = AxisDirection(json.value("bend_forward").toInt(json.value("bend_axis").toInt(defaults.bend_forward)));
	settings.bend_up = AxisDirection(json.value("bend_up").toInt(defaults.bend_up));
	settings.bend_merge_materials = json.value("bend_merge_materials").toBool(defaults.bend_merge_materials);
	settings.bend_mesh_angle = float(json.value("bend_mesh_angle").toDouble(defaults.bend_mesh_angle));
	const QJsonValue parts = json.value("bend_parts");
	for (const QJsonValue &item : parts.toArray())
		settings.bend_parts.append(bend_part_from_json(item.toObject()));
	// The builds before took one pattern, one start and one end.
	if (parts.isObject())
	{
		for (int r = 0; r < 3; ++r)
		{
			const QJsonObject item = parts.toObject().value(QString::fromUtf8(BEND_ROLE_KEYS[r])).toObject();
			if (item.value("source").toString().isEmpty())
				continue;
			RoadBendPart part = bend_part_from_json(item);
			part.role = RoadBendRole(r);
			settings.bend_parts.append(part);
		}
	}
	if (parts.isUndefined() && !json.value("bend_source").toString().isEmpty())
	{
		RoadBendPart part;
		part.source = json.value("bend_source").toString();
		part.source_kind = json.value("bend_source_kind").toInt();
		part.source_name = json.value("bend_source_name").toString();
		settings.bend_parts.append(part);
	}
	settings.decal_depth = float(json.value("decal_depth").toDouble(defaults.decal_depth));
	settings.decal_lift = float(json.value("decal_lift").toDouble(defaults.decal_lift));
	settings.decal_visible_distance = float(json.value("decal_visible_distance").toDouble(defaults.decal_visible_distance));
	settings.decal_fade_distance = float(json.value("decal_fade_distance").toDouble(defaults.decal_fade_distance));
	settings.ground.surface_types = json.value("ground_types").toInt(defaults.ground.surface_types);
	settings.ground.only_immovable = json.value("ground_immovable").toBool(defaults.ground.only_immovable);
	settings.ground.only_intersection = json.value("ground_intersection").toBool(defaults.ground.only_intersection);
	settings.inner_round = float(json.value("inner_round").toDouble(defaults.inner_round));
	settings.roll = float(json.value("roll").toDouble(defaults.roll));
	settings.side_offset = float(json.value("side_offset").toDouble(defaults.side_offset));
	settings.vertex_colors = json.value("vertex_colors").toBool(defaults.vertex_colors);
	settings.color_edge = float(json.value("color_edge").toDouble(defaults.color_edge));
	settings.color_start_fade = float(json.value("color_start_fade").toDouble(defaults.color_start_fade));
	settings.color_end_fade = float(json.value("color_end_fade").toDouble(defaults.color_end_fade));
	settings.color_green = RoadGreenMode(json.value("color_green").toInt(defaults.color_green));
	settings.color_noise_size = float(json.value("color_noise_size").toDouble(defaults.color_noise_size));
	settings.color_noise_clip = float(json.value("color_noise_clip").toDouble(defaults.color_noise_clip));
	settings.material = json.value("material").toString();
	settings.folder = json.value("folder").toString();

	return limited(settings);
}

} // namespace

QJsonObject RoadDetail::settings_to_json(const RoadSettings &settings)
{
	QJsonObject json;
	json.insert("width", double(settings.width));
	json.insert("columns", settings.columns);
	json.insert("step", double(settings.step));
	json.insert("max_angle", double(settings.max_angle));
	json.insert("closed", settings.closed);
	json.insert("terrain_mode", int(settings.terrain_mode));
	if (!settings.terrain_layer.isEmpty()) json.insert("terrain_layer", settings.terrain_layer);
	else if (settings.new_terrain_layer) json.insert("new_terrain_layer", true);
	json.insert("smoothing", settings.smoothing.json());
	if (settings.surface.enabled || settings.surface.green != 100 || settings.surface.blue != 100
		|| settings.surface.curves != RoadSurface{}.curves)
		json.insert("surface", settings.surface.json());
	json.insert("cut_height", settings.cut_height);
	json.insert("cut_margin", settings.cut_margin);
	json.insert("cut_bit", settings.cut_bit);
	json.insert("cut_clutter", settings.cut_clutter);
	json.insert("cut_clusters", settings.cut_clusters);
	json.insert("snap_to_ground", settings.snap_to_ground);
	json.insert("ground_offset", double(settings.ground_offset));
	json.insert("uv_length", double(settings.uv_length));
	json.insert("uv_width", double(settings.uv_width));
	json.insert("uv_rotation", double(settings.uv_rotation));
	json.insert("piece_length", double(settings.piece_length));
	json.insert("output", int(settings.output));
	json.insert("bend_merge_materials", settings.bend_merge_materials);
	json.insert("bend_mesh_angle", double(settings.bend_mesh_angle));
	json.insert("bend_forward", int(settings.bend_forward));
	json.insert("bend_up", int(settings.bend_up));
	QJsonArray parts;
	for (const RoadBendPart &part : settings.bend_parts)
	{
		QJsonObject item;
		item.insert("source", part.source);
		item.insert("kind", part.source_kind);
		item.insert("name", part.source_name);
		item.insert("role", QString::fromUtf8(BEND_ROLE_KEYS[part.role]));
		item.insert("scale_x", double(part.scale.x));
		item.insert("scale_y", double(part.scale.y));
		item.insert("scale_z", double(part.scale.z));
		item.insert("length", double(part.length));
		item.insert("auto_length", part.auto_length);
		item.insert("count", part.count);
		parts.append(item);
	}
	json.insert("bend_parts", parts);
	json.insert("decal_depth", double(settings.decal_depth));
	json.insert("decal_lift", double(settings.decal_lift));
	json.insert("decal_visible_distance", double(settings.decal_visible_distance));
	json.insert("decal_fade_distance", double(settings.decal_fade_distance));
	json.insert("ground_types", settings.ground.surface_types);
	json.insert("ground_immovable", settings.ground.only_immovable);
	json.insert("ground_intersection", settings.ground.only_intersection);
	json.insert("inner_round", double(settings.inner_round));
	json.insert("roll", double(settings.roll));
	json.insert("side_offset", double(settings.side_offset));
	json.insert("vertex_colors", settings.vertex_colors);
	json.insert("color_edge", double(settings.color_edge));
	json.insert("color_start_fade", double(settings.color_start_fade));
	json.insert("color_end_fade", double(settings.color_end_fade));
	json.insert("color_green", int(settings.color_green));
	json.insert("color_noise_size", double(settings.color_noise_size));
	if (settings.color_noise_clip > 0) json.insert("color_noise_clip", double(settings.color_noise_clip));
	json.insert("material", settings.material);
	json.insert("folder", settings.folder);
	return json;
}

QJsonObject RoadSettings::presetJson() const
{
	auto json = settings_to_json(*this);
	json.remove("terrain_layer");
	json.remove("new_terrain_layer");
	json.remove("closed");
	return json;
}

QJsonObject RoadBuilder::presetSettings() const
{
	auto json = settings_.presetJson();
	// An artist may have changed the material on the generated pieces.
	// Use the one shown in the Material field, even when the saved GUID differs.
	if (settings_.output == ROAD_OUTPUT_BENT)
		json.insert("material", QString());
	else if (hasRoad())
	{
		const bool decal = isDecalOutput(settings_.output);
		const MaterialPtr material = piece_material(decal ? Node::DECAL_MESH : Node::OBJECT_MESH_STATIC);
		if (material)
		{
			const auto file = material->getFileGUID();
			const auto fallback = default_road_material(decal);
			if (fallback && material->getGUID() == fallback->getGUID())
			{
				// Keep a missing reference visible instead of silently baking the fallback.
				if (!settings_.material.isEmpty() && Materials::findMaterialByFileGUID(guidOf(settings_.material)))
					json.insert("material", QString());
			} else if (file.isValid())
				json.insert("material", QString::fromUtf8(file.makeString().get()));
		}
	}
	return json;
}

QString RoadBuilder::applyPreset(const QJsonObject &preset)
{
	RoadSettings settings = settings_from_json(preset);
	if (settings.presetJson() != preset)
		return uiText("Invalid or incompatible road preset.", "Повреждённый или несовместимый пресет дороги.");
	// Folder is relative to data. Empty means the world default, "." means data itself.
	const QString &folder = settings.folder;
	if (!folder.isEmpty() && (QDir::isAbsolutePath(folder) || folder.contains(':') || folder.contains('\\')
		|| folder == ".." || folder.startsWith("../") || QDir::cleanPath(folder) != folder))
		return uiText("The preset folder must be inside the project's data folder.",
			"Папка пресета должна находиться внутри папки data проекта.");
	settings.closed = settings_.closed;
	settings.terrain_layer = settings_.terrain_layer;
	settings.new_terrain_layer = settings_.new_terrain_layer;
	MaterialPtr material;
	if (settings.output != ROAD_OUTPUT_BENT)
	{
		const bool decal = isDecalOutput(settings.output);
		material = settings.material.isEmpty() ? default_road_material(decal)
			: Materials::findMaterialByFileGUID(guidOf(settings.material));
		if (!material_suits(material, decal ? Node::DECAL_MESH : Node::OBJECT_MESH_STATIC))
			return uiText("The preset material is missing or incompatible. No changes were made.",
				"Материал пресета не найден или несовместим. Настройки не изменены.");
	}

	const bool active = hasRoad();
	if (active) ::UnigineEditor::Undo::begin();
	// Presets already have a piece length for their output type. Do not
	// run the heuristic for switching the output with the Mesh/Decal buttons.
	// The page may be closed or show another road when Undo runs.
	auto pieces = std::make_unique<SetPiecesAction>();
	update_settings(settings, pieces.get());
	if (!pieces->isEmpty()) ::UnigineEditor::Undo::apply(pieces.release());
	++settings_revision_;
	preview_dirty_ = true;
	if (active)
	{
		save_settings(true, false);
		if (material) apply_material(material);
		::UnigineEditor::Undo::commit();
	}
	report(MSG_INFO, QString());
	notify_changed();
	return {};
}

void RoadBuilder::load_settings()
{
	surface_signature_.clear();
	setProfileCapture(-1);
	terrain_filter_dirty_ = true;
	const char *data = root_->getData(SETTINGS_DATA);
	saved_settings_ = QByteArray(data ? data : "");
	++settings_revision_;
	const QJsonObject json = QJsonDocument::fromJson(saved_settings_).object();
	damaged_settings_ = json.isEmpty() && !saved_settings_.isEmpty();
	if (damaged_settings_)
		report(MSG_WARNING, uiText("Damaged road settings. Restore the record or choose a preset.",
			"Настройки дороги повреждены. Восстановите данные или выберите пресет."));

	// The same limits as for the values set from the page: a damaged record must not
	// make a grid of millions of rows. Another ground to lie on (an undo of Lay On):
	// the heights found so far are not those.
	const SurfaceFilter old_ground = settings_.ground;
	settings_ = settings_from_json(json);
	settings_.resolveTerrainLayer();
	if (old_ground.surface_types != settings_.ground.surface_types || old_ground.only_immovable != settings_.ground.only_immovable
		|| old_ground.only_intersection != settings_.ground.only_intersection)
		ground_cache_.clear();
	editor_.setSurfaceFilter(settings_.ground);
}

void RoadBuilder::save_settings(bool undoable, bool merge)
{
	if (!root_ || root_.isDeleted())
		return;

	damaged_settings_ = false;
	SetNodeDataAction::saveSettings(root_, SETTINGS_DATA, settings_to_json(settings_), saved_settings_, undoable, merge);
}

////////////////////////////////////////////////////////////////////////////////
// The grid.
////////////////////////////////////////////////////////////////////////////////
QByteArray RoadBuilder::snapshot(bool as_saved, QByteArray *filter) const
{
	QByteArray state;
	const NodePtr path = editor_.getPathNode();
	if (!path)
		return state;

	putBytes(state, double(isOldCurve()));
	putBytes(state, double(settings_.width));
	putBytes(state, double(settings_.columns));
	putBytes(state, double(settings_.step));
	putBytes(state, double(settings_.max_angle));
	putBytes(state, double(settings_.closed));
	if (settings_.cut_clusters || settings_.cut_clutter)
	{
		putBytes(state, double(settings_.cut_clusters));
		putBytes(state, double(settings_.cut_clutter));
		putBytes(state, double(settings_.cut_bit));
		putBytes(state, double(settings_.cut_margin));
		putBytes(state, double(settings_.cut_height));
	}
	putBytes(state, double(settings_.snap_to_ground));
	putBytes(state, double(settings_.ground_offset));
	putBytes(state, double(settings_.uv_length));
	putBytes(state, double(settings_.uv_width));
	putBytes(state, double(settings_.uv_rotation));
	putBytes(state, double(settings_.piece_length));
	putBytes(state, double(settings_.output));
	if (filter)
	{
		// Changing layers changes the source heights. A filter edit only
		// changes how those heights are used.
		state.append(settings_.terrain_layer.toUtf8()).append('|');
		filter->clear();
	}
	if (settings_.output == ROAD_OUTPUT_TERRAIN || (filter && view_ == ROAD_VIEW_TERRAIN))
	{
		auto &target = filter ? *filter : state;
		putBytes(target, double(settings_.terrain_mode));
		if (settings_.usesSurfaceProfile())
		{
			const bool fade = settings_.color_edge > 0 || (!settings_.closed
				&& (settings_.color_start_fade > 0 || settings_.color_end_fade > 0));
			if (surface_signature_.isEmpty())
				surface_signature_ = QJsonDocument(settings_.surface.json()).toJson(QJsonDocument::Compact);
			target.append(fade ? "bezier-r:" : "bezier:").append(surface_signature_);
		}
		if (!filter) target.append(settings_.terrain_layer.toUtf8()).append('|');
		const auto defaults = smoothing_data(settings_.smoothing);
		target.append(defaults);
		for (int i = 0; i < path->getNumChildren(); ++i)
		{
			target.append('|');
			const auto point = path->getChild(i);
			const char *data = point->getData(POINT_TERRAIN_DATA);
			if (filter)
			{
				if (data) target.append(data);
			} else
				target.append(data && *data ? smoothing_data(point_smoothing(point, settings_.smoothing)) : defaults);
		}
	}
	putBytes(state, double(settings_.decal_lift));
	putBytes(state, double(settings_.ground.surface_types));
	putBytes(state, double(settings_.ground.only_immovable));
	putBytes(state, double(settings_.ground.only_intersection));
	putBytes(state, double(settings_.inner_round));
	putBytes(state, double(settings_.roll));
	putBytes(state, double(settings_.side_offset));
	// Keep the old signature for roads that already wrote colors. Profile-only
	// roads now depend on the same sampling settings, but export white vertices.
	if (settings_.usesColorMasks())
	{
		if (!settings_.vertex_colors) state.append("profile-masks");
		putBytes(state, double(settings_.color_edge));
		putBytes(state, double(settings_.color_start_fade));
		putBytes(state, double(settings_.color_end_fade));
		putBytes(state, double(settings_.color_green));
		putBytes(state, double(settings_.color_noise_size));
		if (settings_.color_noise_clip > 0) putBytes(state, double(settings_.color_noise_clip));
	}
	if (settings_.output == ROAD_OUTPUT_BENT)
	{
		putBytes(state, double(settings_.bend_merge_materials));
		putBytes(state, double(settings_.bend_mesh_angle));
		putBytes(state, double(settings_.bend_forward));
		putBytes(state, double(settings_.bend_up));
		for (const RoadBendPart &part : settings_.bend_parts)
		{
			state.append(part.source.toUtf8()).append('|');
			// The mesh as it is now: a road made before its asset was changed is outdated.
			state.append(bend_sources_.value(part.source).fingerprint);
			putBytes(state, double(part.role));
			putBytes(state, double(part.count));
			putBytes(state, Math::Vec3(part.scale));
			putBytes(state, part.auto_length ? -1.0 : double(part.length));
		}
	}
	// The bytes without 'as_saved' are not to change: the roads generated by the builds
	// before have their hash.
	const Math::Mat4 saved_path = as_saved ? saved_world_transform(path) : Math::Mat4_identity;
	for (int i = 0, num = path->getNumChildren(); i < num; ++i)
	{
		const NodePtr point = path->getChild(i);
		const Math::Mat4 transform = as_saved ? saved_path * saved_local_transform(point) : point->getWorldTransform();
		putBytes(state, as_saved ? Math::Vec3(transform.getColumn3(3)) : Math::Vec3(point->getWorldPosition()));
		putBytes(state, double(isCornerPoint(point)));
		putBytes(state, double(isPointFlag(point, CURVE_OFF_GROUND_DATA)));
		putBytes(state, Math::Vec3(transform.getColumn3(2)));
		putBytes(state, point_width(point));
	}
	return state;
}

bool RoadBuilder::isGroundFromTerrain() const
{
	const SurfaceFilter &ground = settings_.ground;
	return ground.surface_types == SurfaceFilter::TERRAIN && !ground.only_immovable && !ground.only_intersection
		&& Landscape::getActiveTerrain();
}

void RoadBuilder::refreshGround()
{
	ground_cache_.clear();
	grid_state_.clear();
	notify_changed();
}

void RoadBuilder::setView(RoadView view)
{
	if (view_ == view) return;
	view_ = view;
	// Keep the last measured numbers in Result when leaving the overlay.
	if (view != ROAD_VIEW_TERRAIN && settings_.output == ROAD_OUTPUT_TERRAIN)
	{
		preview_dirty_ = true;
		return;
	}
	terrain_ = {};
	visible_terrain_ = {};
	terrain_dirty_ = true;
	terrain_error_.clear();
	preview_dirty_ = true;
}

void RoadBuilder::prepare_terrain()
{
	const auto path = editor_.getPathNode();
	terrain_ = {};
	visible_terrain_ = {};
	terrain_error_.clear();
	terrain_dirty_ = false;
	terrain_filter_dirty_ = true;
	if (!Landscape::getActiveTerrain())
		terrain_error_ = uiText("No active Landscape Terrain.", "Нет активного Landscape Terrain.");
	else if (settings_.output == ROAD_OUTPUT_BENT && bend_.isEmpty())
		terrain_error_ = uiText("Choose a valid bent mesh first.", "Сначала выберите меш для изгиба.");
	else
	{
		const auto points = editor_.getPoints();
		auto m = measure(points);
		offset_measured(m, double(settings_.side_offset), points.closed);
		QVector<double> left, right, roll;
		const bool bent = settings_.output == ROAD_OUTPUT_BENT;
		for (int i = 0; i < points.count(); ++i)
		{
			const double scale = point_width(path->getChild(i));
			left.append(scale * (bent ? bend_.left_extent : settings_.width * 0.5));
			right.append(scale * (bent ? bend_.right_extent : settings_.width * 0.5));
			roll.append(points.rolls[i] + settings_.roll);
		}
		terrain_.prepare(m.samples, m.point_samples, left, right, roll, points.off_ground, points.closed);
		if (terrain_.rows.isEmpty())
			terrain_error_ = uiText("The road has no horizontal length.", "У дороги нет длины в плане.");
	}
}

void RoadBuilder::ground_heights(const QVector<Math::Vec3> &points, QVector<double> &heights) const
{
	const int count = int(points.size());
	heights.resize(count);
	if (ground_cache_.size() > MAX_GROUND_CACHE)
		ground_cache_.clear();

	// What is known already.
	const bool from_terrain = isGroundFromTerrain();
	QVector<int> missing;
	for (int i = 0; i < count; ++i)
	{
		const auto it = ground_cache_.constFind(ground_key(points[i], !from_terrain));
		if (it != ground_cache_.constEnd())
			heights[i] = *it;
		else
			missing.append(i);
	}
	if (missing.isEmpty())
		return;

	if (from_terrain)
	{
		for (int first = 0; first < missing.size(); first += FETCH_BATCH)
			fetch_terrain(points, heights, first, qMin(FETCH_BATCH, int(missing.size()) - first), &missing);
	} else
	{
		// A ray down at every point. The road itself, its old mesh and its preview
		// included, is looked through: on its own preview the road would rise a little
		// with every change, and a ray tests every triangle of that one big mesh.
		Vector<NodePtr> ignore;
		ignore.append(root_);
		if (preview_ && !preview_.isDeleted())
			ignore.append(preview_);
		for (int i : missing)
		{
			const Math::Vec3 above = points[i] + Math::Vec3(0.0, 0.0, SNAP_UP);
			const Math::Vec3 below = points[i] - Math::Vec3(0.0, 0.0, SNAP_DOWN);
			const SurfaceHit hit = raycastSurface(above, below, settings_.ground, ignore);
			heights[i] = hit.found ? double(hit.point.z) : NO_GROUND;
		}
	}

	for (int i : missing)
		ground_cache_.insert(ground_key(points[i], !from_terrain), heights[i]);
}

void RoadBuilder::update_grid_hashes()
{
	grid_hash_ = state_hash(snapshot(true));
	grid_old_hash_ = state_hash(snapshot());
}

void RoadBuilder::rebuild_grid(bool on_ground)
{
	terrain_dirty_ = !generating_terrain_;
	grid_ = RoadGrid();
	midpoint_normals_.clear();
	bend_ = RoadBend();
	cutout_ = RoadGrid();
	clutter_ribbon_ = RoadGrid();
	margin_preview_ = {};
	preview_dirty_ = true;
	// Before the state is taken: it has the meshes to bend in it.
	if (settings_.output == ROAD_OUTPUT_BENT)
		load_bend_parts();
	grid_state_ = snapshot(false, &terrain_filter_state_);
	update_grid_hashes();
	grid_draft_ = !on_ground && settings_.snap_to_ground && settings_.output != ROAD_OUTPUT_BENT;

	const CurvePoints points = editor_.getPoints();
	if (points.spans() == 0)
		return;

	Measured measured = measure(points);
	offset_measured(measured, double(settings_.side_offset), points.closed);
	if (measured.distances.last() < 1e-6)
		return;

	PointValues values;
	const NodePtr path = editor_.getPathNode();
	for (int i = 0; i < points.count(); ++i)
	{
		values.widths.append(point_width(path->getChild(i)));
	}

	// Subdivide uses t = 0.5, which need not be halfway along the arc.
	const auto midpoint_distance = [&](int span) {
		const int sample = (measured.point_samples[span] + measured.point_samples[span + 1]) / 2;
		return measured.distances[sample];
	};

	// A bent mesh follows the curve itself: no grid, no ground.
	if (settings_.output == ROAD_OUTPUT_BENT)
	{
		rebuild_bend(points, values.widths, measured.point_samples, measured.samples, measured.distances);
		if (!bend_.isEmpty())
		{
			for (int span = 0; span < points.spans(); ++span)
				midpoint_normals_.append(bend_frame(midpoint_distance(span)).up);
			rebuild_cutout();
		}
		return;
	}

	bool too_many = false;
	QVector<Station> stations = place_stations(measured, points, values, settings_.step, settings_.max_angle, &too_many);
	if (too_many)
	{
		report(MSG_WARNING, uiText("The road would get more than %1 rows: make the Step or the Bend Angle larger.",
			"У дороги получилось бы больше %1 рядов: увеличьте «Шаг» или «Угол на поворотах».").arg(MAX_STATIONS));
		return;
	}
	const bool colors = settings_.usesColorMasks();
	if (colors) add_color_stations(stations, settings_, points.closed);
	add_cut_stations(stations, double(settings_.piece_length));
	if (stations.size() < 2)
		return;

	// The fade of R at the edges needs a column of vertices that far from each edge.
	const bool edge_columns = colors && settings_.color_edge > 0.0f;
	RoadGrid &grid = grid_;
	grid.columns = settings_.columns + (edge_columns ? 2 : 0);
	grid.stations = int(stations.size());
	grid.length = measured.distances.last();
	const int columns = grid.columns;
	const int row_size = columns + 1;
	grid.vertices.resize(grid.stations * row_size);
	grid.uvs.resize(grid.vertices.size());

	// Where every vertex of a row is across the road, from 0 on the left edge to 1 on
	// the right one; the edge columns of the vertex colors go in among the strips.
	QVector<double> across(grid.stations * row_size);
	QVector<double> edges(grid.stations, 0.0);
	QVector<double> row(row_size);
	for (int i = 0; i < grid.stations; ++i)
	{
		for (int j = 0; j <= settings_.columns; ++j)
			row[j] = double(j) / settings_.columns;
		if (edge_columns)
		{
			const double width = double(settings_.width) * stations[i].width;
			edges[i] = Math::clamp(double(settings_.color_edge) / qMax(width, 1e-6), 0.01, 0.5);
			row[settings_.columns + 1] = edges[i];
			row[settings_.columns + 2] = 1.0 - edges[i];
			std::sort(row.begin(), row.end());
			// An edge column on a line of the grid (Edge a whole number of strips), or the
			// two of them in the middle of a narrow road: the columns of one place are spread
			// over the strip after it instead of making strips of no width. The fade is
			// read from where the vertices are, so it stays as it is.
			const int last = row_size - 1;
			for (int k = 1; k < last;)
			{
				int end = k;
				while (end < last && row[end] - row[k - 1] < 1e-4)
					++end;
				const double from = row[k - 1];
				const double to = row[end];
				for (int m = k; m < end; ++m)
					row[m] = from + (to - from) * double(m - k + 1) / double(end - k + 1);
				k = end + 1;
			}
		}
		for (int j = 0; j <= columns; ++j)
			across[grid.index(i, j)] = row[j];
	}

	// The texture repeats a whole number of times around a closed road, so that it
	// meets itself where the road closes.
	double v_scale = 1.0 / double(settings_.uv_length);
	if (points.closed)
		v_scale = qMax(1.0, std::round(grid.length * v_scale)) / grid.length;

	const double uv_angle = double(settings_.uv_rotation) * Math::Consts::DEG2RAD_D;
	const double uv_cos = std::cos(uv_angle);
	const double uv_sin = std::sin(uv_angle);

	// The rows across the road. At a point where the curve bends, the row goes along
	// the bisector of the bend and is longer, so that the road keeps its width on both
	// sides of it (a mitre joint).
	QVector<Math::Vec3> forwards(grid.stations);
	QVector<Math::Vec3> rights(grid.stations);
	Math::Vec3 last_right(1.0, 0.0, 0.0);
	for (int i = 0; i < grid.stations; ++i)
	{
		const Station &station = stations[i];
		Math::Vec3 right_in = right_of(station.incoming);
		Math::Vec3 right_out = right_of(station.outgoing);
		if (Math::length2(right_in) == 0.0)
			right_in = Math::length2(right_out) > 0.0 ? right_out : last_right;
		if (Math::length2(right_out) == 0.0)
			right_out = right_in;
		Math::Vec3 right = unitOrZero(right_in + right_out);
		if (Math::length2(right) == 0.0)
			right = right_in;	// the road turns right back
		last_right = right;
		rights[i] = right;
		const double scale = 1.0 / qMax(double(Math::dot(right, right_in)), 1.0 / MITER_LIMIT);

		forwards[i] = unitOrZero(level(station.incoming) + level(station.outgoing));
		if (Math::length2(forwards[i]) == 0.0)
			forwards[i] = Math::Vec3(-right.y, right.x, 0.0);

		for (int j = 0; j <= columns; ++j)
		{
			const double f = across[grid.index(i, j)];
			const double offset = (f - 0.5) * double(settings_.width) * station.width * scale;
			grid.vertices[grid.index(i, j)] = station.position + right * Math::Scalar(offset);
			// Across the road U, along it V, then turned by uv_rotation. V goes back
			// along the road: in the engine V runs down the image (its own plane has
			// v = 1 - y), so with V going forward the texture lay mirrored and its
			// normal map turned inside out - unseen near the camera, plain in the
			// distance, on decals most of all.
			const double u = f * double(settings_.uv_width);
			const double v = -station.distance * v_scale;
			grid.uvs[grid.index(i, j)] = Math::vec2(float(u * uv_cos - v * uv_sin), float(u * uv_sin + v * uv_cos));
		}
	}

	// On a tight bend the inner edge gets sharp or would even fold over itself. That
	// part of the edge is laid anew along a smooth arc (see round_edge()), and the rows
	// are straight lines between the two edges again, so the grid fans out evenly
	// around the inner side of the bend.
	QVector<double> distances(grid.stations);
	for (int i = 0; i < grid.stations; ++i)
		distances[i] = stations[i].distance;
	for (int j : {0, columns})
	{
		QVector<Math::Vec3> edge(grid.stations);
		for (int i = 0; i < grid.stations; ++i)
			edge[i] = grid.vertices[grid.index(i, j)];
		round_edge(edge, forwards, distances, double(settings_.inner_round));
		for (int i = 0; i < grid.stations; ++i)
			grid.vertices[grid.index(i, j)] = edge[i];
	}
	for (int i = 0; i < grid.stations; ++i)
	{
		const Math::Vec3 left = grid.vertices[grid.index(i, 0)];
		const Math::Vec3 right = grid.vertices[grid.index(i, columns)];
		for (int j = 1; j < columns; ++j)
			grid.vertices[grid.index(i, j)] = left + (right - left) * Math::Scalar(across[grid.index(i, j)]);
	}

	// The vertex colors, while the vertices are where the curve has put them (the noise
	// keeps to the place, whatever the ground under it).
	if (colors)
	{
		grid.masks.resize(grid.vertices.size());
		const int count = points.count();
		const auto green_at_point = [count](int point) { return (point % qMax(count, 1)) % 2 == 0 ? 1.0 : 0.0; };
		const double start_fade = points.closed ? 0.0 : double(settings_.color_start_fade);
		const double end_fade = points.closed ? 0.0 : double(settings_.color_end_fade);
		const double clip = settings_.color_noise_clip / 100.;
		for (int i = 0; i < grid.stations; ++i)
		{
			const Station &station = stations[i];
			double ends = 1.0;
			if (start_fade > 0.0)
				ends = qMin(ends, station.distance / start_fade);
			if (end_fade > 0.0)
				ends = qMin(ends, (grid.length - station.distance) / end_fade);
			ends = Math::clamp(ends, 0.0, 1.0);

			const double f = Math::clamp(station.along, 0.0, 1.0);
			double green;
			if (settings_.color_green == ROAD_GREEN_TO_MIDDLE)
				green = 0.5 * (1.0 + std::cos(2.0 * Math::Consts::PI_D * f));
			else
			{
				const double from = green_at_point(station.span);
				const double to = green_at_point(station.span + 1);
				green = from + (to - from) * f * f * (3.0 - 2.0 * f);
			}

			for (int j = 0; j <= columns; ++j)
			{
				const int index = grid.index(i, j);
				double red = ends;
				if (edge_columns)
				{
					const double a = across[index];
					red *= Math::clamp(qMin(a, 1.0 - a) / edges[i], 0.0, 1.0);
				}
				const double noise = place_noise(grid.vertices[index], double(settings_.color_noise_size));
				const double blue = noise > clip ? (noise - clip) / (1. - clip) : 0.;
				grid.masks[index] = Math::vec4(float(red), float(green), float(blue), 1.0f);
			}
		}
		if (settings_.output == ROAD_OUTPUT_TERRAIN)
		{
			grid.color_across = std::move(across);
			grid.color_along.reserve(grid.stations);
			for (const auto &station : stations)
				grid.color_along.append(station.span+station.along);
		}
	}

	if (settings_.vertex_colors) grid.colors = grid.masks;
	else grid.colors.fill(Math::vec4(1.0f, 1.0f, 1.0f, 1.0f), grid.vertices.size());

	// The roll: every row leans about the curve, the right edge down for a positive
	// one. On the ground it shows only where the road keeps to the curve.
	for (int i = 0; i < grid.stations; ++i)
	{
		const double roll = (stations[i].roll + double(settings_.roll)) * Math::Consts::DEG2RAD_D;
		if (std::abs(roll) < 1e-6)
			continue;
		const double c = std::cos(roll);
		const double s = std::sin(roll);
		for (int j = 0; j <= columns; ++j)
		{
			Math::Vec3 &vertex = grid.vertices[grid.index(i, j)];
			const double offset = double(Math::dot(level(vertex - stations[i].position), rights[i]));
			vertex = vertex + rights[i] * Math::Scalar(offset * (c - 1.0)) - Math::Vec3(0.0, 0.0, Math::Scalar(offset * s));
		}
	}

	// Onto the ground. A decal mesh is lifted above it by half of its projection depth:
	// it is projected down from where it is, and the ground between its vertices may be
	// a little higher or lower than they are.
	// Near a point marked "off the ground" the road keeps to the height of the curve,
	// and goes over to the ground smoothly between such a point and an ordinary one.
	const bool decal = isDecalOutput(settings_.output);
	// The lift is everywhere, at the height of the curve too: the points are put on the
	// ground, and a mesh that goes through them flickers with it.
	const double lift = decal ? double(settings_.decal_lift) : double(settings_.ground_offset);
	const bool snap = (settings_.snap_to_ground || generating_terrain_) && on_ground;
	QVector<Math::Vec3> wanted;
	if (snap)
	{
		for (int i = 0; i < grid.stations; ++i)
		{
			if (stations[i].ground <= 0.0)
				continue;
			for (int j = 0; j <= columns; ++j)
				wanted.append(grid.vertices[grid.index(i, j)]);
		}
	}
	QVector<double> heights;
	if (generating_terrain_)
	{
		heights.resize(wanted.size());
		RoadLayer::withoutPrevious(root_,settings_.terrain_layer,[&]() {
			for (int k = 0; k < wanted.size(); k += FETCH_BATCH)
				fetch_terrain(wanted,heights,k,std::min(FETCH_BATCH,int(wanted.size())-k));
		});
	} else ground_heights(wanted, heights);
	int next_height = 0;
	for (int i = 0; i < grid.stations; ++i)
	{
		const double ground = snap ? stations[i].ground : 0.0;
		const int section = generating_terrain_ && ground > 0
			? terrain_.nearest(stations[i].position, stations[i].span) : -1;
		for (int j = 0; j <= columns; ++j)
		{
			Math::Vec3 &vertex = grid.vertices[grid.index(i, j)];
			const Math::Vec3 on_curve = vertex + Math::Vec3(0.0, 0.0, Math::Scalar(lift));
			if (ground <= 0.0)
			{
				vertex = on_curve;
				continue;
			}
			// No ground under the vertex: it stays at the height of the curve.
			double height = heights[next_height++];
			if (section >= 0 && hasGround(height))
				height = terrain_.project(section,vertex,height);
			const Math::Vec3 on_ground(vertex.x, vertex.y,
				Math::Scalar((hasGround(height) ? height : double(vertex.z)) + lift));
			vertex = on_curve + (on_ground - on_curve) * Math::Scalar(ground);
		}
	}

	// Pieces of about the same length, none longer than piece_length.
	grid.piece_starts.append(0);
	if (settings_.piece_length > 0.0f && grid.length > double(settings_.piece_length))
	{
		const int pieces = int(std::ceil(grid.length / double(settings_.piece_length)));
		for (int p = 1; p < pieces; ++p)
		{
			const double target = grid.length * double(p) / double(pieces);
			int best = grid.piece_starts.last() + 1;
			for (int i = best; i < grid.stations - 1; ++i)
			{
				if (std::abs(stations[i].distance - target) < std::abs(stations[best].distance - target))
					best = i;
			}
			if (best < grid.stations - 1 && best > grid.piece_starts.last())
				grid.piece_starts.append(best);
		}
	}

	// A decal piece of too many triangles is cut into equal parts.
	if (isDecalOutput(settings_.output))
	{
		const int max_rows = qMax(1, MAX_DECAL_TRIANGLES / (2 * columns));
		QVector<int> starts;
		for (int piece = 0; piece < grid.piece_starts.size(); ++piece)
		{
			const int first = grid.piece_starts[piece];
			const int rows = grid.pieceEnd(piece) - first;
			const int parts = qMax(1, (rows + max_rows - 1) / max_rows);
			for (int k = 0; k < parts; ++k)
				starts.append(first + rows * k / parts);
		}
		grid.piece_starts = starts;
	}
	grid.normals.resize(grid.vertices.size());
	// Normals from the neighbours in the grid, the whole road at once: the pieces it
	// is cut into join without a seam in the lighting.
	const bool closed = points.closed;
	for (int i = 0; i < grid.stations; ++i)
	{
		int previous = i - 1;
		int next = i + 1;
		if (closed)
		{
			// The last row is the first one again.
			if (previous < 0)
				previous = grid.stations - 2;
			if (next >= grid.stations)
				next = 1;
		} else
		{
			previous = qMax(previous, 0);
			next = qMin(next, grid.stations - 1);
		}
		for (int j = 0; j <= columns; ++j)
		{
			const Math::Vec3 along = grid.vertices[grid.index(next, j)] - grid.vertices[grid.index(previous, j)];
			const Math::Vec3 across = grid.vertices[grid.index(i, qMin(j + 1, columns))]
				- grid.vertices[grid.index(i, qMax(j - 1, 0))];
			Math::vec3 normal = Math::vec3(unitOrZero(Math::cross(across, along)));
			if (Math::length2(normal) < 0.5f)
				normal = Math::vec3(0.0f, 0.0f, 1.0f);
			grid.normals[grid.index(i, j)] = normal;
		}
	}

	// Interpolate the overlay normals at the centre of each span after
	// roll and ground projection. Hovering needs no additional terrain queries.
	const auto center_normal = [&](int row) {
		return (grid.normals[grid.index(row, columns / 2)]
			+ grid.normals[grid.index(row, (columns + 1) / 2)]) * 0.5f;
	};
	int lower_row = 0;
	for (int span = 0; span < points.spans(); ++span)
	{
		const double distance = midpoint_distance(span);
		while (lower_row + 2 < grid.stations && distances[lower_row + 1] < distance) ++lower_row;
		const double step = distances[lower_row + 1] - distances[lower_row];
		const float t = step > 1e-9 ? float(qBound(0.0, (distance - distances[lower_row]) / step, 1.0)) : 0.0f;
		midpoint_normals_.append(center_normal(lower_row) * (1.0f - t) + center_normal(lower_row + 1) * t);
	}

	rebuild_cutout();
}

bool RoadBuilder::isOutdated() const
{
	return hasRoad() && getNumPieces() > 0 && !is_up_to_date();
}

////////////////////////////////////////////////////////////////////////////////
// Every frame while the tool is active.
////////////////////////////////////////////////////////////////////////////////
static std::optional<Math::Vec3> profile_hit(QWidget *viewport, const QPointF &global)
{
	Math::Vec3 a,b;
	if (!viewport || !World::isLoaded() || !screenRay(viewport,viewport->mapFromGlobal(global),a,b)) return {};
	const auto terrain = Landscape::getActiveTerrain();
	if (!terrain) return {};
	SurfaceFilter filter;
	filter.surface_types = SurfaceFilter::TERRAIN;
	filter.look_through = true;
	const auto hit = raycastSurface(a,b,filter,{});
	if (!hit.found || !hit.allowed || !hit.object || hit.object->getID()!=terrain->getID()) return {};
	return hit.point;
}

bool RoadBuilder::eventFilter(QObject *watched, QEvent *event)
{
	if (!active_) return false;
	if (capture_release_ && event->type() == QEvent::MouseButtonPress)
		capture_release_ = false;
	if (capture_release_ && event->type() == QEvent::MouseButtonRelease && watched->isWidgetType()
		&& static_cast<QMouseEvent *>(event)->button() == Qt::LeftButton)
	{
		capture_release_ = false;
		return findViewportWidget(watched) != nullptr;
	}
	if (capture_layer_ >= 0)
	{
		if (event->type() == QEvent::KeyPress && static_cast<QKeyEvent *>(event)->key() == Qt::Key_Escape
			&& isEscapeFree(watched))
		{
			setProfileCapture(-1);
			return true;
		}
		if (event->type() != QEvent::MouseButtonPress && event->type() != QEvent::MouseButtonDblClick) return false;
		const auto *mouse = static_cast<QMouseEvent *>(event);
		auto *viewport = findViewportWidget(watched);
		if (!viewport || mouse->button()!=Qt::LeftButton || (mouse->modifiers() & Qt::AltModifier)) return false;
		capture_release_ = true;
		if (auto hit = profile_hit(viewport,mouse->globalPosition())) capture_profile_point(*hit);
		else report(MSG_WARNING,uiText("Click the active Landscape Terrain.","Щёлкните по активному Landscape Terrain."));
		return true;
	}
	if (!hasRoad())
		return false;

	if (event->type() == QEvent::KeyPress && isAddingPoints()
		&& static_cast<QKeyEvent *>(event)->key() == Qt::Key_Escape && isEscapeFree(watched))
	{
		setAddingPoints(false);
		return true;
	}
	return editor_.handleEvent(watched, event, CURVE_DRAW_STEPS, midpoint_normals_);
}

void RoadBuilder::update()
{
	if (!active_)
		return;

	if (removed_root_ && (removed_root_.isDeleted() || ++removed_root_frames_ >= 3))
	{
		removed_root_ = NodePtr();
		if (on_roads_changed)
			on_roads_changed();
	}

	// The road was deleted or its world closed.
	if (root_ && !hasRoad())
	{
		root_ = NodePtr();
		editor_.setRoot(NodePtr());
		grid_ = RoadGrid();
		bend_ = RoadBend();
		remove_preview();
		grid_state_.clear();
		setAddingPoints(false);
		notify_changed();
	}
	if (capture_layer_ >= 0)
	{
		if (!World::isLoaded() || !Landscape::getActiveTerrain()) setProfileCapture(-1);
		else
		{
			const QPoint cursor = QCursor::pos();
			const auto hit = profile_hit(findViewportWidget(QApplication::widgetAt(cursor)),cursor);
			MeasureTool::drawRuler(profile_start_ ? &*profile_start_ : nullptr,hit ? &*hit : nullptr);
		}
	}
	if (!hasRoad())
	{
		remove_preview();
		return;
	}

	// The settings in the road are not those last written or read: an undo or a redo
	// has put others there.
	{
		const char *data = root_->getData(SETTINGS_DATA);
		if (QByteArray(data ? data : "") != saved_settings_)
		{
			load_settings();
			editor_.setClosed(settings_.closed);
		if (!damaged_settings_) apply_decal_settings();
			// The material is not a part of the state of the grid: the preview gets it here.
			preview_dirty_ = true;
			notify_changed();
		}
	}

	if (capture_layer_ < 0) editor_.update();

	const bool mouse_held = QApplication::mouseButtons() & Qt::LeftButton;
	update_grid(mouse_held);
	update_preview();
	if (view_ == ROAD_VIEW_TERRAIN) update_terrain(mouse_held);
	draw();
}

void RoadBuilder::update_grid(bool mouse_held)
{
	// Not while a button is held: the point may be in the hands of the manipulator.
	if (!mouse_held)
		align_points();

	// With "snap after release" on, the road is not put on the ground while it is
	// changed with the mouse held, only when the button is let go.
	QByteArray filter;
	if (snapshot(false, &filter) != grid_state_)
	{
		rebuild_grid(!(snap_after_release_ && mouse_held));
		notify_changed();
	} else if (grid_draft_ && !mouse_held)
	{
		rebuild_grid();
		notify_changed();
	} else if (filter != terrain_filter_state_)
	{
		terrain_filter_state_ = filter;
		terrain_filter_dirty_ = true;
		if (settings_.output == ROAD_OUTPUT_TERRAIN) update_grid_hashes();
		notify_changed();
	}
}

void RoadBuilder::align_points()
{
	const NodePtr path = editor_.getPathNode();
	if (!path)
		return;

	// Only the points that look elsewhere are turned: a turn about the vertical (or
	// a tilt along the road) means nothing to the road, the roll is kept. This is not
	// an undo step - the points only follow the curve, as the objects of a path do.
	const double aligned = std::cos(0.5 * Math::Consts::DEG2RAD_D);
	const CurvePoints points = editor_.getPoints();
	for (int i = 0; i < points.count(); ++i)
	{
		const NodePtr point = path->getChild(i);
		const Math::Vec3 forward = unitOrZero(level(points.direction(i)));
		if (Math::length2(forward) == 0.0)
			continue;
		const Math::Mat4 transform = point->getWorldTransform();
		const Math::Vec3 y_axis = unitOrZero(Math::Vec3(transform.getColumn3(1)));
		if (double(Math::dot(y_axis, forward)) >= aligned)
			continue;
		point->setWorldTransform(Math::translate(point->getWorldPosition())
			* Math::Mat4(curvePointBasis(forward, points.rolls[i]) * Math::scale(point->getWorldScale())));
	}
}

void RoadBuilder::draw() const
{
	if (view_ == ROAD_VIEW_GRID || view_ == ROAD_VIEW_MARGIN)
	{
		const Math::vec4 border(0.05f, 1.0f, 0.76f, 1.0f);
		const Math::vec4 stripe(0.05f, 1.0f, 0.76f, 0.45f);
		for (const auto &line : margin_preview_.hatching)
			Visualizer::renderLine3D(line.first, line.second, stripe, 0.0f, false);
		const Math::vec4 section(0.05f, 1.0f, 0.76f, 0.8f);
		for (const auto &line : margin_preview_.sections)
			Visualizer::renderLine3D(line.first, line.second, section, 0.0f, false);
		for (const auto &line : margin_preview_.outline)
			Visualizer::renderLine3D(line.first, line.second, border, 0.0f, false);
		// In Grid the road already has orange edges, except for bent meshes.
		if (view_ == ROAD_VIEW_MARGIN || !bend_.isEmpty())
			for (const auto &line : margin_preview_.inner_edges)
				Visualizer::renderLine3D(line.first, line.second, border, 0.0f, false);
	}

	if (view_ == ROAD_VIEW_TERRAIN && !terrain_dirty_ && settings_.hasTerrainEffect())
		visible_terrain_.draw();
	const bool show_grid = view_ != ROAD_VIEW_CURVE && view_ != ROAD_VIEW_MARGIN && view_ != ROAD_VIEW_TERRAIN;
	// The grid the mesh is going to have: the edges of the road orange, the lines of
	// the grid along and across it dim blue, the joints of the pieces yellow.
	const RoadGrid &grid = grid_;
	// The joints of the copies of a bent mesh, dim blue lines; where it is cut into
	// pieces, a yellow section.
	if (show_grid && !bend_.isEmpty())
	{
		const Math::vec4 copy_color(0.45f, 0.65f, 0.9f, 0.8f);
		const Math::vec4 joint_color(1.0f, 0.9f, 0.2f, 1.0f);
		const Math::vec4 section_color(1.0f, 0.9f, 0.2f, 0.3f);
		for (int copy = 0; copy <= bend_.copies.size(); ++copy)
		{
			const double distance = copy < bend_.copies.size() ? bend_.copies[copy].start : bend_.length;
			const BendFrame f = bend_frame(distance);
			const Math::Vec3 right = Math::Vec3(f.right * f.width);
			const Math::Vec3 left_point = f.position - right * Math::Scalar(bend_.left_extent);
			const Math::Vec3 right_point = f.position + right * Math::Scalar(bend_.right_extent);
			if (!(bend_.piece_starts.contains(copy) && copy > 0))
			{
				Visualizer::renderLine3D(left_point, right_point, copy_color, 0.0f, false);
				continue;
			}
			// Where the mesh is cut into pieces: the section of the copies there, a
			// plane as wide and as high as they are.
			const Math::Vec3 low = Math::Vec3(f.up) * Math::Scalar(bend_.up_min);
			const Math::Vec3 high = Math::Vec3(f.up) * Math::Scalar(qMax(bend_.up_max, bend_.up_min + 0.01));
			const Math::Vec3 corners[4] = {left_point + low, right_point + low, right_point + high, left_point + high};
			Visualizer::renderQuad3D(corners[0], corners[1], corners[2], corners[3], section_color, 0.0f, false);
			for (int k = 0; k < 4; ++k)
				Visualizer::renderLine3D(corners[k], corners[(k + 1) % 4], joint_color, 0.0f, false);
		}
	}
	// The grid filled with the vertex colors: every cell in small quads, the color of
	// each blended from the corners of the cell, as the GPU blends it over the mesh.
	const bool color_view = view_ >= ROAD_VIEW_COLOR_R && view_ <= ROAD_VIEW_COLOR_RGB;
	if (color_view && !grid.isEmpty() && grid.masks.size() == grid.vertices.size())
	{
		const auto shown = [this](const Math::vec4 &c) {
			switch (view_)
			{
				case ROAD_VIEW_COLOR_R: return Math::vec4(c.x, c.x, c.x, 0.9f);
				case ROAD_VIEW_COLOR_G: return Math::vec4(c.y, c.y, c.y, 0.9f);
				case ROAD_VIEW_COLOR_B: return Math::vec4(c.z, c.z, c.z, 0.9f);
				default: return Math::vec4(c.x, c.y, c.z, 0.9f);
			}
		};
		// As many quads as a frame can draw quickly, however long the road: a short road
		// gets every cell cut finer, a very long one several rows in one quad.
		const int cells = (grid.stations - 1) * grid.columns;
		const int split = qBound(1, int(std::sqrt(double(MAX_COLOR_VIEW_QUADS) / double(qMax(cells, 1)))), 6);
		const int rows_per_quad = qMax(1, (cells + MAX_COLOR_VIEW_QUADS - 1) / MAX_COLOR_VIEW_QUADS);
		const double step = 1.0 / double(split);
		for (int i = 0; i + 1 < grid.stations; i += rows_per_quad)
		{
			const int next = qMin(i + rows_per_quad, grid.stations - 1);
			for (int j = 0; j < grid.columns; ++j)
			{
				const int corners[4] = {grid.index(i, j), grid.index(i, j + 1), grid.index(next, j + 1), grid.index(next, j)};
				const auto position = [&](double u, double v) {
					const Math::Vec3 this_row = grid.vertices[corners[0]] + (grid.vertices[corners[1]] - grid.vertices[corners[0]]) * Math::Scalar(u);
					const Math::Vec3 next_row = grid.vertices[corners[3]] + (grid.vertices[corners[2]] - grid.vertices[corners[3]]) * Math::Scalar(u);
					return this_row + (next_row - this_row) * Math::Scalar(v);
				};
				const auto color = [&](double u, double v) {
					const Math::vec4 this_row = Math::lerp(grid.masks[corners[0]], grid.masks[corners[1]], float(u));
					const Math::vec4 next_row = Math::lerp(grid.masks[corners[3]], grid.masks[corners[2]], float(u));
					return shown(Math::lerp(this_row, next_row, float(v)));
				};
				for (int a = 0; a < split; ++a)
				{
					for (int b = 0; b < split; ++b)
					{
						const double u = step * a;
						const double v = step * b;
						Visualizer::renderQuad3D(position(u, v), position(u + step, v), position(u + step, v + step),
							position(u, v + step), color(u + 0.5 * step, v + 0.5 * step), 0.0f, false);
					}
				}
			}
		}
	}

	if (show_grid && !grid.isEmpty())
	{
		const Math::vec4 edge_color(1.0f, 0.55f, 0.1f, 1.0f);
		const Math::vec4 grid_color(0.45f, 0.65f, 0.9f, 0.55f);
		const Math::vec4 joint_color(1.0f, 0.9f, 0.2f, 1.0f);

		for (int j = 0; j <= grid.columns; ++j)
		{
			const bool edge = j == 0 || j == grid.columns;
			// Over the colors only the outline and the joints: the lines would hide them.
			if (color_view && !edge)
				continue;
			for (int i = 0; i + 1 < grid.stations; ++i)
			{
				Visualizer::renderLine3D(grid.vertices[grid.index(i, j)], grid.vertices[grid.index(i + 1, j)],
					edge ? edge_color : grid_color, 0.0f, false);
			}
		}
		for (int i = 0; i < grid.stations; ++i)
		{
			Math::vec4 color = grid_color;
			if (i == 0 || i == grid.stations - 1)
				color = edge_color;
			else if (grid.piece_starts.contains(i))
				color = joint_color;
			else if (color_view)
				continue;
			for (int j = 0; j < grid.columns; ++j)
				Visualizer::renderLine3D(grid.vertices[grid.index(i, j)], grid.vertices[grid.index(i, j + 1)], color, 0.0f, false);
		}
	}

	// A point the road keeps to the curve at, while the rest lies on the ground: a
	// line down to the ground under it shows how high it is.
	if (settings_.snap_to_ground && view_ != ROAD_VIEW_TERRAIN)
	{
		const CurvePoints points = editor_.getPoints();
		const Math::vec4 height_color(0.35f, 0.7f, 1.0f, 0.8f);
		for (int i = 0; i < points.count(); ++i)
		{
			if (!points.off_ground[i])
				continue;
			QVector<Math::Vec3> point(1, points.positions[i]);
			QVector<double> height;
			ground_heights(point, height);
			if (hasGround(height[0]))
			{
				Visualizer::renderLine3D(points.positions[i],
					Math::Vec3(points.positions[i].x, points.positions[i].y, Math::Scalar(height[0])), height_color, 0.0f, false);
			}
		}
	}

	// Keep the editable curve and its points over every viewport overlay.
	const CurvePolyline curve = buildPolyline(editor_.getPoints(), CURVE_DRAW_STEPS);
	const Math::vec4 curve_color = view_ == ROAD_VIEW_TERRAIN
		? Math::vec4(0.85f, 0.67f, 1.0f, 0.72f) : Math::vec4(1.0f, 1.0f, 1.0f, 0.8f);
	for (int i = 0; i + 1 < curve.samples.size(); ++i)
		Visualizer::renderLine3D(curve.samples[i], curve.samples[i + 1], curve_color, 0.0f, false);

	if (capture_layer_ < 0) editor_.drawSubdividePreview(curve, CURVE_DRAW_STEPS, midpoint_normals_);
	editor_.drawPoints();
}

void RoadBuilder::update_preview()
{
	// Shown while the road is not generated as it is now: the pieces that are there show
	// it once they are up to date.
	const bool bent = settings_.output == ROAD_OUTPUT_BENT;
	const bool decal = isDecalOutput(settings_.output);
	// Terrain is an overlay. Keep the live road visible while its height
	// samples wait for the point drag to finish.
	bool show = active_ && hasRoad() && (bent ? !bend_.isEmpty() : !grid_.isEmpty());
	if (show && getNumPieces() > 0)
		show = !is_up_to_date();
	if (!show)
	{
		hide_preview();
		return;
	}

	// Decals: one per piece, the pieces are cut to few triangles for them. The mesh is
	// given to them from memory, no file is written.
	if (decal)
	{
		if (preview_ && !preview_.isDeleted())
			preview_.deleteLater();
		preview_ = ObjectMeshDynamicPtr();
		const int pieces = int(grid_.piece_starts.size());
		if (decal_previews_.size() != pieces)
			preview_dirty_ = true;
		while (decal_previews_.size() > pieces)
		{
			const DecalMeshPtr extra = decal_previews_.takeLast();
			if (extra && !extra.isDeleted())
				extra.deleteLater();
		}
		decal_preview_hashes_.resize(decal_previews_.size());
		if (preview_dirty_)
		{
			preview_dirty_ = false;
			const MaterialPtr material = piece_material(Node::DECAL_MESH);
			for (int piece = 0; piece < pieces; ++piece)
			{
				if (piece == decal_previews_.size() || !decal_previews_[piece] || decal_previews_[piece].isDeleted())
				{
					// A new decal: no mesh yet.
					if (piece < decal_preview_hashes_.size())
						decal_preview_hashes_[piece].clear();
					DecalMeshPtr created = DecalMesh::create();
					created->setName("artist_tool_road_preview");
					created->setShowInEditorEnabled(false);
					created->setSaveToWorldEnabled(false);
					created->setMeshProceduralMode(ObjectMeshStatic::PROCEDURAL_MODE_DYNAMIC);
					if (piece == decal_previews_.size())
						decal_previews_.append(created);
					else
						decal_previews_[piece] = created;
				}
				const DecalMeshPtr &preview = decal_previews_[piece];
				// Only a piece whose grid changed gets its mesh anew (projected again): while
				// a point is dragged, that is the piece or two around it, not the whole road.
				const int first = grid_.piece_starts[piece];
				const int last = grid_.pieceEnd(piece);
				QCryptographicHash hash(QCryptographicHash::Md5);
				for (int i = first; i <= last; ++i)
				{
					for (int j = 0; j <= grid_.columns; ++j)
					{
						const int index = grid_.index(i, j);
						hash.addData(QByteArrayView(reinterpret_cast<const char *>(&grid_.vertices[index]), sizeof(Math::Vec3)));
						hash.addData(QByteArrayView(reinterpret_cast<const char *>(&grid_.uvs[index]), sizeof(Math::vec2)));
						hash.addData(QByteArrayView(reinterpret_cast<const char *>(&grid_.colors[index]), sizeof(Math::vec4)));
					}
				}
				const QByteArray piece_hash = hash.result();
				if (decal_preview_hashes_.size() <= piece)
					decal_preview_hashes_.resize(piece + 1);
				if (decal_preview_hashes_[piece] != piece_hash)
				{
					decal_preview_hashes_[piece] = piece_hash;
					Math::Vec3 pivot;
					preview->applyMoveMeshProceduralForce(make_grid_mesh(first, last, pivot, false));
					preview->setWorldTransform(Math::translate(pivot));
				}
				preview->setRadius(settings_.decal_depth);
				preview->setMaxVisibleDistance(settings_.decal_visible_distance > 0.0f ? settings_.decal_visible_distance : Math::Consts::INF);
				preview->setMaxFadeDistance(settings_.decal_fade_distance);
				if (material)
					preview->setMaterial(material);
			}
		}
		for (const DecalMeshPtr &preview : decal_previews_)
		{
			if (!preview->isEnabled())
				preview->setEnabled(true);
		}
		return;
	}

	// A bent or a grid mesh: one mesh for the whole road.
	if (!decal_previews_.isEmpty())
	{
		for (const DecalMeshPtr &preview : decal_previews_)
		{
			if (preview && !preview.isDeleted())
				preview.deleteLater();
		}
		decal_previews_.clear();
		decal_preview_hashes_.clear();
	}
	if (!preview_ || preview_.isDeleted())
	{
		preview_ = ObjectMeshDynamic::create();
		preview_->setName("artist_tool_road_preview");
		preview_->setShowInEditorEnabled(false);
		preview_->setSaveToWorldEnabled(false);
		preview_dirty_ = true;
		// The points are not put on it: it moves with them.
		editor_.setLookThrough(preview_);
	}
	if (preview_dirty_)
	{
		preview_dirty_ = false;
		Math::Vec3 pivot;
		MeshPtr mesh;
		if (bent)
		{
			pivot = bend_.samples.first();
			mesh = Mesh::create();
			add_bend_copies(0, int(bend_.copies.size()), pivot, mesh);
			for (int surface = 0; surface < mesh->getNumSurfaces(); ++surface)
			{
				mesh->createTangents(surface);
				mesh->createBounds(surface);
			}
		} else
			mesh = make_grid_mesh(0, grid_.stations - 1, pivot, false);
		preview_->setMesh(mesh);
		preview_->setWorldTransform(Math::translate(pivot));
		// The materials of the assets, or the one of the road; the preview is not picked
		// by the clicks.
		if (bent)
			apply_bend_materials(preview_);
		else if (const MaterialPtr material = piece_material(Node::OBJECT_MESH_STATIC))
			preview_->setMaterial(material, "*");
		apply_distances(preview_);
		for (int surface = 0; surface < preview_->getNumSurfaces(); ++surface)
		{
			preview_->setIntersection(false, surface);
			preview_->setCollision(false, surface);
			preview_->setPhysicsIntersection(false, surface);
		}
	}
	if (!preview_->isEnabled())
		preview_->setEnabled(true);
}

bool RoadBuilder::is_up_to_date() const
{
	const QByteArray hash = dataString(root_, STATE_DATA).toUtf8();
	return hash == grid_hash_ || hash == grid_old_hash_;
}

void RoadBuilder::setHideOutdated(bool hide)
{
	hide_outdated_ = hide;
	if (!hide)
		show_hidden_pieces();
}

void RoadBuilder::update_hidden_pieces()
{
	if (!active_ || !hasRoad()) return;
	// The preview and the old pieces would overlap. Pieces of a bent mesh while the road
	// is made into a grid mesh or decals are not what the road is now, they only confuse:
	// they are hidden whatever "Hide Outdated Mesh" is.
	const NodePtr holder = mesh_node();
	const bool bent_pieces = settings_.output != ROAD_OUTPUT_BENT && dataString(root_, KIND_DATA).startsWith(QLatin1String("bent"));
	if (!holder || holder->getNumChildren() == 0 || (!bent_pieces && (!hide_outdated_ || is_up_to_date())))
		return;
	for (int i = 0, num = holder->getNumChildren(); i < num; ++i)
	{
		const NodePtr piece = holder->getChild(i);
		if (is_piece(piece)) hidden_pieces_.hide(piece);
	}
}

void RoadBuilder::show_hidden_pieces()
{
	const auto show = [](const NodePtr &piece) {
		// Not a piece the editor keeps for its undo: it would be drawn out of the world. It
		// is shown when it is back, by the search of the "mesh" of its road below.
		if (isNodeAlive(piece) && piece->hasData(HIDDEN_DATA))
		{
			piece->setEnabled(true);
			piece->removeData(HIDDEN_DATA);
		}
	};
	hidden_pieces_.restore();
	if (const NodePtr holder = hasRoad() ? mesh_node() : NodePtr())
	{
		for (int i = 0, num = holder->getNumChildren(); i < num; ++i)
			show(holder->getChild(i));
	}
}

void RoadBuilder::hide_preview()
{
	if (preview_ && !preview_.isDeleted() && preview_->isEnabled())
		preview_->setEnabled(false);
	for (const DecalMeshPtr &preview : decal_previews_)
	{
		if (preview && !preview.isDeleted() && preview->isEnabled())
			preview->setEnabled(false);
	}
}

void RoadBuilder::remove_preview()
{
	if (preview_ && !preview_.isDeleted())
		preview_.deleteLater();
	preview_ = ObjectMeshDynamicPtr();
	for (const DecalMeshPtr &preview : decal_previews_)
	{
		if (preview && !preview.isDeleted())
			preview.deleteLater();
	}
	decal_previews_.clear();
	decal_preview_hashes_.clear();
	editor_.setLookThrough(NodePtr());
	preview_dirty_ = true;
}

void RoadBuilder::notify_changed() const
{
	if (on_changed)
		on_changed();
}

void RoadBuilder::report(int level, const QString &text) const
{
	if (on_message)
		on_message(level, text);
}

} // namespace ArtistTool

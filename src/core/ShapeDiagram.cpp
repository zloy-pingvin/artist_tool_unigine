#include "ShapeDiagram.h"

#include <QHBoxLayout>
#include <QLabel>
#include <QPainter>
#include <QPainterPath>

namespace ArtistTool
{
namespace
{
void arrow(QPainter &p, QPointF from, QPointF to, bool both = false)
{
	const QLineF line(from, to);
	p.save();
	p.translate(from);
	p.rotate(-line.angle());
	const qreal end = line.length();
	p.drawLine(QPointF(0, 0), QPointF(end, 0));
	p.drawPolyline(QPolygonF{{end - 3, -3}, {end, 0}, {end - 3, 3}});
	if (both)
		p.drawPolyline(QPolygonF{{3, -3}, {0, 0}, {3, 3}});
	p.restore();
}

// The blue outline gives context. Orange marks what the field controls.
class ShapeIcon final : public QWidget
{
public:
	explicit ShapeIcon(ShapeDiagram diagram) : diagram_(diagram)
	{
		setFixedSize(32, 22);
		setAttribute(Qt::WA_TransparentForMouseEvents);
	}

private:
	void paintEvent(QPaintEvent *) override
	{
		QPainter p(this);
		p.setRenderHint(QPainter::Antialiasing);
		const QColor edge(178, 200, 220);
		const QColor accent(255, 164, 64);
		const QColor fill(90, 130, 168, 85);
		const QPen highlight(accent, 1.8, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin);
		const QPen outline(edge, 1.3, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin);
		p.setPen(outline);
		switch (diagram_)
		{
			case ShapeDiagram::Strength:
				p.drawPolyline(QPolygonF{{2,18}, {16,3}, {30,18}});
				p.setPen(highlight);
				p.drawPolyline(QPolygonF{{16,4}, {16,11}, {13,8}});
				p.drawLine(QPointF(16,11), QPointF(19,8));
				p.drawLine(QPointF(2,18), QPointF(30,18));
				return;
			case ShapeDiagram::Distance:
				p.drawPolyline(QPolygonF{{1,13}, {7,10}, {14,3}, {23,11}, {31,8}});
				p.setPen(highlight);
				p.drawPolyline(QPolygonF{{6,14}, {6,18}, {26,18}, {26,14}});
				return;
			case ShapeDiagram::Sensitivity:
				p.drawPolyline(QPolygonF{{1,17}, {7,8}, {13,17}, {21,12}, {30,17}});
				p.setPen(highlight);
				p.drawEllipse(QPointF(21,12), 5, 5);
				p.drawLine(QPointF(24.5,8.5), QPointF(29,4));
				return;
			case ShapeDiagram::TerrainOffset:
			case ShapeDiagram::BaseFalloff:
			case ShapeDiagram::Falloff:
			{
				// Cross-section from the road edge to zero influence.
				const bool offset = diagram_ == ShapeDiagram::TerrainOffset;
				const qreal start = offset ? 19 : 11;
				const qreal end = diagram_ == ShapeDiagram::BaseFalloff ? 18 : 30;
				p.fillRect(QRectF(1,4,7,15), fill);
				p.drawLine(QPointF(8,3), QPointF(8,20));
				p.drawLine(QPointF(1,5), QPointF(start,5));
				QPainterPath fade(QPointF(start,5));
				fade.cubicTo((start+end)/2,5, (start+end)/2,17, end,17);
				if (!offset) p.setPen(highlight);
				p.drawPath(fade);
				if (end < 30)
				{
					p.setPen(QPen(edge, 1.3));
					p.drawLine(QPointF(end,17), QPointF(30,17));
				}
				p.setPen(highlight);
				if (offset)
					p.drawPolyline(QPolygonF{{9,10}, {9,14}, {start,14}, {start,10}});
				else
					p.drawEllipse(QPointF(end,17), 1.2, 1.2);
				return;
			}
			case ShapeDiagram::Margin:
				p.fillRect(QRectF(10,2,12,18), fill);
				for (int x : {10,22}) p.drawLine(QPointF(x,2), QPointF(x,20));
				p.setPen(QPen(accent, 1.4));
				for (int x : {3,23})
					for (int y : {7,13,19})
						p.drawLine(QPointF(x,y), QPointF(x+6,y-5));
				return;
			case ShapeDiagram::CutHeight:
				p.fillRect(QRectF(3,3,26,16), fill);
				for (int y : {3,19}) p.drawLine(QPointF(3,y), QPointF(29,y));
				p.drawLine(QPointF(1,11), QPointF(31,11));
				p.setPen(highlight);
				p.drawLine(QPointF(16,3), QPointF(16,19));
				p.drawPolyline(QPolygonF{{13,6}, {16,3}, {19,6}});
				p.drawPolyline(QPolygonF{{13,16}, {16,19}, {19,16}});
				return;
			case ShapeDiagram::ClutterBit:
				for (int x : {3,10,17,24})
				{
					p.setPen(QPen(x == 17 ? accent : edge, 1.2));
					p.setBrush(x == 17 ? accent : fill);
					p.drawRoundedRect(QRectF(x,8,5,8), 1, 1);
				}
				p.setPen(highlight);
				p.drawPolyline(QPolygonF{{17,3}, {19.5,5}, {22,3}});
				return;
			case ShapeDiagram::Closed:
			{
				const QPointF a(5, 15), b(11, 4), c(25, 5), d(27, 16);
				p.drawPolyline(QPolygonF{a, b, c, d});
				p.setPen(highlight);
				p.drawLine(d, a);
				p.setPen(Qt::NoPen);
				for (const auto &point : {a, b, c, d})
				{
					p.setBrush(point == a || point == d ? accent : edge);
					p.drawEllipse(point, 2.3, 2.3);
				}
				return;
			}
			case ShapeDiagram::Bend:
				p.drawPolyline(QPolygonF{{2, 19}, {15, 19}, {29, 5}});
				p.setPen(QPen(edge, 1, Qt::DashLine));
				p.drawLine(QPointF(15, 19), QPointF(31, 19));
				p.setPen(highlight);
				p.drawArc(QRectF(4, 8, 22, 22), 0, 45 * 16);
				p.setBrush(accent);
				p.drawEllipse(QPointF(15, 19), 1.2, 1.2);
				return;
			case ShapeDiagram::Rounding:
			{
				QPainterPath road;
				road.moveTo(3, 21);
				road.lineTo(3, 2);
				road.lineTo(30, 2);
				road.lineTo(30, 9);
				road.lineTo(21, 9);
				road.quadTo(11, 9, 11, 19);
				road.lineTo(11, 21);
				p.fillPath(road, fill);
				p.drawPath(road);
				p.setPen(QPen(edge, 1, Qt::DotLine));
				p.drawPolyline(QPolygonF{{11, 19}, {11, 9}, {21, 9}});
				p.setPen(highlight);
				QPainterPath corner(QPointF(21, 9));
				corner.quadTo(11, 9, 11, 19);
				p.drawPath(corner);
				return;
			}
			case ShapeDiagram::Piece:
				for (int x : {1, 11, 21})
				{
					p.fillRect(QRectF(x, 6, 9, 10), x == 11 ? accent : fill);
					p.drawLine(QPointF(x, 5), QPointF(x + 8, 5));
					p.drawLine(QPointF(x, 17), QPointF(x + 8, 17));
				}
				p.setPen(highlight);
				for (int x : {11, 20}) p.drawLine(QPointF(x, 3), QPointF(x, 19));
				return;
			case ShapeDiagram::Roll:
				p.setPen(QPen(edge, 1.2, Qt::DashLine));
				p.drawLine(QPointF(1, 11), QPointF(31, 11));
				p.setPen(highlight);
				p.drawLine(QPointF(3, 5), QPointF(29, 17));
				p.drawArc(QRectF(5, 0, 22, 22), 0, -25 * 16);
				p.setBrush(edge);
				p.setPen(Qt::NoPen);
				p.drawEllipse(QPointF(16, 11), 2, 2);
				return;
			case ShapeDiagram::TextureLength:
			case ShapeDiagram::Repeats:
			{
				const bool length = diagram_ == ShapeDiagram::TextureLength;
				const int cols = length ? 4 : 6;
				const int rows = length ? 4 : 3;
				p.translate(length ? 3 : 4, length ? 3 : 8);
				for (int j = 0; j < rows; ++j)
					for (int i = 0; i < cols; ++i)
						p.fillRect(i * 4, j * 4, 4, 4, (i + j) % 2 ? edge : fill);
				p.setPen(highlight);
				if (length)
					p.drawPolyline(QPolygonF{{19, 0}, {23, 0}, {23, 16}, {19, 16}});
				else
					for (int x : {0, 8, 16})
					{
						p.drawLine(QPointF(x + 1, -3), QPointF(x + 7, -3));
						p.drawLine(QPointF(x + 1, -3), QPointF(x + 1, -5));
						p.drawLine(QPointF(x + 7, -3), QPointF(x + 7, -5));
					}
				return;
			}
			// Wires. The straight chord is the reference for sag.
			case ShapeDiagram::SagMode:
			case ShapeDiagram::Sag:
			case ShapeDiagram::SagRandom:
			{
				const auto span = [&](qreal left, qreal right, qreal depth) {
					QPainterPath cable(QPointF(left, 4));
					cable.quadTo((left + right) / 2, 4 + 2 * depth, right, 4);
					p.drawPath(cable);
				};
				const bool mode = diagram_ == ShapeDiagram::SagMode;
				for (int x : {2, 30}) p.drawLine(x, 2, x, 12);
				if (mode)
				{
					p.drawLine(13, 2, 13, 12);
					p.setPen(highlight);
					span(2, 13, 5);
					span(13, 30, 13);
				} else if (diagram_ == ShapeDiagram::Sag)
				{
					span(2, 30, 14);
					p.setPen(QPen(edge, 1, Qt::DashLine));
					p.drawLine(2, 4, 30, 4);
					p.setPen(highlight);
					arrow(p, {16, 5}, {16, 17});
				} else
				{
					span(2, 30, 5);
					span(2, 30, 10);
					p.setPen(highlight);
					span(2, 30, 15);
				}
				return;
			}
			case ShapeDiagram::Segments:
			case ShapeDiagram::SegmentLength:
			{
				const QPolygonF joints{{2, 5}, {8, 11}, {16, 13}, {24, 11}, {30, 5}};
				p.drawPolyline(joints);
				if (diagram_ == ShapeDiagram::Segments)
				{
					p.setPen(Qt::NoPen);
					p.setBrush(accent);
					for (const auto &point : joints) p.drawEllipse(point, 2, 2);
				} else
				{
					p.setPen(highlight);
					p.drawLine(joints[1], joints[2]);
					p.drawPolyline(QPolygonF{{8, 15}, {8, 18}, {16, 20}, {16, 17}});
				}
				return;
			}
			case ShapeDiagram::Thickness:
				p.fillRect(QRectF(2, 4, 28, 14), fill);
				p.drawLine(2, 4, 30, 4);
				p.drawLine(2, 18, 30, 18);
				p.setPen(highlight);
				arrow(p, {16, 5}, {16, 17}, true);
				return;
			case ShapeDiagram::Sides:
				p.setBrush(fill);
				p.drawPolygon(QPolygonF{{6, 11}, {11, 3}, {21, 3}, {26, 11}, {21, 19}, {11, 19}});
				p.setPen(highlight);
				p.drawPolyline(QPolygonF{{11, 3}, {21, 3}, {26, 11}});
				return;
			case ShapeDiagram::RibbonBend:
				p.setPen(QPen(edge, 1, Qt::DashLine));
				p.drawLine(2, 17, 30, 17);
				p.setPen(outline);
				p.drawPolyline(QPolygonF{{2, 17}, {16, 4}, {30, 17}});
				p.setPen(highlight);
				arrow(p, {16, 17}, {16, 6});
				return;
			case ShapeDiagram::Twist:
			{
				QPainterPath ribbon(QPointF(2, 4));
				ribbon.cubicTo(9, 4, 9, 18, 16, 18);
				ribbon.cubicTo(23, 18, 23, 4, 30, 4);
				p.drawPath(ribbon);
				p.scale(1, -1);
				p.translate(0, -22);
				p.setPen(highlight);
				p.drawPath(ribbon);
				return;
			}
			case ShapeDiagram::TwistStep:
				p.drawEllipse(QRectF(6, 1, 20, 20));
				p.drawLine(16, 2, 16, 20);
				p.drawLine(8, 16, 24, 6);
				p.setPen(highlight);
				p.drawArc(QRectF(9, 4, 14, 14), 30 * 16, 60 * 16);
				p.drawLine(16, 11, 24, 6);
				return;
			case ShapeDiagram::EndOffset:
				p.fillRect(QRectF(14, 2, 4, 18), fill);
				p.drawLine(16, 2, 16, 20);
				p.drawLine(1, 10, 7, 5);
				p.drawLine(25, 5, 31, 10);
				p.setPen(highlight);
				arrow(p, {15, 13}, {7, 13});
				arrow(p, {17, 13}, {25, 13});
				return;
			case ShapeDiagram::MeshAngle:
				p.setBrush(fill);
				p.drawPolygon(QPolygonF{{2, 12}, {11, 12}, {17, 10}, {21, 6}, {24, 2},
					{30, 5}, {26, 11}, {20, 16}, {12, 19}, {2, 19}});
				p.setPen(highlight);
				p.drawLine(11, 12, 12, 19);
				p.drawLine(17, 10, 20, 16);
				p.drawLine(21, 6, 26, 11);
				return;
			// Placement and physical dimensions.
			case ShapeDiagram::SurfaceOffset:
			case ShapeDiagram::VerticalOffset:
				p.drawLine(2, 20, 30, 13);
				p.translate(16, 16.5);
				if (diagram_ == ShapeDiagram::SurfaceOffset) p.rotate(-14);
				p.setBrush(fill);
				p.drawRect(QRectF(-6, -14, 12, 6));
				p.setPen(highlight);
				arrow(p, {0, 0}, {0, -8});
				return;
			case ShapeDiagram::LocalOffset:
			case ShapeDiagram::WorldOffset:
			case ShapeDiagram::LocalRotation:
			case ShapeDiagram::WorldRotation:
			case ShapeDiagram::Rotation:
			{
				const bool offset = diagram_ == ShapeDiagram::LocalOffset || diagram_ == ShapeDiagram::WorldOffset;
				const bool local = diagram_ == ShapeDiagram::LocalOffset || diagram_ == ShapeDiagram::LocalRotation;
				p.translate(offset ? 10 : 16, offset ? 14 : 11);
				p.rotate(-25);
				p.setBrush(fill);
				p.drawRect(QRectF(-6, -4, 12, 8));
				p.setBrush(Qt::NoBrush);
				if (!local) p.rotate(25);
				p.setPen(highlight);
				if (offset)
					arrow(p, {0, 0}, {19, 0});
				else
				{
					p.drawArc(QRectF(-10, -9, 20, 18), 180 * 16, -150 * 16);
					p.drawPolyline(QPolygonF{{5, -5}, {9, -4}, {10, -8}});
				}
				return;
			}
			case ShapeDiagram::Scale:
				p.setBrush(fill);
				p.drawRect(QRectF(5, 2, 22, 18));
				p.drawRect(QRectF(5, 12, 9, 8));
				p.setPen(highlight);
				arrow(p, {14, 12}, {25, 4});
				return;
			case ShapeDiagram::Spacing:
				p.drawLine(2, 18, 30, 18);
				p.setBrush(fill);
				for (int x : {3, 25}) p.drawRect(QRectF(x, 5, 4, 13));
				p.setPen(highlight);
				arrow(p, {9, 11}, {23, 11}, true);
				return;
			case ShapeDiagram::Radius:
			case ShapeDiagram::Zone:
				p.setBrush(fill);
				if (diagram_ == ShapeDiagram::Zone)
				{
					p.drawEllipse(QRectF(6, 1, 20, 20));
					p.drawEllipse(QRectF(6, 7, 20, 8));
					p.setPen(highlight);
					p.drawEllipse(QPointF(16, 11), 2, 2);
					p.drawLine(16, 11, 23, 4);
				} else
				{
					p.drawEllipse(QRectF(1, 4, 30, 14));
					p.setPen(highlight);
					arrow(p, {16, 11}, {30, 11});
					p.drawEllipse(QPointF(16, 11), 1, 1);
				}
				return;
			case ShapeDiagram::Height:
				p.setBrush(fill);
				p.drawRect(QRectF(6, 2, 10, 7));
				p.drawLine(2, 19, 30, 19);
				p.setPen(highlight);
				arrow(p, {23, 3}, {23, 18}, true);
				return;
			case ShapeDiagram::MaxSize:
				p.setBrush(fill);
				p.drawRect(QRectF(4, 7, 18, 13));
				p.drawPolyline(QPolygonF{{4, 7}, {10, 2}, {28, 2}, {28, 15}, {22, 20}});
				p.drawLine(22, 7, 28, 2);
				p.setPen(highlight);
				arrow(p, {5, 19}, {27, 3}, true);
				return;
			case ShapeDiagram::GridSteps:
			case ShapeDiagram::GridSize:
			case ShapeDiagram::SplitStep:
				for (int x : {3, 12, 21, 30}) p.drawLine(x, 2, x, 20);
				for (int y : {2, 11, 20}) p.drawLine(3, y, 30, y);
				p.setPen(highlight);
				if (diagram_ == ShapeDiagram::GridSteps)
				{
					for (int x : {3, 12, 21}) p.fillRect(x+1, 3, 8, 7, accent);
				} else if (diagram_ == ShapeDiagram::GridSize)
				{
					p.drawLine(4, 13, 28, 3);
					p.setBrush(accent);
					p.drawEllipse(QPointF(16, 8), 2, 2);
				} else
					p.drawPolyline(QPolygonF{{12, 18}, {12, 11}, {21, 11}, {21, 18}});
				return;
			case ShapeDiagram::CageFront:
			case ShapeDiagram::CageBack:
			{
				const bool front = diagram_ == ShapeDiagram::CageFront;
				p.drawLine(2, 11, 30, 11);
				p.setPen(QPen(edge, 1, Qt::DashLine));
				p.drawLine(3, 3, 29, 3);
				p.drawLine(3, 19, 29, 19);
				p.setPen(highlight);
				const int y = front ? 3 : 19;
				p.drawLine(3, y, 29, y);
				arrow(p, {16, 11}, {16, qreal(y)});
				return;
			}
			case ShapeDiagram::Width:
			case ShapeDiagram::Step:
			case ShapeDiagram::Strips:
			case ShapeDiagram::Offset:
				break;
		}

		const bool offset = diagram_ == ShapeDiagram::Offset;
		const qreal left = offset ? 13.5 : 5.5;
		const qreal right = offset ? 29.5 : 26.5;
		const qreal center = (left + right) * 0.5;
		p.fillRect(QRectF(left, 1, right - left, 20), fill);
		p.setPen(QPen(edge, 1.15));
		for (qreal x : {left, right})
			p.drawLine(QPointF(x, 1), QPointF(x, 21));

		if (diagram_ == ShapeDiagram::Strips)
		{
			p.setPen(QPen(QColor(160, 192, 220, 130), 1));
			for (qreal y : {5.5, 16.5})
				p.drawLine(QPointF(left, y), QPointF(right, y));
			p.setPen(QPen(accent, 1.4));
			for (int i = 1; i < 4; ++i)
			{
				const qreal x = left + i * (right - left) / 4;
				p.drawLine(QPointF(x, 1), QPointF(x, 21));
			}
			return;
		}

		const bool step = diagram_ == ShapeDiagram::Step;
		if (step)
		{
			for (qreal y : {2.5, 19.5})
				p.drawLine(QPointF(left, y), QPointF(right, y));
		} else
		{
			p.setPen(QPen(edge, 1.3, Qt::DashLine));
			p.drawLine(QPointF(center, 1), QPointF(center, 21));
			if (offset)
				p.drawLine(QPointF(3, 1), QPointF(3, 21));
		}

		p.setPen(highlight);
		p.translate(16, 11);
		if (step) p.rotate(90);
		const qreal a = offset ? -13 : (step ? -6.5 : -8.5);
		const qreal b = offset ? 5.5 : -a;
		arrow(p, {a, 0}, {b, 0}, !offset);
	}

	ShapeDiagram diagram_;
};

} // namespace

QWidget *shape_icon(ShapeDiagram diagram)
{
	return new ShapeIcon(diagram);
}

QWidget *shape_label(QLabel *label, ShapeDiagram diagram)
{
	auto *row = new QWidget;
	row->setToolTip(label->toolTip());
	auto *layout = new QHBoxLayout(row);
	layout->setContentsMargins(0, 0, 0, 0);
	layout->setSpacing(4);
	layout->addWidget(label, 1);
	layout->addWidget(shape_icon(diagram));
	return row;
}

QWidget *shape_label(const QString &text, ShapeDiagram diagram)
{
	return shape_label(new QLabel(text), diagram);
}

} // namespace ArtistTool

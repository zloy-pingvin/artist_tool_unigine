#pragma once

class QLabel;
class QString;
class QWidget;

namespace ArtistTool
{
enum class ShapeDiagram
{
	Width, Step, Strips, Offset, Bend, Rounding, Piece, Roll, TextureLength, Repeats, Closed,
	Strength, Distance, Sensitivity, TerrainOffset, BaseFalloff, Falloff,
	Margin, CutHeight, ClutterBit,
	SagMode, Sag, SagRandom, Segments, SegmentLength, Thickness, Sides, RibbonBend,
	Twist, TwistStep, EndOffset, MeshAngle, GridSize,
	SurfaceOffset, VerticalOffset, LocalOffset, WorldOffset, LocalRotation, WorldRotation, Scale, Spacing,
	Radius, Height, Rotation, Zone, MaxSize, GridSteps, SplitStep, CageFront, CageBack
};

QWidget *shape_icon(ShapeDiagram diagram);
QWidget *shape_label(QLabel *label, ShapeDiagram diagram);
QWidget *shape_label(const QString &text, ShapeDiagram diagram);
}

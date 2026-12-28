#include "RoadBuilder.h"
#include "Localization.h"
#include "PlaceableAsset.h"
#include "UndoActions.h"

#include <UnigineFileSystem.h>
#include <UnigineMaterials.h>
#include <UnigineMesh.h>
#include <QFileInfo>
#include <QRegularExpression>
#include <QSet>

#include <algorithm>
#include <cmath>

using namespace Unigine;

namespace ArtistTool
{
// The most copies a bent road may have.
const int MAX_BEND_COPIES = 100000;
// The most triangles the copies of a bent mesh may have all together.
const int MAX_BEND_TRIANGLES = 1000000;

////////////////////////////////////////////////////////////////////////////////
// Bent mesh.
////////////////////////////////////////////////////////////////////////////////
bool RoadBuilder::addSelectedBendParts()
{
	if (!hasRoad())
	{
		report(MSG_WARNING, uiText("Create a road or select an existing one first.", "Сначала создайте дорогу или выделите существующую."));
		return false;
	}
	const QVector<PlaceableAsset> assets = resolveSelectedAssets();
	if (assets.isEmpty())
	{
		report(MSG_WARNING, uiText("Select meshes, nodes or models in the Asset Browser first.",
			"Сначала выделите меши, ноды или модели в Asset Browser."));
		return false;
	}

	RoadSettings settings = settings_;
	QStringList failed;
	for (const PlaceableAsset &asset : assets)
	{
		RoadBendPart part;
		part.source = QString::fromUtf8(asset.path.get());
		part.source_kind = int(asset.kind);
		part.source_name = QFileInfo(asset.name).completeBaseName();
		if (!bend_sources_.contains(part.source))
		{
			BendSource source;
			QString error;
			if (!BendSource::load(asset, source, error))
			{
				failed.append(QString::fromUtf8("%1: %2").arg(part.source_name, error));
				continue;
			}
			if (!source.note.isEmpty())
				failed.append(QString::fromUtf8("%1: %2").arg(part.source_name, source.note));
			bend_sources_.insert(part.source, source);
		}
		settings.bend_parts.append(part);
	}
	if (settings.bend_parts.size() != settings_.bend_parts.size())
		setSettings(settings);
	report(failed.isEmpty() ? MSG_INFO : MSG_WARNING, failed.join(QLatin1Char('\n')));
	return failed.isEmpty();
}

bool RoadBuilder::replaceBendPart(int part, const Vector<UGUID> &guids)
{
	if (part < 0 || part >= settings_.bend_parts.size())
		return false;
	PlaceableAsset asset;
	if (!resolveSelection(guids, asset))
	{
		report(MSG_WARNING, uiText("That is not a mesh: pick a .mesh, a .node or a model.", "Это не меш: выберите .mesh, .node или модель."));
		return false;
	}
	RoadSettings settings = settings_;
	RoadBendPart &bend_part = settings.bend_parts[part];
	bend_part.source = QString::fromUtf8(asset.path.get());
	bend_part.source_kind = int(asset.kind);
	bend_part.source_name = QFileInfo(asset.name).completeBaseName();
	bend_part.auto_length = true;
	QString note;
	if (!bend_sources_.contains(bend_part.source))
	{
		BendSource source;
		QString error;
		if (!BendSource::load(asset, source, error))
		{
			report(MSG_WARNING, QString::fromUtf8("%1: %2").arg(bend_part.source_name, error));
			return false;
		}
		if (!source.note.isEmpty())
			note = QString::fromUtf8("%1: %2").arg(bend_part.source_name, source.note);
		bend_sources_.insert(bend_part.source, source);
	}
	setSettings(settings);
	report(note.isEmpty() ? MSG_INFO : MSG_WARNING, note);
	return true;
}

void RoadBuilder::removeBendPart(int part)
{
	if (part < 0 || part >= settings_.bend_parts.size())
		return;
	RoadSettings settings = settings_;
	settings.bend_parts.removeAt(part);
	setSettings(settings);
}

void RoadBuilder::moveBendPart(int part, int offset)
{
	const int other = part + offset;
	if (part < 0 || part >= settings_.bend_parts.size() || other < 0 || other >= settings_.bend_parts.size())
		return;
	RoadSettings settings = settings_;
	settings.bend_parts.swapItemsAt(part, other);
	setSettings(settings);
}

void RoadBuilder::clearBendParts()
{
	RoadSettings settings = settings_;
	settings.bend_parts.clear();
	setSettings(settings);
}

bool RoadBuilder::showBendPart(int part) const
{
	if (part < 0 || part >= settings_.bend_parts.size())
		return false;
	PlaceableAsset asset;
	asset.kind = PlaceableAsset::Kind(settings_.bend_parts[part].source_kind);
	asset.path = String(settings_.bend_parts[part].source.toUtf8().constData());
	asset.name = settings_.bend_parts[part].source_name;
	return showInAssetBrowser(asset);
}

BendAxes RoadBuilder::bend_axes(int part) const
{
	BendAxes axes;
	axes.forward = settings_.bend_forward;
	axes.up = settings_.bend_up;
	axes.scale = settings_.bend_parts[part].scale;
	return axes;
}

double RoadBuilder::getBendPartLength(int part) const
{
	if (part < 0 || part >= settings_.bend_parts.size())
		return 0.0;
	const RoadBendPart &item = settings_.bend_parts[part];
	if (!item.auto_length)
		return double(item.length);
	const auto it = bend_sources_.constFind(item.source);
	return it == bend_sources_.constEnd() || it->isEmpty() ? 0.0 : double(bendBounds(*it, bend_axes(part)).length());
}

QString RoadBuilder::getBendError() const
{
	// Only of the assets the road still has: a replaced or removed one is not an error.
	QStringList errors;
	for (const RoadBendPart &part : settings_.bend_parts)
	{
		const QString error = bend_errors_.value(part.source);
		if (!error.isEmpty() && !errors.contains(error))
			errors.append(error);
	}
	return errors.join(QLatin1Char('\n'));
}

void RoadBuilder::load_bend_parts()
{
	for (const RoadBendPart &part : settings_.bend_parts)
	{
		if (part.source.isEmpty() || bend_sources_.contains(part.source) || bend_errors_.contains(part.source))
			continue;
		PlaceableAsset asset;
		asset.kind = PlaceableAsset::Kind(part.source_kind);
		asset.path = String(part.source.toUtf8().constData());
		asset.name = part.source_name;
		BendSource source;
		QString error;
		if (BendSource::load(asset, source, error))
		{
			if (!source.note.isEmpty())
				report(MSG_INFO, QString::fromUtf8("%1: %2").arg(part.source_name, source.note));
			bend_sources_.insert(part.source, source);
		}
		else
			bend_errors_.insert(part.source, QString::fromUtf8("%1: %2").arg(part.source_name, error));
	}
}

void RoadBuilder::bend_asset_changed(const char *path)
{
	const QString changed = bendSourceFile(path);
	if (changed.isEmpty())
		return;
	// Only the meshes made of that asset; one that could not be loaded is tried again when
	// its own file changes.
	bool any = false;
	for (auto it = bend_sources_.begin(); it != bend_sources_.end();)
	{
		if (it->files.contains(changed))
		{
			it = bend_sources_.erase(it);
			any = true;
		} else
			++it;
	}
	for (auto it = bend_errors_.begin(); it != bend_errors_.end();)
	{
		if (bendSourceFile(it.key().toUtf8().constData()) == changed)
		{
			it = bend_errors_.erase(it);
			any = true;
		} else
			++it;
	}
	if (any)
	{
		grid_state_.clear();
		notify_changed();
	}
}

void RoadBuilder::bend_names(QVector<QStringList> &names, QHash<QString, BendSource::Surface> &surfaces) const
{
	const QVector<RoadBendPart> &parts = settings_.bend_parts;
	names = QVector<QStringList>(parts.size());
	surfaces.clear();

	// What a surface of the result gets: not the geometry.
	const auto settings_of = [](const BendSource::Surface &surface) {
		BendSource::Surface info;
		info.material = surface.material;
		info.min_visible = surface.min_visible;
		info.max_visible = surface.max_visible;
		info.min_fade = surface.min_fade;
		info.max_fade = surface.max_fade;
		info.viewport_mask = surface.viewport_mask;
		info.shadow_mask = surface.shadow_mask;
		info.cast_shadow = surface.cast_shadow;
		info.cast_world_shadow = surface.cast_world_shadow;
		return info;
	};

	// Merged: the pattern meshes are looked through first, so that a merged surface
	// takes its settings from the first mesh of the pattern that has its material.
	QVector<int> order;
	for (int k = 0; k < parts.size(); ++k)
	{
		if (parts[k].role == ROAD_BEND_PATTERN)
			order.append(k);
	}
	for (int k = 0; k < parts.size(); ++k)
	{
		if (parts[k].role != ROAD_BEND_PATTERN)
			order.append(k);
	}

	QStringList sources;
	QHash<QString, QString> merged;
	QSet<QString> used;
	for (int k : order)
	{
		const auto source = bend_sources_.constFind(parts[k].source);
		if (source == bend_sources_.constEnd())
			continue;
		if (!sources.contains(parts[k].source))
			sources.append(parts[k].source);
		for (const BendSource::Surface &surface : source->surfaces)
		{
			QString name;
			if (settings_.bend_merge_materials)
			{
				// One surface per material, per LOD level and for the shadow LOD.
				const int lod = qMax(surface.lod, 0);
				const QString key = QString::fromUtf8(surface.material.makeString().get()) + QLatin1Char('|')
					+ QString::number(lod) + QLatin1Char('|') + QString::number(int(surface.shadow_lod));
				name = merged.value(key);
				if (name.isEmpty())
				{
					// The name of the .mat file of the project; a material that has no such
					// file of its own (made by the import of a model: its file is named by a
					// GUID) - the name of the surface without its LOD.
					static const QRegularExpression lod_suffix(QString::fromUtf8("_(shadow_?)?lod_?\\d*$"),
						QRegularExpression::CaseInsensitiveOption);
					static const QRegularExpression hash_name(QString::fromUtf8("^[0-9a-f]{32,}$"),
						QRegularExpression::CaseInsensitiveOption);
					QString base = surface.name;
					base.remove(lod_suffix);
					if (const MaterialPtr material = Materials::findMaterialByGUID(surface.material))
					{
						const UGUID file = material->getFileGUID();
						const QString path = file.isValid() ? QString::fromUtf8(FileSystem::getVirtualPath(file).get()) : QString();
						const QString file_name = QFileInfo(path).completeBaseName();
						if (!file_name.isEmpty() && !hash_name.match(file_name).hasMatch() && !path.contains(QLatin1String(".runtimes")))
							base = file_name;
						else if (base.isEmpty() && material->getManualName())
							base = QString::fromUtf8(material->getManualName());
					}
					if (base.isEmpty())
						base = QString::fromUtf8("material");
					if (surface.shadow_lod)
						base += QString::fromUtf8("_shadow_lod");
					else if (surface.lod >= 0)
						base += QString::fromUtf8("_lod%1").arg(surface.lod);
					name = base;
					for (int n = 2; used.contains(name); ++n)
						name = QString::fromUtf8("%1_%2").arg(base).arg(n);
					used.insert(name);
					merged.insert(key, name);
					surfaces.insert(name, settings_of(surface));
				}
			} else
			{
				// Apart: the surfaces of different assets may be named the same, so every
				// asset adds its number among the different assets of the list.
				name = QString::fromUtf8("m%1_").arg(sources.indexOf(parts[k].source)) + surface.name;
				surfaces.insert(name, settings_of(surface));
			}
			names[k].append(name);
		}
	}
}

QHash<QString, BendSource::Surface> RoadBuilder::bend_surfaces() const
{
	QVector<QStringList> names;
	QHash<QString, BendSource::Surface> surfaces;
	bend_names(names, surfaces);
	return surfaces;
}

void RoadBuilder::apply_bend_materials(const ObjectPtr &object, const PieceState *keep) const
{
	if (!object)
		return;
	const QHash<QString, BendSource::Surface> surfaces = bend_surfaces();
	for (int surface = 0; surface < object->getNumSurfaces(); ++surface)
	{
		if (keep)
		{
			if (const PieceState::Surface *settings = keep->surface(object->getSurfaceName(surface)))
			{
				PieceState::putSurface(object, surface, *settings);
				PieceState::putExtras(object, surface, *settings);
				continue;
			}
		}
		const auto it = surfaces.constFind(QString::fromUtf8(object->getSurfaceName(surface)));
		if (it != surfaces.constEnd())
			applySurface(object, surface, *it);
	}
}

void RoadBuilder::add_bend_copies(int first, int end, const Math::Vec3 &pivot, const MeshPtr &mesh) const
{
	const auto frame = [this](double distance) { return bend_frame(distance); };
	QVector<QStringList> names;
	QHash<QString, BendSource::Surface> surfaces;
	bend_names(names, surfaces);
	QHash<int, BendBounds> bounds;
	for (int c = first; c < end; ++c)
	{
		const RoadBendCopy &copy = bend_.copies[c];
		const auto source = bend_sources_.constFind(settings_.bend_parts[copy.part].source);
		if (source == bend_sources_.constEnd())
			continue;
		if (!bounds.contains(copy.part))
			bounds.insert(copy.part, bendBounds(*source, bend_axes(copy.part)));
		bendCopy(*source, bend_axes(copy.part), bounds.value(copy.part), names[copy.part], copy.start, copy.fit, frame,
			pivot, mesh, settings_.bend_mesh_angle);
	}
}

void RoadBuilder::rebuild_bend(const CurvePoints &points, const QVector<double> &widths, const QVector<int> &point_samples,
	const QVector<Math::Vec3> &samples, const QVector<double> &distances)
{
	load_bend_parts();

	RoadBend &bend = bend_;
	bend.samples = samples;
	bend.distances = distances;
	bend.point_samples = point_samples;
	bend.rolls = points.rolls;
	bend.widths = widths;
	bend.roll = double(settings_.roll);
	bend.length = distances.last();

	// The way the curve goes at every sample: between the pieces of the polyline on
	// both sides of it, so that the copies turn smoothly. A closed curve goes on past
	// its end to its start.
	const int count = int(samples.size());
	bend.tangents.resize(count);
	for (int k = 0; k < count; ++k)
	{
		int previous = k - 1;
		int next = k + 1;
		if (points.closed)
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
		Math::Vec3 way = unitOrZero(samples[next] - samples[previous]);
		if (Math::length2(way) == 0.0)
			way = k > 0 ? Math::Vec3(bend.tangents[k - 1]) : Math::Vec3(0.0, 1.0, 0.0);
		bend.tangents[k] = Math::vec3(way);
	}

	// The lengths and the bounds of the meshes, measured once: every copy takes them.
	QVector<double> part_lengths(settings_.bend_parts.size(), 0.0);
	QVector<BendBounds> part_bounds(settings_.bend_parts.size());
	for (int k = 0; k < settings_.bend_parts.size(); ++k)
	{
		const auto source = bend_sources_.constFind(settings_.bend_parts[k].source);
		if (source == bend_sources_.constEnd())
			continue;
		part_bounds[k] = bendBounds(*source, bend_axes(k));
		part_lengths[k] = settings_.bend_parts[k].auto_length ? double(part_bounds[k].length()) : double(settings_.bend_parts[k].length);
	}

	// The meshes that are loaded: the pattern ones in order, the first start and the
	// first end (a closed curve has no ends). Nothing without a pattern.
	QVector<int> pattern;
	int start = -1;
	int end = -1;
	for (int k = 0; k < settings_.bend_parts.size(); ++k)
	{
		const RoadBendPart &part = settings_.bend_parts[k];
		if (!bend_sources_.contains(part.source))
			continue;
		// A pattern mesh as many times in a row as its count.
		if (part.role == ROAD_BEND_PATTERN)
		{
			for (int n = 0; n < part.count; ++n)
				pattern.append(k);
		}
		else if (part.role == ROAD_BEND_START && start < 0 && !points.closed)
			start = k;
		else if (part.role == ROAD_BEND_END && end < 0 && !points.closed)
			end = k;
	}
	if (pattern.isEmpty())
		return;
	double cycle = 0.0;
	for (int k : pattern)
		cycle += part_lengths[k];
	if (cycle < 1e-4)
	{
		report(MSG_WARNING, uiText("The pattern takes no length of the curve: set the lengths of its meshes.",
			"Паттерн не занимает длины кривой: задайте длины его мешей."));
		return;
	}

	// The start and the end take their lengths at the ends of the curve; the pattern
	// is repeated between them as many times as fits best, and then all of it is
	// stretched or squeezed a little to fill the curve exactly. A curve too short for
	// them gets one mesh of the pattern, everything squeezed together.
	const double start_length = start >= 0 ? part_lengths[start] : 0.0;
	const double end_length = end >= 0 ? part_lengths[end] : 0.0;
	const double middle = bend.length - start_length - end_length;
	QVector<int> sequence;
	double nominal = 0.0;
	for (int i = 0; sequence.size() < MAX_BEND_COPIES; ++i)
	{
		const int k = pattern[i % pattern.size()];
		const double length = part_lengths[k];
		if (!sequence.isEmpty() && nominal + length * 0.5 > middle)
			break;
		sequence.append(k);
		nominal += length;
	}
	double ends_fit = 1.0;
	double middle_fit = nominal > 1e-9 ? middle / nominal : 1.0;
	if (middle < part_lengths[pattern.first()] * 0.5)
	{
		ends_fit = bend.length / (start_length + end_length + nominal);
		middle_fit = ends_fit;
	}

	qint64 triangles = 0;
	double position = 0.0;
	const auto add = [&](int k, double fit) {
		const double length = part_lengths[k] * fit;
		bend.copies.append(RoadBendCopy{k, position, length, fit});
		position += length;
		triangles += bend_sources_.value(settings_.bend_parts[k].source).numTriangles();
	};
	if (start >= 0)
		add(start, ends_fit);
	for (int k : sequence)
		add(k, middle_fit);
	if (end >= 0)
		add(end, ends_fit);
	// Mesh Angle cuts the copies where the curve turns: their share of its turn adds the
	// triangles of the cuts.
	if (settings_.bend_mesh_angle > 0.0f && bend.length > 1e-9)
	{
		double turn = 0.0;
		for (int i = 0; i + 1 < bend.tangents.size(); ++i)
		{
			const double cosine = qBound(-1.0, double(Math::dot(bend.tangents[i], bend.tangents[i + 1])), 1.0);
			turn += std::acos(cosine) * Math::Consts::RAD2DEG_D;
		}
		QHash<int, QPair<int, double>> by_part;
		for (const RoadBendCopy &copy : bend.copies)
		{
			by_part[copy.part].first += 1;
			by_part[copy.part].second += copy.length;
		}
		triangles = 0;
		for (auto it = by_part.constBegin(); it != by_part.constEnd(); ++it)
		{
			const int k = it.key();
			triangles += bentTriangles(bend_sources_.value(settings_.bend_parts[k].source), bend_axes(k), it.value().first,
				turn * it.value().second / bend.length, settings_.bend_mesh_angle);
		}
	}
	if (triangles > MAX_BEND_TRIANGLES)
	{
		bend.copies.clear();
		report(MSG_WARNING, uiText("The copies of the meshes would have more than %1 triangles: make the pattern longer, the curve shorter or Mesh Angle larger.",
			"У копий мешей было бы больше %1 треугольников: сделайте паттерн длиннее, кривую короче или «Угол меша» больше.").arg(MAX_BEND_TRIANGLES));
		return;
	}
	bend.pattern_copies = int(sequence.size());
	bend.pattern_fit = middle_fit;
	bend.triangles = int(triangles);
	bool first_bounds = true;
	for (const RoadBendCopy &copy : bend.copies)
	{
		const BendBounds &bounds = part_bounds[copy.part];
		bend.right_extent = qMax(bend.right_extent, double(bounds.right_max));
		bend.left_extent = qMax(bend.left_extent, -double(bounds.right_min));
		bend.up_min = first_bounds ? double(bounds.up_min) : qMin(bend.up_min, double(bounds.up_min));
		bend.up_max = first_bounds ? double(bounds.up_max) : qMax(bend.up_max, double(bounds.up_max));
		first_bounds = false;
	}

	// Pieces of whole copies, none longer than piece_length (but at least one copy).
	double piece = 0.0;
	for (int c = 0; c < bend.copies.size(); ++c)
	{
		if (c == 0 || (settings_.piece_length > 0.0f && piece + bend.copies[c].length > double(settings_.piece_length) + 1e-6))
		{
			bend.piece_starts.append(c);
			piece = 0.0;
		}
		piece += bend.copies[c].length;
	}
}

BendFrame RoadBuilder::bend_frame(double distance) const
{
	const RoadBend &bend = bend_;
	BendFrame frame;
	const int count = int(bend.samples.size());
	if (count < 2)
		return frame;

	distance = Math::clamp(distance, 0.0, bend.length);
	int k = int(std::upper_bound(bend.distances.begin(), bend.distances.end(), distance) - bend.distances.begin()) - 1;
	k = qBound(0, k, count - 2);
	const double piece = bend.distances[k + 1] - bend.distances[k];
	const double t = piece > 1e-12 ? Math::clamp((distance - bend.distances[k]) / piece, 0.0, 1.0) : 0.0;
	frame.position = bend.samples[k] + (bend.samples[k + 1] - bend.samples[k]) * Math::Scalar(t);
	Math::vec3 forward = bend.tangents[k] + (bend.tangents[k + 1] - bend.tangents[k]) * float(t);
	forward = Math::length2(forward) > 1e-12f ? Math::normalize(forward) : Math::vec3(0.0f, 1.0f, 0.0f);

	// The roll and the width go from one point of the curve to the next one smoothly,
	// as on a road.
	const int spans = int(bend.point_samples.size()) - 1;
	int span = int(std::upper_bound(bend.point_samples.begin(), bend.point_samples.end(), k) - bend.point_samples.begin()) - 1;
	span = qBound(0, span, qMax(spans - 1, 0));
	const int points = int(bend.rolls.size());
	const int next = (span + 1) % qMax(points, 1);
	const double span_start = bend.distances[bend.point_samples[span]];
	const double span_length = bend.distances[bend.point_samples[span + 1]] - span_start;
	const double f = span_length > 1e-9 ? Math::clamp((distance - span_start) / span_length, 0.0, 1.0) : 0.0;
	const double smooth = f * f * (3.0 - 2.0 * f);
	const double roll = (bend.rolls[span] + (bend.rolls[next] - bend.rolls[span]) * smooth + bend.roll) * Math::Consts::DEG2RAD_D;
	frame.width = float(bend.widths[span] + (bend.widths[next] - bend.widths[span]) * smooth);
	if (span_length > 1e-9 && f > 0.0 && f < 1.0)
		frame.width_slope = float((bend.widths[next] - bend.widths[span]) * 6.0 * f * (1.0 - f) / span_length);

	// Right is level, up leans with the slope of the curve; then both turn by the roll,
	// the right side down for a positive one.
	Math::vec3 right(forward.y, -forward.x, 0.0f);
	right = Math::length2(right) > 1e-12f ? Math::normalize(right) : Math::vec3(1.0f, 0.0f, 0.0f);
	const Math::vec3 up = Math::normalize(Math::cross(right, forward));
	const float c = float(std::cos(roll));
	const float s = float(std::sin(roll));
	frame.forward = forward;
	frame.right = right * c - up * s;
	frame.up = up * c + right * s;
	return frame;
}

MeshPtr RoadBuilder::bend_mesh(int first_copy, int end_copy, Math::Vec3 &pivot) const
{
	// The piece is put where the middle of its curve is.
	const double start = bend_.copies[first_copy].start;
	const double end = bend_.copies[end_copy - 1].start + bend_.copies[end_copy - 1].length;
	pivot = bend_frame((start + end) * 0.5).position;

	MeshPtr mesh = Mesh::create();
	add_bend_copies(first_copy, end_copy, pivot, mesh);
	for (int surface = 0; surface < mesh->getNumSurfaces(); ++surface)
	{
		mesh->createTangents(surface);
		mesh->createBounds(surface);
		mesh->createCollisionData(surface);
	}
	return mesh;
}

} // namespace ArtistTool

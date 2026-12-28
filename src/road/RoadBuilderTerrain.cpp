#include "RoadBuilder.h"
#include "RoadLayer.h"
#include "Localization.h"
#include "UiHelpers.h"
#include "UndoActions.h"

#include <UnigineWorld.h>
#include <QJsonDocument>
#include <algorithm>
#include <cmath>

using namespace Unigine;

namespace ArtistTool
{
QByteArray RoadBuilder::smoothing_data(const RoadSmoothing &settings)
{
	return QJsonDocument(settings.json()).toJson(QJsonDocument::Compact);
}

RoadSmoothing RoadBuilder::point_smoothing(const NodePtr &node, const RoadSmoothing &fallback)
{
	const QByteArray bytes(node->getData(POINT_TERRAIN_DATA));
	if (bytes.isEmpty()) return fallback;
	const auto json = QJsonDocument::fromJson(bytes).object();
	return json.isEmpty() ? fallback : RoadSmoothing::read(json);
}

void RoadBuilder::fetch_terrain(const QVector<Math::Vec3> &points, QVector<double> &heights,
	int first, int size, const QVector<int> *indices, RoadSurface::MaskSamples *masks) const
{
	const auto at = [&](int k) { return indices ? (*indices)[first + k] : first + k; };
	const int channels = masks ? std::min(RoadSurface::MaskCount,Landscape::getActiveTerrain()->getNumDetailMasks()) : 0;
	Vector<LandscapeFetchPtr> batch;
	while (fetches_.size() < size)
	{
		LandscapeFetchPtr fetch = LandscapeFetch::create();
		fetch->setUses(0);
		fetch->setUsesHeight(true);
		fetch->setHolesEnabled(true);
		fetches_.append(fetch);
	}
	for (int k = 0; k < size; ++k)
	{
		const Math::Vec3 &point = points[at(k)];
		for (int id=0; id<channels; ++id) fetches_[k]->setUsesMask(id,true);
		fetches_[k]->setFetchPosition(Math::Vec2(point.x, point.y));
		batch.append(fetches_[k]);
	}
	LandscapeFetch::fetchForce(batch);
	for (int k = 0; k < size; ++k)
	{
		heights[at(k)] = batch[k]->isIntersection() ? double(batch[k]->getPosition().z)
			: NO_GROUND;
		for (int id=0; id<channels; ++id)
		{
			// Pooled requests must return to height-only for the regular preview.
			const float weight = batch[k]->isIntersection() ? batch[k]->getMask(id) : 0.f;
			batch[k]->setUsesMask(id,false);
			if (!(weight > 0.f)) continue;
			auto &values = (*masks)[id];
			if (values.isEmpty()) values.resize(heights.size());
			values[at(k)] = std::max(1,qRound(std::min(weight,1.f)*100.f));
		}
	}
}

void RoadBuilder::refreshTerrain()
{
	terrain_dirty_ = true;
	terrain_error_.clear();
	notify_changed();
}

Qt::CheckState RoadBuilder::selectedSmoothing(RoadSmoothing &values) const
{
	const auto selected = editor_.getSelectedPoints();
	values = settings_.smoothing;
	int overrides = 0;
	for (const auto &point : selected)
	{
		if (QByteArray(point->getData(POINT_TERRAIN_DATA)).isEmpty()) continue;
		if (!overrides) values = point_smoothing(point, settings_.smoothing);
		++overrides;
	}
	if (!overrides) return Qt::Unchecked;
	return overrides == selected.size() ? Qt::Checked : Qt::PartiallyChecked;
}

void RoadBuilder::setSmoothingOverride(bool enabled)
{
	auto *action = new SetNodeDataAction;
	const QByteArray data = enabled ? smoothing_data(settings_.smoothing) : QByteArray();
	for (const auto &point : editor_.getSelectedPoints())
	{
		const QByteArray old(point->getData(POINT_TERRAIN_DATA));
		if (enabled == old.isEmpty()) action->set(point, POINT_TERRAIN_DATA, data);
	}
	SetNodeDataAction::push(action, false);
	notify_changed();
}

void RoadBuilder::setSmoothing(double RoadSmoothing::*field, double value, bool points)
{
	// Editing one field must preserve the precision of the other values,
	// including those inherited from a preset or interpolated at Subdivide.
	const auto edit = [&](RoadSmoothing &p) {
		p.*field = value;
		p.base_falloff = std::min(p.base_falloff, p.falloff);
	};
	if (!points)
	{
		auto settings = settings_;
		edit(settings.smoothing);
		setSettings(settings);
		return;
	}
	auto *action = new SetNodeDataAction;
	for (const auto &point : editor_.getSelectedPoints())
	{
		auto params = point_smoothing(point, settings_.smoothing);
		edit(params);
		action->set(point, POINT_TERRAIN_DATA, smoothing_data(params));
	}
	SetNodeDataAction::push(action);
	notify_changed();
}

std::optional<QPointF> RoadBuilder::terrainAnchor() const
{
	if (!hasRoad() || getNumPoints() < 2) return {};
	// Match the first valid centre sample used by Generate. Before the
	// terrain preview is ready, use the centre of the first road station.
	if (!terrain_dirty_ && !terrain_.target.isEmpty())
	{
		for (int k = terrain_.Mid; k < terrain_.rows.size()*terrain_.Across; k += terrain_.Across)
			if (hasGround(terrain_.ground[k])) return QPointF(terrain_.samples[k].x, terrain_.samples[k].y);
		return {};
	}
	if (grid_.isEmpty()) return {};
	const auto &a = grid_.vertices.first(), &b = grid_.vertices[grid_.columns];
	return QPointF((a.x+b.x)*0.5, (a.y+b.y)*0.5);
}

QString RoadBuilder::terrainSummary() const
{
	if (!hasRoad() || getNumPoints() < 2) return {};
	if (!settings_.hasTerrainEffect()) return {};
	if (!terrain_dirty_ && !terrain_error_.isEmpty()) return terrain_error_;
	if (terrain_dirty_ || visible_terrain_.target.isEmpty()
		|| (view_ != ROAD_VIEW_TERRAIN && (terrain_filter_dirty_ || !terrain_.pending.isEmpty())))
	{
		if (view_ != ROAD_VIEW_TERRAIN)
			return uiText("Select Terrain in the viewport to preview smoothing.",
				"Для предпросмотра выберите «Рельеф» во вьюпорте.");
		if (terrain_dirty_ || terrain_.pending.isEmpty()) return {};
		return uiText("Reading landscape heights…", "Измеряем высоты рельефа…");
	}
	return uiText("Max cut %1 m    ·    Max fill %2 m    ·    Step %3 m",
		"Макс. срез %1 м    ·    Макс. насыпь %2 м    ·    Шаг %3 м")
		.arg(visible_terrain_.max_cut, 0, 'f', 2).arg(visible_terrain_.max_fill, 0, 'f', 2)
		.arg(visible_terrain_.step, 0, 'f', 2);
}

// Interpolate the actual painted vertex channels in road coordinates. In
// particular, Noise Size = 0 hashes vertices, not individual LMap texels.
Math::vec4 RoadGrid::surfaceWeights(double along, double across) const
{
	if (color_along.size() < 2) return Math::vec4(1.f,0.f,0.f,1.f);
	const int row = std::clamp(int(std::upper_bound(color_along.begin(),color_along.end(),along)
		- color_along.begin())-1,0,stations-2);
	const auto sample = [&](int i) {
		const auto start = color_across.begin()+index(i,0);
		const int column = std::clamp(int(std::upper_bound(start,start+columns+1,across)-start)-1,0,columns-1);
		const int k = index(i,column);
		const double t = (across-color_across[k])/std::max(1.e-9,color_across[k+1]-color_across[k]);
		return Math::lerp(masks[k],masks[k+1],float(t));
	};
	const double t = std::clamp((along-color_along[row])/std::max(1.e-9,color_along[row+1]-color_along[row]),0.,1.);
	return Math::lerp(sample(row),sample(row+1),float(t));
}

void RoadBuilder::apply_surface_profile()
{
	const auto &profile = settings_.surface;
	terrain_.layoutSurface(settings_.usesSurfaceProfile() ? &profile : nullptr);
	if (!terrain_.relief.isEmpty())
	{
		using CrossSection = QVector<RoadSurface::Values>;
		const int count = terrain_.surfaceCount();
		CrossSection heights(count,RoadSurface::Values{});
		QMap<int,CrossSection> masks;
		// A disabled profile must not register its masks: an assigned zero
		// in an active profile would otherwise overwrite the terrain.
		for (int k = 0; k < 3; ++k)
		{
			if (!profile.active(k)) continue;
			const auto &curve = profile.curves[k];
			for (int j=0; j<count; ++j)
				heights[j][k] = RoadSurface::evaluate(curve,terrain_.surfaceX[j],settings_.width*.5);
			for (int id : RoadSurface::assignedMasks(curve))
			{
				auto &section = masks[id];
				if (section.isEmpty()) section.fill(RoadSurface::Values{},count);
				for (int j=0; j<count; ++j)
					section[j][k] = RoadSurface::maskAt(curve,id,terrain_.surfaceX[j]);
			}
		}
		for (auto it=masks.cbegin(); it!=masks.cend(); ++it)
			terrain_.masks[it.key()].resize(terrain_.relief.size());
		const auto byte = [](double x) { return quint8(qRound(std::clamp(x,0.,1.)*255.)); };
		for (int i = 0; i < terrain_.rows.size(); ++i)
		{
			const auto &r = terrain_.rows[i];
			for (int j = 0; j < count; ++j)
			{
				const double u = (terrain_.surfaceX[j]+1.)*.5;
				const auto mask = grid_.surfaceWeights(r.span+r.along,u);
				const auto weights = profile.blendWeights(mask);
				const auto mix = [&](const RoadSurface::Values &v) {
					return v[0]*weights[0]+v[1]*weights[1]+v[2]*weights[2];
				};
				const double coverage = r.contact*mask.x;
				const int index = i*count+j;
				terrain_.relief[index] = coverage*mix(heights[j])*.01;
				auto dst = terrain_.masks.begin();
				for (auto it=masks.cbegin(); it!=masks.cend(); ++it,++dst)
					dst.value()[index] = {byte(mix(it.value()[j])*.01),byte(coverage)};
			}
		}
	}
}

void RoadBuilder::update_terrain(bool mouse_held)
{
	const auto path = editor_.getPathNode();
	if (!path) return;
	if (!settings_.hasTerrainEffect() || path->getNumChildren() < 2) return;
	if (terrain_dirty_)
	{
		// Do not stall a point drag on synchronous landscape requests.
		if (mouse_held) return;
		prepare_terrain();
		notify_changed();
	}
	if (terrain_.samples.isEmpty()) return;
	// Reuse the centreline. Finish one consistent set of shoulder heights
	// before starting the latest requested filter, skipping intermediate clicks.
	auto &pending = terrain_.pending;
	const auto configure = [&]() {
		terrain_filter_dirty_ = false;
		QVector<RoadSmoothing> overrides;
		if (settings_.terrain_mode != TerrainMode::Off)
			for (int i = 0; i < path->getNumChildren(); ++i)
				overrides.append(point_smoothing(path->getChild(i), settings_.smoothing));
		terrain_.configure(overrides, settings_.terrain_mode);
		apply_surface_profile();
	};
	if (pending.isEmpty() && terrain_filter_dirty_) configure();
	if (!pending.isEmpty())
	{
		if (!Landscape::getActiveTerrain()) { terrain_dirty_ = true; return; }
		const int batch = std::min(int(pending.size()), visible_terrain_.target.isEmpty() && terrain_.relief.isEmpty() ? 1024 : FETCH_BATCH);
		const int first = int(pending.size()) - batch;
		RoadLayer::withoutPrevious(root_, settings_.terrain_layer, [&]() {
			fetch_terrain(terrain_.samples, terrain_.ground, first, batch, &pending);
		});
		pending.resize(first);
		if (!pending.isEmpty()) return;
		// The first pass measures the centreline and the two fixed road edges.
		if (terrain_.opacity.isEmpty())
		{
			configure();
			if (!pending.isEmpty()) return;
		}
	}
	if (!terrain_.target.isEmpty()) return;
	terrain_.finish();
	visible_terrain_ = terrain_;
	terrain_error_ = terrain_.valid_rows ? QString()
		: uiText("No terrain under this road.", "Под дорогой нет данных рельефа.");
	notify_changed();
}

bool RoadBuilder::measure_terrain()
{
	terrain_dirty_ = true;
	do
	{
		update_terrain(false);
		if (terrain_dirty_ || !terrain_error_.isEmpty() || terrain_.samples.isEmpty()) return false;
	} while (!terrain_.pending.isEmpty());
	return terrain_.valid_rows > 0 && !terrain_.target.isEmpty();
}

void RoadBuilder::setProfileCapture(int layer, bool masks)
{
	if (layer == capture_layer_) return;
	if (layer >= 0 && (!active_ || layer >= int(settings_.surface.curves.size())
		|| !settings_.usesSurfaceProfile() || !World::isLoaded() || !Landscape::getActiveTerrain()))
	{
		report(MSG_WARNING,uiText("Capture requires an active Landscape Terrain.",
			"Для снятия профиля нужен активный Landscape Terrain."));
		layer = -1;
	}
	capture_layer_ = layer;
	capture_masks_ = masks;
	profile_start_.reset();
	notify_changed();
}

void RoadBuilder::capture_profile_point(const Math::Vec3 &point)
{
	if (!profile_start_)
	{
		profile_start_ = point;
		notify_changed();
		return;
	}
	const auto delta = point - *profile_start_;
	if (std::hypot(delta.x,delta.y) < .05)
	{
		report(MSG_WARNING,uiText("Place the second point at least 5 cm away.",
			"Поставьте вторую точку на расстоянии хотя бы 5 см."));
		return;
	}
	// Read the visible landscape, including any previously baked road layer.
	constexpr int count = 129;
	QVector<Math::Vec3> samples(count);
	QVector<double> heights(count);
	for (int i=0; i<count; ++i)
		samples[i] = *profile_start_ + delta * (Math::Scalar(i) / Math::Scalar(count-1));
	RoadSurface::MaskSamples masks;
	auto *details = capture_masks_ ? &masks : nullptr;
	fetch_terrain(samples,heights,0,count,nullptr,details);
	RoadSettings settings = settings_;
	auto &curve = settings.surface.curves[capture_layer_];
	auto captured = RoadSurface::capture(heights,double(settings.width)*.5,curve,details);
	if (captured.isEmpty())
	{
		report(MSG_WARNING,uiText("Missing terrain or relief exceeds ±1 m. Pick another end point or press Esc.",
			"Есть разрыв рельефа или перепад больше ±1 м. Выберите другой конец или нажмите Esc."));
		return;
	}
	curve = std::move(captured);
	capture_layer_ = -1;
	profile_start_.reset();
	setSettings(settings,false);
	report(MSG_INFO,details
		? uiText("Captured %1 points and %2 terrain masks.","Снят профиль. Точек %1, масок %2.").arg(curve.size()).arg(masks.size())
		: uiText("Captured surface profile (%1 points).","Снят профиль (%1 точек).").arg(curve.size()));
}

} // namespace ArtistTool

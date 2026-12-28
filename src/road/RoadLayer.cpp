#include "RoadLayer.h"
#ifdef ARTIST_TOOL_DEV_PAGES
#include "Regression.h"
#endif
#include "RoadCutout.h"
#include "GeneratedFiles.h"
#include "Localization.h"
#include "ViewportPicking.h"
#include <editor/UnigineAssetManager.h>
#include <UnigineFileSystem.h>
#include <UnigineLog.h>
#include <UnigineTextures.h>
#include <QComboBox>
#include <QMessageBox>
#include <QCoreApplication>
#include <QBitArray>
#include <QDataStream>
#include <QDateTime>
#include <QFileInfo>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QQueue>
#include <QRectF>
#include <QSettings>
#include <QTemporaryDir>
#include <QTimer>
#include <QUuid>
#include <QtEndian>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <utility>

namespace ArtistTool::RoadLayer
{
using namespace Unigine;
namespace
{
constexpr int Tile = 128;
constexpr int MaxBlocks = 2048;
constexpr char binding[] = "artist_tool_road_lmap";
constexpr char footprints[] = "artist_tool_road_profiles";
constexpr char ownLayer[] = "artist_tool_height_layer";
constexpr char pendingWrites[] = "artist_tool_road_pending";
constexpr char removalsKey[] = "artist_tool_road_removed_profiles";
constexpr char writerBusy[] = "artist_tool_landscape_busy";
QString key(const UGUID &id) { return id.isValid() ? QString::fromUtf8(id.makeString().get()) : QString(); }

QVector<LandscapeLayerMapPtr> layers()
{
	Vector<NodePtr> nodes;
	World::getNodesByType(Node::LANDSCAPE_LAYER_MAP, nodes);
	QVector<LandscapeLayerMapPtr> result;
	for (const auto &node : nodes)
		if (isNodeAlive(node) && !isEditorInternal(node))
			result.append(checked_ptr_cast<LandscapeLayerMap>(node));
	return result;
}

QString previous(const NodePtr &root)
{
	const QByteArray bytes(root->getData(binding));
	if (bytes.isEmpty()) return {};
	const auto prefix = QByteArray::number(root->getID()) + ':';
	return bytes.startsWith(prefix) ? QString::fromUtf8(bytes.mid(prefix.size())) : QString();
}

// Only the container codec is reversible. Texture compression converts the
// samples themselves (for example R32F to R16F) and must never be round-tripped.
constexpr int MaskTextures = 5; // Twenty channels packed into five RGBA textures.
bool lossless(const LandscapeMapFileSettingsPtr &s)
{
	if (s->isEnabledHeightTextureCompression() || s->isEnabledOpacityHeightTextureCompression()
		|| s->isEnabledAlbedoTextureCompression()) return false;
	for (int i = 0; i < MaskTextures; ++i)
		if (s->isEnabledMaskTextureCompression(i) || s->isEnabledMaskOpacityTextureCompression(i)) return false;
	return true;
}

// Keep the original codecs across a single asynchronous write. A subsequent
// Undo/Redo checks the file afresh in case its import settings have changed.
class MapCompression
{
	LandscapeMapFileCompressionPtr codec;
	bool convert(bool pack)
	{
		QTemporaryDir cache;
		if (!cache.isValid()) return false;
		codec->setCacheDirectory(cache.path().toUtf8().constData());
		if (!(pack ? codec->compress(true) : codec->decompress(true))) return false;
		const auto check = LandscapeMapFileSettings::create();
		return check->load(codec->getGUID()) && check->isCompressed() == pack && (!pack || lossless(check));
	}
public:
	void initNew(const UGUID &id)
	{
		codec = LandscapeMapFileCompression::create();
		codec->setGUID(id);
		codec->setCompressorAll(Landscape::COMPRESSOR_TYPE_JACKALLESS);
	}

	bool begin(const UGUID &id, bool restore_lossless)
	{
		const auto s = LandscapeMapFileSettings::create();
		if (!s->load(id)) return false;
		if (!s->isCompressed())
		{
			if (restore_lossless) initNew(id);
			return true;
		}
		if (!lossless(s)) return false;
		codec = LandscapeMapFileCompression::create();
		codec->setGUID(id);
		codec->setHeightCompressor(s->getHeightCompressor());
		codec->setOpacityHeightCompressor(s->getOpacityHeightCompressor());
		codec->setAlbedoCompressor(s->getAlbedoCompressor());
		for (int i = 0; i < MaskTextures; ++i)
		{
			codec->setMaskCompressor(i, s->getMaskCompressor(i));
			codec->setMaskOpacityCompressor(i, s->getMaskOpacityCompressor(i));
		}
		if (convert(false)) return true;
		codec = {};
		return false;
	}

	bool finish()
	{
		if (!codec) return true;
		const bool ok = convert(true);
		codec = {};
		return ok;
	}
};

// A layer just created by Generate can still be loading when New Road is
// clicked. Only show such layers in the picker. Writing requires full validation.
bool writable(const LandscapeLayerMapPtr &layer, bool allow_loading = false)
{
	if (!layer->isEnabled() || layer->getPossessor() || !layer->getGUID().isValid()
		|| !QFileInfo(QString::fromUtf8(FileSystem::getAbsolutePath(layer->getGUID()).get())).isWritable()) return false;
	if (!layer->isInit()) return allow_loading && layer->hasData(ownLayer);
	if (layer->isCompressed())
	{
		const auto s = LandscapeMapFileSettings::create();
		if (!s->load(layer->getGUID()) || !lossless(s)) return false;
	}
	return layer->isEnabledHeight() && layer->isEnabledOpacityHeight()
		&& layer->getHeightBlending() == Landscape::ALPHA_BLEND && layer->getHeightScale() > 0;
}

// Keep the last generated cross sections, not a second heightmap. A neighbouring
// road may have moved in the editor without Generate, or its layer may be unloaded.
struct SurfaceSample
{
	qint32 ground_mm{}; // Original terrain relative to the banked smoothing plane.
	qint16 offset_tenths_mm{};
	std::array<RoadSurface::Mask,RoadSurface::MaskCount> masks{};
};
struct Section
{
	double x{}, y{}, rx{}, ry{}, width{}, bank{}, core{}, fade{}, z{}, amount{};
	bool valid{};
	double left_fade{fade}; // Version 1 used one width on both sides.
	QVector<SurfaceSample> surface;
	QVector<double> columns; // Shared across all valid rows.
	quint32 channels{};
	bool affectsHeight() const { return amount > 0 || !surface.isEmpty(); }
};
using Profile = QVector<Section>;
Profile capture(const RoadTerrainPreview &t)
{
	Profile result;
	quint32 channels = 0;
	for (int channel : t.masks.keys()) channels |= 1u << channel;
	for (int i = 0; i < t.rows.size(); ++i)
	{
		const auto &r = t.rows[i];
		const int mid = i * t.Across + t.Mid;
		const auto &c = t.samples[mid], &edge = t.samples[mid + t.RoadEdge];
		const double width = t.halfWidth(mid, 1);
		const bool valid = hasGround(t.ground[mid]);
		result.append({double(c.x), double(c.y), r.right_x, r.right_y, width, double(edge.z),
			std::max(0., width + r.smoothing.offset), r.right_falloff,
			r.amount > 0 ? r.center_height : valid ? t.ground[mid] : 0., r.amount, valid, r.left_falloff});
		if (!t.relief.isEmpty() && valid)
		{
			auto &s = result.last();
			s.channels = channels;
			s.columns = t.surfaceX;
			s.surface.reserve(t.surfaceCount());
			for (int j = 0; j < t.surfaceCount(); ++j)
			{
				const int k = t.surfaceStart(i)+j;
				if (!hasGround(t.ground[k])) { s.surface.append(SurfaceSample{}); continue; }
				const double residual = t.ground[k]-s.z-t.samples[k].z;
				s.surface.append({qint32(std::round(std::clamp(residual,-2.e6,2.e6)*1000.)),
					qint16(std::round(t.relief[i*t.surfaceCount()+j]*10000.))});
				for (auto it=t.masks.cbegin(); it!=t.masks.cend(); ++it)
					s.surface.last().masks[it.key()] = it.value()[i*t.surfaceCount()+j];
			}
		}
	}
	if (t.closed && !result.isEmpty()) result.append(result.first());
	return result;
}

quint32 maskChannels(const Profile &rows)
{
	for (const auto &row : rows) if (row.valid) return row.channels;
	return 0;
}

QByteArray encode(const Profile &rows)
{
	QByteArray bytes;
	QDataStream out(&bytes, QIODevice::WriteOnly);
	// v3 records that this road participates in junction blending. Old maps
	// keep their exact previous surface for Undo until each road is regenerated.
	const auto first = std::find_if(rows.begin(),rows.end(),[](const Section &r){return !r.surface.isEmpty();});
	const bool surface = first != rows.end();
	const auto channels = maskChannels(rows);
	out << quint32(surface ? 7 : 3) << quint32(rows.size());
	if (surface)
	{
		out << channels << quint16(first->columns.size());
		for (double x : first->columns) out << x;
	}
	for (const auto &r : rows)
	{
		out << r.x << r.y << r.rx << r.ry << r.width << r.bank << r.core << r.fade << r.z << r.amount << r.valid << r.left_fade;
		if (surface && r.valid)
			for (const auto &p : r.surface)
			{
				out << p.ground_mm << p.offset_tenths_mm;
				for (int m=0; channels>>m; ++m)
					if (channels & (1u<<m)) out << p.masks[m].opacity << p.masks[m].value;
			}
	}
	return qCompress(bytes, 3).toBase64();
}
bool decode(const QString &value, Profile &rows, bool *blend = nullptr)
{
	const auto bytes = QByteArray::fromBase64(value.toLatin1());
	constexpr quint32 max_bytes = 4096u + 8193u*(89u + RoadTerrainPreview::MaxSamples*(6u + 2u*RoadSurface::MaskCount));
	if (bytes.size() < 5 || qFromBigEndian<quint32>(bytes.constData()) > max_bytes) return false;
	QDataStream in(qUncompress(bytes));
	quint32 version{}, n{};
	in >> version >> n;
	if ((version < 1 || version > 7) || n < 2 || n > 8193) return false;
	quint32 channels{};
	if (version >= 5)
	{
		in >> channels;
		if ((!channels && version < 7) || channels >> RoadSurface::MaskCount) return false;
	}
	QVector<double> columns;
	if (version == 7)
	{
		quint16 count{};
		in >> count;
		if (count < 2 || count > RoadTerrainPreview::MaxSamples) return false;
		for (int i=0; i<count; ++i)
		{
			double x{};
			in >> x;
			if (!(x >= -1. && x <= 1.) || (i && x <= columns.last())) return false;
			columns.append(x);
		}
		if (columns.first()!=-1. || columns.last()!=1.) return false;
	}
	else if (version >= 4)
		for (int i=0; i<=32; ++i) columns.append(i/16.-1.);
	if (blend) *blend = version >= 3;
	rows.resize(n);
	for (auto &r : rows)
	{
		in >> r.x >> r.y >> r.rx >> r.ry >> r.width >> r.bank >> r.core >> r.fade >> r.z >> r.amount >> r.valid;
		if (version >= 2) in >> r.left_fade;
		else r.left_fade = r.fade;
		r.surface.clear();
		r.channels = channels;
		if (version >= 4 && r.valid)
		{
			r.columns = columns;
			r.surface.resize(columns.size());
			for (auto &p : r.surface)
			{
				in >> p.ground_mm >> p.offset_tenths_mm;
				if (std::abs(int(p.offset_tenths_mm)) > 10000) return false;
				for (int m=0; channels>>m; ++m)
				{
					if (!(channels & (1u<<m))) continue;
					in >> p.masks[m].opacity;
					p.masks[m].value = 255;
					if (version >= 6) in >> p.masks[m].value;
				}
			}
		}
		if (!std::isfinite(r.left_fade) || r.left_fade < 0) return false;
		if (!std::isfinite(r.x+r.y+r.rx+r.ry+r.width+r.bank+r.core+r.fade+r.z+r.amount)
			|| r.amount < 0 || r.amount > 1 || r.fade < 0 || r.core < 0) return false;
	}
	return in.status() == QDataStream::Ok && in.atEnd();
}

struct Grid
{
	Math::Mat4 local;
	double dx{}, dy{}, scale{};
	int nx{}, ny{};
	double origin_z{};

	QString indexKey() const
	{
		QByteArray bytes;
		QDataStream out(&bytes,QIODevice::WriteOnly);
		out << nx << ny << dx << dy << origin_z;
		for (int i=0; i<4; ++i)
		{
			const auto column = local.getColumn3(i);
			out << double(column.x) << double(column.y);
		}
		// Old keys were generated with the default height scale.
		if (scale != 1.) out << scale;
		return QString::fromLatin1(bytes.toBase64());
	}

	// Saving and loading a node can round its transform or change the sign of
	// zero. Allow sub-texel roundoff only, not a new pixel grid.
	bool compatible(const QString &stored) const
	{
		QDataStream in(QByteArray::fromBase64(stored.toLatin1()));
		int w{}, h{};
		double sx{}, sy{}, z{}, height_scale = 1.;
		in >> w >> h >> sx >> sy >> z;
		if (w != nx || h != ny) return false;
		const double extent = std::max({nx*dx, ny*dy, 1.});
		const double tolerance = 0.001*std::min(dx,dy);
		if (!(std::abs(sx-dx)*nx <= tolerance && std::abs(sy-dy)*ny <= tolerance
			&& std::abs(z-origin_z) <= tolerance)) return false;
		for (int i=0; i<4; ++i)
		{
			double x{}, y{};
			in >> x >> y;
			const auto column = local.getColumn3(i);
			if (!(std::hypot(x-column.x,y-column.y)*(i == 3 ? 1. : extent) <= tolerance)) return false;
		}
		if (!in.atEnd()) in >> height_scale;
		return in.status() == QDataStream::Ok && in.atEnd() && height_scale == scale;
	}
};
struct Pixel
{
	float height{}, opacity{};
};
struct Change
{
	Pixel before, after;
};
using Block = QVector<Change>;
struct Vertex
{
	double x, y, z, amount, fade;
	double lateral{};
	const Section *section{};
};

// A tile also needs the neighbouring samples to grade a junction which
// crosses a tile border. Keep that scratch space local to one tile.
enum class Pass { Before, After, Both };
struct Triangle { Vertex a,b,c; };
struct Strip
{
	QString owner;
	Pass pass;
	bool blend;
	QVector<Triangle> triangles;
	double height_scale{1.};
	quint32 channels{};
};
struct MaskPixels
{
	QByteArray value, opacity;
};
struct MaskRect
{
	int block, x, y, w, h;
	MaskPixels before, after;
};
using MaskTile = std::array<MaskPixels,MaskTextures>;
constexpr int MaxRadius = 48;
constexpr double JunctionMetres = 2.5;
constexpr double RefreshMetres = 5.;
constexpr char refreshedTiles[] = "artist_tool_road_refreshed_tiles";
using TileKey = QPair<int,int>;
struct Raster
{
	// Plane 0 is height. Planes 1..5 are packed mask textures.
	using DirtyPlanes = std::array<QBitArray,MaskTextures+1>;
	QMap<TileKey,DirtyPlanes> retry;
	quint32 retry_channels{};
	bool restore_lossless{};
	QMap<TileKey, QVector<Strip>> tiles;
	// Keep the samples referenced by triangles alive until resolve(), including
	// the neighbours decoded one at a time in Plan::prepare.
	QVector<Profile> surfaces;
	QJsonObject refreshed;
	double dx, dy;
	int rx, ry;
	explicit Raster(const Grid &g)
		: dx(g.dx), dy(g.dy), rx(std::clamp(int(std::ceil(JunctionMetres/g.dx)), 2, MaxRadius)),
		  ry(std::clamp(int(std::ceil(JunctionMetres/g.dy)), 2, MaxRadius)) {}
};

// Persist just the rectangles awaiting I/O, never a copy of the terrain.
// Recompose them from the current footprints even when Generate hasn't
// changed any parameters (or the road has moved to another map).
bool restoreRegions(Raster &raster, const Grid &grid, const QString &record)
{
	const auto bytes = QByteArray::fromBase64(record.toLatin1());
	if (bytes.size()<5 || qFromBigEndian<quint32>(bytes.constData()) > 128u*1024*1024) return false;
	QDataStream in(qUncompress(bytes));
	quint32 channels{};
	bool packed{};
	in >> channels >> packed;
	if (channels >> RoadSurface::MaskCount || in.atEnd()) return false;
	raster.retry_channels |= channels;
	raster.restore_lossless |= packed;
	while (!in.atEnd())
	{
		qint32 x{},y{};
		quint8 plane{},w{},h{};
		in >> x >> y >> plane >> w >> h;
		if (in.status()!=QDataStream::Ok || plane>MaskTextures || !w || !h || x<0 || y<0
			|| x>grid.nx-w || y>grid.ny-h || x%Tile+w>Tile || y%Tile+h>Tile) return false;
		const TileKey tile{x/Tile,y/Tile};
		auto &bits = raster.retry[tile][plane];
		if (raster.retry.size()>MaxBlocks) return false;
		if (bits.isEmpty()) bits.resize(Tile*Tile);
		for (int row=0; row<h; ++row)
		{
			const int first = (y%Tile+row)*Tile+x%Tile;
			bits.fill(true,first,first+w);
		}
		if (!raster.tiles.contains(tile)) raster.tiles.insert(tile,QVector<Strip>{});
	}
	return true;
}

bool raster(const Grid &g, const Profile &rows, const QString &owner, Pass pass, bool blend, Raster &raster,
	QRect *bounds = nullptr)
{
	// Only the generated road can extend the update. The filter keeps its
	// own (smaller) support and unchanged roads only populate existing tiles.
	const int padX = pass == Pass::After ? std::max(raster.rx+1, int(std::ceil(RefreshMetres/g.dx))) : raster.rx+1;
	const int padY = pass == Pass::After ? std::max(raster.ry+1, int(std::ceil(RefreshMetres/g.dy))) : raster.ry+1;
	bool retained = false;
	const quint32 channels = maskChannels(rows);
	const auto index = [&](Vertex a, Vertex b, Vertex c) {
		const double x0 = std::min({a.x,b.x,c.x}), x1 = std::max({a.x,b.x,c.x});
		const double y0 = std::min({a.y,b.y,c.y}), y1 = std::max({a.y,b.y,c.y});
		if (x0 < -1.e-4 || y0 < -1.e-4 || x1 > g.nx+1.e-4 || y1 > g.ny+1.e-4) return false;
		if (std::abs((b.x-a.x)*(c.y-a.y)-(b.y-a.y)*(c.x-a.x)) < 1.e-10) return true;
		const int left = std::max(0,int(std::floor(x0))-padX);
		const int right = std::min(g.nx,int(std::ceil(x1))+padX);
		const int bottom = std::max(0,int(std::floor(y0))-padY);
		const int top = std::min(g.ny,int(std::ceil(y1))+padY);
		if (bounds)
			*bounds |= QRect(QPoint(left/Tile,bottom/Tile),QPoint((right-1)/Tile,(top-1)/Tile));
		for (int ty = bottom/Tile; ty*Tile < top; ++ty)
			for (int tx = left/Tile; tx*Tile < right; ++tx)
			{
				const TileKey key{tx,ty};
				auto it = raster.tiles.find(key);
				if (it == raster.tiles.end())
				{
					// Neighbours cannot extend the dirty region to the whole map.
					if (pass == Pass::Both) continue;
					if (raster.tiles.size() >= MaxBlocks) return false;
					it = raster.tiles.insert(key, QVector<Strip>{});
				}
				if (a.section && !retained)
				{
					raster.surfaces.append(rows);
					retained = true;
				}
				auto &list = it.value();
				if (list.isEmpty() || list.last().owner != owner || list.last().pass != pass)
					list.append(Strip{owner,pass,blend,{},g.scale,channels});
				list.last().triangles.append(Triangle{a,b,c});
			}
		return true;
	};
	auto vertex = [&](const Section &r,int side,int band) {
		const double distance = band == 0 ? 0. : band == 1 ? std::min(r.width,r.core)
			: band == 2 ? r.core : r.core + (side < 0 ? r.left_fade : r.fade);
		const double bank = r.bank*std::min(1.,distance/std::max(r.width,1.e-9));
		auto p = g.local * Math::Vec3(r.x + side*distance*r.rx,r.y + side*distance*r.ry,r.z + side*bank + g.origin_z);
		return Vertex{p.x/g.dx,p.y/g.dy,p.z/g.scale,r.amount,band == 3 ? 1. : 0.,
			side*distance/std::max(r.width,1.e-9),r.surface.isEmpty() ? nullptr : &r};
	};
	for (int i = 1; i < rows.size(); ++i)
	{
		const auto &a = rows[i-1], &b = rows[i];
		if (!a.valid || !b.valid || (!a.affectsHeight() && !b.affectsHeight())) continue;
		for (int side : {-1,1})
		{
			auto x = vertex(a,side,0), y = vertex(b,side,0);
			for (int j = 1; j <= 3; ++j)
			{
				auto z = vertex(a,side,j), w = vertex(b,side,j);
				if (!index(x,y,z) || !index(y,w,z)) return false;
				x = z; y = w;
			}
		}
	}
	return true;
}

// Resolve the triangles of one road first. Shared edges and folded strips
// must not give the same road extra weight in the intersection.
void paintStrip(const Strip &strip, const QRect &box, QVector<Pixel> &pixels, MaskTile *masks)
{
	pixels.fill(Pixel{},box.width()*box.height());
	for (const auto &[a,b,c] : strip.triangles)
	{
		const double area = (b.x-a.x)*(c.y-a.y)-(b.y-a.y)*(c.x-a.x);
		const int left = std::max(box.left(),int(std::floor(std::min({a.x,b.x,c.x}))));
		const int right = std::min(box.right()+1,int(std::ceil(std::max({a.x,b.x,c.x}))));
		const int bottom = std::max(box.top(),int(std::floor(std::min({a.y,b.y,c.y}))));
		const int top = std::min(box.bottom()+1,int(std::ceil(std::max({a.y,b.y,c.y}))));
		for (int y = bottom; y < top; ++y)
			for (int x = left; x < right; ++x)
			{
				const double px = x+.5-a.x, py = y+.5-a.y;
				const double v = (px*(c.y-a.y)-py*(c.x-a.x))/area;
				const double w = ((b.x-a.x)*py-(b.y-a.y)*px)/area;
				const double u = 1-v-w;
				if (std::min({u,v,w}) < -1.e-8) continue;
				const double f = std::clamp(u*a.fade+v*b.fade+w*c.fade,0.,1.);
				double amount = u*a.amount+v*b.amount+w*c.amount;
				double height = u*a.z+v*b.z+w*c.z;
				const double lateral = u*a.lateral+v*b.lateral+w*c.lateral;
				if (a.section && b.section && c.section && std::abs(lateral) < 1.)
				{
					// Sample in road space, without tessellating every strip into
					// dozens of extra triangles per tile. Preserve the underlying
					// terrain even where Auto has zero smoothing influence.
					double t;
					const int j = RoadTerrainPreview::interval(a.section->columns,lateral,t);
					const auto sample = [&](auto value) {
						const auto at = [&](const Vertex &p) {
							const auto &s = p.section->surface;
							return Math::lerp(double(value(s[j])),double(value(s[j+1])),t);
						};
						return u*at(a)+v*at(b)+w*at(c);
					};
					if (masks && strip.channels)
					{
						const int tx=x-box.left()-(box.width()-Tile)/2, ty=y-box.top()-(box.height()-Tile)/2;
						if (tx>=0 && tx<Tile && ty>=0 && ty<Tile)
							for (int m=0; strip.channels>>m; ++m)
							{
								if (!(strip.channels & (1u<<m))) continue;
								const double coverage = sample([m](const auto &p){return p.masks[m].opacity;});
								const int opacity = qRound(coverage);
								if (!opacity) continue;
								const int index = (ty*Tile+tx)*4+m%4;
								auto &dst = (*masks)[m/4];
								if (opacity < uchar(dst.opacity[index])) continue;
								// Interpolate premultiplied weights so transparent samples
								// at the edge do not darken the assigned value.
								const int value = std::clamp(qRound(sample([m](const auto &p){
									return p.masks[m].value*p.masks[m].opacity;
								})/coverage),0,255);
								if (opacity == uchar(dst.opacity[index]) && value <= uchar(dst.value[index])) continue;
								dst.value[index] = char(value);
								dst.opacity[index] = char(opacity);
							}
					}
					const double dz = sample([](const auto &p){return p.offset_tenths_mm;})*.0001;
					if (std::abs(dz) > 1.e-7)
					{
						// Solve Alpha Blend for the smoothed height plus dz.
						// Fade coverage near zero instead of stamping a hard edge.
						const double coverage = std::max(amount,std::min(1.,std::abs(dz)/.05));
						const double ground = sample([](const auto &p){return p.ground_mm;})*.001;
						height += (dz+(coverage-amount)*ground)/(coverage*strip.height_scale);
						amount = coverage;
					}
				}
				const float alpha = float(std::clamp(amount*(1.-Math::smoothstep(f)),0.,1.));
				if (alpha <= 0) continue;
				auto &out = pixels[(y-box.top())*box.width()+x-box.left()];
				const float z = float(height);
				if (alpha > out.opacity || (alpha == out.opacity && z > out.height)) out = {z,alpha};
			}
	}
}

struct Grade
{
	double z{}, weight{}, opacity{}, coverage{}, junction{}, opacity_seam{};
};

// A separable compact kernel smooths the profile and feathers the seam mask.
// Normalization excludes empty texels: zero height is a real elevation.
void filterGrade(const Grade *src, Grade *dst, int count, int stride, int radius)
{
	double kernel[MaxRadius+1];
	for (int i = 0; i <= radius; ++i)
		kernel[i] = 1. - Math::smoothstep(double(i)/(radius+1));
	for (int i = 0; i < count; ++i)
	{
		Grade sum;
		for (int j = -radius; j <= radius; ++j)
		{
			const auto &p = src[(i+j)*stride];
			const double k = kernel[std::abs(j)];
			sum.z += k*p.z;
			sum.weight += k*p.weight;
			sum.opacity += k*p.opacity;
			sum.coverage += k*p.coverage;
			sum.junction = std::max(sum.junction, k*p.junction);
			sum.opacity_seam = std::max(sum.opacity_seam, k*p.opacity_seam);
		}
		dst[i*stride] = sum;
	}
}

void composite(const QVector<Strip> &strips, const QRect &box, Pass pass, Block &block, MaskTile *masks, bool includeLegacy = false)
{
	const int w = box.width(), h = box.height();
	const int x0 = (w-Tile)/2, y0 = (h-Tile)/2;
	// Most road tiles contain only one profile. Preserve its exact heights
	// and opacity without materializing a neighbourhood for the filter.
	const Strip *single = nullptr;
	bool multiple = false;
	for (const auto &road : strips)
	{
		if (road.pass != pass && road.pass != Pass::Both) continue;
		if (single) { multiple = true; break; }
		single = &road;
	}
	if (!single) return;
	QVector<Pixel> pixels;
	if (!multiple)
	{
		paintStrip(*single, box.adjusted(x0,y0,-x0,-y0), pixels, masks);
		for (int k = 0; k < pixels.size(); ++k)
			(pass == Pass::Before ? block[k].before : block[k].after) = pixels[k];
		return;
	}
	const int count = w*h;
	QVector<Pixel> top(count);
	QVector<Grade> field(count);
	QVector<int> source(count, -1);
	bool junction = false;
	for (int id = 0; id < strips.size(); ++id)
	{
		const auto &road = strips[id];
		if (road.pass != pass && road.pass != Pass::Both) continue;
		paintStrip(road,box,pixels,masks);
		for (int i = 0; i < count; ++i)
		{
			const Pixel p = pixels[i];
			if (!p.opacity) continue;
			auto &out = top[i];
			auto &g = field[i];
			if (source[i] >= 0 && (includeLegacy || road.blend || strips[source[i]].blend)
				&& (p.height != out.height || p.opacity != out.opacity))
			{
				g.junction = 1.;
				junction = true;
			}
			g.weight += p.opacity;
			g.z += double(p.height)*p.opacity;
			if (p.opacity > out.opacity || (p.opacity == out.opacity && p.height > out.height))
			{
				out = p;
				source[i] = id;
			}
		}
	}
	// End-to-end roads can meet between texel centres, with no overlapping
	// samples at all. Mark both sides, leaving gaps and unpainted land alone.
	for (int y = 1; y < h; ++y)
		for (int x = 1; x < w; ++x)
		{
			const int i = y*w+x, a = source[i];
			if (a < 0) continue;
			for (int j : {i-1,i-w})
			{
				const int b = source[j];
				if (b < 0) continue;
				const double jump = std::abs(top[i].opacity-top[j].opacity);
				// A hairpin can also end on its own shoulder inside a crossing.
				// Limit that correction to samples shared by multiple profiles.
				if (a == b)
				{
					if (jump > .1 && (field[i].weight > top[i].opacity || field[j].weight > top[j].opacity))
						field[i].opacity_seam = field[j].opacity_seam = 1.;
					continue;
				}
				if (!includeLegacy && !strips[a].blend && !strips[b].blend) continue;
				field[i].junction = field[j].junction = 1.;
				if (jump > .01)
					field[i].opacity_seam = field[j].opacity_seam = 1.;
				junction = true;
			}
		}
	QVector<Grade> smooth;
	if (junction)
	{
		for (int i = 0; i < count; ++i)
		{
			field[i].opacity = top[i].opacity;
			field[i].coverage = top[i].opacity > 0;
		}
		QVector<Grade> horizontal(Tile*h);
		smooth.resize(Tile*Tile);
		for (int y = 0; y < h; ++y)
			filterGrade(field.constData()+y*w+x0, horizontal.data()+y*Tile, Tile, 1, x0-1);
		for (int x = 0; x < Tile; ++x)
			filterGrade(horizontal.constData()+y0*Tile+x, smooth.data()+x, Tile, Tile, y0-1);
	}
	for (int y = 0; y < Tile; ++y)
		for (int x = 0; x < Tile; ++x)
		{
			const int k = y*Tile+x;
			Pixel out = top[(y+y0)*w+x+x0];
			if (!out.opacity) continue;
			if (junction && smooth[k].junction > 0)
			{
				const auto &s = smooth[k];
				out.height = float(Math::lerp(double(out.height),s.z/s.weight,s.junction));
				out.opacity = float(Math::lerp(double(out.opacity),s.opacity/s.coverage,std::min(s.junction,s.opacity_seam)));
			}
			(pass == Pass::Before ? block[k].before : block[k].after) = out;
		}
}

// Measure from the actual outer falloff, including caps and asymmetric
// bends. Feather the final metre to avoid cutting a new step at the limit.
int refreshWeight(const Raster &raster, const Strip &road, int x, int y)
{
	const Math::dvec3 point((x+.5)*raster.dx,(y+.5)*raster.dy,0.);
	const auto xy = [&](const Vertex &v) { return Math::dvec3(v.x*raster.dx,v.y*raster.dy,0.); };
	double distance = RefreshMetres;
	for (const auto &[a,b,c] : road.triangles)
	{
		distance = std::min(distance, Math::pointTriangleDistance(point,xy(a),xy(b),xy(c),Math::dvec4(0.,0.,1.,0.)));
		if (distance <= RefreshMetres-1.) return 255;
	}
	return int(std::round(255.*(1.-Math::smoothstep(RefreshMetres-1.,RefreshMetres,distance))));
}

// v1/v2 pairs still use the old height winner until generated. Remember
// just the parts upgraded by a nearby Generate, so moving that road away
// does not undo the repair or upgrade other crossings on a long road.
// Height and packed RGBA patches share the same sparse scanline traversal.
template<class Dirty, class Append>
void changedRuns(Dirty dirty, Append append)
{
	for (int y=0; y<Tile; ++y)
	{
		int x=0;
		while (x<Tile)
		{
			while (x<Tile && !dirty(y*Tile+x)) ++x;
			if (x==Tile) break;
			const int left=x;
			while (x<Tile && dirty(y*Tile+x)) ++x;
			append(left,y,x-left);
		}
	}
}

// Keep only changes for Undo/Redo. Merge identical scanline spans into rectangles
// so untouched pixels, including gaps between parallel roads, are never uploaded.
struct Rect
{
	int x{}, y{}, w{}, h{};
	QVector<Change> pixels;
};
struct Patch
{
	UGUID guid;
	int x{}, y{};
	QVector<Rect> rects;
	QVector<MaskRect> masks;
	quint32 channels{};
};
using Updates = QVector<Patch>;

bool resolve(Raster &raster, const UGUID &guid, Updates &out, quint32 edited_channels)
{
	Block block(Tile*Tile);
	for (auto it = raster.tiles.begin(); it != raster.tiles.end(); ++it)
	{
		auto &strips = it.value();
		std::sort(strips.begin(), strips.end(), [](const Strip &a, const Strip &b) { return a.owner < b.owner; });
		const int x = it.key().first*Tile, y = it.key().second*Tile;
		const int padX = raster.rx+1, padY = raster.ry+1;
		const QRect box(x-padX, y-padY, Tile+2*padX, Tile+2*padY);
		block.fill(Change{});
		Patch patch{guid,x,y,{}, {},edited_channels};
		const auto retry = raster.retry.value(it.key());
		quint32 channels = 0;
		for (const auto &strip : strips) channels |= strip.channels;
		MaskTile before,after;
		for (int b=0; b<MaskTextures; ++b)
			if ((channels & (15u<<(4*b))) || !retry[b+1].isEmpty())
			{
				for (auto *pixels : {&before[b],&after[b]})
				{
					pixels->value.fill(0,Tile*Tile*4);
					pixels->opacity.fill(0,Tile*Tile*4);
				}
			}
		composite(strips,box,Pass::Before,block,&before);
		composite(strips,box,Pass::After,block,&after);
		for (int b=0; b<MaskTextures; ++b)
		{
			const auto &dirty = retry[b+1];
			if (dirty.isEmpty() && before[b].value == after[b].value && before[b].opacity == after[b].opacity) continue;
			auto &changes = patch.masks;
			changedRuns([&](int k){
				return (!dirty.isEmpty() && dirty.testBit(k))
					|| std::memcmp(before[b].value.constData()+k*4,after[b].value.constData()+k*4,4)!=0
					|| std::memcmp(before[b].opacity.constData()+k*4,after[b].opacity.constData()+k*4,4)!=0;
			},[&](int start,int row,int width){
				const int offset=(row*Tile+start)*4;
				if (changes.isEmpty() || changes.last().block!=b || changes.last().x!=start
					|| changes.last().w!=width || changes.last().y+changes.last().h!=row)
					changes.append({b,start,row,width,0,{},{}});
				auto &rect = changes.last();
				++rect.h;
				rect.before.value.append(before[b].value.constData()+offset,width*4);
				rect.before.opacity.append(before[b].opacity.constData()+offset,width*4);
				rect.after.value.append(after[b].value.constData()+offset,width*4);
				rect.after.opacity.append(after[b].opacity.constData()+offset,width*4);
			});
		}

		const auto mergeLegacy = [&]() -> bool {
			if (std::count_if(strips.cbegin(),strips.cend(),[](const Strip &s) { return !s.blend; }) < 2)
				return true;
			const QString key = QString::number(x) + ',' + QString::number(y);
			const auto saved = raster.refreshed.value(key);
			const auto nearby = std::find_if(strips.cbegin(),strips.cend(),
				[](const Strip &s) { return s.pass == Pass::After && s.blend; });
			if (saved.isUndefined() && nearby == strips.cend()) return true;

			QByteArray mask;
			if (!saved.isUndefined())
			{
				const auto data = QByteArray::fromBase64(saved.toString().toLatin1());
				QDataStream in(data);
				quint32 size{};
				in >> size;
				if (size != Tile*Tile) return false;
				mask = qUncompress(data);
				if (mask.size() != Tile*Tile) return false;
			}
			bool changed = false;
			for (const auto pass : {Pass::Before,Pass::After})
			{
				if (pass == Pass::Before && mask.isEmpty()) continue;
				Block blended(Tile*Tile);
				composite(strips,box,pass,blended,nullptr,true);
				for (int k = 0; k < block.size(); ++k)
				{
					auto &p = pass == Pass::Before ? block[k].before : block[k].after;
					const auto q = pass == Pass::Before ? blended[k].before : blended[k].after;
					if (p.height == q.height && p.opacity == q.opacity) continue;
					int weight = mask.isEmpty() ? 0 : uchar(mask[k]);
					if (pass == Pass::After && nearby != strips.cend() && weight < 255)
					{
						const int amount = refreshWeight(raster,*nearby,x+k%Tile,y+k/Tile);
						if (amount > weight)
						{
							if (mask.isEmpty()) mask.fill(0,Tile*Tile);
							weight = amount;
							mask[k] = char(weight);
							changed = true;
						}
					}
					if (!weight) continue;
					p.height = float(Math::lerp(double(p.height),double(q.height),weight/255.));
					p.opacity = float(Math::lerp(double(p.opacity),double(q.opacity),weight/255.));
				}
			}
			if (changed) raster.refreshed.insert(key,QString::fromLatin1(qCompress(mask,3).toBase64()));
			return true;
		};
		if (!mergeLegacy()) return false;
		changedRuns([&](int k){
			const auto &p=block[k];
			return (!retry[0].isEmpty() && retry[0].testBit(k)) || p.before.opacity != p.after.opacity || p.before.height != p.after.height;
		},[&](int left,int y,int w){
			if (patch.rects.isEmpty() || patch.rects.last().x != left || patch.rects.last().w != w
				|| patch.rects.last().y+patch.rects.last().h != y)
				patch.rects.append({left,y,w,0,{}});
			auto &rect = patch.rects.last();
			++rect.h;
			for (int col=left; col<left+w; ++col) rect.pixels.append(block[y*Tile+col]);
		});
		if (!patch.rects.isEmpty() || !patch.masks.isEmpty()) out.append(std::move(patch));
	}
	return true;
}

bool upload(const LandscapeTexturesPtr &textures, const Patch &patch, bool after)
{
	if (!textures) return false;
	if (!patch.rects.isEmpty() && (!textures->getHeight() || !textures->getOpacityHeight())) return false;
	const auto height = Image::create(), opacity = Image::create();
	for (const Rect &rect : patch.rects)
	{
		if (!height->create2D(rect.w,rect.h,Image::FORMAT_R32F)
			|| !opacity->create2D(rect.w,rect.h,Image::FORMAT_R32F)) return false;
		auto *h = reinterpret_cast<float *>(height->getPixels2D());
		auto *a = reinterpret_cast<float *>(opacity->getPixels2D());
		for (const Change &change : rect.pixels)
		{
			const auto p = after ? change.after : change.before;
			*h++ = p.height;
			*a++ = p.opacity;
		}
		if (!textures->getHeight()->setImage2D(height,rect.x,rect.y)
			|| !textures->getOpacityHeight()->setImage2D(opacity,rect.x,rect.y)) return false;
	}
	for (const auto &rect : patch.masks)
	{
		const auto data = textures->getMask(rect.block);
		const auto alpha = textures->getOpacityMask(rect.block);
		if (!data || !alpha || !height->create2D(rect.w,rect.h,Image::FORMAT_RGBA8)
			|| !opacity->create2D(rect.w,rect.h,Image::FORMAT_RGBA8)) return false;
		const auto &bytes = after ? rect.after : rect.before;
		std::memcpy(height->getPixels2D(),bytes.value.constData(),bytes.value.size());
		std::memcpy(opacity->getPixels2D(),bytes.opacity.constData(),bytes.opacity.size());
		if (!data->setImage2D(height,rect.x,rect.y) || !alpha->setImage2D(opacity,rect.x,rect.y)) return false;
	}
	return true;
}

// Enable only channels used by this road in the dedicated road layer. Applying
// the descriptor changes the header, without recreating the existing tile data.
bool enableMasks(const UGUID &id, quint32 channels)
{
	if (!channels) return true;
	const auto settings = LandscapeMapFileSettings::create();
	if (!settings->load(id)) return false;
	bool changed = false;
	for (int m=0; channels>>m; ++m)
	{
		if (!(channels & (1u<<m))) continue;
		if (settings->isEnabledMask(m))
		{
			if (!settings->isEnabledOpacityMask(m) || settings->getMaskBlending(m)!=Landscape::ALPHA_BLEND) return false;
			continue;
		}
		settings->setEnabledMask(m,true);
		settings->setEnabledOpacityMask(m,true);
		settings->setMaskBlending(m,Landscape::ALPHA_BLEND);
		changed = true;
	}
	return !changed || settings->apply();
}

// The engine owns landscape I/O. Wait for its draw notifications and then
// the matching save event before starting a later Generate, Undo or Redo.
struct Job
{
	Updates updates;
	bool after{};
	std::function<void(bool)> done;
	QSet<QString> repack;
	QMap<QString,QStringList> tickets;
	QMap<QString, QString> recovery;
	QString token;
	int next{};
	bool error{};
};

// The layer records pending writes, but it might not be saved before
// shutdown. Keep a local copy of in-flight regions and compression policy.
class WriteJournal
{
	QSettings settings{QSettings::IniFormat, QSettings::UserScope,
		QStringLiteral("zloy_pingvin"), QStringLiteral("ArtistToolLMapRecovery")};
public:
	explicit WriteJournal(const QString &id)
	{
		settings.beginGroup(QString::fromLatin1(dataPath().toUtf8().toHex()) + "/" + id);
	}
	QJsonObject records() const
	{
		QJsonObject entries;
		for (const auto &name : settings.childKeys()) entries.insert(name, settings.value(name).toString());
		return entries;
	}
	bool record(const Job &job, const QString &id)
	{
		settings.setValue(job.token, job.recovery.value(id));
		settings.sync();
		return settings.status() == QSettings::NoError;
	}
	void complete(const QStringList &tokens)
	{
		for (const auto &token : tokens) settings.remove(token);
		settings.sync();
		if (settings.status() != QSettings::NoError)
			Log::warning("Artist Tool: cannot clear the local LMap recovery record.\n");
	}
};

QJsonObject pending(const LandscapeLayerMapPtr &layer)
{
	return QJsonDocument::fromJson(QByteArray(layer->getData(pendingWrites))).object();
}

void trackWrites(Job &job, const QString &owner)
{
	const auto maps = layers();
	job.token = owner + ":" + QUuid::createUuid().toString(QUuid::Id128);
	for (int i=0; i<job.updates.size();)
	{
		const auto &first = job.updates.at(i);
		const auto id = key(first.guid);
		QByteArray bytes;
		QDataStream out(&bytes,QIODevice::WriteOnly);
		out << first.channels << job.repack.contains(id);
		do
		{
			const auto &patch = job.updates.at(i++);
			const auto write = [&](const auto &rect, int plane) {
				out << qint32(patch.x+rect.x) << qint32(patch.y+rect.y)
					<< quint8(plane) << quint8(rect.w) << quint8(rect.h);
			};
			for (const auto &r : patch.rects) write(r,0);
			for (const auto &r : patch.masks) write(r,r.block+1);
		} while (i<job.updates.size() && job.updates.at(i).guid==first.guid);
		job.recovery[id] = QString::fromLatin1(qCompress(bytes,1).toBase64());
		job.tickets[id].append(job.token);
		for (const auto &map : maps)
		{
			if (map->getGUID()!=first.guid) continue;
			auto records = pending(map);
			records.insert(job.token, job.recovery.value(id));
			map->setData(pendingWrites,QJsonDocument(records).toJson(QJsonDocument::Compact).constData());
			break;
		}
	}
}
class Writer final : public QObject
{
	EventConnections connections;
	QQueue<Job> queue;
	QHash<int,int> draws;
	int save{-1};
	UGUID file;
	MapCompression compression;
	bool saved_file{};
	QTimer timer;
	int wait{};
	bool failed{};
public:
	Writer()
	{
		Landscape::getEventTextureDraw().connect(connections, this, &Writer::draw);
		Landscape::getEventSaveFile().connect(connections, this, &Writer::saved);
		connect(&timer, &QTimer::timeout, this, &Writer::advance);
	}
	~Writer() override
	{
		connections.disconnectAll();
		if (qApp) qApp->setProperty(writerBusy, false);
		if (saved_file) finishFile();
		if (!queue.isEmpty()) Log::warning("Artist Tool: LMap update interrupted. Generate again after reloading.\n");
	}
	void enqueue(Job job, const QString &owner)
	{
		if (qApp) qApp->setProperty(writerBusy, true);
		trackWrites(job,owner);
		queue.enqueue(std::move(job));
		if (!timer.isActive()) timer.start(16);
	}
private:
	void draw(const UGUID &id, int operation, const LandscapeTexturesPtr &textures,
		const Math::ivec2 &coord, int)
	{
		if (queue.isEmpty() || id != file || !draws.contains(operation)) return;
		const auto &patch = queue.head().updates.at(draws.take(operation));
		if (coord.x != patch.x || coord.y != patch.y || !upload(textures,patch,queue.head().after))
			failed = true;
		wait = 0;
	}
	void saved(const UGUID &id, int operation, const char *, const char *)
	{
		if (save < 0 || operation != save || id != file) return;
		save = -1;
		wait = 0;
		saved_file = true;
	}
	void finishFile()
	{
		// File reopen must happen outside the engine's save callback.
		saved_file = false;
		if (!compression.finish())
		{
			failed = true;
			Log::error("Artist Tool: cannot restore lossless compression for %s. Check the LMap.\n",FileSystem::guidToPath(file).get());
		}
		if (failed) Log::error("Artist Tool: incomplete LMap write for %s. Undo and retry.\n",FileSystem::guidToPath(file).get());
		else
		{
			// A later Undo/Redo may already be queued for this same map.
			// Acknowledge only the rectangles completed by this job.
			const auto file_key = key(file);
			const auto tokens = queue.head().tickets.value(file_key);
			WriteJournal(file_key).complete(tokens);
			for (const auto &map : layers())
			{
				if (map->getGUID()!=file) continue;
				auto records = pending(map);
				for (const auto &token : tokens) records.remove(token);
				if (records.isEmpty()) map->removeData(pendingWrites);
				else map->setData(pendingWrites,QJsonDocument(records).toJson(QJsonDocument::Compact).constData());
				break;
			}
			Log::message("Artist Tool: saved road terrain in %s\n",FileSystem::guidToPath(file).get());
		}
		queue.head().error |= failed;
		failed = false;
		file = UGUID();
	}
	void advance()
	{
		if (queue.isEmpty()) { timer.stop(); if (qApp) qApp->setProperty(writerBusy, false); return; }
		if (saved_file) finishFile();
		if (save >= 0 || !draws.isEmpty())
		{
			if (++wait > 3750)
			{
				Log::error("Artist Tool: LMap operation timed out. Verify write access, Undo and retry.\n");
				// Do not reopen a file while a timed-out draw may still be writing.
				compression = {};
				draws.clear(); save = -1; wait = 0; failed = false; file = UGUID();
				const auto cancelled = std::move(queue);
				queue.clear();
				for (const auto &job : cancelled) if (job.done) job.done(false);
			}
			return;
		}
		auto &job = queue.head();
		if (file.isValid() && (job.next == job.updates.size() || job.updates.at(job.next).guid != file))
		{
			save = Landscape::generateOperationID();
			Landscape::asyncSaveFile(save,file);
			return;
		}
		if (job.next == job.updates.size())
		{
			const auto finished = queue.dequeue();
			if (finished.done) finished.done(!finished.error);
			return;
		}
		if (!file.isValid())
		{
			const auto id = job.updates.at(job.next).guid;
			const auto file_key = key(id);
			// Persist before decompressing. A timed-out draw may still be using the file.
			if (!WriteJournal(file_key).record(job, file_key))
			{
				Log::error("Artist Tool: cannot record pending LMap update. The file was left unchanged.\n");
				job.error = true;
				job.next = int(job.updates.size());
				return;
			}
			if (!compression.begin(id, job.repack.contains(file_key)))
			{
				Log::error("Artist Tool: cannot open lossless or uncompressed LMap %s for editing.\n",FileSystem::guidToPath(id).get());
				job.error = true;
				job.next = int(job.updates.size());
				return;
			}
			if (!enableMasks(id,job.updates.at(job.next).channels))
			{
				Log::error("Artist Tool: cannot enable road masks in %s.\n",FileSystem::guidToPath(id).get());
				compression.finish();
				job.error = true;
				while (job.next < job.updates.size() && job.updates.at(job.next).guid == id) ++job.next;
				return;
			}
			file = id;
		}
		while (job.next < job.updates.size() && draws.size() < 8)
		{
			const auto &patch = job.updates.at(job.next);
			if (patch.guid != file) break;
			const int op = Landscape::generateOperationID();
			draws.insert(op,job.next++);
			int flags = patch.rects.isEmpty() ? 0 : Landscape::FLAGS_FILE_DATA_HEIGHT | Landscape::FLAGS_FILE_DATA_OPACITY_HEIGHT;
			for (const auto &rect : patch.masks)
				flags |= (Landscape::FLAGS_FILE_DATA_MASK_0 | Landscape::FLAGS_FILE_DATA_OPACITY_MASK_0) << rect.block;
			Landscape::asyncTextureDraw(op,file,Math::ivec2(patch.x,patch.y),Math::ivec2(Tile,Tile),flags);
		}
	}
};
std::unique_ptr<Writer> writer;

class Paint final : public TrackedEditorAction
{
public:
	Updates updates;
	QString owner;
	QSet<QString> repack;
	QMap<QString,QStringList> tickets;
	std::function<void(bool)> done;
	void apply() override { submit(true); }
	void undo() override { submit(false); }
	void redo() override { submit(true); }
private:
	void submit(bool after)
	{
		if (!writer) writer = std::make_unique<Writer>();
		writer->enqueue({updates, after, std::move(done), repack, tickets},owner);
	}
};

// A road map must not be the only height layer at any point: the first
// landscape layer is sampled without opacity. Start with the lowest height
// layer under the road and join only tiles forming a solid rectangle.
struct Extent
{
	Math::Mat4 world = Math::Mat4_identity;
	NewMapSize dimensions;
};

bool terrainExtent(const QVector<LandscapeLayerMapPtr> &maps, const Math::Vec3 &point, Extent &extent)
{
	const auto usable = [](const LandscapeLayerMapPtr &map) {
		return map->isEnabled() && map->isInit() && map->isEnabledHeight() && map->isIntersection()
			&& !map->hasData(ownLayer) && String::isEmpty(map->getData(footprints));
	};
	LandscapeLayerMapPtr base;
	for (const auto &map : maps)
	{
		if (!usable(map) || (base && map->getOrder() >= base->getOrder())) continue;
		const auto p = map->getIWorldTransform() * point;
		const auto size = map->getSize();
		if (p.x >= 0 && p.y >= 0 && p.x <= size.x && p.y <= size.y) base = map;
	}
	if (!base) return false;

	// Use a horizontal, unscaled frame. The inherited XY rotation is retained;
	// baking absolute world heights must not inherit the base's height scale.
	const auto transform = base->getWorldTransform();
	const auto axis = transform.getColumn3(0);
	const double length = std::hypot(double(axis.x), double(axis.y));
	if (length < 1.e-9) return false;
	const auto origin = base->getWorldPosition();
	extent.world.setColumn3(0, Math::Vec3(axis.x / length, axis.y / length, 0.));
	extent.world.setColumn3(1, Math::Vec3(-axis.y / length, axis.x / length, 0.));
	extent.world.setColumn3(3, Math::Vec3(origin.x, origin.y, 0.));
	const auto local = Math::inverse(extent.world);
	QVector<QRectF> bounds;
	constexpr double eps = 0.001;
	for (const auto &map : maps)
	{
		if (!usable(map) || map->getOrder() != base->getOrder()) continue;
		const auto matrix = local * map->getWorldTransform();
		const auto size = map->getSize();
		const auto a = matrix.getColumn3(3);
		const auto b = matrix * Math::Vec3(size.x, 0., 0.);
		const auto c = matrix * Math::Vec3(0., size.y, 0.);
		const auto d = matrix * Math::Vec3(size.x, size.y, 0.);
		if (std::min(std::abs(b.x-a.x), std::abs(b.y-a.y)) > eps ||
			std::min(std::abs(c.x-a.x), std::abs(c.y-a.y)) > eps) continue;
		const QRectF rect = QRectF(QPointF(a.x,a.y), QPointF(d.x,d.y)).normalized();
		if (!rect.isEmpty()) bounds.append(rect);
	}
	// A union across a gap, e.g. two disconnected islands, would create
	// spurious ground at z=0. Only merge neighbours with a shared full side.
	for (int i = 0; i < bounds.size(); ++i)
	{
		for (int j = 0; j < i; ++j)
		{
			const auto &a = bounds[i], &b = bounds[j];
			const bool horizontal = std::abs(a.top()-b.top()) < eps && std::abs(a.bottom()-b.bottom()) < eps
				&& std::max(a.left(), b.left()) <= std::min(a.right(), b.right()) + eps;
			const bool vertical = std::abs(a.left()-b.left()) < eps && std::abs(a.right()-b.right()) < eps
				&& std::max(a.top(), b.top()) <= std::min(a.bottom(), b.bottom()) + eps;
			if (!horizontal && !vertical) continue;
			bounds[i] = a.united(b);
			bounds.removeAt(j);
			--i;
			j = -1;
		}
	}
	const auto p = local * point;
	QRectF area;
	for (const auto &rect : bounds)
		if (rect.adjusted(-eps,-eps,eps,eps).contains(QPointF(p.x,p.y))
			&& rect.width()*rect.height() > area.width()*area.height()) area = rect;
	if (area.isEmpty()) return false;
	extent.world.setColumn3(3, extent.world * Math::Vec3(area.left(),area.top(),0.));
	// Adjacent base tiles can cover more than one texture. Respect the
	// physical texel size of the first tile, including its world scale.
	const auto resolution = base->getResolution();
	const auto size = base->getSize();
	const auto axis_y = transform.getColumn3(1);
	const double depth = std::hypot(double(axis_y.x), double(axis_y.y));
	if (depth < 1.e-9 || resolution.x <= 0 || resolution.y <= 0 || size.x <= 0 || size.y <= 0) return false;
	const auto pixels = [](double n) { return qRound(std::clamp(n, double(Tile), 65536.)); };
	extent.dimensions = {area.size(), QSize(pixels(area.width()*resolution.x/(size.x*length)),
		pixels(area.height()*resolution.y/(size.y*depth)))};
	return true;
}

bool createLayer(Plan &plan, const Extent &extent, const QString &folder, const Grid &grid)
{
	const QString path = (folder.isEmpty() ? QString() : folder+"/") + "road_heights_"
		+ QUuid::createUuid().toString(QUuid::Id128) + ".lmap";
	if (QFileInfo::exists(dataPath()+path)) return false;
	const auto creator = LandscapeMapFileCreator::create();
	creator->setPath(path.toUtf8().constData());
	creator->setResolution(Math::ivec2(grid.nx, grid.ny));
	// Empty maps contain only the header and tile tables. The ordinary
	// incremental writer allocates height and opacity tiles on first use.
	if (!creator->run(true)) return false;
	plan.uncommitted_path = path;
	const auto guid = FileSystem::getGUID(path.toUtf8().constData());
	const auto settings = LandscapeMapFileSettings::create();
	if (!guid.isValid() || !settings->load(guid)) return false;
	const auto resolution = settings->getResolution();
	if (resolution.x != grid.nx || resolution.y != grid.ny) return false;
	settings->setEnabledHeight(true);
	settings->setHeightBlending(Landscape::ALPHA_BLEND);
	settings->setEnabledOpacityHeight(true);
	settings->setEnabledAlbedo(false);
	for (int i = 0; i < 20; ++i) settings->setEnabledMask(i,false);
	if (!settings->apply()) return false;
	int order = 1;
	for (const auto &other : layers())
		if (other->isEnabled()) order = std::max(order,other->getOrder()+1);
	auto layer = LandscapeLayerMap::create();
	layer->setName(("Road Heights " + path.right(13).left(8)).toUtf8().constData());
	layer->setPath(path.toUtf8().constData());
	layer->setSize(Math::Vec2(extent.dimensions.metres.width(), extent.dimensions.metres.height()));
	layer->setHeightScale(1.0f);
	layer->setWorldTransform(extent.world);
	layer->setOrder(std::min(order,127));
	layer->setIntersection(true);
	layer->setCollision(true);
	layer->setShowInEditorEnabled(true);
	layer->setSaveToWorldEnabled(true);
	// Keep creation order across checkouts and edits to the LMap file.
	layer->setData(ownLayer, QByteArray::number(QDateTime::currentMSecsSinceEpoch()).constData());
	plan.created = layer;
	plan.guid = key(guid);
	return true;
}
}

NewMapSize estimate(const QPointF &anchor)
{
	Extent extent;
	if (!terrainExtent(layers(), Math::Vec3(anchor.x(), anchor.y(), 0.), extent)) return {};
	return extent.dimensions;
}

QSize NewMapSize::resolution(int longest_side) const
{
	if (metres.isEmpty() || native.isEmpty()) return {};
	QSize requested = native;
	if (longest_side > 0)
	{
		const double density = longest_side / std::max(metres.width(), metres.height());
		requested = QSize(std::max(Tile, qRound(metres.width()*density)),
			std::max(Tile, qRound(metres.height()*density)));
	}
	// The engine rounds rectangular resolutions to its tile/LOD alignment.
	// Ask the same creator for both the read-only preview and the final grid.
	const auto creator = LandscapeMapFileCreator::create();
	creator->setResolution(Math::ivec2(requested.width(), requested.height()));
	const auto actual = creator->getResolution();
	return QSize(actual.x, actual.y);
}

void shutdown() { writer.reset(); }

bool hasBinding(const NodePtr &root) { return root && root->hasData(binding) && !previous(root).isEmpty(); }

// A hierarchy deletion has already detached the road when we receive it.
// Remember explicit deletions only. An absent layer by itself proves nothing.
bool deferRemoval(const NodePtr &root, RoadCutout *cut)
{
	const QString id = previous(root);
	if (id.isEmpty()) return false;
	const QByteArray bytes(World::getData(removalsKey));
	auto removed = QJsonDocument::fromJson(bytes).object();
	if (!bytes.isEmpty() && removed.isEmpty()) return false;
	removed.insert(QString::number(root->getID()),id);
	if (auto *step = worldDataChange(removalsKey,QJsonDocument(removed).toJson(QJsonDocument::Compact)))
	{
		if (cut) cut->geometry.add(step);
		else ::UnigineEditor::Undo::apply(step);
	}
	return true;
}

QString worldDefault()
{
	if (!World::isLoaded()) return {};
	const QString preferred = QString::fromUtf8(World::getData(worldKey));
	const auto maps = layers();
	QHash<QString, int> counts;
	for (const auto &map : maps) ++counts[key(map->getGUID())];
	QString best;
	qint64 newest = -1;
	for (const auto &map : maps)
	{
		// Never infer ownership from a display name, path or layer order.
		const auto guid = map->getGUID();
		const auto id = key(guid);
		const bool selected = !preferred.isEmpty() && id == preferred;
		if (!map->hasData(ownLayer) || counts.value(id) != 1 || !writable(map, true)) continue;
		if (selected) return id;
		qint64 time = QByteArray(map->getData(ownLayer)).toLongLong();
		if (time <= 1)
		{
			// Earlier versions marked generated layers with just "1".
			const QFileInfo file(QString::fromUtf8(FileSystem::getAbsolutePath(guid).get()));
			time = (file.birthTime().isValid() ? file.birthTime() : file.lastModified()).toMSecsSinceEpoch();
		}
		if (time > newest || (time == newest && id > best))
		{
			newest = time;
			best = id;
		}
	}
	return best;
}

QString texelSizeText(double x, double y)
{
	const QString dx = QString::number(100*x, 'f', 2);
	const QString dy = QString::number(100*y, 'f', 2);
	return uiText("%1 cm/px", "%1 см/пикс.").arg(dx == dy ? dx : dx + " × " + dy);
}

void fillPicker(QComboBox *picker, const QString &selected)
{
	picker->clear();
	picker->addItem(uiText("New LMap", "Новая LMap"),QString());
	for (const auto &layer : layers())
	{
		if (!writable(layer, true)) continue;
		// Previously bound legacy layers can be explicitly adopted. A
		// compatible hand-painted layer is not by itself a road candidate.
		if (!layer->hasData(ownLayer) && String::isEmpty(layer->getData(footprints))
			&& key(layer->getGUID()) != selected) continue;
		const auto id = key(layer->getGUID());
		QString step = uiText("Loading…", "Загрузка…");
		if (layer->isInit())
		{
			const auto size = layer->getTexelSize();
			step = texelSizeText(size.x, size.y);
		}
		picker->addItem(QString("%1 · %2").arg(QString::fromUtf8(layer->getName()), step), id);
	}
	if (!selected.isEmpty() && picker->findData(selected) < 0)
		picker->addItem(uiText("Missing or unavailable LMap","LMap не найдена или недоступна"),selected);
	picker->setCurrentIndex(selected.isEmpty() ? 0 : picker->findData(selected));
}

bool prepareSelection(QComboBox *picker, const QString &id, SetNodeDataAction &adopt)
{
	if (id.isEmpty()) return true;
	LandscapeLayerMapPtr selected;
	for (const auto &map : layers())
	{
		if (key(map->getGUID()) != id) continue;
		if (selected || !writable(map,true)) return false;
		selected = map;
	}
	if (!selected) return false;
	if (selected->hasData(ownLayer)) return true;
	if (QMessageBox::warning(picker, uiText("Road Heights", "Высоты дорог"),
		uiText("Use “%1” exclusively for roads? Road will replace heights and masks in the generated area. Manual edits there cannot be recovered.",
			"Закрепить «%1» только за дорогами? В зоне генерации Road заменит высоты и маски. Ручные правки в этой зоне восстановить не получится.")
			.arg(picker->currentText()), QMessageBox::Yes | QMessageBox::No, QMessageBox::No) != QMessageBox::Yes)
		return false;
	if (!isNodeAlive(selected) || key(selected->getGUID()) != id || !writable(selected)) return false;
	adopt.set(selected, ownLayer, QByteArray::number(QDateTime::currentMSecsSinceEpoch()));
	return true;
}

void withoutPrevious(const NodePtr &root, const QString &selected, const std::function<void()> &fetch)
{
	const QString old = previous(root);
	QVector<LandscapeLayerMapPtr> restore;
	for (const auto &layer : layers())
	{
		if (!layer->isIntersection()) continue;
		const QString id = key(layer->getGUID());
		if (layer->hasData(ownLayer) || !String::isEmpty(layer->getData(footprints))
			|| (!id.isEmpty() && (id == old || id == selected)))
		{
			layer->setIntersection(false);
			restore.append(layer);
		}
	}
	fetch();
	for (const auto &layer : restore) layer->setIntersection(true);
}

Plan::~Plan()
{
	// Only the unique, freshly created file belongs to this plan. A failed
	// mesh export can abandon it before the editor takes ownership.
	if (uncommitted_path.isEmpty()) return;
	created = {};
	const auto path = uncommitted_path.toUtf8();
	if (!guid.isEmpty() && key(FileSystem::getGUID(path.constData())) != guid) return;
	using ::UnigineEditor::AssetManager;
	const bool removed = AssetManager::isAsset(path.constData())
		? AssetManager::removeAssetSync(path.constData()) : QFile::remove(dataPath()+uncommitted_path);
	if (!removed) Log::warning("Artist Tool: could not discard unused LMap %s.\n",path.constData());
}

bool Plan::prepare(const NodePtr &root, const RoadTerrainPreview *profile, const QString &selected, const QString &folder,
	int new_map_resolution, const NodePtr &successor)
{
	const QString owner = QString::number(root->getID());
	const QString old = previous(root);
	auto removed = QJsonDocument::fromJson(QByteArray(World::getData(removalsKey))).object();
	const auto initial_removals = removed.size();
	const auto maps = layers();
	// If a write to the previous destination was interrupted, its binding
	// may have moved or been cleared already. Recover it on the next Generate.
	QMap<QString,QJsonObject> unfinished;
	for (const auto &map : maps)
	{
		const QString id = key(map->getGUID());
		if (id.isEmpty()) continue;
		auto records = pending(map);
		if (map->hasData(ownLayer))
		{
			const auto local = WriteJournal(id).records();
			for (auto it = local.begin(); it != local.end(); ++it) records.insert(it.key(),it.value());
		}
		for (auto it = records.begin(); it != records.end(); ++it)
			// A pending removal has no live road to select. Rebuild its dirty
			// rectangles from the current profiles on the next edit of this map.
			if (it.key().startsWith(owner + ":") || id == old || (profile && id == selected))
				unfinished[id].insert(it.key(),it.value());
	}
	if (!profile && old.isEmpty() && unfinished.isEmpty()) return true;
	const auto fresh = profile ? capture(*profile) : Profile();
	const bool has_height = std::adjacent_find(fresh.cbegin(),fresh.cend(),[](const Section &a, const Section &b) {
		return a.valid && b.valid && (a.affectsHeight() || b.affectsHeight());
	}) != fresh.cend();
	guid = profile ? selected : QString();
	metadata = std::make_unique<SetNodeDataAction>();
	auto paint = std::make_unique<Paint>();
	paint->owner = owner;
	const auto edit = [&](const QString &id, bool add) {
		Grid grid;
		Extent extent;
		LandscapeLayerMapPtr layer;
		if (id.isEmpty())
		{
			const auto start = std::find_if(fresh.cbegin(), fresh.cend(), [](const Section &r) { return r.valid; });
			if (start == fresh.cend() || !terrainExtent(maps, Math::Vec3(start->x,start->y,0.), extent))
			{
				error = uiText("No active base height layer under the road.",
					"Под дорогой нет активного базового слоя высот.");
				return false;
			}
			const auto res = extent.dimensions.resolution(new_map_resolution);
			grid = {Math::inverse(extent.world),extent.dimensions.metres.width()/res.width(),extent.dimensions.metres.height()/res.height(),
				1.,res.width(),res.height()};
		} else
		{
			for (const auto &map : maps)
				if (key(map->getGUID()) == id)
				{
					if (layer) { error = uiText("Multiple nodes share this LMap.","Эту LMap используют несколько нод."); return false; }
					layer = map;
				}
			if (layer && !layer->hasData(ownLayer))
			{
				error = uiText("Reselect the previous LMap to confirm exclusive use by Road.",
					"Повторно выберите прежнюю LMap и подтвердите её назначение только для дорог.");
				return false;
			}
			if (!layer || !writable(layer))
			{
				error = uiText("Load a writable lossless or uncompressed LMap with Height, Alpha Blend and Height Opacity.",
					"Нужна доступная для записи LMap без сжатия или с Lossless, с Height, Alpha Blend и Height Opacity.");
				return false;
			}
			const auto size = layer->getSize();
			const auto res = layer->getResolution();
			if (res.x <= 0 || res.y <= 0 || size.x <= 0 || size.y <= 0 || res.x%Tile || res.y%Tile)
			{
				error = uiText("Invalid LMap dimensions.","Недопустимый размер LMap.");
				return false;
			}
			grid = {layer->getIWorldTransform(),double(size.x)/res.x,double(size.y)/res.y,layer->getHeightScale(),res.x,res.y,double(layer->getWorldPosition().z)};
		}
		const QByteArray bytes = layer ? QByteArray(layer->getData(footprints)) : QByteArray();
		auto saved = QJsonDocument::fromJson(bytes).object();
		if ((!bytes.isEmpty() && saved.isEmpty()) || (!old.isEmpty() && id == old && !saved.contains(owner)))
		{
			error = uiText("Missing road footprint. Load the original road layer.","Не найден след дороги. Загрузите исходный дорожный слой.");
			return false;
		}
		Raster tiles(grid);
		const auto retry = unfinished.take(id);
		for (auto it=retry.begin(); it!=retry.end(); ++it)
		{
			if (!restoreRegions(tiles,grid,it.value().toString()))
			{
				error = uiText("Cannot recover the pending LMap update.","Не удалось восстановить незавершённую запись LMap.");
				return false;
			}
			paint->tickets[id].append(it.key());
		}
		Profile prior;
		bool blended = false;
		if (saved.contains(owner) && id != old)
		{
			error = uiText("A different road already owns this footprint.", "Этот след уже принадлежит другой дороге.");
			return false;
		}
		// The difference between two world-space profiles is valid only on
		// their original grid. Reindexing alone would leave the old pixels.
		const auto grid_key = grid.indexKey();
		for (const auto &entry : std::as_const(saved))
		{
			const auto stored = entry.toObject().value("grid").toString();
			if (!stored.isEmpty() && stored != grid_key && !grid.compatible(stored))
			{
				error = uiText("Road LMap grid changed. Restore its original transform, size, resolution and height scale.",
					"Сетка дорожной LMap изменилась. Верните её исходные трансформ, размер, разрешение и масштаб высот.");
				return false;
			}
		}
		const auto payload = [](const QJsonValue &v) {
			return v.isString() ? v.toString() : v.toObject().value("data").toString();
		};
		const auto indexed = [&](const QString &data, const QRect &box) {
			return QJsonObject{{"data",data},{"grid",grid_key},
				{"tiles",QJsonArray{box.x(),box.y(),box.width(),box.height()}}};
		};
		const bool transfer = successor && id == old;
		const auto new_owner = transfer ? QString::number(successor->getID()) : owner;
		if (transfer && saved.contains(new_owner))
		{
			error = uiText("The new group already has a road profile.", "У новой группы уже есть профиль дороги.");
			return false;
		}
		const auto prior_entry = saved.take(owner);
		const QByteArray encoded = add ? encode(fresh) : QByteArray();
		for (auto it = removed.begin(); it != removed.end();)
		{
			if (it.value().toString() != id) { ++it; continue; }
			// A restored owner supersedes the deferred deletion.
			const auto node = World::getNodeByID(it.key().toInt());
			if (it.key() != owner && saved.contains(it.key()) && !(isNodeAlive(node) && previous(node)==id))
			{
				Profile abandoned;
				bool blend = false;
				if (!decode(payload(saved.take(it.key())),abandoned,&blend)
					|| !raster(grid,abandoned,it.key(),Pass::Before,blend,tiles))
				{
					error = uiText("Cannot remove the deferred road profile.","Не удалось очистить отложенный след дороги.");
					return false;
				}
			}
			it = removed.erase(it);
		}
		const bool same = removed.size() == initial_removals && retry.isEmpty() && add && payload(prior_entry).toLatin1() == encoded
			&& prior_entry.toObject().value("grid").toString() == grid_key;
		if (same && saved.size() < 2) return true;
		QRect fresh_bounds;
		if ((!prior_entry.isUndefined() && !decode(payload(prior_entry),prior,&blended))
			|| !raster(grid,prior,owner,Pass::Before,blended,tiles)
			|| (transfer && !raster(grid,prior,new_owner,Pass::After,blended,tiles,&fresh_bounds))
			|| (add && !raster(grid,fresh,owner,Pass::After,true,tiles,&fresh_bounds)))
		{
			error = uiText("Check the saved road footprint, map bounds and resolution. A road must fit inside the map.",
				"Проверьте след дороги, границы и разрешение LMap. Дорога должна помещаться в карту целиком.");
			return false;
		}
		int legacy = 0;
		QRect dirty;
		for (auto it = tiles.tiles.cbegin(); it != tiles.tiles.cend(); ++it)
			dirty |= QRect(it.key().first,it.key().second,1,1);
		for (auto it = saved.begin(); it != saved.end(); ++it)
		{
			const auto entry = it.value().toObject();
			const auto box = entry.value("tiles").toArray();
			if (box.size()==4 && entry.value("grid").toString()==grid_key)
			{
				const QRect bounds(box[0].toInt(),box[1].toInt(),box[2].toInt(),box[3].toInt());
				if (bounds.isValid() && !dirty.intersects(bounds)) continue;
			}
			Profile adjacent;
			QRect bounds;
			const auto data = payload(it.value());
			if (!decode(data,adjacent,&blended)
				|| !raster(grid,adjacent,it.key(),Pass::Both,blended,tiles,&bounds))
			{
				error = uiText("Cannot reconstruct a neighbouring road.","Не удалось прочитать профиль соседней дороги.");
				return false;
			}
			if (!blended) ++legacy;
			else if (box.size()!=4 || entry.value("grid").toString()!=grid_key)
				it.value() = indexed(data,bounds);
		}
		if (same && legacy < 2) return true;
		const quint32 channels = tiles.retry_channels | maskChannels(prior) | (add ? maskChannels(fresh) : 0u);
		if (layer && channels)
		{
			for (int m=0; m<RoadSurface::MaskCount; ++m)
				if ((channels & (1u<<m)) && layer->isEnabledMask(m)
					&& (!layer->isEnabledOpacityMask(m) || layer->getMaskBlending(m)!=Landscape::ALPHA_BLEND))
				{
					error = uiText("Road mask %1 requires Alpha Blend and Opacity.",
						"Для маски дороги %1 нужны Alpha Blend и Opacity.").arg(m);
					return false;
				}
		}
		// Reject out-of-bounds roads before creating any asset or scene node.
		if (!layer)
		{
			if (!createLayer(*this,extent,folder,grid))
			{
				error = uiText("Could not create the road LMap.","Не удалось создать дорожную LMap.");
				return false;
			}
			layer = created;
		}
		const QByteArray refreshed(layer->getData(refreshedTiles));
		tiles.refreshed = QJsonDocument::fromJson(refreshed).object();
		const auto first_patch = paint->updates.size();
		if ((!refreshed.isEmpty() && tiles.refreshed.isEmpty()) || !resolve(tiles,layer->getGUID(),paint->updates,channels))
		{
			error = uiText("Cannot read the road update mask.","Не удалось прочитать маску обновления дорог.");
			return false;
		}
		if (legacy < 2) tiles.refreshed = {};
		const auto updated = tiles.refreshed.isEmpty() ? QByteArray() : QJsonDocument(tiles.refreshed).toJson(QJsonDocument::Compact);
		if (updated != refreshed) metadata->set(layer,refreshedTiles,updated);
		if (paint->updates.size() != first_patch)
		{
			if (layer == created || layer->isCompressed() || tiles.restore_lossless)
				paint->repack.insert(key(layer->getGUID()));
		}
		else if (layer == created)
		{
			MapCompression empty;
			empty.initNew(layer->getGUID());
			if (!empty.finish())
			{
				error = uiText("Cannot compress the new LMap.", "Не удалось сжать новую LMap.");
				return false;
			}
		}
		if (transfer)
		{
			RoadCutout::trackOwner(successor);
			saved.insert(new_owner, prior_entry);
			metadata->set(successor,binding,(new_owner+":"+id).toUtf8());
		}
		if (add) saved.insert(owner,indexed(QString::fromLatin1(encoded),fresh_bounds));
		metadata->set(layer,footprints,saved.isEmpty() ? QByteArray() : QJsonDocument(saved).toJson(QJsonDocument::Compact));
		return true;
	};
	if (!old.isEmpty() && (!has_height || old != selected) && !edit(old,false)) return false;
	// A new map is also a valid destination on a completely flat road.
	if (profile && (has_height || selected.isEmpty()) && !edit(selected,has_height)) return false;
	for (const auto &id : unfinished.keys()) if (!edit(id,false)) return false;
	// A node held by the editor's undo stack still owns its data. Clear
	// the binding with the footprint so Undo restores both, and Redo
	// cannot mistake the detached node for a second pending deletion.
	metadata->set(root,binding,has_height ? (owner+":"+guid).toUtf8() : QByteArray());
	if (removed.size() != initial_removals)
		deferred_change.reset(worldDataChange(removalsKey,removed.isEmpty() ? QByteArray() : QJsonDocument(removed).toJson(QJsonDocument::Compact)));
	blocks = int(paint->updates.size());
	if (blocks) pixels = std::move(paint);
	return true;
}

void Plan::apply(RoadCutout &cut, std::function<void(bool)> done)
{
	uncommitted_path.clear();
	if (created)
		if (auto *step = worldDataChange(worldKey, guid.toUtf8())) cut.geometry.add(step);
	if (deferred_change) cut.geometry.add(deferred_change.release());
	if (metadata && !metadata->isEmpty()) cut.geometry.add(metadata.release());
	if (pixels)
	{
		static_cast<Paint *>(pixels.get())->done = std::move(done);
		cut.geometry.add(pixels.release());
	}
}
#ifdef ARTIST_TOOL_DEV_PAGES
#include "LayerTests.inl"
#endif
} // namespace ArtistTool::RoadLayer

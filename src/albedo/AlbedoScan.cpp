#include "AlbedoScan.h"

#include "GeneratedFiles.h"
#include "Localization.h"

#include <editor/UnigineViewportManager.h>

#include <UnigineCamera.h>
#include <UnigineFileSystem.h>
#include <UnigineImage.h>
#include <UnigineLog.h>
#include <UnigineMaterials.h>
#include <UnigineObjects.h>
#include <UniginePlayers.h>
#include <UnigineRender.h>
#include <UnigineWorld.h>

#include <QFileInfo>

#include <algorithm>
#include <map>

using namespace Unigine;

namespace ArtistTool
{
namespace Albedo
{

namespace
{

// A material fine on average is still flagged when this share of its texture is out of
// the range.
const float SHARE_WARN = 0.05f;
// Textures are shrunk to this size before counting - plenty for averages.
const int SAMPLE_SIZE = 256;

// The post material of the highlight, data/plugins/zloy_pingvin/artist_tool/materials. Its
// .meta comes with the plugin, so the GUID is the same in every project.
const char HIGHLIGHT_GUID[] = "03cb6073fe06674e9ec22dc03ef2301e24d85360";
const char HIGHLIGHT_NAME[] = "artist_tool_albedo_check";
const char HIGHLIGHT_FILE[] = "albedo_check.basemat";

// A texture shrunk to SAMPLE_SIZE x SAMPLE_SIZE, 4 bytes per pixel.
struct Sample
{
	std::vector<unsigned char> rgba;
	bool ok = false;
};

Sample read_texture(const MaterialPtr &mat, int num)
{
	Sample out;
	if (num < 0)
		return out;

	ImagePtr image = Image::create();
	// The copy already on the GPU first, the file if there is none.
	if (!mat->getTextureImage(num, image) || !image->isLoaded())
	{
		const char *path = mat->getTexturePath(num);
		if (!path || !*path || !image->load(path))
			return out;
	}
	if (image->getType() != Image::IMAGE_2D)
		return out;
	// Converting also unpacks compressed textures.
	if (!image->convertToFormat(Image::FORMAT_RGBA8) || !image->resize(SAMPLE_SIZE, SAMPLE_SIZE))
		return out;
	const unsigned char *pixels = image->getPixels2D();
	if (!pixels)
		return out;
	out.rgba.assign(pixels, pixels + SAMPLE_SIZE * SAMPLE_SIZE * 4);
	out.ok = true;
	return out;
}

QString percent(float share)
{
	return QString::number(int(share * 100.0f + 0.5f)) + QLatin1Char('%');
}

QString texture_name(const char *path)
{
	if (!path || !*path)
		return QString();
	const String virtual_path = FileSystem::getVirtualPath(path);
	return QString::fromUtf8(virtual_path.empty() ? path : virtual_path.get());
}

// False when the material has no albedo at all (sky, water, helpers...).
bool analyze(const MaterialPtr &mat, const Limits &limits, Report &r)
{
	const int albedo_tex = mat->findTexture("albedo");
	const int albedo_color = mat->findParameter("albedo_color");
	if (albedo_tex < 0 && albedo_color < 0)
		return false;

	r.name = materialName(mat);
	if (albedo_tex >= 0)
		r.texture = texture_name(mat->getTexturePath(albedo_tex));

	const int workflow = mat->findState("workflow");
	if (workflow >= 0 && mat->getState(workflow) == 1)
	{
		r.status = STATUS_SKIPPED;
		r.verdict = uiText("Specular workflow - not checked", "Specular - не проверяется");
		return true;
	}

	// The color multiplier is taken as the color picker shows it (sRGB).
	Math::vec4 tint(1.0f, 1.0f, 1.0f, 1.0f);
	if (albedo_color >= 0)
		tint = mat->getParameterFloat4(albedo_color);
	const float tint_r = toLinear(tint.x);
	const float tint_g = toLinear(tint.y);
	const float tint_b = toLinear(tint.z);

	const int metal_param = mat->findParameter("metalness");
	const float metalness = metal_param >= 0 ? mat->getParameterFloat(metal_param) : 0.0f;

	// Cut-out (alpha test) or blended: the transparent part of the texture is never seen. A
	// Material Graph material has no "transparent" state, the material itself is asked.
	const int transparent = mat->findState("transparent");
	const bool see_through = (transparent >= 0 && mat->getState(transparent) != 0) || mat->isAlphaTest()
		|| mat->getTransparent() != Material::TRANSPARENT_NONE;
	// The brightness multiplier of the vegetation graphs (albedo * albedo_multiply).
	const int multiply_param = mat->findParameter("albedo_multiply");
	const float multiply = multiply_param >= 0 ? mat->getParameterFloat(multiply_param) : 1.0f;

	Sample albedo = read_texture(mat, albedo_tex);
	if (!albedo.ok)
	{
		if (albedo_tex >= 0)
		{
			r.status = STATUS_SKIPPED;
			r.verdict = uiText("Could not read the albedo texture", "Текстура альбедо не читается");
			return true;
		}
		// No texture slot: the color alone is the albedo.
		albedo.rgba.assign(SAMPLE_SIZE * SAMPLE_SIZE * 4, 255);
	}

	// Metalness is in the red channel of the shading texture.
	const Sample shading = read_texture(mat, mat->findTexture("shading"));

	float lut[256];
	for (int i = 0; i < 256; ++i)
		lut[i] = toLinear(i / 255.0f);

	// Sums in linear space, kept apart for metal and non-metal pixels.
	double sum[2][3] = {};
	int count[2] = {};
	int dark = 0;
	int bright = 0;

	for (int i = 0; i < SAMPLE_SIZE * SAMPLE_SIZE; ++i)
	{
		const unsigned char *p = &albedo.rgba[i * 4];
		// Cut-out parts of leaves, fences etc. are never seen.
		if (see_through && p[3] < 128)
			continue;

		const float lr = std::min(1.0f, lut[p[0]] * tint_r * multiply);
		const float lg = std::min(1.0f, lut[p[1]] * tint_g * multiply);
		const float lb = std::min(1.0f, lut[p[2]] * tint_b * multiply);
		const float value = toSrgb(0.2126f * lr + 0.7152f * lg + 0.0722f * lb) * 255.0f;

		const float metal_tex = shading.ok ? shading.rgba[i * 4] / 255.0f : 1.0f;
		const int metal = metalness * metal_tex >= 0.5f ? 1 : 0;

		sum[metal][0] += lr;
		sum[metal][1] += lg;
		sum[metal][2] += lb;
		++count[metal];

		const Verdict verdict = check(value, metal != 0, limits);
		if (verdict == VERDICT_TOO_DARK)
			++dark;
		else if (verdict == VERDICT_TOO_BRIGHT)
			++bright;
	}

	const int total = count[0] + count[1];
	if (total == 0)
	{
		r.status = STATUS_SKIPPED;
		r.verdict = uiText("Texture is fully transparent", "Текстура вся прозрачная");
		return true;
	}

	r.metal_share = count[1] / float(total);
	r.dark_share = dark / float(total);
	r.bright_share = bright / float(total);

	// The average of what most of the surface is made of.
	const int major = count[1] > count[0] ? 1 : 0;
	const float ar = float(sum[major][0] / count[major]);
	const float ag = float(sum[major][1] / count[major]);
	const float ab = float(sum[major][2] / count[major]);
	r.brightness = toSrgb(0.2126f * ar + 0.7152f * ag + 0.0722f * ab) * 255.0f;
	r.average = QColor::fromRgbF(toSrgb(ar), toSrgb(ag), toSrgb(ab));

	const Verdict verdict = check(r.brightness, major == 1, limits);
	if (verdict != VERDICT_OK)
	{
		r.status = STATUS_BAD;
		r.verdict = verdict == VERDICT_TOO_BRIGHT ? uiText("Too bright", "Слишком светлый")
			: major == 1 ? uiText("Too dark for a metal", "Тёмный для металла") : uiText("Too dark", "Слишком тёмный");
		return true;
	}

	if (r.dark_share > SHARE_WARN)
	{
		r.status = STATUS_WARN;
		r.verdict = uiText("%1 of the texture is too dark", "%1 текстуры слишком тёмные").arg(percent(r.dark_share));
	}
	else if (r.bright_share > SHARE_WARN)
	{
		r.status = STATUS_WARN;
		r.verdict = uiText("%1 of the texture is too bright", "%1 текстуры слишком светлые").arg(percent(r.bright_share));
	}
	else
	{
		r.status = STATUS_OK;
		r.verdict = uiText("OK", "Норма");
	}
	return true;
}

// Objects the viewport camera sees. False when there is no viewport camera.
bool viewport_objects(Vector<ObjectPtr> &objects)
{
	using namespace ::UnigineEditor;

	ViewportWindowPtr window = ViewportManager::getLastHoveredViewportWindow();
	if (!window)
		window = ViewportManager::getActiveViewportWindow();
	if (!window)
	{
		Vector<ViewportWindowPtr> all;
		ViewportManager::getViewports(all);
		if (!all.empty())
			window = all[0];
	}
	if (!window || window->getWidth() <= 0 || window->getHeight() <= 0)
		return false;

	const PlayerPtr player = window->getPlayer();
	const CameraPtr camera = player ? player->getCamera() : CameraPtr();
	if (!camera)
		return false;

	const Math::mat4 projection = camera->getAspectCorrectedProjection(
		float(window->getHeight()) / float(window->getWidth()));
	const Math::WorldBoundFrustum frustum(projection, camera->getModelview());
	World::getVisibleIntersection(player->getWorldPosition(), frustum, objects, camera->getZFar());
	return true;
}

MaterialPtr find_highlight_material()
{
	MaterialPtr mat = Materials::findMaterialByFileGUID(guidOf(QString::fromUtf8(HIGHLIGHT_GUID)));
	if (mat)
		return mat;
	mat = Materials::findManualMaterial(HIGHLIGHT_NAME);
	if (mat)
		return mat;
	// By the name of its file: the editor gave it another GUID (its .meta was lost).
	for (int i = 0; i < Materials::getNumMaterials(); ++i)
	{
		MaterialPtr m = Materials::getMaterial(i);
		if (!m || !m->isBase() || !m->getFileGUID().isValid())
			continue;
		const String path = FileSystem::getVirtualPath(m->getFileGUID());
		if (!path.empty() && path.endsWith(HIGHLIGHT_FILE))
			return m;
	}
	return MaterialPtr();
}

} // namespace

QString materialName(const MaterialPtr &material)
{
	for (MaterialPtr m = material; m; m = m->getParent())
	{
		QString name;
		if (m->getFileGUID().isValid())
		{
			const String path = FileSystem::getVirtualPath(m->getFileGUID());
			if (!path.empty())
				name = QFileInfo(QString::fromUtf8(path.get())).completeBaseName();
		}
		if (name.isEmpty() && m->getManualName() && *m->getManualName())
			name = QString::fromUtf8(m->getManualName());
		if (name.isEmpty())
			continue;
		if (m.get() != material.get())
			name += uiText("  (changed on object)", "  (изменён на объекте)");
		return name;
	}
	return material ? uiText("unnamed material", "материал без имени") : QString();
}

bool checkViewport(const Limits &limits, std::vector<Report> &reports)
{
	reports.clear();
	Vector<ObjectPtr> objects;
	if (!viewport_objects(objects))
		return false;

	// Every material of those objects, with the objects using it.
	struct Use
	{
		MaterialPtr material;
		std::vector<int> node_ids;
	};
	std::map<UGUID, Use> uses;
	for (const ObjectPtr &object : objects)
	{
		if (!object)
			continue;
		for (int s = 0; s < object->getNumSurfaces(); ++s)
		{
			// Hidden surfaces are not on the screen.
			if (!object->isEnabled(s))
				continue;
			const MaterialPtr mat = object->getMaterial(s);
			if (!mat)
				continue;
			Use &use = uses[mat->getGUID()];
			use.material = mat;
			if (use.node_ids.empty() || use.node_ids.back() != object->getID())
				use.node_ids.push_back(object->getID());
		}
	}

	for (auto &it : uses)
	{
		Report r;
		if (!analyze(it.second.material, limits, r))
			continue;
		r.node_ids = it.second.node_ids;
		reports.push_back(r);
	}

	// The worst first, then by name.
	std::sort(reports.begin(), reports.end(), [](const Report &a, const Report &b) {
		if (a.status != b.status)
			return a.status < b.status;
		return a.name.compare(b.name, Qt::CaseInsensitive) < 0;
	});
	return true;
}

Highlight::Highlight()
	: limits_(limits(false))
{
	// The render settings go to the world file: the highlight is off while it is saved,
	// and is put back after a world is loaded (it comes with its own settings).
	World::getEventPreWorldSave().connect(world_connections_, [this](const char *) { apply(false); });
	World::getEventPostWorldSave().connect(world_connections_, [this](const char *) { apply(enabled_); });
	World::getEventPostWorldLoad().connect(world_connections_, [this](const char *) { apply(enabled_); });
}

Highlight::~Highlight()
{
	world_connections_.disconnectAll();
	apply(false);
}

bool Highlight::setEnabled(bool enabled)
{
	if (enabled && !material_)
	{
		const MaterialPtr base = find_highlight_material();
		if (!base)
		{
			Log::error("artist_tool: the albedo highlight material %s is not found\n", HIGHLIGHT_FILE);
			return false;
		}
		material_ = base->inherit();
		setLimits(limits_);
	}
	enabled_ = enabled;
	apply(enabled);
	return true;
}

void Highlight::setLimits(const Limits &limits)
{
	limits_ = limits;
	if (!material_)
		return;
	material_->setParameterFloat("dark_limit", limits.plain_min);
	material_->setParameterFloat("bright_limit", limits.plain_max);
	material_->setParameterFloat("metal_limit", limits.metal_min);
	material_->setParameterFloat("wet_roughness", skip_wet_ ? WET_ROUGHNESS : 0.0f);
}

void Highlight::setSkipWet(bool skip)
{
	skip_wet_ = skip;
	setLimits(limits_);
}

void Highlight::apply(bool on)
{
	if (!material_)
		return;
	const int index = Render::findScriptableMaterial(material_);
	if (on && index < 0)
		Render::addScriptableMaterial(material_);
	else if (!on && index >= 0)
		Render::removeScriptableMaterial(index);
}

} // namespace Albedo
} // namespace ArtistTool

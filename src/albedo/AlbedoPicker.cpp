#include "AlbedoPicker.h"

#include "AlbedoData.h"
#include "AlbedoScan.h"
#include "BakeGpu.h"
#include "UiHelpers.h"
#include "ViewportPicking.h"

#include <UnigineCallback.h>
#include <UnigineImage.h>
#include <UnigineMaterial.h>
#include <UnigineRender.h>
#include <UnigineTextures.h>
#include <UnigineWorld.h>

#include <QApplication>
#include <QElapsedTimer>
#include <QKeyEvent>
#include <QMouseEvent>
#include <QTimer>
#include <QWidget>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <vector>

using namespace Unigine;

namespace ArtistTool
{

namespace
{

// How long a click waits for its pixels before it gives up.
const int TIMEOUT_MS = 3000;

// A copy of a small square of a G-buffer texture around a pixel.
TexturePtr copy_square(const TexturePtr &src, int x0, int y0, int w, int h)
{
	if (!src)
		return TexturePtr();
	TexturePtr dst = Texture::create();
	dst->create2D(w, h, src->getFormat(), Texture::SAMPLER_FILTER_POINT | Texture::FORMAT_USAGE_RENDER);
	if (!dst->copyRegion(src, Math::ivec3(x0, y0, 0), 0, Math::ivec3(0, 0, 0), 0, w, h, 1))
		return TexturePtr();
	return dst;
}

} // namespace

struct AlbedoPicker::Capture
{
	// Where the camera of the clicked viewport stands: the render of that viewport is
	// told from the others (other viewports, probes, previews) by it.
	Math::Vec3 camera;
	// The click as a share of the picture, 0..1 from the top left corner: the G-buffer
	// may be of another size than the viewport (render scale, upscaling).
	double fx{0.0}, fy{0.0};
	double aspect{1.0};
	int radius{0};
	Sample info;
	QElapsedTimer started;

	// Filled in the render.
	bool copied{false};
	TexturePtr albedo;
	TexturePtr shading;
	// Roughness is in its alpha.
	TexturePtr normal;
	// The clicked pixel inside the copied square.
	int cx{0}, cy{0};

	bool requested{false};
	std::atomic<int> arrived{0};
	ImagePtr albedo_image;
	ImagePtr shading_image;
	ImagePtr normal_image;
};

AlbedoPicker::AlbedoPicker(QObject *parent)
	: QObject(parent)
{
	poll_timer_ = new QTimer(this);
	poll_timer_->setInterval(15);
	connect(poll_timer_, &QTimer::timeout, this, [this]() { poll(); });
}

AlbedoPicker::~AlbedoPicker()
{
	stop();
}

void AlbedoPicker::setListening(bool listening)
{
	listening_ = listening;
	if (!listening)
		set_mode(MODE_OFF);
	update_filter();
}

void AlbedoPicker::setActive(bool active)
{
	set_mode(active ? MODE_ONCE : MODE_OFF);
}

void AlbedoPicker::set_mode(Mode mode)
{
	if (mode_ == mode)
		return;
	const bool was_active = mode_ != MODE_OFF;
	mode_ = mode;
	update_filter();
	if (was_active != (mode != MODE_OFF) && onActiveChanged)
		onActiveChanged(mode != MODE_OFF);
}

void AlbedoPicker::update_filter()
{
	const bool wanted = listening_ || mode_ != MODE_OFF;
	if (wanted == filter_installed_)
		return;
	filter_installed_ = wanted;
	if (wanted)
		qApp->installEventFilter(this);
	else
		qApp->removeEventFilter(this);
}

void AlbedoPicker::stop()
{
	listening_ = false;
	set_mode(MODE_OFF);
	update_filter();
	render_connections_.disconnectAll();
	poll_timer_->stop();
	capture_.reset();
	BakeGpu::drainOnShutdown();
}

bool AlbedoPicker::eventFilter(QObject *watched, QEvent *event)
{
	switch (event->type())
	{
		// The editor lost the keyboard while C was held: its release will not come.
		case QEvent::ApplicationDeactivate:
			if (mode_ == MODE_HELD)
				set_mode(MODE_OFF);
			break;

		case QEvent::ShortcutOverride:
		case QEvent::KeyPress:
		case QEvent::KeyRelease:
		{
			const QKeyEvent *key = static_cast<QKeyEvent *>(event);
			const bool escape = key->key() == Qt::Key_Escape;
			// C alone, by its place on the keyboard (any layout); Ctrl+C stays a copy.
			const bool hold_key = latinKey(key) == Qt::Key_C
				&& !(key->modifiers() & (Qt::ControlModifier | Qt::AltModifier | Qt::ShiftModifier | Qt::MetaModifier));
			if (event->type() == QEvent::KeyRelease)
			{
				if (!hold_key || key->isAutoRepeat() || mode_ != MODE_HELD)
					break;
				set_mode(MODE_OFF);
				return true;
			}
			if (escape ? (mode_ == MODE_OFF || !isEscapeFree(watched))
					: (!hold_key || !listening_ || isTypingInField(watched)))
				break;
			// The keys are the pipette's only over a viewport.
			QWidget *under_mouse = QApplication::widgetAt(QCursor::pos());
			if (!findViewportWidget(watched) && !findViewportWidget(under_mouse))
				break;
			if (event->type() == QEvent::ShortcutOverride)
			{
				event->accept();
				return true;
			}
			if (key->isAutoRepeat())
				return true;
			set_mode(escape ? MODE_OFF : MODE_HELD);
			return true;
		}

		case QEvent::MouseButtonPress:
		case QEvent::MouseButtonDblClick:
		{
			if (mode_ == MODE_OFF)
				break;
			const QMouseEvent *mouse = static_cast<QMouseEvent *>(event);
			// Alt + LMB stays with the camera of the editor.
			if (mouse->button() != Qt::LeftButton || (mouse->modifiers() & Qt::AltModifier))
				break;
			QWidget *viewport = findViewportWidget(watched);
			if (!viewport || !World::isLoaded())
				break;
			if (event->type() == QEvent::MouseButtonPress)
			{
				start_capture(viewport, viewport->mapFromGlobal(mouse->globalPosition()));
				// The button gives one click; C held - as many as are made.
				if (mode_ == MODE_ONCE)
					set_mode(MODE_OFF);
			}
			swallow_release_ = true;
			return true;
		}

		case QEvent::MouseButtonRelease:
		{
			if (static_cast<QMouseEvent *>(event)->button() != Qt::LeftButton || !swallow_release_)
				break;
			if (!findViewportWidget(watched))
				break;
			swallow_release_ = false;
			return true;
		}

		default:
			break;
	}
	return false;
}

void AlbedoPicker::start_capture(QWidget *viewport, const QPointF &position)
{
	const QPointF scene = viewportScenePosition(viewport, position);
	start_capture_window(matchViewport(viewport), scene.x(), scene.y(), radius_);
}

void AlbedoPicker::pickAt(double x, double y, int radius)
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
	start_capture_window(window, x, y, std::clamp(radius, 0, 64));
}

void AlbedoPicker::start_capture_window(const ::UnigineEditor::ViewportWindowPtr &window, double x, double y, int radius)
{
	const PlayerPtr player = window ? window->getPlayer() : PlayerPtr();
	if (!player || window->getWidth() <= 0 || window->getHeight() <= 0)
	{
		Sample sample;
		sample.error = QString::fromUtf8("No viewport camera found.");
		finish(sample);
		return;
	}

	auto capture = std::make_shared<Capture>();
	capture->camera = player->getWorldPosition();
	const double width = window->getWidth();
	const double height = window->getHeight();
	capture->fx = std::clamp((x + 0.5) / width, 0.0, 1.0);
	capture->fy = std::clamp((y + 0.5) / height, 0.0, 1.0);
	capture->aspect = width / height;
	capture->radius = radius;
	capture->info.x = int(x);
	capture->info.y = int(y);
	capture->started.start();

	// What is under the mouse, only to name it.
	Math::Vec3 p0, p1;
	player->getDirectionFromScreen(p0, p1, int(std::lround(x)), int(std::lround(y)), 0, 0, int(width), int(height));
	{
		const SurfaceHit hit = raycastSurface(p0, p1, SurfaceFilter(), Vector<NodePtr>());
		if (hit.found && hit.object)
		{
			capture->info.object = QString::fromUtf8(hit.object->getName());
			if (capture->info.object.isEmpty())
				capture->info.object = QString::fromUtf8(hit.object->getTypeName());
			if (hit.surface >= 0)
				capture->info.material = Albedo::materialName(hit.object->getMaterial(hit.surface));
		}
	}

	capture_ = capture;
	render_connections_.disconnectAll();
	// After the decals: they are drawn into the G-buffer too.
	Render::getEventEndOpacityDecals().connect(render_connections_, [this]() { on_render(); });
	poll_timer_->start();
}

void AlbedoPicker::on_render()
{
	const std::shared_ptr<Capture> capture = capture_;
	if (!capture || capture->copied)
		return;

	// Only the render of the clicked viewport: its camera, its proportions.
	if (Math::length(Renderer::getCameraPosition() - capture->camera) > 0.01)
		return;
	const TexturePtr albedo = Renderer::getTextureGBufferAlbedo();
	const TexturePtr shading = Renderer::getTextureGBufferShading();
	const TexturePtr normal = Renderer::getTextureGBufferNormal();
	if (!albedo || !shading || !normal)
		return;
	const int width = albedo->getWidth();
	const int height = albedo->getHeight();
	if (width < 16 || height < 16 || std::abs(double(width) / height - capture->aspect) > 0.02 * capture->aspect)
		return;

	int x = std::clamp(int(capture->fx * width), 0, width - 1);
	int y = std::clamp(int(capture->fy * height), 0, height - 1);
	// Row 0 of a texture is the top of the screen unless the render is upside down.
	if (!Render::isFlipped())
		y = height - 1 - y;

	const int x0 = std::max(0, x - capture->radius);
	const int y0 = std::max(0, y - capture->radius);
	const int x1 = std::min(width - 1, x + capture->radius);
	const int y1 = std::min(height - 1, y + capture->radius);
	capture->albedo = copy_square(albedo, x0, y0, x1 - x0 + 1, y1 - y0 + 1);
	capture->shading = copy_square(shading, x0, y0, x1 - x0 + 1, y1 - y0 + 1);
	capture->normal = copy_square(normal, x0, y0, x1 - x0 + 1, y1 - y0 + 1);
	capture->cx = x - x0;
	capture->cy = y - y0;
	capture->copied = true;
}

void AlbedoPicker::poll()
{
	const std::shared_ptr<Capture> capture = capture_;
	if (!capture)
	{
		if (BakeGpu::transfersInFlight()) return;
		if (parent()) parent()->setProperty("artist_tool_busy", false);
		poll_timer_->stop();
		return;
	}

	if (capture->started.elapsed() > TIMEOUT_MS)
	{
		Sample sample = capture->info;
		sample.error = QString::fromUtf8("The viewport did not give its picture - click again.");
		finish(sample);
		return;
	}

	if (!capture->copied)
		return;

	if (!capture->requested)
	{
		render_connections_.disconnectAll();
		capture->requested = true;
		if (!capture->albedo || !capture->shading || !capture->normal)
		{
			Sample sample = capture->info;
			sample.error = QString::fromUtf8("Could not copy the G-buffer.");
			finish(sample);
			return;
		}
		if (parent()) parent()->setProperty("artist_tool_busy", true);
		const auto request = [&](const TexturePtr &source, ImagePtr Capture::*destination) {
			BakeGpu::readback(source, [capture, destination](ImagePtr image) {
				(*capture).*destination = image;
				capture->arrived.fetch_add(1);
			});
		};
		request(capture->albedo, &Capture::albedo_image);
		request(capture->shading, &Capture::shading_image);
		request(capture->normal, &Capture::normal_image);
		return;
	}

	if (capture->arrived.load() < 3)
		return;

	Sample sample = capture->info;
	ImagePtr albedo = capture->albedo_image;
	ImagePtr shading = capture->shading_image;
	ImagePtr normal = capture->normal_image;
	if (!albedo || !shading || !normal || !albedo->convertToFormat(Image::FORMAT_RGBA8)
		|| !shading->convertToFormat(Image::FORMAT_RGBA8) || !normal->convertToFormat(Image::FORMAT_RGBA8))
	{
		sample.error = QString::fromUtf8("Could not read the G-buffer.");
		finish(sample);
		return;
	}

	// Averaged in linear space, as light adds up.
	const int w = albedo->getWidth();
	const int h = albedo->getHeight();
	const unsigned char *pa = albedo->getPixels2D();
	const unsigned char *ps = shading->getPixels2D();
	const unsigned char *pn = normal->getPixels2D();
	if (!pa || !ps || !pn || shading->getWidth() != w || shading->getHeight() != h
		|| normal->getWidth() != w || normal->getHeight() != h)
	{
		sample.error = QString::fromUtf8("Could not read the G-buffer.");
		finish(sample);
		return;
	}
	double sum[3] = {0.0, 0.0, 0.0};
	double metal = 0.0;
	double rough = 0.0;
	float darkest = 256.0f;
	int under_30 = 0;
	int count = 0;
	for (int y = 0; y < h; ++y)
	{
		for (int x = 0; x < w; ++x)
		{
			if (capture->radius == 0 && (x != capture->cx || y != capture->cy))
				continue;
			const unsigned char *a = pa + (y * w + x) * 4;
			for (int c = 0; c < 3; ++c)
				sum[c] += Albedo::toLinear(a[c] / 255.0f);
			const float value = Albedo::brightness(a[0], a[1], a[2]);
			darkest = std::min(darkest, value);
			if (value < 30.0f)
				++under_30;
			metal += ps[(y * w + x) * 4] / 255.0;
			rough += pn[(y * w + x) * 4 + 3] / 255.0;
			++count;
		}
	}
	if (count == 0)
	{
		sample.error = QString::fromUtf8("Could not read the G-buffer.");
		finish(sample);
		return;
	}

	sample.ok = true;
	sample.r = Albedo::toSrgb(float(sum[0] / count)) * 255.0f;
	sample.g = Albedo::toSrgb(float(sum[1] / count)) * 255.0f;
	sample.b = Albedo::toSrgb(float(sum[2] / count)) * 255.0f;
	sample.metalness = float(metal / count);
	sample.roughness = float(rough / count);
	sample.pixels = count;
	sample.darkest = darkest;
	sample.under_30 = under_30;
	finish(sample);
}

void AlbedoPicker::finish(const Sample &sample)
{
	render_connections_.disconnectAll();
	capture_.reset();
	// Keep polling after a timeout as long as renderer callbacks live.
	if (!BakeGpu::transfersInFlight())
	{
		poll_timer_->stop();
		if (parent()) parent()->setProperty("artist_tool_busy", false);
	}
	if (onSample)
		onSample(sample);
}

} // namespace ArtistTool

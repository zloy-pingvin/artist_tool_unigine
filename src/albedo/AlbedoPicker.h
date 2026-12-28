#pragma once

#include <editor/UnigineViewportManager.h>

#include <UnigineEvent.h>

#include <QObject>
#include <QPointF>
#include <QString>

#include <functional>
#include <memory>

class QTimer;
class QWidget;

namespace ArtistTool
{

// The albedo pipette: while it is on, a left click in a viewport reads the albedo the
// engine has drawn there - what the Albedo view mode of the viewport shows: the
// textures with the color of the material, the decals, the layers of a terrain, the
// vertex colors - with no light. The click goes to the pipette, not to the editor.
//
// It is on for one click (the button of the page), or while C is held with the mouse over
// a viewport (as the height pick of the Landscape tool) - only while the page listens.
//
// The G-buffer of the viewport is copied around the clicked pixel in the render of the
// next frame and read back to the CPU a frame or two later.
class AlbedoPicker final : public QObject
{
public:
	struct Sample
	{
		bool ok{false};
		// Why there is no sample.
		QString error;
		// The albedo, 0-255 sRGB.
		float r{0.0f}, g{0.0f}, b{0.0f};
		// 0..1, from the G-buffer.
		float metalness{0.0f};
		float roughness{1.0f};
		// How many pixels were averaged.
		int pixels{0};
		// The darkest of them (brightness 0-255) and how many are under 30.
		float darkest{0.0f};
		int under_30{0};
		// Where it was taken, in the pixels of the viewport.
		int x{0}, y{0};
		// What is under the mouse, for the reference.
		QString object;
		QString material;
	};

	explicit AlbedoPicker(QObject *parent = nullptr);
	~AlbedoPicker() override;

	// While the page is seen: the C key is watched.
	void setListening(bool listening);
	// On for the next click only.
	void setActive(bool active);
	bool isActive() const { return mode_ != MODE_OFF; }
	// How many pixels around the clicked one are averaged: 0 - the pixel alone.
	void setRadius(int radius) { radius_ = radius; }
	// Reads the albedo at a pixel of the viewport the mouse was last in, as a click
	// there would, averaging 'radius' pixels around it (up to 64): for the console
	// command of the page.
	void pickAt(double x, double y, int radius);
	// Ends the pipette and waits for the readbacks still on their way: called before
	// the plugin unloads (their callbacks are code of the plugin).
	void stop();

	std::function<void(const Sample &)> onSample;
	// The pipette was turned on or off by itself (the click taken, C, Esc).
	std::function<void(bool)> onActiveChanged;

protected:
	bool eventFilter(QObject *watched, QEvent *event) override;

private:
	struct Capture;

	enum Mode
	{
		MODE_OFF,
		MODE_ONCE,
		// While C is held.
		MODE_HELD,
	};

	void set_mode(Mode mode);
	void update_filter();
	void start_capture(QWidget *viewport, const QPointF &position);
	void start_capture_window(const ::UnigineEditor::ViewportWindowPtr &window, double x, double y, int radius);
	void on_render();
	void poll();
	void finish(const Sample &sample);

	Mode mode_{MODE_OFF};
	bool listening_{false};
	bool filter_installed_{false};
	int radius_{2};
	bool swallow_release_{false};
	std::shared_ptr<Capture> capture_;
	Unigine::EventConnections render_connections_;
	QTimer *poll_timer_{nullptr};
};

} // namespace ArtistTool

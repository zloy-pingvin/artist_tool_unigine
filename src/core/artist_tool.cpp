#include "artist_tool.h"
#include "ColorMeasurePage.h"
#include "ArtistToolWindow.h"
#include "ClusterPaintPresets.h"
#include "AssetBrowserJump.h"
#include "AssetLocator.h"
#include <editor/UnigineUndo.h>
#include "RoadCutout.h"
#include "RoadLayer.h"
#ifdef ARTIST_TOOL_DEV_PAGES
#include "Regression.h"
#endif

#include <editor/UnigineConstants.h>
#include <editor/UnigineWindowManager.h>

#include <UnigineCallback.h>
#include <UnigineConsole.h>
#include <UnigineLog.h>

#include <cstdlib>

#include <QAction>
#include <QApplication>
#include <QMenu>
#include <QScrollArea>
#include <QScrollBar>
#include <QTabBar>
#include <QTabWidget>
#include <QTimer>
#include <QVariant>

using ::UnigineEditor::WindowManager;

namespace
{
// The albedo pipette from the console, for checks without the mouse (the result goes to
// the log): artist_tool_albedo_pick <x> <y> [radius] - a pixel of the viewport.
const char ALBEDO_PICK_COMMAND[] = "artist_tool_albedo_pick";
constexpr char SHOW_COMMAND[] = "artist_tool_show";
constexpr char DOCK_SLOT[] = "zloy_pingvin_artist_tool_dock_slot";

QTabWidget *dockTabs(QWidget *window)
{
	for (auto *p = window->parentWidget(); p; p = p->parentWidget())
		if (auto *tabs = qobject_cast<QTabWidget *>(p); tabs && tabs->indexOf(window) >= 0)
			return tabs;
	return nullptr;
}

QScrollBar *pageScroll(QWidget *window)
{
	for (auto *area : window->findChildren<QScrollArea *>())
		if (area->isVisibleTo(window)) return area->verticalScrollBar();
	return nullptr;
}

// take() leaves a plain Qt widget in the editor's layout. Store only Qt
// values on it, never callbacks or types belonging to the unloaded DLL.
void detachWindow(QWidget *window)
{
	if (!WindowManager::has(window)) return;
	if (QApplication::closingDown() || !WindowManager::isVisible(window))
	{
		WindowManager::remove(window);
		return;
	}
	auto *tabs = dockTabs(window);
	const int index = tabs ? tabs->indexOf(window) : -1;
	const int current = tabs ? tabs->currentIndex() : -1;
	const auto *scroll = pageScroll(window);
	const int offset = scroll ? scroll->value() : 0;
	auto state = WindowManager::take(window);
	if (!state.anchor)
	{
		if (WindowManager::has(window)) WindowManager::remove(window);
		return;
	}
	state.anchor->setObjectName(window->objectName());
	state.anchor->setProperty(DOCK_SLOT,index);
	state.anchor->setProperty("activeTab",current);
	state.anchor->setProperty("pageOffset",offset);
	state.anchor->setProperty("floatingGeometry",state.floating_window_geometry);
}

bool restoreWindow(QWidget *window, QWidget *anchor)
{
	const int index = anchor->property(DOCK_SLOT).toInt();
	const int current = anchor->property("activeTab").toInt();
	const int offset = anchor->property("pageOffset").toInt();
	WindowManager::RestoreState state;
	state.anchor = anchor;
	state.floating_window_geometry = anchor->property("floatingGeometry").toByteArray();
	anchor->setProperty(DOCK_SLOT,QVariant());
	if (!WindowManager::restore(window,state)) return false;
	if (auto *tabs = dockTabs(window))
	{
		if (index >= 0 && index < tabs->count())
			tabs->tabBar()->moveTab(tabs->indexOf(window),index);
		if (current != index && current >= 0 && current < tabs->count())
			tabs->setCurrentIndex(current);
	}
	if (offset > 0)
		QTimer::singleShot(0,window,[window,offset]() {
			if (auto *bar = pageScroll(window)) bar->setValue(offset);
		});
	Unigine::Log::message("Artist Tools: restored window in %s, tab %d.\n",
		WindowManager::getAreaName(window).toUtf8().constData(),index);
	return true;
}
}

artist_tool::artist_tool()  = default;
artist_tool::~artist_tool() = default;

bool artist_tool::init()
{
	QMenu *menu = WindowManager::findMenu(::UnigineEditor::Constants::MM_WINDOWS);
	if (!menu)
	{
		Unigine::Log::error("artist_tool: the Windows menu is not found\n");
		return false;
	}

	action_ = menu->addAction("Artist Tools", this, &artist_tool::showWindow);
#ifdef ARTIST_TOOL_DEV_PAGES
	ArtistTool::Regression::install([this]{showWindow();});
	Unigine::Console::addCommand("artist_tool_test_road_cutout", "Test cutout on temporary nodes",
		Unigine::MakeCallback([](int, char **) { ArtistTool::testRoadCutout(); }));
#endif
	ArtistTool::watchRoadRemovals(this, world_connections_);
	Unigine::World::getEventPreWorldClear().connect(world_connections_, [](const char *) { ArtistTool::RoadLayer::shutdown(); });
	asset_locator_ = new ArtistTool::AssetLocator(this);
	cluster_presets_ = new ArtistTool::ClusterPaintPresets(this);
	asset_browser_jump_ = new ArtistTool::AssetBrowserJump(this);
	Unigine::Console::addCommand(ALBEDO_PICK_COMMAND, "Artist Tools: albedo at a viewport pixel - x y [radius]",
		Unigine::MakeCallback([this](int argc, char **argv) {
			if (argc < 3)
			{
				Unigine::Log::message("usage: %s x y [radius]\n", ALBEDO_PICK_COMMAND);
				return;
			}
			showWindow();
			window_->colorMeasurePage()->pickAt(std::atof(argv[1]), std::atof(argv[2]), argc > 3 ? std::atoi(argv[3]) : 0);
		}));
	Unigine::Console::addCommand(SHOW_COMMAND, "Show Artist Tools, optionally beside an editor tab by title",
		Unigine::MakeCallback([this](int argc, char **argv) {
			QStringList parts;
			for (int i = 1; i < argc; ++i) parts.append(QString::fromUtf8(argv[i]));
			const QString title = parts.join(' ');
			showWindow();
			if (title.isEmpty()) return;
			for (auto *other : WindowManager::allWindows())
			{
				if (other == window_ || !WindowManager::isVisible(other)) continue;
				auto *tabs = dockTabs(other);
				if (other->windowTitle() != title && (!tabs || tabs->tabText(tabs->indexOf(other)) != title)) continue;
				if (auto *area = WindowManager::getArea(other))
				{
					if (area != WindowManager::getArea(window_))
						WindowManager::move(window_,WindowManager::REF_ADD_TO,area);
					WindowManager::show(window_);
					Unigine::Log::message("Artist Tools: docked beside %s in %s.\n",title.toUtf8().constData(),
						WindowManager::getAreaName(window_).toUtf8().constData());
					return;
				}
			}
			Unigine::Log::warning("Artist Tools: tab not found: %s\n",title.toUtf8().constData());
		}));
	for (auto *anchor : QApplication::allWidgets())
	{
		if (!anchor->property(DOCK_SLOT).isValid()) continue;
		window_ = new ArtistTool::ArtistToolWindow(*cluster_presets_, *asset_locator_, *asset_browser_jump_);
		if (!restoreWindow(window_,anchor))
		{
			delete window_;
			window_ = nullptr;
			showWindow();
		}
		break;
	}
	return true;
}

void artist_tool::shutdown()
{
#ifdef ARTIST_TOOL_DEV_PAGES
	ArtistTool::Regression::uninstall();
	if (Unigine::Console::isCommand("artist_tool_test_road_cutout"))
		Unigine::Console::removeCommand("artist_tool_test_road_cutout");
#endif
	if (Unigine::Console::isCommand(SHOW_COMMAND)) Unigine::Console::removeCommand(SHOW_COMMAND);
	if (Unigine::Console::isCommand(ALBEDO_PICK_COMMAND))
		Unigine::Console::removeCommand(ALBEDO_PICK_COMMAND);

	delete asset_browser_jump_;
	delete cluster_presets_;
	cluster_presets_ = nullptr;
	asset_browser_jump_ = nullptr;
	delete asset_locator_;
	asset_locator_ = nullptr;

	if (action_)
	{
		if (QMenu *menu = WindowManager::findMenu(::UnigineEditor::Constants::MM_WINDOWS))
			menu->removeAction(action_);
		delete action_;
		action_ = nullptr;
	}

	if (window_)
	{
		window_->shutdown();
		detachWindow(window_);
		delete window_;
		window_ = nullptr;
	}

	world_connections_.disconnectAll();
	ArtistTool::RoadLayer::shutdown();

	// Even SDK actions such as SetNodeTransformAction can have a vtable in
	// this DLL on MSVC. Destroy both stacks before the editor unloads it.
	if (::UnigineEditor::Undo::instance())
		::UnigineEditor::Undo::reset();
}

void artist_tool::showWindow()
{
	// The window is created on first use and then only hidden / shown again, so the
	// tool options and the log survive closing it.
	if (!window_)
	{
		window_ = new ArtistTool::ArtistToolWindow(*cluster_presets_, *asset_locator_, *asset_browser_jump_);
		WindowManager::add(window_, WindowManager::NEW_FLOATING_AREA);
		WindowManager::resize(window_, 480, 720);
	}

	WindowManager::show(window_);
}

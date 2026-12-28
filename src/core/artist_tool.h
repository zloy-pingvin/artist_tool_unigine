#pragma once

#include <editor/UniginePlugin.h>
#include <QObject>
#include <UnigineEvent.h>

class QAction;

namespace ArtistTool
{
class ArtistToolWindow;
class ClusterPaintPresets;
class AssetBrowserJump;
class AssetLocator;
}

class artist_tool : public QObject, public ::UnigineEditor::Plugin
{
	Q_OBJECT
	Q_DISABLE_COPY(artist_tool)
	Q_PLUGIN_METADATA(IID UNIGINE_EDITOR_PLUGIN_IID FILE "../../artist_tool.json")
	Q_INTERFACES(UnigineEditor::Plugin)
public:
	artist_tool();
	~artist_tool() override;

	bool init() override;
	void shutdown() override;

public slots:
	void showWindow();

private:
	Unigine::EventConnections world_connections_;
	QAction *action_{nullptr};
	ArtistTool::ArtistToolWindow *window_{nullptr};
	ArtistTool::ClusterPaintPresets *cluster_presets_{nullptr};
	// The hotkey and the context menu item that go from a node to its asset.
	ArtistTool::AssetLocator *asset_locator_{nullptr};
	// The button of the select dialogs that goes to the folder of the Asset Browser.
	ArtistTool::AssetBrowserJump *asset_browser_jump_{nullptr};
};

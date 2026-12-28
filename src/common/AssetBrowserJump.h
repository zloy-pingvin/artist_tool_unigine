#pragma once

#include <QObject>
#include <QPointer>
#include <QSettings>

class QWidget;
class QAbstractItemModel;
class QModelIndex;

namespace ArtistTool
{

// A button in the select and save dialogs of the editor that opens in
// the dialog the folder open in the Asset Browser. The editor has no API for this, so it
// goes through the Qt objects of as::Browser, the widget both windows are made of.
class AssetBrowserJump : public QObject
{
	Q_OBJECT
public:
	explicit AssetBrowserJump(QObject *parent = nullptr);
	~AssetBrowserJump() override;
	bool isEnabled() const { return enabled_; }
	void setEnabled(bool enabled);

signals:
	void removeButtons();

protected:
	// Adds the button when an asset dialog opens.
	bool eventFilter(QObject *watched, QEvent *event) override;

private:
#ifdef ARTIST_TOOL_DEV_PAGES
	friend class Regression;
#endif
	static QModelIndex find_folder(const QAbstractItemModel *model, const QStringList &names);
	void add_button(QWidget *dialog);
	void jump(QWidget *dialog_browser);

	// The Asset Browser the user was in last: the editor can have several of them.
	QPointer<QWidget> last_browser_;
	QSettings settings_{"zloy_pingvin", "artist_tool"};
	bool enabled_{};
};

} // namespace ArtistTool

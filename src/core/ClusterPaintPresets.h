#pragma once

#include <QObject>
#include <QPointer>

class QWidget;
class QComboBox;
class QDir;

namespace ArtistTool
{
class ClusterPaintPresets final : public QObject
{
	Q_OBJECT
public:
	explicit ClusterPaintPresets(QObject *parent);
	~ClusterPaintPresets() override;
	bool isEnabled() const { return enabled_; }
	void setEnabled(bool enabled);
	bool resetOnClose() const { return reset_on_close_; }
	void setResetOnClose(bool enabled);

protected:
	bool eventFilter(QObject *object, QEvent *event) override;

private slots:
	void paintModeClosed();

private:
#ifdef ARTIST_TOOL_DEV_PAGES
	friend class Regression;
	ClusterPaintPresets() = default; // Detached, with no preferences or application hooks.
#endif
	void watch();
	void attach(QWidget *view);
	void detach();
	void refresh(const QString &file = {});
	void apply();
	void selectFile(const QString &file);
	enum class Edit { Create, Update, Rename, Remove };
	void edit(Edit operation);
	static QString commitEdit(const QDir &dir, Edit operation, const QString &file, const QString &world,
		const QString &name, const QJsonObject &original, QJsonObject preset);
	bool enabled_{};
	bool reset_on_close_{true};
	QPointer<QWidget> view_;
	QPointer<QWidget> row_;
	QPointer<QComboBox> combo_;
	QString world_;
	QString selected_file_;
	QList<int> closing_ids_;
	QString closing_world_;
	QMetaObject::Connection removal_connection_;
	QMetaObject::Connection close_connection_;
};
}

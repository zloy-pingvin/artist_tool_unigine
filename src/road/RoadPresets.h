#pragma once

#include <QDir>
#include <QJsonObject>
#include <QWidget>

class QComboBox;

namespace ArtistTool
{
class RoadBuilder;

// A project preset is a snapshot, never a live link to a road.
class RoadPresetBar final : public QWidget
{
public:
	RoadPresetBar(RoadBuilder *builder, const QDir &directory, QWidget *parent);
	void reload(const QString &preferred = {});
	void refresh();
	QComboBox *picker() const { return combo_; }
	QString displayName() const;

private:
#ifdef ARTIST_TOOL_DEV_PAGES
	friend class Regression;
#endif
	enum class Edit { Create, Update, Rename, Remove };
	void edit(Edit operation);
	QString commitEdit(Edit operation, const QString &file, const QString &name,
		const QJsonObject &original, const QJsonObject &snapshot);
	void apply(const QJsonObject &settings);
	RoadBuilder *builder_;
	QDir directory_;
	QComboBox *combo_;
	QJsonObject clipboard_;
};
}

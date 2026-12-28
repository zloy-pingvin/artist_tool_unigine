#pragma once

#include <QJsonArray>
#include <QHash>

class QWidget;
class QAbstractItemModel;

namespace ArtistTool
{
// Adapter for the stock 2.22 Cluster Paint widget. Both operations run on the
// editor thread and validate the native model before using it.
bool isClusterPaintSlider(QWidget *widget);
bool readClusterPaintValue(QWidget *field, double &value);
bool captureClusterPaint(QWidget *view, QJsonArray &clusters, QString &error, bool active_only = false);
bool applyClusterPaint(QWidget *view, const QJsonArray &clusters, int &missing, QString &error);
QAbstractItemModel *clusterPaintSource(QWidget *view);
QList<int> activeClusterPaintIds(QAbstractItemModel *source);
void selectActiveClusterPaintRows(QWidget *view);
QHash<int, double> clusterSpacingRadii(QAbstractItemModel *source, bool active_only);
void addClusterSpacingField(QWidget *view, QWidget *lifetime);
void clearSavedClusterDrawFlags(const QList<int> &ids);
}

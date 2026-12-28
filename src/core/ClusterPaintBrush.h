#pragma once

#include <QObject>
#include <UnigineMathLib.h>
#include <memory>

class QWidget;

namespace ArtistTool
{
class ClusterPaintBrush final : public QObject
{
	Q_OBJECT
public:
	ClusterPaintBrush(QWidget *view, QWidget *radius, QWidget *multiplier, QObject *parent);
	~ClusterPaintBrush() override;
	bool setOptions(bool rounding, bool random_single, bool spacing);
	bool isSingleMode() const;
	bool hasMask() const;
	using State = int; // Signal spelling used by the editor's FilterListWidget.
signals:
	void modeChanged();
public slots:
	void setMask(State mask);
private slots:
	void beginStroke();
	void sampleRay(const Unigine::Math::Vec3 &from, const Unigine::Math::Vec3 &to);
	void endStroke();

private:
#ifdef ARTIST_TOOL_DEV_PAGES
	friend class Regression;
#endif
	struct Impl;
	std::unique_ptr<Impl> impl_;
};
} // namespace ArtistTool

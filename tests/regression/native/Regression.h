#pragma once

#include <UnigineNode.h>
#include <QString>
#include <QStringList>
#include <QVector>
#include <QJsonObject>
#include <cmath>
#include <functional>
#include <stdexcept>

namespace ArtistTool
{
// Tests own their temporary nodes. Nothing is selected, registered with Undo,
// added to the asset database or retained across commands / plugin reloads.
struct RegressionCurve
{
	Unigine::NodePtr root, path;
	QVector<Unigine::NodePtr> nodes;
	RegressionCurve(std::initializer_list<Unigine::Math::Vec3> points);
	~RegressionCurve();
	RegressionCurve(const RegressionCurve &) = delete;
	RegressionCurve &operator=(const RegressionCurve &) = delete;
	Unigine::NodePtr add(const Unigine::NodePtr &parent, const char *name);
};

class Regression
{
public:
	static void install(std::function<void()> showPanel);
	void windowTest(bool reopen);
	static void uninstall();

	template<typename Test>
	void check(const char *id, const char *detail, Test test, bool complete = true)
	{
		if (!requested_.contains(QString::fromLatin1(id))) return;
		try
		{
			test();
			record(id,complete ? "pass" : "partial",QString::fromUtf8(detail));
		}
		catch (const std::exception &error) { record(id,"fail",QString::fromUtf8(error.what())); }
	}
private:
	bool wants(std::initializer_list<const char *> groups) const;
	void roads();
	void tools();
	void assets();
	void settings();
	void paintSettings();
	void paintPreset(const QString &id,const Unigine::NodePtr &first,const Unigine::NodePtr &second);
	void paintBrush();
	void paintStroke(const QString &id,const Unigine::NodePtr &first,const Unigine::NodePtr &second,QString &timing);
	void physics();
	static void verifySkew(const Unigine::NodePtr &node,const char *original,const char *mask);
	void roadPanel();
	void dialTest();
	void editorTests(QStringList *catalog = nullptr);
	static const QStringList terrainCases,dropCases,clutterCases;
	bool startDrop(QObject *owner,std::function<void(const QJsonObject &)> done);
	bool startClutter(QObject *owner,std::function<void(const QJsonObject &)> done);
	bool startTerrain(QObject *owner,std::function<void(const QJsonObject &)> done);
	void timeWirePreview(QObject *owner,std::function<void(const QJsonObject &)> done);
	void gpuBake(QObject *owner,std::function<void(const QJsonObject &)> done);
	void cleanupEditorFiles();
	QStringList editorFolders_;
	void record(const char *id, const char *status, const QString &note);
	QStringList requested_;
	QJsonObject results_;
};

inline bool nearValue(double a, double b, double epsilon = 1.e-5) { return std::abs(a-b) <= epsilon; }
namespace RoadLayer { void testRaster(Regression &run); }
#define AT_REQUIRE(condition) do { if (!(condition)) throw std::runtime_error(#condition); } while (false)
} // namespace ArtistTool

#include "Regression.h"
#include "ReloadPolicy.h"
#include "CurveEditor.h"
#include "GeneratedFiles.h"
#include <UnigineConsole.h>
#include <UnigineLog.h>
#include <UnigineEngine.h>
#include <UnigineNodes.h>
#include <UnigineWorld.h>
#include <UnigineXml.h>
#include <UnigineVersion.h>
#include <editor/UnigineAssetManager.h>
#include <editor/UnigineWindowManager.h>
#include <editor/UnigineShortcutManager.h>
#include <QScrollArea>
#include <QScrollBar>
#include <QAbstractButton>
#include <QApplication>
#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QJsonDocument>
#include <QJsonArray>
#include <QLabel>
#include <QPluginLoader>
#include <QRegularExpression>
#include <QScopedValueRollback>
#include <QScopeGuard>
#include <QStackedWidget>
#include <QTabWidget>
#include <QTimer>
#include <memory>

namespace ArtistTool
{
using namespace Unigine;
const QStringList Regression::terrainCases{"LAND-01","LAND-04","LAND-06","LAND-07","LAND-08","LAND-20","LAND-22","SURF-01","SURF-09","SURF-10","SURF-11","SURF-17","SURF-19","SURF-21","SURF-23","VIEW-11","LAND-15","LAND-17","LAND-05","LAND-14","ROAD-23","LAND-24","LAND-03","LAND-18","LAND-19","LAND-21","LAND-23","LAND-25","LAND-26"};
const QStringList Regression::dropCases{"PHYS-01","PHYS-02","PHYS-03","PHYS-06","PHYS-07","PHYS-08","PHYS-09","PHYS-12","PHYS-13","PHYS-14","PHYS-15","PHYS-16","PHYS-17","PHYS-19","PHYS-20"};
const QStringList Regression::clutterCases{"UNP-03","UNP-06","UNP-08"};
namespace
{
constexpr char command[] = "artist_tool_regression";
// Asset import can render its own frame. Run editor operations from Qt's
// event loop, outside the render callback which services MCPBridge.
struct EditorJob : QObject
{
	std::function<void()> showPanel;
	QString version;
	QByteArray token;
	bool pending=false;
	QJsonObject results;
	QString error;
	QJsonObject beforeReload,afterReload;
	void finish(const QJsonObject &data)
	{
		results = data;
		pending = false;
		qApp->setProperty(ReloadPolicy::regressionBusy,QVariant());
	}
};
// Only a detached byte array lives across the DLL unload. Do not retain
// editor widgets, QObjects, callbacks or plugin-owned string literals.
constexpr char reloadKey[]="artist_tool_test_previous_panel";
QJsonObject panelState()
{
	using ::UnigineEditor::WindowManager;
	QJsonObject state{{"visible",false}};
	int count=0;
	// WindowManager::take gives the placeholder the same object name.
	// Count only registered windows, not the temporary Qt anchor.
	for(auto *panel:WindowManager::allWindows()){
		if(panel->objectName()!="ArtistToolWindow")continue;
		++count;
		if(!WindowManager::isVisible(panel))continue;
		state["visible"]=true;
		state["area"]=WindowManager::getAreaName(panel);
		for(auto *stack:panel->findChildren<QStackedWidget *>())
			if(stack->count()==10)state["page"]=stack->currentIndex();
		for(auto *bar:panel->findChildren<QScrollArea *>())
			if(bar->isVisibleTo(panel)){state["offset"]=bar->verticalScrollBar()->value();break;}
	}
	state["count"]=count;
	return state;
}
struct PauseAssetRefresh
{
	PauseAssetRefresh() { ::UnigineEditor::AssetManager::blockAutoRefresh(); }
	~PauseAssetRefresh() { ::UnigineEditor::AssetManager::unblockAutoRefresh(); }
};
std::unique_ptr<EditorJob> job;
QByteArray binaryHash(const QString &path)
{
	QFile file(path);
	QCryptographicHash hash(QCryptographicHash::Sha256);
	if (!file.open(QIODevice::ReadOnly) || !hash.addData(&file)) return {};
	return hash.result().toHex();
}

// Same in-memory serialization as MCPBridge node_xml/get. Only accept dummy
// nodes here. Never serialize live mesh or landscape data into console output.
void curveDigests(const QString &request,QJsonObject &reply)
{
	const auto ids=request.mid(4).split(',');
	if(ids.size()>10 || request.size()>120)
	{
		reply.insert("error","Invalid XML batch");
		return;
	}
	QJsonObject hashes;
	for (const auto &s:ids)
	{
		bool ok=false;
		const int id=s.toInt(&ok);
		auto node=ok && id>0 ? World::getNodeByID(id) : NodePtr();
		auto xml=Xml::create("node");
		if(!node || node->getType()!=Node::NODE_DUMMY || !node->saveWorld(xml))
		{
			reply.insert("error",QString("Missing or unavailable dummy #%1").arg(s));
			return;
		}
		const auto text=xml->getFormattedSubTree();
		const QByteArray bytes=QByteArray::fromRawData(text.get(),text.size());
		const auto hash=QCryptographicHash::hash(bytes,QCryptographicHash::Sha256).toHex().toUpper();
		const bool root=bytes.contains("<artist_tool_road>") || bytes.contains("<artist_tool_path>") || bytes.contains("<artist_tool_wire>");
		hashes.insert(s,QJsonArray{QString::fromLatin1(hash),root});
	}
	reply.insert("nodes",hashes);
}
}

RegressionCurve::RegressionCurve(std::initializer_list<Math::Vec3> points)
{
	root = add({},"__artist_tools_test__");
	path = add(root,CURVE_PATH_NODE_NAME);
	for (const auto &point : points)
		add(path,CURVE_POINT_NODE_NAME)->setWorldPosition(point);
}
NodePtr RegressionCurve::add(const NodePtr &parent, const char *name)
{
	NodePtr node = NodeDummy::create();
	nodes.append(node);
	node->setName(name);
	if (parent) node->setParent(parent);
	return node;
}
RegressionCurve::~RegressionCurve()
{
	for (auto i=nodes.size(); i>0; --i)
		if (nodes[i-1] && !nodes[i-1].isDeleted()) nodes[i-1].deleteLater();
}

void Regression::record(const char *id,const char *status,const QString &note)
{
	results_.insert(QString::fromLatin1(id),QJsonObject{{"status",status},{"note",note}});
}

bool Regression::wants(std::initializer_list<const char *> groups) const
{
	for (const auto &id : requested_)
		for (auto group : groups)
			if (id.section('-',0,0) == QLatin1String(group)) return true;
	return false;
}

void Regression::windowTest(bool reopen)
{
	if(!wants({"APP","COL"}))return;
	const auto &before=job->beforeReload;
	const auto &after=job->afterReload;
	const auto verifyReload=[&](bool ok){
		if(!ok)throw std::runtime_error("Reload "+QJsonDocument(before).toJson(QJsonDocument::Compact).toStdString()
			+" -> "+QJsonDocument(after).toJson(QJsonDocument::Compact).toStdString());
	};
	if(requested_.contains("APP-12")){
		if(before.isEmpty() || after.isEmpty())record("APP-12","blocked","Нужны две последовательные Dev-сборки в одном процессе.");
		else check("APP-12","Обнаружена штатная выгрузка и загрузка в том же процессе, без дублирования панелей. Глубина истории до и после не доступна.",[&]{
			verifyReload(before["count"].toInt()<=1 && after["count"].toInt()<=1);
			AT_REQUIRE(Console::isCommand(command));
		},false);
	}
	for(const auto *id:{"APP-04","APP-05"}){
		if(!requested_.contains(id)) continue;
		const bool visible=QString::fromLatin1(id)=="APP-04";
		if(before.isEmpty() || after.isEmpty() || before["visible"].toBool()!=visible){
			record(id,"blocked",visible?"Нужна перезагрузка Dev с открытой панелью.":"Нужна перезагрузка Dev с закрытой панелью.");continue;
		}
		check(id,visible?"После перезагрузки совпали область стыковки, активная вкладка, прокрутка и число панелей.":"После перезагрузки скрытая панель не открылась.",[&]{
			verifyReload(after["visible"].toBool()==visible && after["count"].toInt()<=1);
			if(visible)verifyReload(before==after && after.contains("page") && after.contains("area"));
		});
	}
	if(!requested_.contains("APP-01") && !requested_.contains("APP-06") && !requested_.contains("COL-09"))return;
	const auto find=[]{
		QList<QWidget *> panels;
		for(auto *w:QApplication::allWidgets())if(w->objectName()=="ArtistToolWindow")panels.append(w);
		return panels;
	};
	if(!reopen && find().isEmpty()){
		for(const auto *id:{"APP-01","APP-06","COL-09"})if(requested_.contains(id))
			record(id,"blocked","Панель закрыта. Прогон без E2E не меняет расположение окон.");
		return;
	}
	check("APP-01",reopen?"Два прямых вызова Show Window вернули одно и то же окно. Проверены десять вкладок, краткая версия и подсказка.":"Одна панель, десять вкладок и версия. Повторное открытие не проверено.",[&]{
		if(reopen)job->showPanel();
		const auto panels=find();
		AT_REQUIRE(panels.size()==1 && !job->version.isEmpty());
		if(reopen){
			job->showPanel();
			AT_REQUIRE(find()==panels);
		}
		int stacks=0,labels=0;
		for(auto *s:panels.first()->findChildren<QStackedWidget *>()) stacks+=s->count()==10;
		for(auto *l:panels.first()->findChildren<QLabel *>())
			labels+=l->text().contains("Artist Tools v"+job->version.section('.',0,2)+" by ") && l->toolTip().contains(job->version);
		AT_REQUIRE(stacks==1 && labels==1);
	},reopen);
	check("APP-06","Проверены ограничения ширины на десяти вкладках и подпись Use selected. Другой DPI и визуальные перекрытия не проверялись.",[&]{
		const auto panels=find();AT_REQUIRE(panels.size()==1);
		int pages=0,labels=0;
		for(auto *stack:panels.first()->findChildren<QStackedWidget *>()){
			if(stack->count()!=10)continue;
			for(int i=0;i<stack->count();i++){
				const auto *page=stack->widget(i);
				AT_REQUIRE(page->minimumSizeHint().width()<=640);++pages;
				if(i!=0)continue;
				for(auto *b:page->findChildren<QAbstractButton *>()){
					if(b->text()!="Use selected" && b->text()!="Взять выделенную")continue;
					AT_REQUIRE(b->maximumWidth()>=b->fontMetrics().horizontalAdvance(b->text()));++labels;
				}
			}
		}
		AT_REQUIRE(pages==10 && labels>0);
	},false);
	check("COL-09","Обе команды Collisions зарегистрированы в отдельном контексте с повышенным приоритетом. Доставка сочетаний не проверялась.",[]{
		using ::UnigineEditor::ShortcutManager;
		AT_REQUIRE(ShortcutManager::hasContext("artist_tool_collisions"));
		const auto context=ShortcutManager::getContext("artist_tool_collisions");
		AT_REQUIRE(context && context->getPriority()>1 && context->isEnabled());
		for(auto id:{"artist_tool_collisions_create","artist_tool_collisions_remove"}){
			AT_REQUIRE(context->hasShortcut(id));
			auto action=context->getShortcut(id);AT_REQUIRE(action && action->isEnabled());
		}
	},false);
}

void Regression::install(std::function<void()> showPanel)
{
	job=std::make_unique<EditorJob>();
	job->beforeReload=QJsonDocument::fromJson(qApp->property(reloadKey).toByteArray()).object();
	qApp->setProperty(reloadKey,QVariant());
	// Installation runs before the dock is recreated. Let both the plugin
	// and the editor's reloader finish their deferred restores first.
	QTimer::singleShot(0,job.get(),[]{
		QTimer::singleShot(250,job.get(),[]{job->afterReload=panelState();});
	});
	job->showPanel=std::move(showPanel);
	const auto path=QCoreApplication::applicationDirPath()+"/plugins/zloy_pingvin/artist_tool/" ARTIST_REGRESSION_FILE;
	const auto dll=binaryHash(path);
	const auto version=QPluginLoader(path).metaData().value("MetaData").toObject().value("Version").toString();
	job->version=version;
	Console::addCommand(command,"Dev tests: token and comma-separated scenario IDs or INFO",
		MakeCallback([dll,version](int argc,char **argv) {
			if (argc!=3) return;
			const QByteArray token(argv[1]);
			if (!QRegularExpression("^[a-f0-9]{16}$").match(QString::fromLatin1(token)).hasMatch()) return;
			QJsonObject reply{{"protocol",1},{"dll",QString::fromLatin1(dll)},{"data",QDir::cleanPath(dataPath())},
				{"engine",QString::fromUtf8(Engine::getVersion())},
				{"world",World::isLoaded() ? QString::fromUtf8(World::getPath()) : QString()}};
			static bool running = false;
			const QString ids = QString::fromLatin1(argv[2]);
			if (ids=="POLL" && job->token==token)
			{
				if (job->pending)reply.insert("pending",true);
				else if (!job->error.isEmpty())reply.insert("error",job->error);
				else reply.insert("results",job->results);
			}
			else if (running || job->pending || qApp->property("artist_tool_landscape_busy").toBool() || !World::isLoaded())
				reply.insert("error","Editor busy or no world");
			else if (ids=="INFO")
			{
				reply.insert("version",version);
				reply.insert("sdk",UNIGINE_VERSION);
				reply.insert("precision",sizeof(Math::Scalar)==8 ? "double" : "float");
				reply.insert("curveBatch",10);
				QStringList catalog;
				Regression().editorTests(&catalog);
				reply.insert("editorTests",4);
				reply.insert("commands",catalog.join(','));
				reply.insert("terrain",terrainCases.join(','));
				reply.insert("drops",dropCases.join(','));
				reply.insert("clutter",clutterCases.join(','));
				reply.insert("preview","WIRE-30,BAKE-10");
			}
			else if(ids.startsWith("XML-"))
			{
				QScopedValueRollback<bool> lock(running,true);
				curveDigests(ids,reply);
			}
			else
			{
				QScopedValueRollback<bool> lock(running,true);
				// Asset import, physics and GPU readback can all pump events.
				// Keep the helper out until the last asynchronous cleanup.
				qApp->setProperty(ReloadPolicy::regressionBusy,true);
				const auto idle=qScopeGuard([]{
					if(!job->pending)qApp->setProperty(ReloadPolicy::regressionBusy,QVariant());
				});
				Regression r;
				const bool live=ids.startsWith("E2E-");
				r.requested_=(live ? ids.mid(4) : ids).split(',');
				if (r.requested_.size()>12 || ids.size()>160 || !QRegularExpression("^[A-Z0-9,-]+$").match(ids).hasMatch())
					reply.insert("error","Invalid test batch");
				else if (live)
				{
					if (reply.value("world").toString()!="empty_cpp.world" ||
						!reply.value("data").toString().endsWith("/empty_cpp/data",Qt::CaseInsensitive))
						reply.insert("error","Editor tests require empty_cpp");
					else
					{
						job->token=token;
						job->pending=true;
						job->error.clear();
						job->results={};
						QTimer::singleShot(0,job.get(),[r]() mutable {
							std::shared_ptr<PauseAssetRefresh> pause;
							if (!World::isLoaded() || QByteArray(World::getPath())!="empty_cpp.world" ||
								qApp->property("artist_tool_landscape_busy").toBool())
								job->error="World changed or busy";
							else
							{
								try {
									const auto finish=[](const QJsonObject &data){ job->finish(data); };
									if (r.startDrop(job.get(),finish))return;
									pause=std::make_shared<PauseAssetRefresh>();
									const auto complete=[pause,finish](const QJsonObject &data){finish(data);};
									if(r.requested_==QStringList{"WIRE-30"}){r.timeWirePreview(job.get(),complete);return;}
									if(r.requested_==QStringList{"BAKE-10"}){r.gpuBake(job.get(),complete);return;}
									if (r.startClutter(job.get(),complete))return;
									if (r.startTerrain(job.get(),complete))return;
									r.editorTests();
								}
								catch (const std::exception &e) { job->error=QString::fromUtf8(e.what()); }
							}
							// Undo keeps removed nodes alive until the frame is finished.
							// Do not invalidate the asset behind a dying NodeReference.
							// The editor schedules import of a freshly created .mat
							// separately from our synchronous texture imports.
							const bool material=r.wants({"BAKE"}) && !r.editorFolders_.isEmpty();
							if(material)pause.reset();
							const int wait=r.editorFolders_.isEmpty()?0:material?1250:160;
							QTimer::singleShot(wait,job.get(),[r,pause]() mutable {
								r.cleanupEditorFiles();
								job->finish(r.results_);
							});
						});
						reply.insert("pending",true);
					}
				}
				else
				{
					r.windowTest(false);
					r.dialTest();
					if (r.requested_.contains("DBG-06"))
					{
						QList<QWidget *> panels;
						for (auto *w:QApplication::allWidgets())
							if (w->objectName()=="ArtistToolWindow") panels.append(w);
						if (panels.isEmpty())
						{
							r.record("DBG-06","blocked","Панель закрыта. Прогон не меняет расположение окон.");
						}
						else
						{
							r.check("DBG-06","В Dev найдены обе справочные вкладки. Поиск, буфер обмена и пользовательская сборка не проверены.",[&]{
								QStringList names;
								for(auto *tabs:panels.first()->findChildren<QTabWidget *>())
									for(int i=0;i<tabs->count();++i) names.append(tabs->tabText(i));
								AT_REQUIRE(names.contains("UI Gallery") && names.contains("Icons"));
							},false);
						}
					}
					r.roads();
					r.tools();
					if (r.requested_.contains("BAKE-15"))
						Log::message("ATREG BAKE-15: expected Baker copy error in a temporary directory (rollback test).\n");
					if (r.requested_.contains("FILES-03"))
						Log::message("ATREG FILES-03: expected external change in temporary b.mesh (conflict test).\n");
					r.assets();
					r.settings();
					if (r.wants({"APP","VIEW","LAND","CUT","ROAD"})) r.roadPanel();
					if (r.wants({"PHYS"})) r.physics();
					if (r.wants({"PAINT"}))
					{
						r.paintSettings();
						r.paintBrush();
					}
					reply.insert("results",r.results_);
				}
			}
			Log::message("ATREG1 %s %s\n",token.constData(),QJsonDocument(reply).toJson(QJsonDocument::Compact).constData());
		}));
}
void Regression::uninstall()
{
	if(job && !QApplication::closingDown())
		qApp->setProperty(reloadKey,QJsonDocument(panelState()).toJson(QJsonDocument::Compact));
	if (Console::isCommand(command)) Console::removeCommand(command);
	job.reset();
	qApp->setProperty(ReloadPolicy::regressionBusy,QVariant());
}
}

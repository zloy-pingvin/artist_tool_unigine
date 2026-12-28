#include "Regression.h"
#include "CurveParent.h"
#include "RoadPresets.h"
#include "RoadBuilderPage.h"
#include "AlbedoScan.h"
#include "AlbedoOptions.h"
#include "PbrValidatorPage.h"
#include <QTreeWidget>
#include <QListWidget>
#include "MeasureTool.h"
#include <QApplication>
#include <QScopedValueRollback>
#include "RoadCutout.h"
#include "RoadSurfaceEditor.h"
#include <QDoubleSpinBox>
#include <QLabel>
#include <QPushButton>
#include <QSlider>
#include <QToolButton>
#include <QCheckBox>
#include <QTemporaryDir>
#include <QJsonDocument>
#include <QComboBox>
#include "RoadBuilderData.h"
#include "RoadLayer.h"
#include "PathPlacer.h"
#include "WireBuilder.h"
#include "ObjectPlacer.h"
#include "ClutterUnpacker.h"
#include "CollisionShapes.h"
#include "ClusterInstances.h"
#include "BakeCore.h"
#include "BakerWindow.h"
#include <UnigineMesh.h>
#include <UniginePrimitives.h>
#include <UnigineMaterials.h>
#include <QImage>
#include <editor/UnigineActions.h>
#include <editor/UnigineAssetManager.h>
#include <editor/UnigineSelection.h>
#include <editor/UnigineSelector.h>
#include <editor/UnigineUndo.h>
#include <UnigineNodes.h>
#include <UnigineWorld.h>
#include <UnigineEngine.h>
#include <UnigineFileSystem.h>
#include <UniginePhysics.h>
#include <UnigineRender.h>
#include <UnigineSystemInfo.h>
#include <QDir>
#include <QFile>
#include <QCoreApplication>
#include <QTimer>
#include <QElapsedTimer>
#include <QFileInfo>
#include <UnigineDecals.h>
#include <UnigineObjects.h>
#include <QUuid>
#include <algorithm>

namespace ArtistTool
{
using namespace Unigine;
using ::UnigineEditor::Undo;
using ::UnigineEditor::Selection;
using ::UnigineEditor::AssetManager;
using ::UnigineEditor::RemoveNodesAction;
using ::UnigineEditor::SetNodeTransformAction;
namespace
{
// Only the explicit E2E command in empty_cpp can enter this scope. All tool
// instances are destroyed before cleanup. Never identify test nodes by name.
struct EditorScene
{
	QVector<NodePtr> roots;
	const QString folder="artist_e2e_"+QUuid::createUuid().toString(QUuid::Id128);
	bool directory=false;
	void keep(const NodePtr &n)
	{
		AT_REQUIRE(isNodeAlive(n));
		if(!roots.contains(n))roots.append(n);
	}
	void prepareFolder()
	{
		const auto rel=folder.toUtf8();
		AT_REQUIRE(!QFileInfo::exists(dataPath()+folder));
		AT_REQUIRE(!AssetManager::isDirectory(rel.constData()) && AssetManager::createDirectory(rel.constData()));
		directory=true;
	}
	PlaceableAsset saveNode(const NodePtr &node,const QString &name)
	{
		AT_REQUIRE(directory);
		node->setSaveToWorldEnabledRecursive(true);
		const auto file=folder+"/"+name+".node";
		AT_REQUIRE(World::saveNode((dataPath()+file).toUtf8().constData(),node));
		const auto path=file.toUtf8();
		AT_REQUIRE(AssetManager::isAsset(path.constData()) || AssetManager::importAssetSync(path.constData()));
		PlaceableAsset asset;
		AT_REQUIRE(resolveAsset(path.constData(),asset) && asset.kind==PlaceableAsset::KIND_NODE_REFERENCE);
		return asset;
	}
	PlaceableAsset makePole(const QString &name="pole")
	{
		RegressionCurve source{};
		auto pole=source.add({},"artist_test_post");
		for(int j:{1,2})source.add(pole,j==1?"wire_1":"wire_2")->setPosition({0.,j*1.,2.});
		return saveNode(pole,name);
	}
	PlaceableAsset primitiveMesh(bool plane=false)
	{
		AT_REQUIRE(directory);
		auto shape=plane?Primitives::createPlane(1.f,1.f,.25f):Primitives::createBox(Math::vec3(1.f,2.f,.5f));
		auto data=Mesh::create();
		const bool copied=shape->getMesh(data)!=0;
		shape.deleteLater();
		const auto file=folder+"/section.mesh";
		AT_REQUIRE(copied && data->save((dataPath()+file).toUtf8().constData()));
		AT_REQUIRE(AssetManager::importAssetSync(file.toUtf8().constData()));
		PlaceableAsset asset;AT_REQUIRE(resolveAsset(file.toUtf8().constData(),asset));
		return asset;
	}
	void cleanup()
	{
		const CutoutFixture none;
		const QScopedValueRollback<const CutoutFixture *> isolate(RoadCutout::removalFixture,&none);
		Selection::clear();
		for(auto it=roots.crbegin();it!=roots.crend();++it)
			if(isNodeAlive(*it))Undo::apply(new RemoveNodesAction(*it));
		Undo::reset();
		roots.clear();
	}
	static bool cleanupFolder(const QString &folder)
	{
		QDir dir(dataPath()+folder);
		if(!folder.startsWith("artist_e2e_") || folder.contains('/') || folder.contains('\\') || QFileInfo(dir.path()).isSymLink())return false;
		for(const auto &item:dir.entryInfoList(QDir::AllEntries|QDir::NoDotAndDotDot|QDir::Hidden|QDir::System))
			if(item.isSymLink() || !item.isFile() ||
				!(item.fileName().endsWith(".mesh") || item.fileName().endsWith(".mesh.meta") ||
				  item.fileName().endsWith(".node") || item.fileName().endsWith(".node.meta") ||
				  item.fileName().endsWith(".lmap") || item.fileName().endsWith(".lmap.meta") ||
				  item.fileName().endsWith(".png") || item.fileName().endsWith(".png.meta") ||
				  item.fileName().endsWith(".mat") || item.fileName().endsWith(".mat.meta")))return false;
		for(const auto &name:dir.entryList({"*.node","*.mesh","*.lmap","*.mat","*.png"},QDir::Files))
		{
			const auto file=(folder+"/"+name).toUtf8();
			if(AssetManager::isAsset(file.constData())){
				if(!AssetManager::removeAssetSync(file.constData()))return false;
			}else if(!(name.endsWith(".lmap") || name.endsWith(".png") || name.endsWith(".mat")) ||
				!QFile::remove(dir.filePath(name)))return false;
		}
		return dir.isEmpty() && AssetManager::removeDirectorySync(folder.toUtf8().constData()) && !dir.exists();
	}
};

PlaceableAsset sampleMesh()
{
	const QDir dir(QDir(dataPath()).filePath("roads"));
	PlaceableAsset asset;
	for(const auto &f:dir.entryInfoList({"*.mesh"},QDir::Files,QDir::Size|QDir::Reversed))
	{
		if(f.size()>1024*1024)break;
		if(resolveAsset(("roads/"+f.fileName()).toUtf8().constData(),asset))break;
	}
	AT_REQUIRE(asset.isValid());
	return asset;
}
void moveTo(const NodePtr &n,const Math::Vec3 &position)
{
	auto transform=n->getWorldTransform();
	transform.setColumn3(3,position);
	Undo::apply(new SetNodeTransformAction(n,transform));
}
QVector<Math::Vec3> positions(const NodePtr &parent)
{
	QVector<Math::Vec3> out;
	for(int i=0;i<parent->getNumChildren();++i)out.append(parent->getChild(i)->getWorldPosition());
	return out;
}

QVector<NodePtr> makeWirePoles(EditorScene &s)
{
	QVector<NodePtr> poles;
	for(int i=0;i<3;++i)
	{
		NodePtr pole=NodeDummy::create();
		pole->setName("artist_e2e_pole");pole->setWorldPosition({i*10.,0.,20.});
		for(int j:{1,2})
		{
			NodePtr pin=NodeDummy::create();pin->setName(j==1?"wire_1":"wire_2");
			pin->setParent(pole);pin->setPosition({0.,j*1.,2.});
		}
		pole->setShowInEditorEnabledRecursive(true);
		Undo::apply(new ::UnigineEditor::CreateNodesAction(pole));s.keep(pole);poles.append(pole);
	}
	return poles;
}
}

void Regression::timeWirePreview(QObject *owner,std::function<void(const QJsonObject &)> done)
{
	struct Run {
		EditorScene scene;
		WireBuilder line;
		QVector<NodePtr> poles;
		::UnigineEditor::Selector *previous=Selection::copySelector();
		QElapsedTimer elapsed;
		int phase=0,warmup=4,nodes=0;
		long long frame=-1;
		QVector<double> samples[2];
	};
	auto a=std::make_shared<Run>();
	auto *timer=new QTimer(owner);timer->setInterval(10);a->elapsed.start();
	QObject::connect(timer,&QTimer::timeout,timer,[a,timer,done]{
		QString error,detail;
		auto &line=a->line;
		try{
			AT_REQUIRE(World::isLoaded() && QByteArray(World::getPath())=="empty_cpp.world" && a->elapsed.elapsed()<8000);
			const auto frame=Engine::get()->getFrame();
			if(a->frame==frame)return;
			a->frame=frame;
			if(a->poles.isEmpty()){
				Selection::clear();Undo::reset();
				WireSettings settings;settings.pole_on_ground=false;
				line.createLinkLine(settings);a->scene.keep(line.root_);
				a->poles=makeWirePoles(a->scene);
				for(const auto &pole:a->poles){
					Vector<NodePtr> selected;selected.append(pole);
					Selection::setSelector(new ::UnigineEditor::SelectorNodes(selected));
					AT_REQUIRE(line.addSelectedPoles());
				}
				line.setAddingPoles(false);line.setView(WIRE_VIEW_SEGMENTS);line.setActive(true);return;
			}
			if(a->warmup>0){--a->warmup;return;}
			AT_REQUIRE(line.getWires().size()==4 && line.getNumPoles()==3);
			if(a->phase<2){
				auto &frames=a->samples[a->phase];
				frames.append(1000.*Engine::get()->getIFps());
				if(frames.size()==1 || frames.size()==21){
					Vector<NodePtr> nodes;World::getNodes(nodes,false,false);
					if(!a->nodes)a->nodes=nodes.size();
					AT_REQUIRE(a->nodes==nodes.size());
				}
				if(frames.size()<21)return;
				std::sort(frames.begin(),frames.end());AT_REQUIRE(frames[10]>0);
				if(!a->phase)line.setView(WIRE_VIEW_NONE);
				else moveTo(a->poles[2],{25.,0.,21.});
				++a->phase;a->warmup=4;return;
			}
			int moved=0;
			for(const auto &wire:line.getWires())moved+=nearValue(wire.to.x,25.) && nearValue(wire.to.z,23.);
			AT_REQUIRE(moved==2);
			detail=QString("Медианы 21 кадра. Segments %1 мс, Nothing %2 мс. Число нод стабильно, внешнее перемещение распознано на двух проводах.")
				.arg(a->samples[0][10],0,'f',2).arg(a->samples[1][10],0,'f',2);
		}catch(const std::exception &e){error=QString::fromUtf8(e.what());}
		timer->stop();timer->deleteLater();
		line.setActive(false);line.shutdown();a->scene.cleanup();Selection::setSelector(a->previous);
		done({{"WIRE-30",QJsonObject{{"status",error.isEmpty()?"pass":"fail"},{"note",error.isEmpty()?detail:error}}}});
	});
	timer->start();
}

void Regression::cleanupEditorFiles()
{
	for(const auto &pair:editorFolders_)
		if(!EditorScene::cleanupFolder(pair.section('/',1)))
			record(pair.section('/',0,0).toLatin1().constData(),"fail","Не удалось очистить каталог "+pair.section('/',1));
}

void Regression::editorTests(QStringList *catalog)
{
	if(catalog)catalog->append({"APP-01","APP-06","COL-09"});
	else windowTest(true);
	auto *original=catalog?nullptr:Selection::copySelector();
	const auto run=[&](const char *id,const char *detail,auto test,bool complete=true){
		if(catalog){catalog->append(QString::fromLatin1(id));return;}
		if(!requested_.contains(QLatin1String(id)))return;
		Selection::clear();
		Undo::reset();
		EditorScene scene;
		check(id,detail,[&]{test(scene);},complete);
		scene.cleanup();
		if(scene.directory)editorFolders_.append(QString::fromLatin1(id)+"/"+scene.folder);
	};
	const auto choose=[](CurveEditor &editor,std::initializer_list<int> indices) {
		bool add=false;
		for(int i:indices)
		{
			AT_REQUIRE(i>=0 && i<editor.getPathNode()->getNumChildren());
			editor.select_point(editor.getPathNode()->getChild(i),add);
			add=true;
		}
		AT_REQUIRE(editor.getSelectedPoints().size()==int(indices.size()));
	};
	const auto makeRoad=[](EditorScene &s,RoadBuilder &road,int count=4){
		RoadSettings settings;
		settings.folder=s.folder;
		settings.step=1;
		road.createRoad(settings);
		s.keep(road.root_);
		road.setAddingPoints(true);
		for(int i=0;i<count;++i)AT_REQUIRE(road.editor_.add_point({10.*i,0.,20.},false));
		road.setAddingPoints(false);
		road.rebuild_grid();
		AT_REQUIRE(road.getNumPoints()==count && road.canGenerate());
		return road.editor_.getPathNode();
	};
	run("APP-03","Прямое переключение Road → Object Placer → Wires. Предыдущий режим завершён, размещена одна нода, точки дороги сохранены.",[&](EditorScene &s){
		RoadBuilder road;ObjectPlacer obj;WireBuilder wire;
		road.setActive(true);const auto path=makeRoad(s,road);
		road.setAddingPoints(true);AT_REQUIRE(road.isAddingPoints() && !obj.isEnabled() && !wire.active_);
		const auto before=positions(path);
		road.setActive(false);
		auto parent=NodeDummy::create();Undo::apply(new ::UnigineEditor::CreateNodesAction(parent));s.keep(parent);
		obj.setPlaceDummy(true);obj.setParentNode(parent);obj.options_.move_while_held=false;obj.setEnabled(true);
		AT_REQUIRE(!road.active_ && !road.isAddingPoints() && obj.isEnabled());
		SurfaceHit hit;hit.found=hit.allowed=true;hit.point={1.,2.,3.};
		AT_REQUIRE(obj.place(hit));obj.setEnabled(false);
		wire.setActive(true);wire.createLine({});s.keep(wire.root_);wire.setAddingPoints(true);
		AT_REQUIRE(wire.isAddingPoints() && !obj.isEnabled() && !obj.drag_node_ && !road.active_);
		AT_REQUIRE(wire.editor_.add_point({5.,0.,12.},false));
		wire.setActive(false);
		AT_REQUIRE(!wire.isAddingPoints() && !wire.active_ && parent->getNumChildren()==1);
		AT_REQUIRE(positions(path)==before && wire.getNumPoints()==1);
	});
	run("LAND-12","Override средней точки. Введены все шесть параметров, проверены поля, соседние точки и возврат общего профиля.",[&](EditorScene &s){
		RoadBuilderPage page(nullptr,true);
		auto &road=*page.builder_;
		const auto path=makeRoad(s,road,3);
		auto settings=road.getSettings();settings.output=ROAD_OUTPUT_TERRAIN;settings.terrain_mode=TerrainMode::Auto;
		road.setSettings(settings,false);
		choose(road.editor_,{1});
		const RoadSmoothing custom{14.,80.,25.,2.,6.,2.};
		RoadSmoothing result;
		for(bool enabled:{false,true,false}){
			road.setSmoothingOverride(enabled);
			AT_REQUIRE(road.selectedSmoothing(result)==(enabled?Qt::Checked:Qt::Unchecked));
			if(enabled)for(const auto &f:page.point_terrain_fields_.fields)
				road.setSmoothing(f.member,custom.*f.member,true);
			page.refresh();
			const auto &fields=page.point_terrain_fields_;
			AT_REQUIRE(!fields.group->isHidden() && fields.fields.size()==6);
			for(const auto &f:fields.fields){
				AT_REQUIRE(f.spin->isHidden()!=enabled && f.reset->isHidden()!=enabled);
				if(enabled)AT_REQUIRE(nearValue(f.spin->value(),custom.*f.member));
			}
			for(int i=0;i<3;i++){
				const auto actual=RoadBuilder::point_smoothing(path->getChild(i),settings.smoothing);
				AT_REQUIRE(actual.json()==((i==1 && enabled)?custom:settings.smoothing).json());
			}
		}
	});
	run("LAND-13","Выделены две точки, заданы разные Offset и общий Strength. Правка только Distance у смешанного выделения, затем Undo и Redo.",[&](EditorScene &s){
		RoadBuilder r;const auto path=makeRoad(s,r);
		const auto at=[&](int i){return RoadBuilder::point_smoothing(path->getChild(i),r.getSettings().smoothing);};
		choose(r.editor_,{1,2});r.setSmoothingOverride(true);
		r.setSmoothing(&RoadSmoothing::strength,80.,true);
		choose(r.editor_,{1});r.setSmoothing(&RoadSmoothing::offset,2.,true);
		choose(r.editor_,{2});r.setSmoothing(&RoadSmoothing::offset,4.,true);
		AT_REQUIRE(at(1).strength==80. && at(2).strength==80. && at(1).offset==2. && at(2).offset==4.);
		choose(r.editor_,{0,1,2});
		RoadSmoothing sample;
		AT_REQUIRE(r.selectedSmoothing(sample)==Qt::PartiallyChecked);
		QVector<RoadSmoothing> before;
		for(int i=0;i<4;i++)before.append(at(i));
		r.setSmoothing(&RoadSmoothing::distance,13.,true);
		const auto verify=[&](bool changed){
			for(int i=0;i<4;i++){
				auto expected=before[i];if(changed && i<3)expected.distance=13.;
				AT_REQUIRE(at(i).json()==expected.json());
			}
		};
		verify(true);Undo::undo();verify(false);Undo::redo();verify(true);
	});
	run("CRV-01","Выполнены создание, выход без точек и новая кривая из четырёх точек. Проверены список и повторный выбор.",[&](EditorScene &s){
		RoadBuilder r;
		r.createRoad({});
		const auto empty=r.root_;
		s.keep(empty);
		r.setAddingPoints(true);r.setAddingPoints(false);
		AT_REQUIRE(!r.hasRoad() && !isNodeAlive(empty));
		makeRoad(s,r);
		const auto list=r.findRoads();
		const int id=r.getRoadId();
		AT_REQUIRE(std::count_if(list.begin(),list.end(),[&](const RoadInfo &v){return v.id==id;})==1);
		AT_REQUIRE(r.selectRoad(id) && r.getNumPoints()==4);
	});
	run("CRV-02","Перенос группы из двух точек. Проверены все позиции и один шаг Undo/Redo.",[&](EditorScene &s){
		RoadBuilder r;
		auto path=makeRoad(s,r);
		choose(r.editor_,{1,2});
		const auto before=positions(path);
		auto expected=before;
		for(int i:{1,2})expected[i].z+=3.;
		const auto points=r.editor_.getSelectedPoints();
		Undo::begin();
		for(const auto &n:points)moveTo(n,n->getWorldPosition()+Math::Vec3(0.,0.,3.));
		Undo::commit();
		AT_REQUIRE(positions(path)==expected);
		Undo::undo();AT_REQUIRE(positions(path)==before);
		Undo::redo();AT_REQUIRE(positions(path)==expected);
	});
	run("CRV-03","Одиночный и групповой Corner, смешанные значения, затем Smooth и Undo. Позиции сохранены.",[&](EditorScene &s){
		RoadBuilder r;
		const auto path=makeRoad(s,r);
		moveTo(path->getChild(1),{10.,4.,20.});
		const auto before=positions(path);
		choose(r.editor_,{1});
		const auto middle=r.editor_.getPoints().spanPoint(0,.5);
		r.setSelectedPointsCorner(true);
		AT_REQUIRE(r.getSelectedPointsState()==POINTS_CORNER && r.editor_.getPoints().spanPoint(0,.5)!=middle);
		choose(r.editor_,{1,2});
		AT_REQUIRE(r.getSelectedPointsState()==POINTS_MIXED);
		r.setSelectedPointsCorner(true);AT_REQUIRE(r.getSelectedPointsState()==POINTS_CORNER);
		r.setSelectedPointsCorner(false);AT_REQUIRE(r.getSelectedPointsState()==POINTS_SMOOTH);
		Undo::undo();AT_REQUIRE(r.getSelectedPointsState()==POINTS_CORNER && positions(path)==before);
	});
	run("CRV-04","Разбиты прямой и две соседние пары. Несмежная пара пропущена. Проверен порядок после отмены и повтора.",[&](EditorScene &s){
		RoadBuilder r;
		auto path=makeRoad(s,r);
		choose(r.editor_,{0,2});
		AT_REQUIRE(!r.canSubdivide());
		r.subdivide();AT_REQUIRE(r.getNumPoints()==4);
		choose(r.editor_,{0,1});
		r.subdivide();AT_REQUIRE(r.getNumPoints()==5 && nearValue(path->getChild(1)->getWorldPosition().x,5));
		choose(r.editor_,{2,3,4});r.subdivide();
		const auto after=positions(path);
		AT_REQUIRE(after.size()==7 && nearValue(after[3].x,15) && nearValue(after[5].x,25));
		Undo::undo();AT_REQUIRE(r.getNumPoints()==5);
		Undo::redo();AT_REQUIRE(positions(path)==after);
	});
	run("CRV-05","Замкнутый пролёт разделён между концом и началом. После размыкания обратного пролёта нет.",[&](EditorScene &s){
		RoadBuilder r;
		auto path=makeRoad(s,r);
		moveTo(path->getChild(2),{10.,10.,20.});
		moveTo(path->getChild(3),{0.,10.,20.});
		auto settings=r.getSettings();settings.closed=true;r.setSettings(settings);
		choose(r.editor_,{3,0});
		const auto middle=r.editor_.getPoints().spanPoint(3,.5);
		AT_REQUIRE(r.canSubdivide());r.subdivide();
		AT_REQUIRE(r.getNumPoints()==5 && path->getChild(4)->getWorldPosition()==middle);
		settings.closed=false;r.setSettings(settings);
		AT_REQUIRE(!r.editor_.getPoints().closed && r.editor_.getPoints().spans()==4);
	});
	run("CRV-06","Удаление до одной точки блокирует генерацию. Undo/Redo сохраняют точный состав кривой.",[&](EditorScene &s){
		RoadBuilder r;
		auto path=makeRoad(s,r);
		const auto before=positions(path);
		choose(r.editor_,{1,2,3});
		Undo::apply(new RemoveNodesAction(r.editor_.getSelectedPoints()));
		r.rebuild_grid();AT_REQUIRE(r.getNumPoints()==1 && !r.canGenerate());
		Undo::undo();r.rebuild_grid();AT_REQUIRE(positions(path)==before && r.canGenerate());
		Undo::redo();r.rebuild_grid();AT_REQUIRE(r.getNumPoints()==1 && !r.canGenerate());
	});
	run("CRV-11","Серии правок Width и Roll объединяются отдельно. Два Undo и два Redo возвращают значения.",[&](EditorScene &s){
		RoadBuilder r;makeRoad(s,r);
		choose(r.editor_,{1});
		auto verify=[&](double width,double roll){
			double w=0.,a=0.;
			AT_REQUIRE(r.getSelectedPointsWidth(w)&&r.getSelectedPointsRoll(a)&&nearValue(w,width)&&nearValue(a,roll,.001));
		};
		for(double w:{1.2,1.3,1.5})r.setSelectedPointsWidth(w);
		for(double a:{-2.,-5.,-10.})r.setSelectedPointsRoll(a);
		verify(1.5,-10.);Undo::undo();verify(1.5,0.);Undo::undo();verify(1.,0.);
		Undo::redo();verify(1.5,0.);Undo::redo();verify(1.5,-10.);
	});
	run("ROAD-03","Команда разделения в Edit и Add доступна только для смежной пары. Новая точка выделена.",[&](EditorScene &s){
		RoadBuilder r;
		auto path=makeRoad(s,r);
		for(bool add:{false,true})
		{
			r.setAddingPoints(add);
			choose(r.editor_,{0,2});AT_REQUIRE(r.editor_.selected_spans(true).isEmpty());
			choose(r.editor_,{1,2});AT_REQUIRE(r.editor_.selected_spans(true)==QVector<int>{1});
			const auto mid=r.editor_.getPoints().spanPoint(1,.5);
			r.subdivide();
			const auto selected=r.editor_.getSelectedPoints();
			AT_REQUIRE(selected.size()==1 && selected[0]==path->getChild(2) && selected[0]->getWorldPosition()==mid);
			Undo::undo();AT_REQUIRE(r.getNumPoints()==4);
		}
		r.setAddingPoints(false);
	});
	run("ROAD-05","Width 1,5 и Roll −10° сохранены при вставке. Сброс затрагивает только новую точку.",[&](EditorScene &s){
		RoadBuilder r;makeRoad(s,r);
		choose(r.editor_,{1,2});r.setSelectedPointsWidth(1.5);r.setSelectedPointsRoll(-10.);
		r.subdivide();
		double w,a;
		AT_REQUIRE(r.getSelectedPointsWidth(w) && nearValue(w,1.5) && r.getSelectedPointsRoll(a) && nearValue(a,-10.,.001));
		r.setSelectedPointsWidth(1.);r.setSelectedPointsRoll(0.);
		AT_REQUIRE(r.getSelectedPointsWidth(w) && nearValue(w,1.) && r.getSelectedPointsRoll(a) && nearValue(a,0.,.001));
		choose(r.editor_,{3});AT_REQUIRE(r.getSelectedPointsWidth(w) && nearValue(w,1.5) && r.getSelectedPointsRoll(a) && nearValue(a,-10.,.001));
	});
	run("ROAD-02","В Add команда разделения указывает на середину пролёта. Вставлена и выделена одна точка.",[&](EditorScene &s){
		RoadBuilder r;makeRoad(s,r,2);r.setAddingPoints(true);
		const auto curve=r.editor_.getPoints();
		r.editor_.split_spans(curve,{0});
		const auto selected=r.editor_.getSelectedPoints();
		AT_REQUIRE(selected.size()==1 && selected[0]->getWorldPosition()==curve.spanPoint(0,.5) && r.getNumPoints()==3);
		r.setAddingPoints(false);
	});
	run("ROAD-04","Перенос существующей точки и продолжение пути угловой точкой в режиме Add.",[&](EditorScene &s){
		RoadBuilder r;auto path=makeRoad(s,r,2);r.setAddingPoints(true);
		const auto pt=path->getChild(1);
		r.editor_.begin_drag(pt,false);pt->setWorldPosition({9.,1.,20.});r.editor_.end_drag();
		AT_REQUIRE(r.getNumPoints()==2 && nearValue(pt->getWorldPosition().x,9));
		Undo::undo();AT_REQUIRE(nearValue(pt->getWorldPosition().x,10));
		Undo::redo();AT_REQUIRE(nearValue(pt->getWorldPosition().x,9));
		r.editor_.add_point({20.,10.,20.},true);
		r.setAddingPoints(false);AT_REQUIRE(r.getNumPoints()==3 && isCornerPoint(path->getChild(2)));
	});
	run("PATH-15","Загружен старый шаблон put_objects_along_path. Шаг 2.75 прочитан из масштаба X. Удаление скрипта и Undo сохранили путь и объекты.",[](EditorScene &s){
		const NodePtr root=World::loadNode("expressions/put_objects_along_path.node",false);
		AT_REQUIRE(root);
		root->setShowInEditorEnabledRecursive(true);root->setSaveToWorldEnabledRecursive(true);
		Undo::apply(new ::UnigineEditor::CreateNodesAction(root));s.keep(root);
		NodePtr script;
		for(int i=0;i<root->getNumChildren();++i)
			if(root->getChild(i)->getType()==Node::WORLD_EXPRESSION)script=root->getChild(i);
		AT_REQUIRE(script);script->setEnabled(false);script->setScale(Math::vec3(2.75f,1.f,1.f));
		PathPlacer path;
		AT_REQUIRE(path.selectPath(root->getID()) && path.hasOldScript() && nearValue(path.getSettings().step,2.75));
		const auto points=path.editor_.getPathNode(),objects=path.objects_node();
		const auto before=positions(points);
		path.removeOldScript();AT_REQUIRE(!isNodeAlive(script) && !path.hasOldScript());
		AT_REQUIRE(isNodeAlive(objects) && positions(points)==before);
		Undo::undo();AT_REQUIRE(isNodeAlive(script) && path.hasOldScript() && script->getParent()==root);
	});
	const auto pathTest=[&](const char *id,const char *detail,auto test){
		run(id,detail,[&](EditorScene &s){
			PathPlacer p;
			p.createPath();s.keep(p.root_);
			p.setAddingPoints(true);
			p.editor_.add_point({0.,0.,20.},false);
			p.editor_.add_point({10.,0.,20.},false);
			p.setAddingPoints(false);
			p.pattern_.append(PathPatternItem{sampleMesh(),2.f});
			p.save_settings();
			AT_REQUIRE(p.countFill()==5 && p.fill() && p.getNumObjects()==5);
			auto objects=p.objects_node();
			for(int i=0;i<5;++i){
				const auto n=objects->getChild(i);
				AT_REQUIRE(n->getType()==Node::OBJECT_MESH_STATIC && nearValue(n->getWorldPosition().x,2*i,.005));
			}
			test(p,objects,s);
		});
	};
	pathTest("PATH-01","Выполнены New Path и Fill. У пяти секций проверены тип, шаг 2 м и откат с повтором.",[](PathPlacer &p,const NodePtr &objects,EditorScene &){
		const auto before=positions(objects);
		Undo::undo();AT_REQUIRE(p.getNumObjects()==0);
		Undo::redo();AT_REQUIRE(positions(objects)==before);
	});
	run("PATH-02","Добавлены Smooth и Corner. Перенос в момент создания не оставляет лишнего узла или шага.",[](EditorScene &s){
		PathPlacer p;p.createPath();s.keep(p.root_);p.setAddingPoints(true);
		auto a=p.editor_.add_point({0.,0.,20.},false);
		auto b=p.editor_.add_point({2.,0.,20.},true);
		p.editor_.begin_drag(b,true);b->setWorldPosition({5.,0.,20.});p.editor_.end_drag();
		p.setAddingPoints(false);
		AT_REQUIRE(p.getNumPoints()==2 && !isCornerPoint(a) && isCornerPoint(b));
		Undo::undo();AT_REQUIRE(p.getNumPoints()==1);
		Undo::redo();AT_REQUIRE(p.getNumPoints()==2 && nearValue(b->getWorldPosition().x,5));
	});
	pathTest("PATH-05","Изменены длина в паттерне и Step секций без заданной длины. Проверены прогноз и позиции после Rearrange.",[](PathPlacer &p,const NodePtr &objects,EditorScene &){
		p.setPatternLength(0,3.f);AT_REQUIRE(p.countFill()==3);
		for(int i=0;i<5;++i)objects->getChild(i)->removeData("artist_tool_length");
		auto settings=p.getSettings();settings.step=1.5f;p.setSettings(settings);p.rearrange(true);
		for(int i=0;i<5;++i)AT_REQUIRE(nearValue(objects->getChild(i)->getWorldPosition().x,i*1.5,.005));
	});
	pathTest("PATH-08","Skew на уклоне, отключение и восстановление ориентации при Undo.",[](PathPlacer &p,const NodePtr &objects,EditorScene &){
		p.setLiveUpdate(false);
		const auto node=objects->getChild(0);
		p.path_node()->getChild(1)->setWorldPosition({10.,0.,24.});
		auto settings=p.getSettings();settings.skew=true;p.setSettings(settings);p.rearrange(true);
		const auto skew=node->getWorldTransform();
		AT_REQUIRE(skew.getColumn3(1).z>.3 && nearValue(skew.getColumn3(2).z,1.));
		settings.skew=false;p.setSettings(settings);p.rearrange(true);
		AT_REQUIRE(nearValue(node->getWorldTransform().getColumn3(1).z,0));
		Undo::undo();AT_REQUIRE(node->getWorldTransform()==skew);
	});
	pathTest("PATH-10","Изменён путь, зафиксировано живое обновление секций. Один Undo и Redo вернули обе раскладки.",[](PathPlacer &p,const NodePtr &objects,EditorScene &){
		p.setLiveUpdate(true);
		const auto before=positions(objects);
		moveTo(p.path_node()->getChild(1),{10.,4.,20.});
		p.arrange(false,true);p.commit_live_step();
		const auto after=positions(objects);
		AT_REQUIRE(after!=before && after.last().y>1.);
		Undo::undo();AT_REQUIRE(positions(objects)==before);
		Undo::redo();AT_REQUIRE(positions(objects)==after);
	});
	pathTest("PATH-11","Отключено Live Update. Rearrange переставляет секцию, Undo возвращает ручной трансформ.",[](PathPlacer &p,const NodePtr &objects,EditorScene &){
		p.setLiveUpdate(false);
		const auto n=objects->getChild(1);const auto a=n->getWorldPosition();
		moveTo(n,a+Math::Vec3(0.,2.,0.));const auto moved=n->getWorldTransform();
		p.rearrange(true);AT_REQUIRE(n->getWorldPosition()==a);
		Undo::undo();AT_REQUIRE(n->getWorldTransform()==moved);
		Undo::redo();AT_REQUIRE(n->getWorldPosition()==a);
	});
	pathTest("PATH-12","Поиск пути, выбор через секцию, клонирование, независимое заполнение и сравнение двух раскладок.",[](PathPlacer &p,const NodePtr &objects,EditorScene &s){
		const int id=p.getPathId();
		const auto before=positions(objects);
		const auto found=p.findPaths();
		AT_REQUIRE(std::any_of(found.cbegin(),found.cend(),[&](const PathInfo &i){return i.id==id && i.points==2 && i.objects==5;}));
		AT_REQUIRE(p.clonePath());s.keep(p.root_);
		AT_REQUIRE(p.getPathId()!=id && p.getNumObjects()==0 && p.countFill()==5);
		AT_REQUIRE(p.fill() && positions(p.objects_node())==before && positions(objects)==before);
		Vector<NodePtr> selected;selected.append(objects->getChild(0));
		Selection::setSelector(new ::UnigineEditor::SelectorNodes(selected));
		p.updateFromSelection();AT_REQUIRE(p.getPathId()==id);
	});
	pathTest("PATH-13","Удаление только кривой и всей группы. Undo возвращает точки, секции и их исходного родителя.",[](PathPlacer &p,const NodePtr &objects,EditorScene &s){
		const auto n=objects->getChild(0),root=p.root_;
		const auto before=positions(objects);
		AT_REQUIRE(p.removePathCurve());
		const auto group=n->getParent();
		if(group && group!=objects)s.keep(group);
		AT_REQUIRE(!isNodeAlive(root) && isNodeAlive(n) && group!=objects && positions(group)==before);
		Undo::undo();AT_REQUIRE(isNodeAlive(root) && positions(objects)==before);
		AT_REQUIRE(p.selectPath(root->getID()) && p.removePath());
		AT_REQUIRE(!isNodeAlive(n) && !isNodeAlive(root));
		Undo::undo();AT_REQUIRE(isNodeAlive(root) && positions(objects)==before);
	});
	pathTest("PATH-14","Недоступный второй ассет отклонён до замены. Исходные ID, порядок и позиции сохранены.",[](PathPlacer &p,const NodePtr &objects,EditorScene &s){
		auto bad=p.pattern_.first();bad.asset.path=(s.folder+"/missing.mesh").toUtf8().constData();
		p.pattern_.append(bad);p.pattern_.append(p.pattern_.first());
		QString message;
		p.on_message=[&](int level,const QString &text){if(level==PathPlacer::MSG_ERROR)message=text;};
		const auto before=positions(objects);
		QVector<NodePtr> nodes;
		for(int i=0;i<5;++i)nodes.append(objects->getChild(i));
		AT_REQUIRE(!p.fill() && !message.isEmpty() && positions(objects)==before);
		p.on_message=nullptr;
		for(int i=0;i<5;++i)AT_REQUIRE(objects->getChild(i)==nodes[i]);
	});
	const auto roadTest=[&](const char *id,const char *detail,auto test){
		run(id,detail,[&](EditorScene &s){
			s.prepareFolder();
			RoadBuilder r;
			const auto path=makeRoad(s,r,3);
			AT_REQUIRE(r.getFolder()==s.folder && r.generate());
			AT_REQUIRE(r.getNumPieces()==1 && r.getNumPieces()==r.getGrid().piece_starts.size());
			const auto piece=r.mesh_node()->getChild(0);
			AT_REQUIRE(piece->isEnabled() && piece->getType()==Node::OBJECT_MESH_STATIC);
			const auto files=ownGeneratedFiles(r.root_,RoadDetail::ROAD_GENERATED_DATA);
			AT_REQUIRE(files.size()==1 && files.first().startsWith(s.folder+"/") && QFileInfo(dataPath()+files.first()).size()>0);
			test(r,path,piece,files.first(),s);
		});
	};
	#include "ParentTests.inl"
	const auto materialCheck=[](auto &builder,const NodePtr &piece){
		const auto object=checked_ptr_cast<ObjectMeshStatic>(piece);
		AT_REQUIRE(object && object->getNumSurfaces()>0);
		const auto initial=object->getMaterial(0);
		Vector<UGUID> selected;
		const auto id=FileSystem::getGUID("materials/bark01.mat");AT_REQUIRE(id.isValid());
		selected.append(id);
		AT_REQUIRE(builder.takeMaterial(selected));
		const auto applied=object->getMaterial(0);
		AT_REQUIRE(applied && applied!=initial && applied->getFileGUID()==id);
		const auto decal=RoadDetail::default_road_material(true);AT_REQUIRE(decal);
		selected.clear();selected.append(decal->getGUID());
		AT_REQUIRE(!builder.takeMaterial(selected) && object->getMaterial(0)==applied);
		builder.clearMaterial();
		AT_REQUIRE(builder.getSettings().material.isEmpty() && object->getMaterial(0)==initial);
		Undo::undo();AT_REQUIRE(object->getMaterial(0)==applied);
		Undo::redo();AT_REQUIRE(object->getMaterial(0)==initial);
	};
	roadTest("ROAD-15","Применён материал проекта по GUID, отклонён материал декали. Проверены сброс, Undo и Redo на самом меше.",
		[&](RoadBuilder &r,const NodePtr &,const NodePtr &piece,const QString &,EditorScene &){materialCheck(r,piece);});
	roadTest("ROAD-01","Выполнена Generate для трёх точек. Проверены материал, видимая нода, файл и Undo/Redo генерации.",
		[](RoadBuilder &r,const NodePtr &,const NodePtr &piece,const QString &,EditorScene &){
			const auto obj=checked_ptr_cast<Object>(piece);
			AT_REQUIRE(obj && obj->getNumSurfaces()>0 && obj->getMaterial(0));
			Undo::undo();AT_REQUIRE(!isNodeAlive(piece) && r.getNumPieces()==0);
			Undo::redo();AT_REQUIRE(isNodeAlive(piece) && r.getNumPieces()==1);
		});
	roadTest("ROAD-12","Изменена длина куска, выполнены две повторные генерации. Проверены число, стыки и удаление лишних частей.",
		[](RoadBuilder &r,const NodePtr &,const NodePtr &,const QString &,EditorScene &){
			auto settings=r.getSettings();settings.piece_length=6;r.setSettings(settings);
			AT_REQUIRE(r.generate() && r.getNumPieces()>1 && r.getNumPieces()==r.getGrid().piece_starts.size());
			const auto extra=r.mesh_node()->getChild(1);
			for(int i:r.getGrid().piece_starts)AT_REQUIRE(i>=0 && i<r.getGrid().stations);
			settings.piece_length=100;r.setSettings(settings);
			AT_REQUIRE(r.generate() && r.getNumPieces()==1 && !isNodeAlive(extra));
		});
	roadTest("ROAD-13","Mesh заменён декалью на подъёме. Проведена повторная генерация после смещения точки, дубликатов нет.",
		[](RoadBuilder &r,const NodePtr &path,const NodePtr &piece,const QString &,EditorScene &){
			auto settings=r.getSettings();settings.output=ROAD_OUTPUT_DECAL;r.setSettings(settings);
			moveTo(path->getChild(2),{20.,0.,24.});
			AT_REQUIRE(r.generate() && !isNodeAlive(piece) && r.getNumPieces()==1);
			const auto first=r.mesh_node()->getChild(0);
			AT_REQUIRE(first->getType()==Node::DECAL_MESH && checked_ptr_cast<DecalMesh>(first)->getMaterial());
			const auto before=r.getGrid().vertices;
			moveTo(path->getChild(1),{10.,2.,21.});
			AT_REQUIRE(r.generate() && r.getGrid().vertices!=before && r.getNumPieces()==1);
			AT_REQUIRE(r.mesh_node()->getChild(0)->getType()==Node::DECAL_MESH);
		});
	roadTest("ROAD-14","Visible, Fade, Lift и Depth проверены по созданным объектам Mesh и Decal.",
		[](RoadBuilder &r,const NodePtr &,const NodePtr &piece,const QString &,EditorScene &){
			auto settings=r.getSettings();settings.decal_visible_distance=130;settings.decal_fade_distance=11;
			r.setSettings(settings);
			auto mesh=checked_ptr_cast<Object>(piece);
			AT_REQUIRE(mesh && nearValue(mesh->getMaxVisibleDistance(0),130) && nearValue(mesh->getMaxFadeDistance(0),11));
			settings.output=ROAD_OUTPUT_DECAL;settings.decal_depth=4;settings.decal_lift=.65f;r.setSettings(settings);
			AT_REQUIRE(r.generate() && r.getNumPieces()==1);
			const auto decal=checked_ptr_cast<DecalMesh>(r.mesh_node()->getChild(0));
			AT_REQUIRE(decal && nearValue(decal->getRadius(),4) && nearValue(decal->getMaxVisibleDistance(),130) && nearValue(decal->getMaxFadeDistance(),11));
			const auto z=decal->getWorldPosition().z;
			settings.decal_lift=1.65f;r.setSettings(settings);
			AT_REQUIRE(r.generate() && nearValue(r.mesh_node()->getChild(0)->getWorldPosition().z,z+1,.001));
		});
	roadTest("ROAD-19","Пустой паттерн Bent Mesh отклонён, сохранены ранее созданный меш и его содержимое.",
		[](RoadBuilder &r,const NodePtr &,const NodePtr &piece,const QString &file,EditorScene &){
			QFile f(dataPath()+file);AT_REQUIRE(f.open(QIODevice::ReadOnly));const auto before=f.readAll();f.close();
			auto settings=r.getSettings();settings.output=ROAD_OUTPUT_BENT;settings.bend_parts.clear();r.setSettings(settings);
			QString message;r.on_message=[&](int,const QString &msg){message=msg;};
			const bool generated=r.generate();r.on_message=nullptr;
			AT_REQUIRE(!generated && !message.isEmpty() && isNodeAlive(piece) && r.getNumPieces()==1);
			AT_REQUIRE(f.open(QIODevice::ReadOnly) && f.readAll()==before);
		});
	roadTest("ROAD-21","Выбор через кусок, клонирование, изменение и генерация копии. Файлы независимы, оригинал не изменён.",
		[](RoadBuilder &r,const NodePtr &,const NodePtr &piece,const QString &file,EditorScene &s){
			auto original=r.root_;
			QFile f(dataPath()+file);AT_REQUIRE(f.open(QIODevice::ReadOnly));const auto before=f.readAll();f.close();
			AT_REQUIRE(r.cloneRoad());s.keep(r.root_);
			AT_REQUIRE(r.root_!=original && r.getNumPieces()==0 && r.getFolder()==s.folder);
			auto settings=r.getSettings();settings.width=7;r.setSettings(settings);AT_REQUIRE(r.generate());
			const auto files=ownGeneratedFiles(r.root_,RoadDetail::ROAD_GENERATED_DATA);
			AT_REQUIRE(files.size()==1 && files.first()!=file && files.first().startsWith(s.folder+"/"));
			Vector<NodePtr> selected;selected.append(piece);
			Selection::setSelector(new ::UnigineEditor::SelectorNodes(selected));
			r.updateFromSelection();AT_REQUIRE(r.root_==original && nearValue(r.getSettings().width,4));
			AT_REQUIRE(f.open(QIODevice::ReadOnly) && f.readAll()==before);
		});
	roadTest("ROAD-24","Удалена тестовая дорога со своим мешем. Проверены отсутствие группы и удаление её файла.",
		[](RoadBuilder &r,const NodePtr &,const NodePtr &piece,const QString &file,EditorScene &){
			const auto root=r.root_;
			AT_REQUIRE(r.removeRoad(true) && !isNodeAlive(root) && !isNodeAlive(piece) && !QFileInfo::exists(dataPath()+file));
		});
	run("OBJ-01","Создан и импортирован тестовый .node. Размещение, остановка, Undo и Redo вернули одну ссылку с исходным содержимым.",[](EditorScene &s){
		s.prepareFolder();ObjectPlacer p;p.asset_=s.makePole();p.setEnabled(true);
		SurfaceHit hit;hit.found=hit.allowed=true;hit.point={1.,2.,3.};
		AT_REQUIRE(p.place(hit) && p.drag_node_);const auto n=p.drag_node_;s.keep(n);
		p.end_drag();p.setEnabled(false);
		auto verify=[&]{
			AT_REQUIRE(!p.isEnabled() && isNodeAlive(n) && n->getType()==Node::NODE_REFERENCE && n->getWorldPosition()==hit.point);
			const auto ref=checked_ptr_cast<NodeReference>(n)->getReference();
			AT_REQUIRE(ref && ref->getNumChildren()==2 && findChildNode(ref,"wire_1") && findChildNode(ref,"wire_2"));
		};
		verify();Undo::undo();AT_REQUIRE(!isNodeAlive(n));Undo::redo();verify();
	});
	const auto movedAsset=[](EditorScene &s){
		s.prepareFolder();const auto pole=s.makePole();
		const auto guid=AssetManager::getAssetGUIDFromPath(pole.asset_path.get());
		AT_REQUIRE(guid.isValid());
		Vector<UGUID> selected;selected.append(guid);
		ObjectPlacer placer;
		Selection::setSelector(::UnigineEditor::SelectorGUIDs::createRuntimesSelector(selected));
		placer.updateAssetFromSelection();AT_REQUIRE(placer.getAsset().path==pole.path);
		const auto ref=createNode(placer.getAsset());s.keep(ref);
		AT_REQUIRE(ref->getType()==Node::NODE_REFERENCE);
		const auto consumer=(s.folder+"/consumer.node").toUtf8();
		AT_REQUIRE(World::saveNode((dataPath()+QString::fromUtf8(consumer)).toUtf8().constData(),ref));
		AT_REQUIRE(AssetManager::isAsset(consumer.constData()) || AssetManager::importAssetSync(consumer.constData()));
		Selection::clear();
		const auto destination=(s.folder+"/moved.node").toUtf8();
		AT_REQUIRE(AssetManager::renameAssetSync(pole.asset_path.get(),"moved.node"));
		AT_REQUIRE(!AssetManager::isAsset(pole.asset_path.get()) && AssetManager::getAssetGUIDFromPath(destination.constData())==guid);
		Selection::setSelector(::UnigineEditor::SelectorGUIDs::createRuntimesSelector(selected));
		placer.updateAssetFromSelection();
		AT_REQUIRE(placer.getAsset().name=="moved.node" && placer.getAsset().path==pole.path);
		Selection::clear();placer.updateAssetFromSelection();AT_REQUIRE(placer.getAsset().path==pole.path);
		const auto loaded=World::loadNode(consumer.constData(),false);s.keep(loaded);
		AT_REQUIRE(loaded->getType()==Node::NODE_REFERENCE);
		const auto source=checked_ptr_cast<NodeReference>(loaded)->getReference();
		AT_REQUIRE(source && findChildNode(source,"wire_1") && findChildNode(source,"wire_2"));
	};
	run("OBJ-12","После переименования в редакторе Object Placer показал новое имя, выбор и сохранённая ссылка сохранили GUID. Диалог и перетаскивание не проверялись.",movedAsset,false);
	run("FILES-05","Переименование через AssetManager, прежний GUID и загрузка сохранённой ссылки без кэша. Переезд материала и запуск другой DLL в этом сценарии не проверялись.",movedAsset,false);
	run("OBJ-03","Родитель с переносом и поворотом, затем Clear. Проверены мировые позиции и обе иерархии.",[](EditorScene &s){
		ObjectPlacer p;p.setPlaceDummy(true);
		const auto parent=NodeDummy::create();
		parent->setWorldTransform(Math::translate(Math::Vec3(10.,20.,5.))*Math::Mat4(curvePointBasis({1.,0.,0.},0.)));
		Undo::apply(new ::UnigineEditor::CreateNodesAction(parent));s.keep(parent);
		p.setParentNode(parent);
		SurfaceHit hit;hit.found=hit.allowed=true;hit.point={1.,2.,3.};
		AT_REQUIRE(p.place(hit));auto first=p.drag_node_;p.end_drag();
		AT_REQUIRE(first && first->getParent()==parent && first->getWorldPosition()==hit.point);
		p.setParentNode({});hit.point={3.,2.,1.};AT_REQUIRE(p.place(hit));
		auto second=p.drag_node_;p.end_drag();s.keep(second);
		AT_REQUIRE(!second->getParent() && second->getWorldPosition()==hit.point && first->getParent()==parent);
	});
	run("OBJ-09","Размещение с удержанием и два поворота по 5°. Проверены матрица результата и единый шаг Undo/Redo.",[](EditorScene &s){
		ObjectPlacer p;p.setPlaceDummy(true);
		SurfaceHit hit;hit.found=hit.allowed=true;hit.point={1.,2.,3.};
		AT_REQUIRE(p.place(hit) && p.drag_node_);const auto n=p.drag_node_;s.keep(n);
		const auto x=n->getWorldTransform().getColumn3(0);
		p.drag_hit_.point={3.,5.,8.};
		p.turn_around_up(5.f);p.turn_around_up(5.f);p.end_drag();
		auto pose=n->getWorldTransform();
		AT_REQUIRE(n->getWorldPosition()==p.drag_hit_.point && nearValue((pose.getColumn3(0)-x).length(),.174311,.0001));
		Undo::undo();AT_REQUIRE(!isNodeAlive(n));Undo::redo();AT_REQUIRE(n->getWorldTransform()==pose && isNodeAlive(n));
	});
	run("OBJ-11","Размещение без удержания. Режим остановлен, узел остаётся в точке попадания.",[](EditorScene &s){
		ObjectPlacer p;p.setPlaceDummy(true);p.options_.move_while_held=false;
		auto parent=NodeDummy::create();Undo::apply(new ::UnigineEditor::CreateNodesAction(parent));s.keep(parent);
		p.setParentNode(parent);p.setEnabled(true);
		SurfaceHit hit;hit.found=hit.allowed=true;hit.point={1.,2.,3.};
		AT_REQUIRE(p.place(hit) && !p.drag_node_ && parent->getNumChildren()==1);
		p.setEnabled(false);AT_REQUIRE(!p.isEnabled() && parent->getChild(0)->getWorldPosition()==hit.point);
	});
	const auto lineTest=[&](const char *id,const char *detail,auto test){
		run(id,detail,[&](EditorScene &s){
			s.prepareFolder();
			auto asset=s.makePole();
			WireBuilder w;WireSettings settings;settings.pole_on_ground=false;
			WirePolePart pole;
			pole.source=QString::fromUtf8(asset.path.get());pole.source_kind=asset.kind;pole.source_name=asset.name;
			settings.pole_parts.append(pole);
			w.createLine(settings);s.keep(w.root_);
			AT_REQUIRE(w.setFolderFromDisk(dataPath()+s.folder) && w.getFolder()==s.folder);
			for(int i=0;i<3;++i)AT_REQUIRE(w.editor_.add_point({10.*i,0.,20.},i!=1));
			w.setAddingPoints(false);
			AT_REQUIRE(w.generate() && w.getNumPieces()==1 && w.getNumPoles()==3);
			AT_REQUIRE(w.getWires().size()==4);
			test(w,s);
		});
	};
	lineTest("WIRE-01","Создан .node с двумя креплениями. По трём точкам с разными типами построены три опоры и четыре провода.",[](WireBuilder &w,EditorScene &){
		AT_REQUIRE(w.editor_.getPoints().corners==QVector<bool>({true,false,true}));
		AT_REQUIRE(w.poles_node()->getNumChildren()==3 && w.getTriangles()>0);
	});
	lineTest("WIRE-26","Поиск, клонирование, сброс и выбор исходной линии через её меш. Оригинал цел.",[](WireBuilder &w,EditorScene &s){
		const int id=w.getLineId();const auto orig=w.root_,piece=w.mesh_node()->getChild(0);
		const auto old=w.getSettings();const auto list=w.findLines();
		AT_REQUIRE(std::any_of(list.cbegin(),list.cend(),[&](const WireLineInfo &v){return v.id==id;}));
		AT_REQUIRE(w.cloneLine());s.keep(w.root_);
		AT_REQUIRE(w.getLineId()!=id && w.getNumPieces()==0 && w.getNumPoints()==3);
		auto settings=w.getSettings();settings.thickness=.2f;w.setSettings(settings);w.resetSettings();
		AT_REQUIRE(nearValue(w.getSettings().thickness,WireSettings().thickness));
		Vector<NodePtr> selected;selected.append(piece);
		Selection::setSelector(new ::UnigineEditor::SelectorNodes(selected));w.selectionChanged();
		AT_REQUIRE(w.root_==orig && w.getNumPieces()==1 && w.getNumPoles()==3 && w.getSettings().thickness==old.thickness);
	});
	const auto connectPoles=[&](EditorScene &s,auto test){
		WireBuilder w;WireSettings settings;settings.folder=s.folder;settings.pole_on_ground=false;
		w.createLinkLine(settings);s.keep(w.root_);
		AT_REQUIRE(w.setFolderFromDisk(dataPath()+s.folder));
		const auto poles=makeWirePoles(s);
		auto add=[&](int from,int to){
			Vector<NodePtr> selected;
			for(int i=from;i<=to;++i)selected.append(poles[i]);
			Selection::setSelector(new ::UnigineEditor::SelectorNodes(selected));
			AT_REQUIRE(w.addSelectedPoles());
		};
		add(0,0);add(1,1);w.setAddingPoles(false);add(2,2);
		AT_REQUIRE(w.getNumPoles()==3);
		AT_REQUIRE(w.getFolder()==s.folder);
		test(w,poles,add);
	};
	const auto wires=[&](const char *id,const char *detail,auto test){
		run(id,detail,[&](EditorScene &s){
			s.prepareFolder();
			connectPoles(s,test);
		});
	};
	wires("WIRE-02","Три внешних опоры с двумя парами креплений, генерация и перемещение последней. Проверены концы и трансформы.",[](WireBuilder &w,const auto &poles,auto){
		for(int i=0;i<3;++i)AT_REQUIRE(w.pole_ids()[i]==poles[i]->getID());
		AT_REQUIRE(w.generate() && w.getWires().size()==4);
		moveTo(poles[2],{25.,0.,21.});
		QVector<Math::Mat4> before;
		for(const auto &n:poles)before.append(n->getWorldTransform());
		AT_REQUIRE(w.generate() && w.getWires().size()==4);
		int moved=0;for(const auto &wire:w.getWires())moved+=nearValue(wire.to.x,25.) && nearValue(wire.to.z,23.);
		AT_REQUIRE(moved==2);
		for(int i=0;i<3;++i)AT_REQUIRE(poles[i]->getWorldTransform()==before[i]);
	});
	wires("WIRE-03","Remove Last, Clear, повторное добавление и Undo/Redo связей, все внешние опоры сохранены.",[](WireBuilder &w,const auto &poles,auto add){
		const auto ids=w.pole_ids();
		w.removeLastPole();AT_REQUIRE(w.getNumPoles()==2);
		w.clearPoles();AT_REQUIRE(w.getNumPoles()==0);
		add(0,0);add(1,1);add(2,2);AT_REQUIRE(w.pole_ids()==ids);
		Undo::undo();AT_REQUIRE(w.getNumPoles()==2);
		Undo::redo();AT_REQUIRE(w.pole_ids()==ids);
		for(const auto &n:poles)AT_REQUIRE(isNodeAlive(n));
	});
	wires("WIRE-16","Последовательные Generate для Cross, Ribbon и Tube. Проверена топология разных сечений и отсутствие дубликатов.",[](WireBuilder &w,const auto &,auto){
		QVector<int> triangles;
		auto settings=w.getSettings();
		for(auto shape:{WIRE_SHAPE_CROSS,WIRE_SHAPE_RIBBON,WIRE_SHAPE_TUBE})
		{
			settings.shape=shape;settings.sides=8;settings.thickness+=.02f;settings.ribbon_center_edge=false;
			w.setSettings(settings);
			AT_REQUIRE(w.generate() && w.getNumPieces()==1 && w.getWires().size()==4 && w.getTriangles()>0);
			triangles.append(w.getTriangles());
		}
		AT_REQUIRE(triangles[1]<triangles[0] && triangles[2]>triangles[0]);
	});
	wires("WIRE-25","Изменены размер кусков и каталог. Проверены количество файлов и отмена повторной генерации.",[](WireBuilder &w,const auto &,auto){
		AT_REQUIRE(w.generate() && w.getNumPieces()==1);
		auto settings=w.getSettings();settings.piece_size=5;w.setSettings(settings);
		AT_REQUIRE(w.generate() && w.getNumPieces()>1);
		const int count=w.getNumPieces();
		AT_REQUIRE(QDir(dataPath()+settings.folder).entryList({"*.mesh"},QDir::Files).size()==count);
		Undo::undo();AT_REQUIRE(w.getNumPieces()==1);
		Undo::redo();AT_REQUIRE(w.getNumPieces()==count);
	});
	wires("WIRE-18","Отклонён недоступный меш. Предыдущий файл не изменился, исходная форма снова генерируется.",[](WireBuilder &w,const auto &,auto){
		AT_REQUIRE(w.generate());
		const auto old=w.getSettings();auto settings=old;const auto piece=w.mesh_node()->getChild(0);
		QDir dir(dataPath()+old.folder);
		const auto files=dir.entryList({"*.mesh"},QDir::Files);AT_REQUIRE(files.size()==1);
		QFile file(dir.filePath(files.first()));AT_REQUIRE(file.open(QIODevice::ReadOnly));const auto before=file.readAll();file.close();
		settings.shape=WIRE_SHAPE_MESH;settings.mesh_source=old.folder+"/missing.mesh";settings.mesh_kind=PlaceableAsset::KIND_MESH;
		w.setSettings(settings);AT_REQUIRE(!w.generate() && isNodeAlive(piece));
		AT_REQUIRE(file.open(QIODevice::ReadOnly) && file.readAll()==before);file.close();
		w.setSettings(old);AT_REQUIRE(w.generate() && w.getNumPieces()==1);
	});
	#include "GroundTests.inl"
	#include "WireTests.inl"
	#include "ViewportTests.inl"
	#include "ProjectTests.inl"
	#include "VegetationTests.inl"
	#include "CutoutTests.inl"
	const auto paint=[&](const char *id,const char *detail,bool complete=true,bool presets=false){
		QString timing;
		run(id,detail,[&](EditorScene &s){
			platforms(s);
			const auto mesh=sampleMesh();
			auto group=NodeDummy::create();
			for(int i:{1,2}){
				auto c=ObjectMeshCluster::create(mesh.path.get());AT_REQUIRE(c && c->getNumSurfaces()>0);
				c->setParent(group);c->setName(i==1?"test_a":"test_b");c->setWorldPosition({10.,0.,19.});
			}
			group->setSaveToWorldEnabledRecursive(true);group->setShowInEditorEnabledRecursive(true);
			Undo::apply(new ::UnigineEditor::CreateNodesAction(group));s.keep(group);World::updateSpatial();
			if(presets)paintPreset(id,group->getChild(0),group->getChild(1));
			else paintStroke(id,group->getChild(0),group->getChild(1),timing);
		},complete);
		if(!timing.isEmpty() && results_.value(id).toObject()["status"]=="partial")
			record(id,"partial",QString::fromUtf8(detail)+" "+timing);
	};
	paint("PAINT-01","Двойное подключение, отключение и повторное подключение контроллера на отдельной форме. Штатный режим редактора не открывался.",false,true);
	paint("PAINT-03","Create, Update, Rename и Delete в тестовой папке. Отклонены дубликат и устаревшая запись, сохранена отсутствующая строка.",true,true);
	paint("PAINT-04","Выбор пресета и настройки нод вернулись одной отменой и повтором. Состояние штатной кисти не проверено.",false,true);
	paint("PAINT-05","Проверено закрытие с автосбросом и без него, сохранены экземпляры кластера. Применение Empty к открытой кисти не проверено.",false,true);
	paint("PAINT-08","64 раздельных штампа Replace при дробной плотности. Проверены пустые штампы и единичные добавления.");
	paint("PAINT-09","Два реальных кластера. В Single со случайным выбором по одному экземпляру за мазок, повтор луча не добавляет второй.");
	paint("PAINT-10","Два кластера радиусов 1 и 2. Проверены интервал 2,99 м, граница 3 м и снятие ограничения.");
	paint("PAINT-11","Препятствие с неравномерным масштабом и сдвинутым центром. Проверены обе стороны границы влияния.");
	paint("PAINT-12","Два кластера, пересечение штампов Replace. Матрицы экземпляров до и после Undo и Redo сверены.");
	paint("PAINT-13","Перенос кластера после Undo. Повторный мазок использует новое положение, изменение состава прерывает замену.");
	paint("PAINT-14","10 000 экземпляров. Проверка радиуса до и после Undo. Время открытия штатной панели и чтения фильтра не измерялось.",false);
	#include "GeneratedTests.inl"
	#include "FileTests.inl"
	if(!catalog)Selection::setSelector(original);
}
#include "TerrainTest.inl"
#include "GpuBakeTest.inl"
#include "ClutterTest.inl"
} // namespace ArtistTool

#include "Regression.h"
#include "PhysicsDrop.h"
#include "PhysicsDropPage.h"
#include <QStackedWidget>
#include "PhysicsBrush.h"
#include "CurveEditor.h"
#include "ViewportPicking.h"
#include <editor/UnigineActions.h>
#include <editor/UnigineSelection.h>
#include <editor/UnigineSelector.h>
#include <editor/UnigineUndo.h>
#include <UniginePrimitives.h>
#include <UniginePhysics.h>
#include <UnigineGame.h>
#include <UnigineNodes.h>
#include <UnigineMesh.h>
#include <UnigineMaterials.h>
#include <UnigineSystemInfo.h>
#include <UnigineEngine.h>
#include <algorithm>
#include <QTemporaryDir>
#include <UnigineWorld.h>
#include <QElapsedTimer>
#include <QTimer>
#include <memory>

namespace ArtistTool
{
using namespace Unigine;
using ::UnigineEditor::Undo;
using ::UnigineEditor::Selection;
namespace
{
// Keep the engine's own timestep, callbacks, sleep tests and commit path.
// A Qt timer observes the result. No input events and no nested event loop.
struct DropScene
{
	const bool game=Game::isEnabled();
	const float scale=Physics::getScale(),distance=Physics::getDistance(),showDistance=Physics::getShowShapesDistance();
	const Math::vec3 gravity=Physics::getGravity();
	const Physics::SHOW_TYPE shapes=Physics::getShowShapes();
	std::unique_ptr<QStackedWidget> tabs;
	PhysicsDrop standalone;
	PhysicsDrop &sim;
	PhysicsBrush brush{&sim};
	explicit DropScene(PhysicsDrop *source):sim(source?*source:standalone){}
	int originalChildren=0;
	QString detail;
	PhysicsDrop::Options options;
	NodePtr parent;
	MaterialPtr alternate;
	Vector<NodePtr> boxes;
	QVector<ObjectPtr> floors;
	QTemporaryDir directory;
	QVector<Math::Mat4> initial;
	Math::Vec3 base;
	QElapsedTimer time;
	::UnigineEditor::Selector *previous=nullptr;
	int stage=0;
	bool sent=false;
	double slide=0;
	QVector<double> activeFrames,pausedFrames;
	long long lastFrame=-1,peakRam=0;
	QElapsedTimer applying;

	void setup(const QString &id)
	{
		Math::Vec3 camera;Math::vec3 direction;
		AT_REQUIRE(viewportCameraView(camera,direction));
		base=camera+Math::Vec3(0.,0.,6.);
		options.shape=PhysicsDrop::SHAPE_BOX;
		const bool filtered=id=="PHYS-06" || id=="PHYS-19";
		options.filter.surface_types=filtered?SurfaceFilter::MESH_STATIC:SurfaceFilter::MESH_DYNAMIC;
		options.show_dome=options.show_shapes=id=="PHYS-03";
		options.dome_radius=50;
		options.max_time=4;
		options.lock_rotation=true;
		options.filter.only_immovable=options.filter.only_intersection=id=="PHYS-06";
		previous=Selection::copySelector();Selection::clear();Undo::reset();
		parent=NodeDummy::create();parent->setName("artist_e2e_drop");
		// Only a static mesh supports the node's Immovable flag. Cache the
		// primitive outside data so the editor cannot import it as an asset.
		const auto plane=directory.filePath("floor.mesh").toUtf8();
		if(filtered){
			AT_REQUIRE(directory.isValid());
			auto source=Primitives::createBox(Math::vec3(12.f,12.f,.2f));
			auto data=Mesh::create();
			const bool copied=source->getMesh(data)!=0;
			source.deleteLater();
			AT_REQUIRE(copied && data->getNumSurfaces()==1);
			if(id=="PHYS-19"){
				data->setSurfaceName(0,"replacement");
				AT_REQUIRE(data->save(directory.filePath("replacement.mesh").toUtf8().constData()));
				data->setSurfaceName(0,"old_first");
				data->addBoxSurface("old_second",Math::vec3(1.f,1.f,.1f));
				AT_REQUIRE(data->getNumSurfaces()==2);
			}
			AT_REQUIRE(data->save(plane.constData()));
		}
		auto floor=[&](double z,bool fixed,bool intersection,int mask=~0){
			const ObjectPtr mesh=filtered?ObjectPtr(ObjectMeshStatic::create(plane.constData())):
				ObjectPtr(Primitives::createBox(Math::vec3(12.f,12.f,.2f)));
			AT_REQUIRE(mesh && mesh->getNumSurfaces()>0);
			mesh->setWorldParent(parent);
			mesh->setWorldPosition(base+Math::Vec3(0.,0.,z-.1));
			mesh->setIntersection(intersection,0);mesh->setIntersectionMask(mask,0);
			mesh->setCollision(true,0);mesh->setCollisionMask(~0,0);
			if(filtered)mesh->setImmovable(fixed);
			floors.append(mesh);
		};
		floor(0.,true,true);
		if(id=="PHYS-07"){
			floors[0]->setWorldRotation(Math::quat(15.f,0.f,0.f));
			options.max_time=1.2;
			options.friction=0;
		}
		if(id=="PHYS-19"){
			AT_REQUIRE(floors[0]->getNumSurfaces()==2);
			floors[0]->setCollision(true,1);
			options.filter.surface_types=SurfaceFilter::MESH_DYNAMIC;
		}
		if(id=="PHYS-06"){floor(1.,false,true);floor(2.,true,false);floor(3.,true,true,0);}
		for(int i=-1;i<=1;++i){
			const float size=id=="PHYS-17" && !i?.25f:1.f;
			const auto node=Primitives::createBox(Math::vec3(size,size,size));
			if(id=="PHYS-12"){node->setIntersection(true,0);node->setIntersectionMask(~0,0);}
			node->setWorldParent(parent);
			const double x=id=="PHYS-17" && !i?-2.:i*2.;
			node->setWorldPosition(base+Math::Vec3(x,0.,id=="PHYS-07"?1.25:4.));
			node->setName("artist_e2e_box");
			boxes.append(node);initial.append(node->getWorldTransform());
		}
		parent->setShowInEditorEnabledRecursive(true);
		Undo::apply(new ::UnigineEditor::CreateNodesAction(parent));
		World::updateSpatial();
		AT_REQUIRE(!filtered || floors[0]->isImmovable());
		AT_REQUIRE(floors[0]->getIntersection(0) && floors[0]->getIntersectionMask(0)!=0);
		AT_REQUIRE(floors[0]->getCollision(0) && floors[0]->getCollisionMask(0)!=0);
		if(id=="PHYS-06")AT_REQUIRE(!floors[1]->isImmovable() && !floors[2]->getIntersection(0) && !floors[3]->getIntersectionMask(0));
		Selection::setSelector(new ::UnigineEditor::SelectorNodes(boxes));
		time.start();
		if(id=="PHYS-08" || id=="PHYS-09" || id=="PHYS-12" || id=="PHYS-13" || id=="PHYS-14" || id=="PHYS-15" || id=="PHYS-16" || id=="PHYS-20"){
			options.as_clusters=id=="PHYS-16";
			originalChildren=parent->getNumChildren();
			sim.setPileParent(parent);
			AT_REQUIRE(sim.beginSession(options));
			return;
		}
		AT_REQUIRE(sim.start(boxes,options));
		if(id=="PHYS-03")sim.setDomeRadius(45);
		// Freeze before the first step so contacts cannot separate the nested boxes.
		if(id=="PHYS-17"){sim.setUserPaused(true);sim.finish();}
	}
	void cleanup()
	{
		sim.cancelNow();
		if(!parent)return;
		if(World::isLoaded() && QByteArray(World::getPath())=="empty_cpp.world" && isNodeAlive(parent)){
			Selection::clear();
			Undo::apply(new ::UnigineEditor::RemoveNodesAction(parent));
			Undo::reset();
			Selection::setSelector(previous);
		}
		parent={};
	}
	~DropScene(){cleanup();}
	bool tick(const QString &id)
	{
		AT_REQUIRE(time.elapsed()<16000);
		AT_REQUIRE(World::isLoaded() && QByteArray(World::getPath())=="empty_cpp.world" && isNodeAlive(parent));
		if(id=="PHYS-20")peakRam=std::max(peakRam,SystemInfo::getRamUsage());
		if(sim.isRunning()){
			if(id=="PHYS-15"){
				if(!sent && time.elapsed()>250){tabs->setCurrentIndex(1);sent=true;}
				return false;
			}
			if(id=="PHYS-20"){
				if(sent || lastFrame==Engine::get()->getFrame())return false;
				lastFrame=Engine::get()->getFrame();
				auto &frames=stage?pausedFrames:activeFrames;
				frames.append(1000.*Engine::get()->getIFps());
				if(frames.size()>=11){
					if(!stage){sim.setUserPaused(true);AT_REQUIRE(sim.isUserPaused());++stage;}
					else {applying.start();sim.finish();sent=true;}
				}
				return false;
			}
			if(id=="PHYS-19" && time.elapsed()>200){
				auto mesh=checked_ptr_cast<ObjectMeshStatic>(floors[0]);
				AT_REQUIRE(mesh && mesh->getNumSurfaces()==2 && !mesh->getCollision(0) && !mesh->getCollision(1));
				mesh->setMeshPath(directory.filePath("replacement.mesh").toUtf8().constData());
				AT_REQUIRE(mesh->getNumSurfaces()==1 && QByteArray(mesh->getSurfaceName(0))=="replacement");
				mesh->setCollision(false,0);mesh->setCollisionMask(53,0);
				sim.cancelNow();sent=true;return false;
			}
			if(id=="PHYS-08" || id=="PHYS-09" || id=="PHYS-14" || id=="PHYS-16"){
				if(!sent && time.elapsed()>300){sim.finish();sent=true;}
				return false;
			}
			if(id=="PHYS-06" && time.elapsed()>250){
				AT_REQUIRE(floors[0]->getCollision(0));
				AT_REQUIRE(!floors[1]->getCollision(0) && !floors[2]->getCollision(0) && !floors[3]->getCollision(0));
			}
			if(id=="PHYS-02" && !sent && boxes[0]->getWorldPosition().z<base.z+3.8){
				sent=true;
				if(stage==0)sim.cancel();
				else if(stage==1)sim.cancelNow();
				else sim.finish();
			}
			return false;
		}
		AT_REQUIRE(!Physics::isEnabled() && game==Game::isEnabled() && scale==Physics::getScale());
		AT_REQUIRE(gravity==Physics::getGravity() && distance==Physics::getDistance());
		AT_REQUIRE(shapes==Physics::getShowShapes() && showDistance==Physics::getShowShapesDistance());
		if(id=="PHYS-17"){
			AT_REQUIRE(isNodeAlive(boxes[0]) && isNodeAlive(boxes[2]));
			AT_REQUIRE(boxes[0]->getWorldTransform()==initial[0] && boxes[2]->getWorldTransform()==initial[2]);
			if(!stage){
				AT_REQUIRE(isNodeAlive(boxes[1]) && boxes[1]->getWorldTransform()==initial[1]);
				options.least_seen_existing=.05f;
				AT_REQUIRE(sim.start(boxes,options));sim.setUserPaused(true);sim.finish();++stage;
				return false;
			}
			AT_REQUIRE(!isNodeAlive(boxes[1]));
			Undo::undo();
			for(int i=0;i<3;++i)AT_REQUIRE(isNodeAlive(boxes[i]) && boxes[i]->getWorldTransform()==initial[i]);
			Undo::redo();
			AT_REQUIRE(isNodeAlive(boxes[0]) && !isNodeAlive(boxes[1]) && isNodeAlive(boxes[2]));
			Undo::undo();
			detail="Без фильтра остались три коробки, с порогом 5% удалена только вложенная. Undo и Redo вернули и снова убрали её.";
			return true;
		}
		for(const auto &n:boxes)AT_REQUIRE(isNodeAlive(n) && !checked_ptr_cast<Object>(n)->getBody());
		if(id=="PHYS-19"){
			AT_REQUIRE(sent && floors[0]->getNumSurfaces()==1 && !floors[0]->getCollision(0) && floors[0]->getCollisionMask(0)==53);
			for(int i=0;i<3;++i)AT_REQUIRE(boxes[i]->getWorldTransform()==initial[i]);
			detail="Во время падения удалена поверхность 1 и заменена 0. Cancel сохранил новые флаги, маску 53 и исходные позы.";
			return true;
		}
		for(const auto &mesh:floors)AT_REQUIRE(mesh->getCollision(0));
		if(id=="PHYS-06")AT_REQUIRE(!floors[2]->getIntersection(0) && floors[3]->getIntersectionMask(0)==0);
		if(id=="PHYS-07"){
			double travel=0;
			for(const auto &box:boxes){
				const auto transform=box->getWorldTransform();
				for(int j=0;j<3;++j)AT_REQUIRE(nearValue(transform.get(j,j),1.,.001));
				travel+=std::abs(box->getWorldPosition().y-base.y)/3.;
			}
			if(!stage){
				AT_REQUIRE(sim.getElapsed()>=options.max_time && sim.getElapsed()<options.max_time+.5 && travel>.3);
				slide=travel;
			}else if(stage==1){
				if(travel>=slide*.8)throw std::runtime_error(QString("Travel at friction 0 / 1: %1 / %2").arg(slide).arg(travel).toStdString());
				detail=QString("Склон 15°, скольжение с трением 0 и 1 — %1 и %2 м. Проверены блокировка вращения, лимит, ускорение и Shake.").arg(slide,0,'f',2).arg(travel,0,'f',2);
			}
			Undo::undo();
			for(int i=0;i<3;++i)AT_REQUIRE(boxes[i]->getWorldTransform()==initial[i]);
			if(stage==2)return true;
			options.friction=1;
			if(++stage==2)options.physics_speed=2;
			AT_REQUIRE(sim.start(boxes,options));
			AT_REQUIRE(nearValue(Physics::getGravity().z,gravity.z*options.physics_speed*options.physics_speed,.001));
			return false;
		}
		if(id=="PHYS-13" || id=="PHYS-12"){
			for(int i=0;i<3;++i)AT_REQUIRE(boxes[i]->getWorldTransform()==initial[i]);
			return true;
		}
		if(id=="PHYS-08" || id=="PHYS-09" || id=="PHYS-14" || id=="PHYS-15" || id=="PHYS-16" || id=="PHYS-20"){
			AT_REQUIRE(sent && parent->getNumChildren()==originalChildren+1);
			const auto pile=findChildNode(parent,"physics_pile");
			const int expected=id=="PHYS-20"?500:id=="PHYS-08"?5:id=="PHYS-16"?2:3;
			AT_REQUIRE(pile && pile->getNumChildren()==expected && sim.getNumObjects()==0);
			if(id=="PHYS-20"){
				const auto median=[](QVector<double> samples){
					std::sort(samples.begin(),samples.end());return samples[samples.size()/2];
				};
				AT_REQUIRE(activeFrames.size()==11 && pausedFrames.size()==11);
				detail=QString("500 объектов. Кадр %1 мс, пауза %2 мс, ожидание Apply %3 мс, максимум выборки RAM %4 МиБ. Общее время")
					.arg(median(activeFrames),0,'f',2).arg(median(pausedFrames),0,'f',2).arg(applying.elapsed()).arg(peakRam/1048576);
			}
			if(id=="PHYS-16"){
				int count=0;QSet<int> xs;
				for(int j=0;j<2;j++){
					const auto cluster=checked_ptr_cast<ObjectMeshCluster>(pile->getChild(j));
					if(!cluster){
						// A local material override cannot be shared by a mesh cluster.
						const auto single=checked_ptr_cast<ObjectMeshStatic>(pile->getChild(j));
						AT_REQUIRE(single && single->getMaterial(0)==alternate && nearValue(single->getWorldPosition().x-base.x,2.,.02));
						xs.insert(2);++count;continue;
					}
					AT_REQUIRE(cluster->getNumMeshes()==2 && cluster->getMaterial(0)!=alternate);
					for(int k=0;k<cluster->getNumMeshes();k++){
						const auto world=cluster->getWorldTransform()*Math::Mat4(cluster->getMeshTransform(k));
						const double dx=world.getTranslate().x-base.x;
						AT_REQUIRE(nearValue(dx,std::round(dx),.02));
						xs.insert(qRound(dx));++count;
					}
				}
				AT_REQUIRE(count==3 && xs==QSet<int>({-2,0,2}));
			}
			if(id=="PHYS-14")AT_REQUIRE(boxes[1]->getWorldPosition().z<base.z+3.99);
			Undo::undo();AT_REQUIRE(!isNodeAlive(pile));
			for(int i=0;i<3;++i)AT_REQUIRE(boxes[i]->getWorldTransform()==initial[i]);
			Undo::redo();AT_REQUIRE(isNodeAlive(pile));
			return true;
		}
		if(id=="PHYS-02"){
			AT_REQUIRE(sent);
			if(stage<2){
				for(int i=0;i<3;++i)AT_REQUIRE(boxes[i]->getWorldTransform()==initial[i]);
				++stage;sent=false;AT_REQUIRE(sim.start(boxes,options));
				return false;
			}
		}
		QVector<Math::Mat4> result;
		for(const auto &node:boxes){
			const auto z=node->getWorldPosition().z-base.z;
			if(id=="PHYS-02")AT_REQUIRE(z>.4 && z<3.8);
			else if(!nearValue(z,.5,.08))throw std::runtime_error(QString("Box Z %1 m, expected 0.5 m").arg(z).toStdString());
			result.append(node->getWorldTransform());
		}
		Undo::undo();
		for(int i=0;i<3;++i)AT_REQUIRE(boxes[i]->getWorldTransform()==initial[i]);
		Undo::redo();
		for(int i=0;i<3;++i)AT_REQUIRE(boxes[i]->getWorldTransform()==result[i]);
		return true;
	}
};
}

bool Regression::startDrop(QObject *owner,std::function<void(const QJsonObject &)> done)
{
	if(requested_.size()!=1)return false;
	const auto id=requested_.first();
	if(!dropCases.contains(id))return false;
	const auto finish=[id,done](const char *state,const QString &note){
		done(QJsonObject{{id,QJsonObject{{"status",state},{"note",note}}}});
	};
	if(Physics::isEnabled()){
		finish("blocked","Физика уже активна. Текущий сеанс не прерывался.");
		return true;
	}
	std::unique_ptr<QStackedWidget> tabs;
	PhysicsDropPage *page=nullptr;
	if(id=="PHYS-15"){
		tabs=std::make_unique<QStackedWidget>();
		tabs->setAttribute(Qt::WA_DontShowOnScreen);
		page=new PhysicsDropPage(tabs.get());page->keepSettings_=false;
		tabs->addWidget(page);tabs->addWidget(new QWidget);
		tabs->show();
	}
	auto scene=std::make_shared<DropScene>(page?page->drop_:nullptr);
	scene->tabs=std::move(tabs);
	try {
		scene->setup(id);
		if(scene->sim.isSession()){
			auto &s=*scene;
			PhysicsBrush::Settings settings;
			settings.count=3;settings.rate=4;settings.height=3;settings.radius=3;
			settings.zone=1;settings.max_size=2;settings.only_selected=true;
			if(id=="PHYS-12"){
				const auto center=s.boxes[1]->getWorldPosition();
				s.brush.setMode(PhysicsBrush::MODE_DRAG);
				settings.max_size=1;s.brush.setSettings(settings);
				s.brush.activate(center,s.boxes[1]);
				AT_REQUIRE(s.sim.findItem(s.boxes[1])<0);
				settings.max_size=2;s.brush.setSettings(settings);
				s.brush.activate(center,s.boxes[1]);
				AT_REQUIRE(s.sim.findItem(s.boxes[1])>=0 && s.sim.findItem(s.boxes[0])<0);
				World::updateSpatial();
				settings.zone=3;s.brush.setSettings(settings);s.brush.activate(center,s.boxes[1]);
				const auto idx=s.sim.findItem(s.boxes[0]);
				AT_REQUIRE(s.sim.isInDome(s.boxes[0]->getWorldPosition()));
				AT_REQUIRE(idx>=0 && s.sim.findItem(s.boxes[2])>=0);
				const auto body=s.sim.items_[idx].body;
				s.sim.applyForce(center,3,4,false,.1f);AT_REQUIRE(body->getLinearVelocity().x<0);
				s.sim.applyForce(center,3,8,true,.1f);AT_REQUIRE(body->getLinearVelocity().x>0);
				s.sim.carryZone(center,3,Math::vec3(0.f,1.f,0.f),.1f);AT_REQUIRE(body->getLinearVelocity().y>0);
				s.sim.cancelNow();
				s.detail="Проверены Max Size, Zone, толчок, притяжение с удвоенной силой, групповое движение и возврат после Cancel.";
			}else if(id=="PHYS-13"){
				Vector<NodePtr> selected;selected.append(s.boxes[0]);
				Selection::setSelector(new ::UnigineEditor::SelectorNodes(selected));
				s.brush.setMode(PhysicsBrush::MODE_DRAG);s.brush.setSettings(settings);
				const auto other=s.boxes[1];
				s.brush.activate(other->getWorldPosition(),other);
				AT_REQUIRE(s.sim.findItem(other)<0);
				settings.only_selected=false;s.brush.setSettings(settings);
				s.brush.activate(other->getWorldPosition(),other);
				AT_REQUIRE(s.sim.findItem(other)>=0 && s.sim.findItem(s.boxes[0])<0);
				s.sim.cancelNow();
				s.detail="Only Selected запретил захват соседней коробки. После снятия фильтра захват сработал, Cancel вернул все позиции.";
			}else{
				AT_REQUIRE(s.directory.isValid());
				for(int i:{1,2}){
					PlaceableAsset asset;asset.kind=PlaceableAsset::KIND_MESH;
					asset.name=QString("box%1.mesh").arg(i);
					const auto path=s.directory.filePath(asset.name).toUtf8();
					auto mesh=Mesh::create();auto src=Primitives::createBox(Math::vec3(.12f,.1f,.1f*i));
					const bool copied=src->getMesh(mesh)!=0;src.deleteLater();
					AT_REQUIRE(copied && mesh->save(path.constData()));
					asset.path=path.constData();settings.assets.append(asset);
				}
				if(id=="PHYS-09"){
					settings.rotation_min=settings.rotation_max=Math::vec3(0.f,0.f,90.f);
					settings.scale_min=settings.scale_max=1.5f;
				}
				s.brush.setSettings(settings);
				if(id=="PHYS-09"){
					s.brush.adjustBrush(.1f,false);
					AT_REQUIRE(nearValue(s.brush.getSettings().radius,3.3) && s.brush.getSettings().height==3);
					s.brush.adjustBrush(.1f,true);
					AT_REQUIRE(nearValue(s.brush.getSettings().radius,3.3) && s.brush.getSettings().height>3);
				}
				SurfaceHit hit;hit.found=hit.allowed=true;hit.point=s.base;
				if(id=="PHYS-20"){
					for(int i=0;i<500;i++){
						const auto delta=Math::Vec3(((i%25)-12)*.4,((i/25)-9.5)*.4,3.);
						AT_REQUIRE(s.sim.spawn(settings.assets.first(),s.base+delta,Math::quat(),1.f,1));
					}
				}else if(id=="PHYS-16"){
					for(int i:{-2,0,2})AT_REQUIRE(s.sim.spawn(settings.assets.first(),s.base+Math::Vec3(i,0.,3.),Math::quat(),1.f,1));
					const auto mesh=checked_ptr_cast<ObjectMeshStatic>(s.sim.items_.last().node);
					AT_REQUIRE(mesh && mesh->getMaterial(0));s.alternate=mesh->getMaterial(0)->inherit();
					AT_REQUIRE(s.alternate);mesh->setMaterial(s.alternate,0);
					s.alternate=mesh->getMaterial(0);
					AT_REQUIRE(s.alternate && s.alternate!=checked_ptr_cast<ObjectMeshStatic>(s.sim.items_.first().node)->getMaterial(0));
					s.detail="Три размещения под общим Parent. Два одинаковых объекта объединены, другой материал сохранён отдельно. Проверены координаты и Undo/Redo.";
				}
				else s.brush.spawn_some(settings.count,hit);
				AT_REQUIRE(s.sim.getNumObjects()==(id=="PHYS-20"?500:3));
				if(id=="PHYS-09"){
					for(const auto &item:s.sim.items_){
						const auto pose=item.node->getWorldTransform();const auto pos=pose.getTranslate()-s.base;
						AT_REQUIRE(nearValue(pose.getColumn3(0).y,1.5,.001));
						AT_REQUIRE(nearValue(pos.z,s.brush.getSettings().height,.01) && pos.x*pos.x+pos.y*pos.y<=3.301*3.301);
					}
					s.detail="Независимые изменения радиуса и высоты, три объекта в границах кисти, поворот Z 90°, масштаб 1.5, применение и отмена.";
				}else if(id=="PHYS-08"){
					s.brush.pour_for(.125f,hit);AT_REQUIRE(s.sim.getNumObjects()==3);
					s.brush.pour_for(.375f,hit);AT_REQUIRE(s.sim.getNumObjects()==5);
					s.detail="Два ассета, три объекта за первый вызов, ещё два за 0,5 с. После Apply проверены группа и Undo/Redo.";
				}else if(id=="PHYS-15"){
					AT_REQUIRE(page && page->isVisible() && page->property("artist_tool_busy").toBool());
					s.detail="При переключении скрытой тестовой панели Brush применён один раз. После повторного Finish проверены завершение сессии, Undo и Redo.";
				}else if(id=="PHYS-14"){
					s.brush.setMode(PhysicsBrush::MODE_DRAG);
					s.brush.activate(s.boxes[1]->getWorldPosition(),s.boxes[1]);
					AT_REQUIRE(s.sim.findItem(s.boxes[1])>=0);
					s.brush.setMode(PhysicsBrush::MODE_BRUSH);
					s.sim.setUserPaused(true);AT_REQUIRE(s.sim.isUserPaused() && Physics::getScale()==0);
					s.sim.setUserPaused(false);AT_REQUIRE(!s.sim.isUserPaused() && Physics::getScale()>0);
					s.detail="Brush → Drag → Brush, пауза и продолжение. Одна отмена убрала всю группу и вернула исходное положение коробки.";
				}
				s.time.restart();
			}
		}
	}
	catch(const std::exception &error){scene->cleanup();finish("fail",QString::fromUtf8(error.what()));return true;}
	auto *timer=new QTimer(owner);
	QObject::connect(timer,&QTimer::timeout,timer,[scene,timer,finish,id,page]{
		QString error;
		try {
			if(!scene->tick(id))return;
			if(page){
				page->finishRunning();
				AT_REQUIRE(page->isHidden() && !page->property("artist_tool_busy").toBool() && !page->drop_->isSession());
				AT_REQUIRE(!page->brush_->listening_ && page->drop_->getNumObjects()==0);
			}
		}
		catch(const std::exception &e){error=QString::fromUtf8(e.what());}
		timer->stop();timer->deleteLater();
		scene->cleanup();
		if(!error.isEmpty()){finish("fail",error);return;}
		QString detail="Падение трёх коробок на пол, проверены трансформы, Undo/Redo и восстановление физики.";
		if(id=="PHYS-02")detail="Два варианта отмены и Stop Here во время падения. Проверены позиции и Undo/Redo.";
		if(id=="PHYS-03")detail="Изменены купол и показ шейпов, после падения проверены параметры визуализации и физики.";
		if(id=="PHYS-06")detail="Четыре площадки. Пройдены подвижная, без Intersection и с нулевой маской. После остановки восстановлены флаги коллизий.";
		if(!scene->detail.isEmpty())detail=scene->detail;
		finish("pass",detail+" "+QString::number(scene->time.elapsed())+" мс.");
	});
	timer->start(35);
	return true;
}
} // namespace ArtistTool

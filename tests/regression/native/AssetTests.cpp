#include "Regression.h"
#include "ObjectPlacer.h"
#include "RoadBuilder.h"
#include "PathPlacer.h"
#include "WireBuilder.h"
#include "ClutterUnpacker.h"
#include "ClusterInstances.h"
#include "ShapeScale.h"
#include "BakeOutput.h"
#include "BakeCore.h"
#include "AssetLocator.h"
#include "PreviewVisibility.h"
#include "PhysicsDrop.h"
#include "CollisionShapes.h"
#include "GeneratedFiles.h"
#include <UnigineObjects.h>
#include <QDir>
#include <QFile>
#include <QImage>
#include <QTemporaryDir>
#include <QJsonDocument>
#include <algorithm>

namespace ArtistTool
{
using namespace Unigine;
void Regression::assets()
{
	check("COL-04","Применены операции создания и удаления к одноимённым посторонним группам. Получены предупреждения, исходная иерархия цела.",[]{
		using namespace CollisionShapes;
		RegressionCurve scope{};
		auto object=scope.add(scope.root,"source");
		auto sibling=scope.add(scope.root,"source_norm_shapes");
		auto child=scope.add(scope.root,"collisions");
		AT_REQUIRE(!normalizedCopy(object) && blocksCollisions(scope.root)==child);
		auto warning=[](const CollisionReport &r){return r.level==CollisionReport::MSG_WARNING && !r.text.isEmpty();};
		AT_REQUIRE(warning(createNormalizedCopy(object)) && warning(removeNormalizedCopy(object)));
		AT_REQUIRE(warning(createBlockShapes(scope.root,2)) && warning(removeBlockShapes(scope.root)));
		AT_REQUIRE(scope.root->getNumChildren()==4 && scope.root->getChild(2)==sibling && scope.root->getChild(3)==child);
	});
	check("CRV-11","Проверены независимые действия с данными двух полей и последовательное Undo/Redo на временной точке. Таймер объединения правок не проверен.",[]{
		RegressionCurve scope{{1.,2.,3.}};
		auto node=scope.path->getChild(0);
		SetNodeDataAction first,second;
		first.set(node,"width","2");first.set(node,"width","3");first.apply();
		second.set(node,"roll","-10");second.apply();
		AT_REQUIRE(first.matches(true) && second.matches(true));
		second.undo();
		AT_REQUIRE(first.matches(true) && second.matches(false));
		first.undo();
		AT_REQUIRE(first.matches(false) && second.matches(false));
		first.redo();second.redo();
		AT_REQUIRE(first.matches(true) && second.matches(true));
	},false);
	if (wants({"OBJ","BAKE","DBG","CRV","ROAD","PHYS"}))
	{
		// Choose one small, already imported mesh. Never instantiate scripts from a .node.
		const char *cases[]={"OBJ-02","DBG-01","BAKE-02","BAKE-05","BAKE-06","CRV-13","ROAD-20","PHYS-05"};
		PlaceableAsset mesh;
		for (const char *id:cases)
		{
			if(!requested_.contains(id)) continue;
			const QDir dir(QDir(dataPath()).filePath("roads"));
			for(const auto &candidate:dir.entryInfoList({"*.mesh"},QDir::Files,QDir::Size|QDir::Reversed))
			{
				if(candidate.size()>1024*1024)break;
				if(resolveAsset(("roads/"+candidate.fileName()).toUtf8().constData(),mesh))break;
			}
			break;
		}
		if (!mesh.isValid())
		{
			for (const char *id:cases)
				if(requested_.contains(id))record(id,"blocked","В data/roads нет импортированного меша размером до 1 МБ.");
		}
		else
		{
			auto pair=[&](auto test) {
				RegressionCurve scope{};
				ObjectPlacer p;
				p.asset_=mesh;
				for(int i=0;i<2;++i)
				{
					auto node=p.create_node();
					scope.nodes.append(node);
					AT_REQUIRE(node && node->getType()==Node::OBJECT_MESH_STATIC);
					node->setParent(scope.root);
					node->setWorldPosition({0.,0.,i*.005});
				}
				auto objects=BakeCore::collectMeshes(scope.root);
				AT_REQUIRE(objects.size()==2);
				test(scope,p,objects);
			};
			check("CRV-13","Временное скрытие не меняет Enabled и сохраняет старые маски видимости и теней при выходе. Слой не сохранялся.",[&]{
				pair([](RegressionCurve &scope,ObjectPlacer &,const auto &objects){
					auto live=objects[0],disabled=objects[1];
					scope.root->getChild(2)->setEnabled(false);
					live->setViewportMask(35,0);
					live->setShadowMask(73,0);
					const int other=disabled->getViewportMask(0);
					{
						PreviewVisibility hide;
						hide.hide(live);hide.hide(disabled);
						AT_REQUIRE(live->getViewportMask(0)==0 && live->getShadowMask(0)==0);
						AT_REQUIRE(live->isEnabledSelf() && !disabled->isEnabledSelf() && disabled->getViewportMask(0)==other);
					}
					AT_REQUIRE(live->getViewportMask(0)==35 && live->getShadowMask(0)==73 && !disabled->isEnabledSelf());
				});
			},false);
			check("ROAD-20","За 30 циклов скрытия и возврата дорожного меша маски не потеряны. Изображение вьюпорта и перетаскивание не проверялись.",[&]{
				pair([](RegressionCurve &,ObjectPlacer &,const auto &objects){
					PreviewVisibility preview;
					auto node=objects[0];
					const int mask=node->getViewportMask(0);
					AT_REQUIRE(mask!=0);
					for(int i=0;i<30;++i)
					{
						preview.hide(node);preview.hide(node);
						AT_REQUIRE(node->getViewportMask(0)==0);
						preview.restore();preview.restore();
						AT_REQUIRE(node->getViewportMask(0)==mask);
					}
				});
			},false);
			check("PHYS-05","Auto использует готовый Box при разрешении и строит свой шейп при запрете. Проверено исходное тело.",[&]{
				pair([](RegressionCurve &scope,ObjectPlacer &,const auto &objects){
					PhysicsDrop sim;
					auto original=BodyRigid::create(objects[0]);
					auto box=ShapeBox::create(original,Math::vec3(1.f,1.f,1.f));
					box->setMass(1.f);
					for(bool use:{true,false})
					{
						sim.options_.use_own_shapes=use;
						PhysicsDrop::Item item;
						PhysicsDrop::ShapeResult result;
						const bool ok=sim.build_item(objects[0],item,result);
						if(item.stand_in)scope.nodes.append(item.stand_in);
						AT_REQUIRE(ok && item.body && item.body->getNumShapes()>0 && item.body!=original);
						AT_REQUIRE((result.kind==PhysicsDrop::SHAPE_READY)==use && original->getNumShapes()==1);
					}
				});
			},false);
			check("OBJ-02","На реальном .mesh проверены тип объекта, Dummy и пустой источник. Импорт модели не запускался.",[&]{
				pair([](RegressionCurve &scope,ObjectPlacer &p,const auto &){
					p.place_dummy_=true;
					auto dummy=p.create_node();
					scope.nodes.append(dummy);
					AT_REQUIRE(dummy && dummy->getType()==Node::NODE_DUMMY);
					p.asset_={};p.place_dummy_=false;
					AT_REQUIRE(!p.hasObject() && !p.create_node());
				});
			},false);
			check("DBG-01","Поиск по двум копиям вернул один GUID источника. У Dummy GUID отсутствует. Команды интерфейса не вызывались.",[&]{
				pair([](RegressionCurve &scope,ObjectPlacer &,const auto &objects){
					auto id=AssetLocator::assetOfNode(objects[0]);
					AT_REQUIRE(id.isValid() && id==AssetLocator::assetOfNode(objects[1]));
					AT_REQUIRE(!AssetLocator::assetOfNode(scope.root).isValid());
				});
			},false);
			check("BAKE-02","Сбор мешей учитывает отключённую копию. Скрытие и возврат проверены без изменения пользовательского списка.",[&]{
				pair([](RegressionCurve &scope,ObjectPlacer &,const auto &objects){
					auto child=scope.root->getChild(1);
					child->setEnabled(false);
					AT_REQUIRE(BakeCore::collectMeshes(scope.root)==objects);
					child->setEnabled(true);
					AT_REQUIRE(BakeCore::collectMeshes(scope.root)==objects);
				});
			},false);
			check("BAKE-05","Проверена оболочка двух мешей, число нормалей, рёбра и раздельные ID деталей. Ручная подстройка не выполнялась.",[&]{
				pair([](RegressionCurve &,ObjectPlacer &,const auto &objects){
					const auto shell=BakeCore::buildCageShell(objects);
					AT_REQUIRE(!shell.edges.empty() && !shell.points.empty() && shell.normals.size()==shell.points.size());
					AT_REQUIRE(shell.points.size()==shell.part.size()*3);
					for(const auto &obj:objects)
						AT_REQUIRE(std::count(shell.part.begin(),shell.part.end(),obj->getID())*2==shell.part.size());
				});
			},false);
			check("BAKE-06","Подбор кейджа прерван через callback и повторён для двух мешей с зазором 5 мм. Состояние панели не проверено.",[&]{
				pair([](RegressionCurve &,ObjectPlacer &,const auto &objects){
					const std::vector<BakeCore::BakeGroup> groups{{{objects[0]},{objects[1]}}};
					int stops=0;
					const auto interrupted=BakeCore::suggestPartCage(groups,.5f,[&](int,const char *){++stops;return false;});
					AT_REQUIRE(stops==1 && interrupted.empty());
					const auto fit=BakeCore::suggestPartCage(groups,.5f,{});
					AT_REQUIRE(fit.size()==1 && fit.count(objects[1]->getID())==1);
				});
			},false);
		}
	}
	const auto surface=[](){
		SurfaceHit hit;
		hit.point={2.,4.,6.};
		hit.normal={0.f,.6f,.8f};
		hit.found=hit.allowed=true;
		return hit;
	};
	check("OBJ-04","Проверены все шесть осей при наклоне и с отключённой ориентацией.",[&]{
		ObjectPlacer p;
		const auto hit=surface();
		for(bool align:{true,false})
		{
			p.options_.normal_orientation=align;
			const Math::Vec3 n=align ? Math::Vec3(hit.normal) : Math::Vec3(0.,0.,1.);
			for (int axis=0;axis<6;++axis)
			{
				p.options_.up_axis=static_cast<PlacerOptions::UpAxis>(axis);
				auto matrix=p.make_transform(hit,p.random_placement());
				auto column=matrix.getColumn3((axis/2+2)%3);
				AT_REQUIRE(Math::length((axis%2 ? -column:column)-n)<1.e-5);
			}
		}
	});
	check("OBJ-05","Разность положений вдоль нормали равна 0,5 м.",[&]{
		ObjectPlacer p;
		const auto hit=surface();
		auto from=p.make_transform(hit,p.random_placement()).getColumn3(3);
		p.options_.surface_offset=.5f;
		auto to=p.make_transform(hit,p.random_placement()).getColumn3(3);
		AT_REQUIRE(Math::length(to-from-Math::Vec3(hit.normal)*Math::Scalar(.5))<1.e-5);
	});
	check("OBJ-06","Локальный X следует касательной плоскости, мировой X остаётся горизонтальным. Сброс строки не проверен.",[&]{
		ObjectPlacer p;
		auto h=surface();
		h.normal={.6f,0.f,.8f};
		auto pose=p.random_placement();
		pose.local_offset={1.f,0.f,0.f};
		auto local=p.make_transform(h,pose).getColumn3(3)-h.point;
		pose.local_offset={0.f,0.f,0.f};
		pose.world_offset={1.f,0.f,0.f};
		auto world=p.make_transform(h,pose).getColumn3(3)-h.point;
		AT_REQUIRE(nearValue(Math::dot(local,Math::Vec3(h.normal)),0.));
		AT_REQUIRE(nearValue(world.x,1.) && nearValue(world.y,0.) && nearValue(world.z,0.));
	},false);
	check("OBJ-07","Проверены фиксированные углы в двух системах и масштаб 2. Случайный масштаб не выходит из диапазона.",[&]{
		ObjectPlacer p;
		auto &o=p.options_;
		o.local_rotation_min=o.local_rotation_max={10.f,20.f,30.f};
		o.world_rotation_min=o.world_rotation_max={0.f,0.f,5.f};
		o.scale_min=o.scale_max=2.f;
		auto hit=surface();
		auto first=p.make_transform(hit,p.random_placement());
		AT_REQUIRE(first==p.make_transform(hit,p.random_placement()));
		for(int j=0;j<3;++j) AT_REQUIRE(nearValue(Math::length(first.getColumn3(j)),2.));
		o.scale_min=.25f;
		for(int i=0;i<64;++i)
		{
			auto pose=p.random_placement();
			AT_REQUIRE(pose.scale>=.25f && pose.scale<=2.f);
		}
	});
	check("COL-03","Масштаб повёрнутых Box и Sphere перенесён в размеры копий, оригиналы не затронуты. История сцены не проверена.",[]{
		ScaleBaker baker;
		Math::mat4 m;
		auto basis=Math::rotateX(28.f)*Math::rotateY(15.f)*Math::scale(2.f,3.f,4.f);
		auto box=ShapeBox::create({1.f,2.f,3.f});
		auto copy=checked_ptr_cast<ShapeBox>(baker.bake(box,basis,m));
		AT_REQUIRE(copy && nearValue(copy->getSize().x,2) && nearValue(copy->getSize().y,6) && nearValue(copy->getSize().z,12));
		AT_REQUIRE(nearValue(box->getSize().z,3));
		for(int i=0;i<3;i++) AT_REQUIRE(nearValue(Math::length(m.getColumn3(i)),1.));
		auto ball=ShapeSphere::create(.5f);
		auto scaled=checked_ptr_cast<ShapeSphere>(baker.bake(ball,basis,m));
		AT_REQUIRE(scaled && nearValue(scaled->getRadius(),2.) && nearValue(ball->getRadius(),.5));
	},false);

	auto cluster=[](auto test) {
		RegressionCurve scope{};
		auto node=ObjectMeshCluster::create();
		scope.nodes.append(node);
		node->setSaveToWorldEnabled(true);
		for(int i=0;i<3;i++)
			node->setMeshTransform(node->addMeshTransform(),Math::scale(1.f+i,1.f,1.f));
		node->updateSpatialTree();
		test(node);
	};
	check("UNP-01","Временный MeshCluster с тремя трансформами распознаётся, экземпляры прочитаны по индексам. Публикация и Undo распаковки не выполнялись.",[&]{
		cluster([](const ObjectMeshClusterPtr &node){
			AT_REQUIRE(ClutterUnpacker::isSupported(node) && ClutterUnpacker::contentLabel(node).contains("3"));
			for(int i=0;i<3;i++) AT_REQUIRE(Clusters::readInstance(node,i).transform==node->getMeshTransform(i));
		});
	},false);
	check("CUT-13","Три экземпляра в одной позиции с различным масштабом прошли вырезание, восстановление и повтор без потерь.",[&]{
		cluster([](const ObjectMeshClusterPtr &node){
			Clusters::ClusterEditAction edit(false);
			Clusters::Edit change{node->getID()};
			for(int i=0;i<3;++i) change.removed.push_back(Clusters::readInstance(node,i));
			edit.edits.push_back(change);
			for(int i=0;i<2;++i)
			{
				AT_REQUIRE(edit.replay(false) && node->getNumMeshes()==0);
				AT_REQUIRE(edit.replay(true) && node->getNumMeshes()==3);
				std::vector<int> indices;
				AT_REQUIRE(Clusters::findInstanceSlots(node,change.removed,indices) && indices.size()==3);
			}
		});
	});
	check("PAINT-12","Изменены два временных кластера. Проверены незатронутые трансформы, Undo и Redo. Непрерывный мазок не воспроизводился.",[&]{
		cluster([&](const ObjectMeshClusterPtr &a){
			cluster([&](const ObjectMeshClusterPtr &b){
				Clusters::ClusterEditAction edit(false);
				for(auto &node:{a,b}) edit.edits.push_back({node->getID(),{Clusters::readInstance(node,0)},{}});
				for(bool reverse:{false,true,false})
				{
					AT_REQUIRE(edit.replay(reverse));
					AT_REQUIRE(a->getNumMeshes()==(reverse?3:2) && b->getNumMeshes()==a->getNumMeshes());
				}
			});
		});
	},false);
	check("BAKE-15","Ошибка второго файла проверена на временной паре PNG. Первый файл восстановлен. Отказ самого восстановления не имитировался.",[]{
		QTemporaryDir temp;
		AT_REQUIRE(temp.isValid());
		auto original=temp.filePath("original.png"),next=temp.filePath("next.png");
		QImage image(4,4,QImage::Format_RGBA8888);
		image.fill(Qt::red);AT_REQUIRE(image.save(original));
		image.fill(Qt::blue);AT_REQUIRE(image.save(next));
		const auto path=std::filesystem::u8path(temp.path().toStdString());
		String a,b,info;
		std::vector<BakeCore::WrittenMap> batch{{path/"next.png",path/"original.png",&a,"a"},
			{path/"missing.png",path/"other.png",&b,"b"}};
		AT_REQUIRE(!BakeCore::replaceMaps(batch,info));
		AT_REQUIRE(QImage(original).pixelColor(0,0)==Qt::red && a.empty() && b.empty());
	},false);
	check("FILES-03","Конфликт Undo на втором файле с той же длиной не меняет ни один меш. Проверено в каталоге временных файлов.",[]{
		QTemporaryDir dir(QDir(dataPath()).absoluteFilePath("../.artist-test-XXXXXX"));
		AT_REQUIRE(dir.isValid());
		auto write=[](const QString &file,const QByteArray &v){
			QFile f(file);
			AT_REQUIRE(f.open(QIODevice::WriteOnly) && f.write(v)==v.size() && f.flush());
		};
		MeshFileHistory history;
		for(const auto &name:{"a.mesh","b.mesh"})
		{
			const auto file=dir.filePath(name);
			const auto relative=QDir(dataPath()).relativeFilePath(file);
			write(file,"original");
			AT_REQUIRE(history.before(relative));
			write(file,"modified");
			AT_REQUIRE(history.after(relative));
		}
		write(dir.filePath("b.mesh"),"external");
		AT_REQUIRE(!history.restore(false));
		QFile a(dir.filePath("a.mesh")),b(dir.filePath("b.mesh"));
		AT_REQUIRE(a.open(QIODevice::ReadOnly) && b.open(QIODevice::ReadOnly));
		AT_REQUIRE(a.readAll()=="modified" && b.readAll()=="external");
	});
}
}

#include "Regression.h"
#include "PhysicsDrop.h"
#include "PhysicsVisibility.h"

namespace ArtistTool
{
using namespace Unigine;

void Regression::physics()
{
	// Exercise the real session actions synchronously on short-lived bodies. A live
	// beginSession() would take over the editor's physics step and other objects.
	auto pile=[](auto test) {
		RegressionCurve scope{};
		PhysicsDrop sim;
		const Math::Vec3 origin(-40.,-40.,50.);
		sim.dome_center_=origin;
		for(int i=0;i<5;++i)
		{
			PhysicsDrop::Item item;
			item.node=scope.add(scope.root,"box");
			item.node->setWorldPosition(origin+Math::Vec3(2.*i,0.,0.));
			item.start_transform=item.node->getWorldTransform();
			item.stand_in=ObjectDummy::create();
			scope.nodes.append(item.stand_in);
			item.stand_in->setSaveToWorldEnabled(false);
			item.stand_in->setWorldTransform(item.start_transform);
			item.body=BodyRigid::create(item.stand_in);
			auto shape=ShapeBox::create(item.body,Math::vec3(1.f,1.f,1.f));
			shape->setMass(1.f);
			item.body->setGravity(true);
			item.is_new=i!=0;
			item.stroke=i?1+(i>2):-1;
			item.size_radius=.8f;
			AT_REQUIRE(sim.register_item(item)==i);
		}
		test(sim,origin);
	};

	check("PHYS-03","Радиус купола, допуск у границы и исключение припаркованного тела. Отрисовка не проверялась.",[&]{
		pile([](PhysicsDrop &sim,const Math::Vec3 &o){
			sim.setDomeRadius(3.f);
			AT_REQUIRE(sim.isInDome(o) && sim.is_in_dome(sim.items_[1]) && !sim.is_in_dome(sim.items_[2]));
			AT_REQUIRE(sim.isInDome(sim.items_[2].body->getWorldCenterOfMass(),1.f));
			sim.setDomeRadius(6.f);
			AT_REQUIRE(sim.is_in_dome(sim.items_[2]));
			sim.set_parked(sim.items_[1],true);
			sim.applyForce(o,5,6,false,.1f);
			AT_REQUIRE(sim.items_[1].body->isImmovable() && sim.items_[1].body->getLinearVelocity().x==0);
			AT_REQUIRE(sim.items_[2].body->getLinearVelocity().x>0);
		});
	},false);

	check("PHYS-10","Два мазка, отмена последнего, локальное стирание и очистка. Временная копия старого объекта сохранилась.",[&]{
		pile([](PhysicsDrop &sim,const Math::Vec3 &o){
			AT_REQUIRE(sim.hasNewObjects() && sim.removeLastStroke());
			AT_REQUIRE(sim.alive_==3 && !sim.items_[1].gone && !sim.items_[2].gone && sim.items_[3].gone && sim.items_[4].gone);
			AT_REQUIRE(sim.eraseNew(o,2.1f)==1 && sim.items_[1].gone && !sim.items_[2].gone);
			sim.clearNew();
			AT_REQUIRE(!sim.hasNewObjects() && !sim.removeLastStroke() && sim.alive_==1);
			AT_REQUIRE(!sim.items_[0].gone && sim.items_[0].node->getWorldTransform()==sim.items_[0].start_transform);
		});
	});

	check("PHYS-07","Shake меняет скорость покоящихся тел, припаркованное остаётся неподвижным. Склон и ограничение времени требуют E2E.",[&]{
		pile([](PhysicsDrop &sim,const Math::Vec3 &){
			sim.set_parked(sim.items_[1],true);sim.jitter();
			AT_REQUIRE(sim.items_[0].body->getLinearVelocity().length()>0 && sim.items_[1].body->getLinearVelocity().length()==0);
		});
	},false);

	check("PHYS-11","Захват и смена цели, движение другого тела через Gizmo, возврат гравитации и затухания. Указатель и отображение манипулятора не проверялись.",[&]{
		pile([](PhysicsDrop &sim,const Math::Vec3 &o){
			auto a=sim.items_[0].body,b=sim.items_[1].body;
			const float damping=a->getAngularDamping();
			sim.grab(0,o);
			sim.setGrabTarget(o+Math::Vec3(0.,2.,0.));
			sim.update_hold();
			AT_REQUIRE(!a->isGravity() && a->getLinearVelocity().y>0);
			sim.grab(1,b->getWorldCenterOfMass());
			AT_REQUIRE(a->isGravity() && nearValue(a->getAngularDamping(),damping) && !b->isGravity());
			sim.release();
			AT_REQUIRE(b->isGravity() && sim.held_==-1);
			auto &item=sim.items_[2];
			item.gizmo_target=item.start_transform;
			item.gizmo_target.setColumn3(3,item.stand_in->getWorldPosition()+Math::Vec3(0.,-2.,0.));
			item.gizmo_held=sim.gizmo_holding_=true;
			item.body->setGravity(false);
			sim.steer_gizmo_items();
			AT_REQUIRE(item.body->getLinearVelocity().y<0);
			sim.release_gizmo_items();
			AT_REQUIRE(!item.gizmo_held && !sim.gizmo_holding_ && item.body->isGravity());
		});
	},false);

	check("PHYS-12","Толчок, притяжение, перенос группы и остановка в заданном радиусе. Фильтр размера не проверен.",[&]{
		pile([](PhysicsDrop &sim,const Math::Vec3 &o){
			auto a=sim.items_[1].body,b=sim.items_[2].body,c=sim.items_[3].body;
			sim.applyForce(o,5,4,false,.1f);
			AT_REQUIRE(a->getLinearVelocity().x>b->getLinearVelocity().x && b->getLinearVelocity().x>0);
			sim.applyForce(o,5,8,true,.1f);
			AT_REQUIRE(a->getLinearVelocity().x<0 && b->getLinearVelocity().x<0 && c->getLinearVelocity().x==0);
			sim.carryZone(o,5,Math::vec3(0.f,1.f,0.f),.1f);
			AT_REQUIRE(a->getLinearVelocity().y>0 && b->getLinearVelocity().y>0 && c->getLinearVelocity().y==0);
			sim.stopZone(a->getWorldCenterOfMass(),1.f);
			AT_REQUIRE(nearValue(a->getLinearVelocity().y,0) && b->getLinearVelocity().y>0);
		});
	},false);

	check("PHYS-18","Потерянные новый и исходный предметы сняты с симуляции. Исходный сохранён выключенным. Автоопределение падения и Undo не проверены.",[&]{
		pile([](PhysicsDrop &sim,const Math::Vec3 &){
			sim.lose_item(sim.items_[0]);sim.lose_item(sim.items_[1]);
			AT_REQUIRE(sim.alive_==3 && sim.items_[0].lost && sim.items_[1].lost);
			AT_REQUIRE(sim.items_[0].was_enabled && !sim.items_[0].node->isEnabledSelf() && !sim.items_[2].gone);
		});
	},false);

	check("PHYS-17","Вложенный куб невидим, наружный виден. Проверены раздельные объекты и обратный порядок. Удаление и Undo не выполнялись.",[]{
		const std::vector<int> triangles{0,2,3,0,3,1,4,5,7,4,7,6,0,1,5,0,5,4,2,6,7,2,7,3,0,4,6,0,6,2,1,3,7,1,7,5};
		auto cube=[&](float radius,float offset){
			VisibilitySolid solid;
			solid.triangles=&triangles;
			for(int i=0;i<8;i++)
				solid.points.emplace_back(offset+((i&1)?radius:-radius),(i&2)?radius:-radius,(i&4)?radius:-radius);
			return solid;
		};
		const auto outer=cube(2,0),inner=cube(.5f,0),far=cube(.5f,10);
		const auto first=measureSeenShares({outer,inner},{});
		const auto reverse=measureSeenShares({inner,outer},{});
		const auto apart=measureSeenShares({outer,far},{});
		AT_REQUIRE(first.size()==2 && reverse.size()==2 && apart.size()==2);
		AT_REQUIRE(first[0]>.95f && first[1]<.01f && reverse[0]<.01f && reverse[1]>.95f);
		AT_REQUIRE(apart[0]>.9f && apart[1]>.8f);
	},false);
}
}

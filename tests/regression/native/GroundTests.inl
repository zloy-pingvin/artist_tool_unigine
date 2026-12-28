// Both levels are above the test world's ground. All rays are world-space
// queries. Keep them independent of the current view and user input.
const auto platforms=[](EditorScene &s){
	if(!s.directory)s.prepareFolder();
	auto asset=s.primitiveMesh();
	auto low=ObjectMeshStatic::create(asset.path.get());
	auto high=Primitives::createBox(Math::vec3(36.f,12.f,.5f));
	s.keep(low);s.keep(high);
	low->setWorldScale(Math::vec3(36.f,6.f,1.f));
	low->setWorldPosition({10.,0.,17.75});
	high->setWorldPosition({10.,0.,18.75});
	low->setIntersection(true,0);low->setIntersectionMask(~0,0);low->setImmovable(true);
	high->setIntersection(true,0);high->setIntersectionMask(~0,0);
	World::updateSpatial();
	return high;
};
run("OBJ-08","Фильтр типа, Immovable, флаг Intersection и маска проверены на двух площадках. Запрещённое попадание не создало копию.",[&](EditorScene &s){
	const auto high=platforms(s);
	ObjectPlacer p;p.asset_=s.makePole();p.setEnabled(true);
	SurfaceFilter f;
	const auto hit=[&]{return raycastSurface({5.,0.,25.},{5.,0.,15.},f,{});};
	f.surface_types=SurfaceFilter::MESH_STATIC;
	AT_REQUIRE(!p.place(hit()) && !p.drag_node_);
	f={};f.only_immovable=true;
	AT_REQUIRE(!p.place(hit()) && !p.drag_node_);
	f.only_immovable=false;f.only_intersection=true;
	high->setIntersection(false,0);AT_REQUIRE(!p.place(hit()));
	high->setIntersection(true,0);high->setIntersectionMask(0,0);AT_REQUIRE(!p.place(hit()));
	f={};AT_REQUIRE(p.place(hit()) && p.drag_node_);s.keep(p.drag_node_);
	p.end_drag();p.setEnabled(false);
});
pathTest("PATH-09","Повторная раскладка на разных поверхностях и после подъёма платформы. Проверен отступ 25 см.",[&](PathPlacer &p,const NodePtr &objects,EditorScene &s){
	const auto top=platforms(s);
	auto options=p.getSettings();options.snap_to_ground=true;options.ground_offset=.25f;
	const auto verify=[&](int type,double z){
		options.ground.surface_types=type;p.setSettings(options);p.rearrange(true);
		for(const auto &v:positions(objects))AT_REQUIRE(nearValue(v.z,z,.002));
	};
	verify(SurfaceFilter::MESH_STATIC,18.25);verify(SurfaceFilter::MESH_DYNAMIC,19.25);
	top->setWorldPosition({10.,0.,19.75});World::updateSpatial();
	verify(SurfaceFilter::MESH_DYNAMIC,20.25);
});
run("ROAD-06","Одна точка поднята на 4 м в On Curve. После Recompute сохранена её высота, On Ground вернул её на поверхность.",[&](EditorScene &s){
	platforms(s);RoadBuilder r;const auto path=makeRoad(s,r,3);
	auto opt=r.getSettings();opt.snap_to_ground=true;opt.ground_offset=0;
	opt.ground.surface_types=SurfaceFilter::MESH_DYNAMIC;r.setSettings(opt);
	choose(r.editor_,{0});r.setSelectedPointsOffGround(true);
	moveTo(path->getChild(0),{0.,0.,24.});r.refreshGround();r.rebuild_grid();
	AT_REQUIRE(r.getSelectedPointsGround()==RoadBuilder::GROUND_OFF && !r.getGrid().vertices.isEmpty());
	AT_REQUIRE(nearValue(r.getGrid().vertices.first().z,24.,.002) && nearValue(r.getGrid().vertices.last().z,19.,.002));
	r.setSelectedPointsOffGround(false);r.rebuild_grid();
	AT_REQUIRE(r.getSelectedPointsGround()==RoadBuilder::GROUND_ON && nearValue(r.getGrid().vertices.first().z,19.,.002));
});
run("ROAD-07","На поднятой платформе проверены высоты при сдвиге точки и после завершения правки, с отложенной привязкой и без неё.",[&](EditorScene &s){
	auto top=platforms(s);RoadBuilder r;const auto path=makeRoad(s,r,3);
	auto opt=r.getSettings();opt.snap_to_ground=true;opt.ground_offset=0;
	opt.ground.surface_types=SurfaceFilter::MESH_DYNAMIC;r.setSettings(opt);
	for(bool defer:{true,false}){
		r.setSnapAfterRelease(defer);
		const double z=defer?18.:19.;
		top->setWorldPosition({10.,0.,z-.25});World::updateSpatial();r.refreshGround();
		moveTo(path->getChild(0),{0.,0.,z+4.});r.update_grid(true);
		AT_REQUIRE(!r.getGrid().vertices.isEmpty() && r.grid_draft_==defer);
		AT_REQUIRE(nearValue(r.getGrid().vertices.first().z,defer?z+4.:z,.002));
		r.update_grid(false);AT_REQUIRE(!r.grid_draft_ && nearValue(r.getGrid().vertices.first().z,z,.002));
	}
});
run("ROAD-08","Пересчитаны два уровня Mesh Static и Dynamic, Immovable, флаг и маска Intersection. После подъёма площадки высота обновилась.",[&](EditorScene &s){
	const auto top=platforms(s);RoadBuilder r;makeRoad(s,r,3);
	auto opt=r.getSettings();opt.snap_to_ground=true;opt.ground_offset=0;
	const auto verify=[&](double z){
		r.setSettings(opt);r.refreshGround();r.rebuild_grid();
		AT_REQUIRE(!r.getGrid().vertices.isEmpty());
		for(const auto &v:r.getGrid().vertices)AT_REQUIRE(nearValue(v.z,z,.002));
	};
	opt.ground.surface_types=SurfaceFilter::MESH_STATIC;verify(18.);
	opt.ground.surface_types|=SurfaceFilter::MESH_DYNAMIC;verify(19.);
	opt.ground.only_immovable=true;verify(18.);
	opt.ground.only_immovable=false;opt.ground.only_intersection=true;
	top->setIntersection(false,0);verify(18.);
	top->setIntersection(true,0);top->setIntersectionMask(0,0);verify(18.);
	top->setIntersectionMask(~0,0);top->setWorldPosition({10.,0.,19.75});World::updateSpatial();verify(20.);
});
lineTest("WIRE-09","После подъёма средней площадки Generate обновил одну опору и все четыре примыкающих конца. Путь остался на месте.",[&](WireBuilder &w,EditorScene &s){
	const auto top=platforms(s);
	top->setWorldScale(Math::vec3(.15f,1.f,1.f));World::updateSpatial();
	auto opt=w.getSettings();opt.pole_on_ground=true;w.setSettings(opt);
	const auto points=w.editor_.getPoints().positions;
	const auto verify=[&](double middle){
		AT_REQUIRE(w.generate() && w.getNumPoles()==3 && w.getWires().size()==4);
		for(const auto &v:positions(w.poles_node()))AT_REQUIRE(nearValue(v.z,nearValue(v.x,10.)?middle:18.,.002));
		int ends=0;
		for(const auto &span:w.getWires())for(const auto &v:{span.from,span.to}){
			const bool mid=nearValue(v.x,10.);
			AT_REQUIRE(nearValue(v.z,mid?middle+2.:20.,.002));ends+=mid;
		}
		AT_REQUIRE(ends==4 && w.editor_.getPoints().positions==points);
	};
	verify(19.);top->setWorldPosition({10.,0.,19.75});World::updateSpatial();verify(20.);
});
lineTest("WIRE-10","Опоры на нижней плоскости, верхней площадке и поднятой кривой проверены после трёх генераций.",[&](WireBuilder &w,EditorScene &s){
	platforms(s);
	auto opt=w.getSettings();opt.pole_on_ground=true;
	const auto verify=[&](double z){
		w.setSettings(opt);AT_REQUIRE(w.generate() && w.getNumPoles()==3);
		for(const auto &v:positions(w.poles_node()))AT_REQUIRE(nearValue(v.z,z,.002));
	};
	opt.ground.surface_types=SurfaceFilter::MESH_STATIC;verify(18.);
	opt.ground.surface_types=SurfaceFilter::MESH_DYNAMIC;verify(19.);
	opt.pole_on_ground=false;
	const auto path=w.editor_.getPathNode();
	for(int i=0;i<3;++i)moveTo(path->getChild(i),{10.*i,0.,24.});
	verify(24.);
});
lineTest("WIRE-14","Над площадкой Wire поднят на половину толщины, положения креплений сохранены.",[&](WireBuilder &w,EditorScene &s){
	const auto hill=platforms(s);
	hill->setWorldPosition({10.,0.,21.55});World::updateSpatial();
	auto opt=w.getSettings();opt.thickness=.1f;opt.sag=2.f;opt.above_ground=false;
	w.setSettings(opt);AT_REQUIRE(w.generate());
	const auto before=w.getWires();opt.above_ground=true;w.setSettings(opt);
	AT_REQUIRE(w.generate() && before.size()==4 && w.getWires().size()==before.size());
	for(int i=0;i<before.size();++i){
		const auto &a=before[i],&b=w.getWires()[i];
		AT_REQUIRE(a.from==b.from && a.to==b.to && b.samples.size()>2);
		AT_REQUIRE(std::any_of(a.samples.begin(),a.samples.end(),[](const auto &v){return v.z<21.8;}));
		for(const auto &v:b.samples)AT_REQUIRE(v.z>=21.849);
	}
});

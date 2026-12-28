// Included beside SpacingGrid. Test its real acceptance path with known transforms.
void Regression::paintStroke(const QString &id,const NodePtr &first,const NodePtr &second,QString &timing)
{
	const auto a=checked_ptr_cast<ObjectMeshCluster>(first),b=checked_ptr_cast<ObjectMeshCluster>(second);
	AT_REQUIRE(a && b);
	QWidget view;
	ClusterPaintBrush brush(&view,nullptr,nullptr,nullptr);
	auto &p=*brush.impl_;
	p.filter.surface_types=SurfaceFilter::MESH_DYNAMIC;p.filter.look_through=true;p.filter.cluster_paint=true;
	p.stroke_radius=10.;p.stroke_multiplier=1.;
	const auto start=[&](PaintMode mode){
		p.mode=mode;p.action=std::make_unique<ClusterEditAction>(true);
		p.ignore.append(first);p.ignore.append(second);
	};
	const auto target=[&](const ObjectMeshClusterPtr &node,int density,int seed,double radius=0.){
		const QJsonObject settings{{"density",density},{"scale",QJsonArray{1.,1.}}};
		p.targets.emplace_back(node,settings,quint32(seed));
		auto &t=p.targets.back();t.spacing=radius;
		if(p.mode==Replace)t.originals=p.indexFor(node,true);
	};
	const auto ray=[&](double x){p.draw(Vec3(x,0.,24.),Vec3(x,0.,16.));};
	const auto stroke=[&](const ObjectMeshClusterPtr &node,double x,double radius,double obstacle){
		start(Single);target(node,1,1,radius);
		if(obstacle>0)p.obstacles.push_back({p.indexFor(a,false),obstacle,false});
		ray(x);p.finish();
	};
	if(id=="PAINT-14"){
		Vector<Mat4> instances;
		for(int x=0;x<100;x++)for(int y=0;y<100;y++){
			auto world=a->getWorldTransform();
			world.setColumn3(3,{10.+x*3.,y*3.,19.});instances.append(world);
		}
		a->createMeshes(instances);a->updateSpatialTree();
		AT_REQUIRE(a->getNumMeshes()==10000);
		auto blocked=[&]{
			QElapsedTimer timer;timer.start();
			stroke(b,10.,1.,1.);
			const double ms=timer.nsecsElapsed()/1.e6;
			AT_REQUIRE(!b->getNumMeshes());return ms;
		};
		const double cold=blocked();const auto cached=p.indexFor(a,false);
		QVector<double> warm;
		for(int i=0;i<10;i++){
			warm.append(blocked());AT_REQUIRE(p.indexFor(a,false)==cached);
		}
		std::sort(warm.begin(),warm.end());
		stroke(b,5.,1.,1.);AT_REQUIRE(b->getNumMeshes()==1);
		Undo::undo();AT_REQUIRE(!b->getNumMeshes() && !p.indices.contains(a->getID()));
		const double again=blocked();
		AT_REQUIRE(p.indexFor(a,false)!=cached);
		timing=QString("Первый мазок %1 мс, медиана следующих десяти %2 мс, после Undo %3 мс.")
			.arg(cold,0,'f',3).arg((warm[4]+warm[5])*.5,0,'f',3).arg(again,0,'f',3);
		return;
	}
	if(id=="PAINT-08"){
		p.rounding=true;p.stroke_multiplier=.5;
		int made=0;
		for(int i=1;i<=64;++i){
			start(Replace);target(a,1,i);ray(10.);
			AT_REQUIRE(p.action && p.targets[0].edit.added.size()<=1);
			made+=int(p.targets[0].edit.added.size());p.finish();
		}
		AT_REQUIRE(made>0 && made<32);return;
	}
	if(id=="PAINT-09"){
		p.random_single=true;
		for(int i=0;i<8;++i){
			start(Single);target(a,1,i);target(b,1,i);
			ray(5.+i);ray(6.+i);ray(7.+i);p.finish();
			AT_REQUIRE(a->getNumMeshes()+b->getNumMeshes()==i+1);
		}
		return;
	}
	if(id=="PAINT-10"){
		stroke(a,10.,1.,0.);AT_REQUIRE(a->getNumMeshes()==1);
		stroke(b,12.99,2.,1.);AT_REQUIRE(!b->getNumMeshes());
		stroke(b,13.,2.,1.);AT_REQUIRE(b->getNumMeshes()==1);
		stroke(b,10.,0.,0.);AT_REQUIRE(b->getNumMeshes()==2);return;
	}
	if(id=="PAINT-11"){
		auto m=scale(2.f,4.f,1.f);m.setColumn3(3,{2.f,0.f,0.f});
		a->setMeshTransform(a->addMeshTransform(),m);a->updateSpatialTree();
		const auto disk=SpacingGrid::disk(a->getWorldTransform()*Mat4(a->getMeshTransform(0)),2.);
		AT_REQUIRE(nearValue(disk.center.x,12.) && nearValue(disk.radius,8.));
		const auto verify=[&](double x,int expected){
			stroke(b,x,1.,2.);
			if(b->getNumMeshes()!=expected)
				throw std::runtime_error(QString("x=%1, pivot=%2, radius=%3, count=%4").arg(x).arg(disk.center.x).arg(disk.radius).arg(b->getNumMeshes()).toStdString());
		};
		verify(1.,1);verify(3.01,1);verify(3.,2);return;
	}
	if(id=="PAINT-13"){
		stroke(a,10.,1.,0.);stroke(b,5.,1.,1.);AT_REQUIRE(b->getNumMeshes()==1);
		Undo::undo();AT_REQUIRE(!b->getNumMeshes());
		a->setWorldPosition({15.,0.,19.});World::updateSpatial();
		stroke(b,10.,1.,1.);AT_REQUIRE(b->getNumMeshes()==1);
		start(Replace);target(a,10,1);target(b,10,2);
		const auto before=a->getMeshTransform(0);
		b->setMeshTransform(b->addMeshTransform(),scale(1.f,1.f,1.f));b->updateSpatialTree();
		ray(10.);
		AT_REQUIRE(!p.action && b->getNumMeshes()==2 && a->getNumMeshes()==1 && a->getMeshTransform(0)==before);return;
	}
	auto far=scale(1.f,2.f,1.f);far.setColumn3(3,{15.f,0.f,0.f});
	for(const auto &c:{a,b}){
		c->setMeshTransform(c->addMeshTransform(),far);
		c->setMeshTransform(c->addMeshTransform(),scale(1.f,1.f,1.f));c->updateSpatialTree();
	}
	start(Replace);target(a,24,1);target(b,24,2);
	ray(9.);const auto n=a->getNumMeshes(),m=b->getNumMeshes();AT_REQUIRE(n>1 && m>1);
	ray(11.);p.finish();AT_REQUIRE(a->getNumMeshes()>=n && b->getNumMeshes()>=m);
	const auto matrices=[](const ObjectMeshClusterPtr &c){
		QVector<mat4> values;
		for(int i=0;i<c->getNumMeshes();++i)values.append(c->getMeshTransform(i));
		return values;
	};
	const auto left=matrices(a),right=matrices(b);AT_REQUIRE(left.contains(far) && right.contains(far));
	Undo::undo();AT_REQUIRE(a->getNumMeshes()==2 && b->getNumMeshes()==2);
	Undo::redo();AT_REQUIRE(matrices(a)==left && matrices(b)==right);
}

void Regression::paintBrush()
{
	check("PAINT-10","Для радиусов 1 и 2 м расстояние 2,99 м отклонено, 3 м принято. При двух нулях совпадение разрешено. Живой мазок не выполнялся.",[]{
		SpacingGrid grid;
		AT_REQUIRE(grid.accept({{-1.,0.,0.},1.}));
		AT_REQUIRE(!grid.accept({{1.99,0.,0.},2.}));
		AT_REQUIRE(grid.accept({{2.,0.,0.},2.}));
		SpacingGrid free;
		AT_REQUIRE(free.accept({{0.,0.,0.},0.}) && free.accept({{0.,0.,0.},0.}));
	},false);
	check("PAINT-11","Проверены неравномерный масштаб, смещённый центр и перенос препятствия в увеличенную сетку. Подвод кисти не проверялся.",[]{
		SpacingGrid grid;
		auto disk=SpacingGrid::disk(translate(Vec3(-37.,22.,1.))*scale(Vec3(2.,4.,12.)),2.);
		AT_REQUIRE(nearValue(disk.radius,8.) && disk.center==Vec3(-37.,22.,1.));
		AT_REQUIRE(grid.accept(disk));
		grid.reserveRadius(100.);
		AT_REQUIRE(!grid.accept({{-37.,30.99,0.},1.}));
		AT_REQUIRE(grid.accept({{-37.,31.,0.},1.}));
	},false);
}

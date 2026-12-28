run("COLOR-07","Подсветка, отключение на время сохранения, возврат, повторное включение и очистка. Материал меша не изменился. Мир не перезаписывался.",[](EditorScene &s){
	const auto n=Primitives::createBox(Math::vec3(.2f,.2f,.2f));s.keep(n);
	const auto mat=n->getMaterial(0);
	const int count=Render::getNumScriptableMaterials();
	{
		Albedo::Highlight overlay;AT_REQUIRE(overlay.setEnabled(true));
		AT_REQUIRE(Render::getNumScriptableMaterials()==count+1 && overlay.isEnabled());
		AT_REQUIRE(overlay.setEnabled(true) && Render::getNumScriptableMaterials()==count+1);
		overlay.apply(false);
		AT_REQUIRE(Render::getNumScriptableMaterials()==count && overlay.isEnabled());
		overlay.apply(overlay.isEnabled());
		AT_REQUIRE(Render::getNumScriptableMaterials()==count+1 && n->getMaterial(0)==mat);
	}
	AT_REQUIRE(Render::getNumScriptableMaterials()==count && n->getMaterial(0)==mat);
},false);

// Execute the selection command synchronously. Destruction of the page
// cancels its deferred camera flight before returning to the editor.
run("COLOR-08","Выбор по расстоянию и переход через удалённую ноду к живой. При пустом списке выбор не изменился. Полёт камеры отключён.",[](EditorScene &s){
	Math::Vec3 origin;Math::vec3 direction;
	AT_REQUIRE(viewportCameraView(origin,direction));
	const auto makeTarget=[&](double distance){
		const auto node=Primitives::createBox(Math::vec3(.2f,.2f,.2f));
		node->setWorldPosition(origin+Math::Vec3(direction)*distance);
		node->setShowInEditorEnabled(true);
		Undo::apply(new ::UnigineEditor::CreateNodesAction(node));s.keep(node);
		return NodePtr(node);
	};
	const auto a=makeTarget(2.),b=makeTarget(3.);
	PbrValidatorPage page(std::make_shared<AlbedoOptions>());
	QTreeWidgetItem row;
	row.setData(0,Qt::UserRole,QVariantList{b->getID(),a->getID()});
	const auto next=[&](const NodePtr &expected){
		Selection::clear();page.fly_to_next(&row);
		const auto selected=Selection::getSelectorNodes();
		if(expected)AT_REQUIRE(selected && selected->getNodes().size()==1 && selected->getNodes().get(0)==expected);
		else AT_REQUIRE(!selected || selected->getNodes().empty());
	};
	next(a);next(b);next(a);
	Undo::apply(new RemoveNodesAction(b));next(a);
	Selection::clear();Undo::apply(new RemoveNodesAction(a));next({});
},false);

run("COLOR-09","Обработчик смены мира сбросил отчёт и отменил старое поколение фокусировки. Повторный анализ выполнен в том же мире.",[](EditorScene &){
	PbrValidatorPage page(std::make_shared<AlbedoOptions>());
	page.check_visible();
	AT_REQUIRE(page.checked_once_ && !page.summary_->text().isEmpty());
	const auto generation=page.report_generation_;
	new QTreeWidgetItem(page.materials_);
	page.clear_report();
	AT_REQUIRE(!page.checked_once_ && page.report_generation_!=generation);
	AT_REQUIRE(!page.materials_->topLevelItemCount() && page.summary_->text().isEmpty());
	page.check_visible();
	AT_REQUIRE(page.checked_once_ && !page.summary_->text().isEmpty());
},false);

run("APP-11","Закрытие старой дороги, создание одноимённой и очистка измерений через обработчик смены мира. Второй мир не загружался.",[&](EditorScene &s){
	RoadBuilder road;makeRoad(s,road,3);
	const auto old=road.root_;
	const QByteArray name(old->getName());
	MeasureTool tool;
	tool.setMeasuring(true);
	tool.add_point({1.,2.,3.});tool.add_point({4.,5.,6.});tool.add_point({7.,8.,9.});
	AT_REQUIRE(!tool.measurements_.isEmpty());
	tool.clear_world();
	AT_REQUIRE(tool.measurements_.isEmpty() && !tool.isMeasuring() && !tool.drag_.isValid() && tool.selected_==-1);
	Undo::apply(new RemoveNodesAction(old));
	RoadBuilder next;makeRoad(s,next,2);
	next.root_->setName(name.constData());
	road.active_=true;road.update();
	AT_REQUIRE(!road.root_ && !road.hasRoad() && next.hasRoad() && next.getNumPoints()==2);
},false);

run("APP-16","Для каждого видимого вида проверены два луча и повторная привязка к его окну. Навигация с Alt и создание дополнительных камер пропущены.",[](EditorScene &){
	int views=0;
	for(auto *w:QApplication::allWidgets()){
		if(!w->isVisible() || !isViewportWidget(w))continue;
		const auto view=matchViewport(w);
		AT_REQUIRE(view && findViewportWidget(w)==w);
		const QPointF mid(w->width()*.5,w->height()*.5);
		Math::Vec3 a,b,c,d,e,f;
		AT_REQUIRE(screenRay(w,mid,a,b) && screenRay(w,mid*.5,c,d) && screenRay(w,mid,e,f));
		AT_REQUIRE((a-e).length()<.001 && (b-f).length()<.001 && (b-d).length()>.001);
		AT_REQUIRE(matchViewport(w)==view);
		++views;
	}
	AT_REQUIRE(views>0);
},false);

// Use a mathematical ray from the active viewport, without moving the
// user's camera or delivering an input event to any window.
run("COLOR-05","Общий материал двух объектов найден одной строкой. Повторный Check Visible после переноса за камеру исключил оба объекта.",[](EditorScene &s){
	Math::Vec3 origin;Math::vec3 direction;
	AT_REQUIRE(viewportCameraView(origin,direction));
	auto a=Primitives::createBox(Math::vec3(.2f,.2f,.2f));
	auto b=Primitives::createBox(Math::vec3(.2f,.2f,.2f));
	s.keep(a);s.keep(b);AT_REQUIRE(a->getMaterial(0));
	b->setMaterial(a->getMaterial(0),0);
	std::vector<Albedo::Report> rows;
	const auto verify=[&](int side){
		a->setWorldPosition(origin+Math::Vec3(direction)*double(side*2));
		b->setWorldPosition(origin+Math::Vec3(direction)*double(side*3));
		World::updateSpatial();
		AT_REQUIRE(Albedo::checkViewport(Albedo::limits(false),rows));
		int hits=0;
		for(const auto &row:rows){
			const auto &ids=row.node_ids;
			const auto n=std::count(ids.begin(),ids.end(),a->getID());
			const auto m=std::count(ids.begin(),ids.end(),b->getID());
			AT_REQUIRE(n==m && n<=1);hits+=int(n);
		}
		AT_REQUIRE(hits==(side>0?1:0));
	};
	verify(1);verify(-1);
});
const auto ruler=[&](const char *id,const char *detail,auto test){
	run(id,detail,[&](EditorScene &s){
		QWidget *viewport=nullptr;QPointF mid;Math::Vec3 start,end;
		for(auto *w:QApplication::allWidgets()){
			if(!w->isVisible() || !isViewportWidget(w))continue;
			mid=QPointF(w->width()*.5,w->height()*.5);
			if(screenRay(w,mid,start,end)){viewport=w;break;}
		}
		AT_REQUIRE(viewport);
		const auto dir=Math::normalize(end-start);
		auto box=Primitives::createBox(Math::vec3(1.f,1.f,1.f));s.keep(box);
		box->setIntersection(true,0);box->setIntersectionMask(~0,0);
		const auto rot=Math::rotateZ(33.);
		const auto local=Math::rotateZ(-33.)*dir;
		const Math::Vec3 corner(local.x>0?-.5:.5,local.y>0?-.5:.5,local.z>0?-.5:.5);
		const auto at=start+dir*2.;
		box->setWorldTransform(Math::translate(at-rot*corner)*rot);
		World::updateSpatial();
		MeasureTool m;m.setPointSnap(false);m.setSnap(MeasureTool::SNAP_VERTEX);
		m.setSurfaceFilter({SurfaceFilter::MESH_DYNAMIC});
		const auto pick=[&]{return m.place_at(viewport,mid,{});};
		test(m,box,at,pick);
	});
};
ruler("MEAS-01","Реальная привязка к вершине повёрнутого меша. По двум положениям получены 3, 4, 12 по осям, горизонталь 5 и длина 13 м.",[](MeasureTool &m,const auto &box,const auto &at,auto pick){
	const auto a=pick();AT_REQUIRE(a.kind==MeasureTool::SNAPPED_VERTEX && a.object==box && (a.point-at).length()<.001);
	const auto delta=Math::Vec3(3.,4.,12.);
	const auto local=Math::inverse(box->getWorldTransform())*a.point;
	box->setWorldPosition(box->getWorldPosition()-delta);World::updateSpatial();
	const auto first=box->getWorldTransform()*local;
	m.add_point(first);m.add_point(a.point);
	MeasureTool::Measurement shown;bool preview=false;
	AT_REQUIRE(m.getShown(shown,preview) && shown.finished && !preview);
	const auto d=shown.points.last()-shown.points.first();
	AT_REQUIRE((d-delta).length()<.001 && nearValue(Math::length(d),13) && nearValue(std::hypot(d.x,d.y),5));
});
ruler("MEAS-04","Переключены поверхность и вершина повёрнутого меша. После смены Place On исключённый тип не даёт точку.",[](MeasureTool &m,const auto &box,const auto &at,auto pick){
	const auto v=pick();AT_REQUIRE(v.kind==MeasureTool::SNAPPED_VERTEX && v.object==box && (v.point-at).length()<.001);
	box->setWorldPosition(at);World::updateSpatial();
	m.setSnap(MeasureTool::SNAP_SURFACE);const auto face=pick();
	AT_REQUIRE(face.kind==MeasureTool::SNAPPED_SURFACE && (face.point-at).length()>.45);
	m.setSurfaceFilter({SurfaceFilter::TERRAIN});AT_REQUIRE(!pick().found);
});
ruler("MEAS-05","Повторный замер взят из сохранённой точки. После отключения привязки тот же луч попадает на другую поверхность.",[](MeasureTool &m,const auto &box,const auto &at,auto pick){
	m.add_point(at);m.add_point(at+Math::Vec3(3.,4.,12.));
	box->setWorldPosition(at);World::updateSpatial();m.setSnap(MeasureTool::SNAP_SURFACE);
	m.setPointSnap(true);const auto anchor=pick();AT_REQUIRE(anchor.kind==MeasureTool::SNAPPED_POINT && anchor.point==at);
	m.add_point(anchor.point);m.setPointSnap(false);const auto other=pick();
	AT_REQUIRE(other.kind==MeasureTool::SNAPPED_SURFACE && (other.point-at).length()>.45);
	m.add_point(other.point);AT_REQUIRE(m.getNumMeasurements()==2);
});

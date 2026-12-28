roadTest("DBG-05","Old Curve и обычный режим на одинаковых Road и Path. Сверены положения после Subdivide, возврат к новому режиму и неизменность файла.",[&](RoadBuilder &r,const NodePtr &path,const NodePtr &,const QString &file,EditorScene &s){
	struct RestoreMode { bool old=isOldCurve();~RestoreMode(){setOldCurve(old);} } restore;
	QFile mesh(dataPath()+file);AT_REQUIRE(mesh.open(QIODevice::ReadOnly));const auto before=mesh.readAll();mesh.close();
	moveTo(path->getChild(1),{3.,6.,20.});
	PathPlacer p;p.createPath();s.keep(p.root_);p.setAddingPoints(true);
	for(const auto &point:positions(path))AT_REQUIRE(p.editor_.add_point(point,false));
	p.setAddingPoints(false);
	const auto split=[&](auto &builder){
		const auto root=builder.editor_.getPathNode();
		choose(builder.editor_,{1,2});builder.subdivide();AT_REQUIRE(root->getNumChildren()==4);
		const auto position=root->getChild(2)->getWorldPosition();
		Undo::undo();AT_REQUIRE(root->getNumChildren()==3);return position;
	};
	QVector<Math::Vec3> samples;
	for(bool legacy:{false,true,false}){
		setOldCurve(legacy);
		const auto a=split(r),b=split(p);AT_REQUIRE((a-b).length()<.001);samples.append(a);
	}
	AT_REQUIRE((samples.first()-samples[1]).length()>.01 && samples.first()==samples.last());
	AT_REQUIRE(mesh.open(QIODevice::ReadOnly) && before==mesh.readAll());
});
// The overlay is laid out offscreen. The same synchronization as the timer
// gets exercised without a real window, toolbar clicks or synthetic events.
const auto overlayTest=[&](const char *id,const char *detail,auto test,bool complete=true){
	run(id,detail,[&](EditorScene &s){
		QWidget scene;
		scene.resize(1600,900);
		RoadBuilderPage page(nullptr,true);
		auto &r=*page.builder_;
		makeRoad(s,r);
		page.refresh();
		page.makeOverlay(&scene);
		page.overlay_->setAttribute(Qt::WA_DontShowOnScreen);
		page.overlay_keys_->setAttribute(Qt::WA_DontShowOnScreen);
		auto sync=[&]{page.refresh();page.layoutOverlay(&scene);};
		sync();
		test(page,r,scene,sync);
	},complete);
};
overlayTest("APP-08","Числовой шаг изменил только ширину дороги, сброс вернул значение по умолчанию. Фокус и прокрутка не проверялись.",[](RoadBuilderPage &p,RoadBuilder &r,QWidget &,auto sync){
	const auto before=r.getSettings();
	p.width_->stepUp();sync();
	AT_REQUIRE(nearValue(r.getSettings().width,before.width+p.width_->singleStep()) && r.getSettings().step==before.step);
	r.resetSettings();sync();
	AT_REQUIRE(nearValue(p.width_->value(),RoadSettings{}.width));
},false);
overlayTest("VIEW-01","Вне экрана проверены привязка справа сверху, подсказки, скрытие в узком окне и возврат при расширении.",[](RoadBuilderPage &p,RoadBuilder &,QWidget &scene,auto sync){
	for(int width:{1600,165,720,1920}){
		scene.resize(width,900);sync();
		AT_REQUIRE(p.overlay_->isHidden()==(width==165));
		if(width==165)continue;
		AT_REQUIRE(scene.mapFromGlobal(p.overlay_->pos())==QPoint(width-p.overlay_->width()-12,10));
		AT_REQUIRE(!p.overlay_keys_->isHidden() && p.overlay_keys_->testAttribute(Qt::WA_TransparentForMouseEvents));
		AT_REQUIRE(scene.mapFromGlobal(p.overlay_keys_->pos()).y()==900-p.overlay_keys_->height()-12);
	}
});
run("VIEW-02","Переключены две дороги с корнями в нуле. Список синхронен, фокус получает все точки нужной дороги. Камеру не перемещали.",[&](EditorScene &s){
	RoadBuilderPage page(nullptr,true);
	auto &road=*page.builder_;RoadBuilder other;
	const auto a=makeRoad(s,road,3),b=makeRoad(s,other,4);
	const int first=road.getRoadId(),second=other.getRoadId();
	for(int i=0;i<b->getNumChildren();++i)moveTo(b->getChild(i),{100.+10.*i,10.,20.});
	page.rescan_roads();
	for(int id:{first,second,first}){
		AT_REQUIRE(road.selectRoad(id));page.refresh();
		AT_REQUIRE(page.current_road_row()>=0 && page.current_road_row()==page.roads_list_->currentRow());
		AT_REQUIRE(page.roads_list_->currentItem()->data(Qt::UserRole).toInt()==id);
		const auto path=id==first?a:b;
		const auto targets=road.focusNodes();AT_REQUIRE(targets.size()==path->getNumChildren());
		for(int i=0;i<targets.size();++i)AT_REQUIRE(targets[i]==path->getChild(i));
	}
},false);
overlayTest("VIEW-03","Синхронизация двух панелей в Edit и Add. Smooth, Corner, два сброса, передача Width и Roll в настройки выбранной точки и обратно.",[&](RoadBuilderPage &p,RoadBuilder &r,QWidget &,auto sync){
	const auto spins=p.overlay_->findChildren<QDoubleSpinBox *>();
	AT_REQUIRE(spins.size()==2);
	for(bool add:{false,true}){
		r.setAddingPoints(add);choose(r.editor_,{1});sync();
		AT_REQUIRE(r.isAddingPoints()==add);
		for(bool corner:{true,false}){
			r.setSelectedPointsCorner(corner);sync();
			for(const auto *source:{p.smooth_button_,p.corner_button_}){
				int count=0;
				for(auto *button:p.overlay_->findChildren<QPushButton *>())
					if(button->text()==source->text() && button->isVisible() && button->isEnabled()
						&& button->isChecked()==source->isChecked())++count;
				AT_REQUIRE(count==1);
			}
		}
		spins[0]->setValue(1.75);spins[1]->setValue(-10.);
		double width=0,roll=0;
		AT_REQUIRE(r.getSelectedPointsWidth(width) && r.getSelectedPointsRoll(roll));
		AT_REQUIRE(nearValue(width,1.75) && nearValue(roll,-10.,.001));
		const auto resets=p.overlay_->findChildren<QToolButton *>();
		AT_REQUIRE(resets.size()==2 && resets.first()->isVisible() && resets.last()->isVisible());
		r.setSelectedPointsWidth(1.);r.setSelectedPointsRoll(0.);sync();
		AT_REQUIRE(nearValue(spins[0]->value(),1.) && nearValue(spins[1]->value(),0.));
	}
});
overlayTest("VIEW-06","В Edit, Add, с парой точек и при Capture проверены разные подсказки. Сворачиваемый раздел клавиш остаётся доступен.",[&](RoadBuilderPage &p,RoadBuilder &r,QWidget &,auto sync){
	const auto normal=p.overlay_keys_->text();
	AT_REQUIRE(normal.contains("Ctrl") && normal.contains("Shift") && !normal.contains("Esc"));
	r.setAddingPoints(true);sync();const auto add=p.overlay_keys_->text();
	AT_REQUIRE(add.contains("Esc") && add.contains("Ctrl") && add!=normal);
	r.setAddingPoints(false);choose(r.editor_,{1,2});sync();const auto pair=p.overlay_keys_->text();
	AT_REQUIRE(r.canSubdivide() && pair!=normal && pair.contains("Del") && !pair.contains("Esc"));
	r.capture_layer_=0;sync();const auto capture=p.overlay_keys_->text();r.capture_layer_=-1;
	AT_REQUIRE(capture.contains("Esc") && !capture.contains("Ctrl") && !capture.contains("Del"));
	p.overlay_->hide();p.overlay_keys_->hide();
	const auto *help=p.sections_.value("hotkeys_expanded");AT_REQUIRE(help && help->isCheckable());
});
// Use the same commit path as Save As, but isolate preset files from the
// team's library and keep dialogs entirely out of the run.
using Edit=RoadPresetBar::Edit;
const auto surfaceTest=[&](const char *id,const char *detail,auto test){
	run(id,detail,[&](EditorScene &s){
		RoadBuilder r;makeRoad(s,r);
		auto opts=r.getSettings();opts.output=ROAD_OUTPUT_TERRAIN;opts.width=8;opts.surface.enabled=true;
		auto &points=opts.surface.curves[0];
		points={{-1,0},{-.6,-1},{-.3,-5},{0.,2},{.3,-5},{.6,-1},{1,0}};
		for(int i=0;i<points.size();++i)points[i].masks[9]=i*15;
		points.last().masks[9]=100;r.setSettings(opts,false);
		RoadSurfaceEditor e(&r);e.canvas_->resize(650,220);e.refresh();e.mirror_->setChecked(false);
		test(e,r);
	});
};
surfaceTest("SURF-06","Отражение левой стороны, вставка, Corner, перенос и удаление. Сверены пары X, высота, тип и маски.",[](RoadSurfaceEditor &e,RoadBuilder &r){
	e.selected_=2;e.group_.clear();e.movePoint(-.33,-12.);
	e.mirror_->setChecked(true);e.mirrorSide(true);
	auto verify=[&](int size){
		r.load_settings();e.refresh();const auto &p=e.curve();
		AT_REQUIRE(p.size()==size && e.mirror_->isChecked());
		for(int j=0;j<size/2;++j){
			const auto &a=p[j],&b=p[size-j-1];
			AT_REQUIRE(a.pos.x()<0 && nearValue(a.pos.x(),-b.pos.x()) && nearValue(a.pos.y(),b.pos.y()));
			AT_REQUIRE(a.corner==b.corner && a.masks==b.masks);
		}
		AT_REQUIRE(p[size/2].pos.x()==0);
	};
	verify(7);e.insertPoint(-.45,-8.);e.setCorner(true);verify(9);
	e.movePoint(-.47,-9.);verify(9);e.removePoint();verify(7);
});
surfaceTest("SURF-03","Добавление, сдвиг, поля X/Z, Corner и Smooth на созданной дороге. Сверены сохранённые координаты и порядок.",[](RoadSurfaceEditor &e,RoadBuilder &r){
	e.insertPoint(-.45,-4.);e.refresh();AT_REQUIRE(e.curve().size()==8 && e.selected_==2);
	e.movePoint(-.4,-5.);e.refresh();e.position_->setValue(-1.5);e.height_->setValue(-8.);
	e.setCorner(true);r.load_settings();e.refresh();
	AT_REQUIRE(e.curve()[2].corner && e.curve()[2].pos==QPointF(-.375,-8.));
	e.setCorner(false);e.movePoint(.7,3.);r.load_settings();e.refresh();
	AT_REQUIRE(!e.curve()[2].corner && e.curve()[2].pos.x()<e.curve()[3].pos.x());
	AT_REQUIRE(e.curve().first().pos==QPointF(-1,0) && e.curve().last().pos==QPointF(1,0));
});
surfaceTest("SURF-05","Рамкой выбраны три точки. Сдвиг до ограничителя, одиночное и групповое удаление. Две отмены вернули координаты и маски.",[](RoadSurfaceEditor &e,RoadBuilder &r){
	const auto before=e.curve();
	const auto box=QRectF(e.screen({-.7,9.}),e.screen({.15,-9.})).normalized();
	e.selectBox(box);AT_REQUIRE(e.affectedPoints()==QSet<int>({1,2,3}));
	e.movePoint(.8,-9.);const auto moved=e.curve();
	AT_REQUIRE(moved[3].pos.x()<moved[4].pos.x() && moved!=before);
	for(int i:{2,3})AT_REQUIRE(((moved[i].pos-moved[1].pos)-(before[i].pos-before[1].pos)).manhattanLength()<1.e-6);
	e.group_.clear();e.selected_=2;e.removePoint();const auto single=e.curve();
	AT_REQUIRE(single.size()==6 && single[2].masks==moved[3].masks);
	e.selected_=1;e.group_={2};e.removePoint();AT_REQUIRE(e.curve().size()==4);
	Undo::undo();r.load_settings();e.refresh();AT_REQUIRE(e.curve()==single);
	Undo::undo();r.load_settings();e.refresh();AT_REQUIRE(e.curve()==moved);
});
surfaceTest("SURF-18","Ползунком изменены две точки со смешанным весом. Градиент на концах сохранён, Undo восстановил оба значения.",[](RoadSurfaceEditor &e,RoadBuilder &r){
	const auto original=e.curve();e.selected_=1;e.group_={2};e.refresh();
	e.mask_header_->setChecked(true);auto &row=e.mask_rows_[9];
	AT_REQUIRE(row.mixed);row.weight->setValue(35);e.refresh();
	AT_REQUIRE(!row.mixed && e.curve()[1].masks.value(9)==35 && e.curve()[2].masks.value(9)==35);
	AT_REQUIRE(nearValue(RoadSurface::maskAt(e.curve(),9,-.8),17.5,.01) && e.curve().last().masks.value(9)==100);
	Undo::undo();r.load_settings();e.refresh();AT_REQUIRE(e.curve()==original);
});
const auto readPreset=[](const QTemporaryDir &folder){
	QFile f(folder.filePath("one.json"));AT_REQUIRE(f.open(QIODevice::ReadOnly));
	auto record=QJsonDocument::fromJson(f.readAll()).object();
	AT_REQUIRE(!record.isEmpty());return record;
};
const auto setProfile=[](RoadBuilder &r,const QString &folder){
	auto a=r.getSettings();a.width=7;a.folder=folder;a.output=ROAD_OUTPUT_TERRAIN;
	a.vertex_colors=true;a.terrain_mode=TerrainMode::Full;a.smoothing.distance=14;
	a.surface.enabled=true;a.surface.curves[2][1].masks[12]=64;a.surface.green=36;
	r.setSettings(a);
};
run("VIEW-09","На отдельной библиотеке проверены Save, Update, Rename, запрет дубликата, Refresh и Delete. Кривая сохранена.",[&](EditorScene &s){
	QTemporaryDir folder;AT_REQUIRE(folder.isValid());
	RoadBuilder r;makeRoad(s,r);QWidget host;RoadPresetBar bar(&r,QDir(folder.path()),&host);bar.reload();
	AT_REQUIRE(bar.commitEdit(Edit::Create,"one.json","Forest",{},r.presetSettings()).isEmpty());
	const auto first=readPreset(folder);
	AT_REQUIRE(bar.picker()->count()==2 && bar.displayName()=="Forest");
	AT_REQUIRE(!bar.commitEdit(Edit::Create,"two.json","FOREST",{},r.presetSettings()).isEmpty());
	AT_REQUIRE(!QFileInfo::exists(folder.filePath("two.json")));
	setProfile(r,s.folder);
	AT_REQUIRE(bar.commitEdit(Edit::Update,"one.json","Forest",first,r.presetSettings()).isEmpty());
	const auto second=readPreset(folder);
	AT_REQUIRE(second!=first && second["settings"].toObject()==r.presetSettings());
	AT_REQUIRE(bar.commitEdit(Edit::Rename,"one.json","Trail",second,{}).isEmpty());
	bar.reload();const auto renamed=readPreset(folder);
	AT_REQUIRE(bar.displayName()=="Trail" && renamed["settings"]==second["settings"]);
	AT_REQUIRE(bar.commitEdit(Edit::Remove,"one.json","Trail",renamed,{}).isEmpty());
	AT_REQUIRE(!QFileInfo::exists(folder.filePath("one.json")) && bar.picker()->count()==1 && r.getNumPoints()==4);
});
run("VIEW-13","Два независимых экземпляра изменили один пресет. Update и Delete с устаревшим снимком отклонены.",[&](EditorScene &s){
	QTemporaryDir folder;AT_REQUIRE(folder.isValid());RoadBuilder r;makeRoad(s,r);
	QWidget host;RoadPresetBar a(&r,QDir(folder.path()),&host),b(&r,QDir(folder.path()),&host);
	a.reload();AT_REQUIRE(a.commitEdit(Edit::Create,"one.json","Trail",{},r.presetSettings()).isEmpty());
	const auto first=readPreset(folder);b.reload();
	AT_REQUIRE(b.commitEdit(Edit::Rename,"one.json","Trail 2",first,{}).isEmpty());
	const auto second=readPreset(folder);AT_REQUIRE(first!=second);
	for(auto op:{Edit::Update,Edit::Remove}){
		AT_REQUIRE(!a.commitEdit(op,"one.json","Trail",first,r.presetSettings()).isEmpty());
		AT_REQUIRE(readPreset(folder)==second);
	}
});
run("VIEW-07","На другой дороге применён записанный на диск пресет Decal + Terrain. Сверены все параметры, один Undo и Redo, родитель, замыкание и точки.",[&](EditorScene &s){
	QTemporaryDir folder;AT_REQUIRE(folder.isValid());RoadBuilder a,b;
	makeRoad(s,a);setProfile(a,s.folder);
	QWidget host;RoadPresetBar bar(&a,QDir(folder.path()),&host);bar.reload();
	AT_REQUIRE(bar.commitEdit(Edit::Create,"one.json","Forest",{},a.presetSettings()).isEmpty());
	const auto preset=readPreset(folder)["settings"].toObject();
	const auto path=makeRoad(s,b,3);auto t=b.getSettings();t.closed=true;b.setSettings(t);
	const auto parent=b.root_->getParent();const auto before=b.presetSettings();const auto curve=positions(path);
	AT_REQUIRE(before!=preset && b.applyPreset(preset).isEmpty());
	const auto verify=[&](const QJsonObject &expected){
		b.load_settings();
		AT_REQUIRE(b.getSettings().closed && b.presetSettings()==expected);
		AT_REQUIRE(b.root_->getParent()==parent && positions(path)==curve);
	};
	verify(preset);Undo::undo();verify(before);Undo::redo();verify(preset);
});
run("VIEW-08","Выбран пресет без активной дороги. После New Road, двух точек и чтения из ноды проверены настройки.",[&](EditorScene &s){
	RoadBuilder r;RoadSettings test;test.folder=s.folder;test.width=7;test.vertex_colors=true;
	const auto preset=test.presetJson();
	AT_REQUIRE(!r.hasRoad() && r.applyPreset(preset).isEmpty());
	const auto next=r.getSettings();r.createRoad(next);s.keep(r.root_);
	r.setAddingPoints(true);for(double x:{0.,10.})r.editor_.add_point({x,0.,20.},false);
	r.setAddingPoints(false);r.load_settings();
	AT_REQUIRE(r.getNumPoints()==2 && r.presetSettings()==preset);
});
run("VIEW-10","Дважды перенесены настройки двух реальных дорог. Проверены сохранность точек, родителя и независимого назначения карты.",[&](EditorScene &s){
	RoadBuilder a,b;makeRoad(s,a);auto path=makeRoad(s,b,3);
	const auto curve=positions(path);
	const auto parent=NodeDummy::create();s.keep(parent);b.root_->setWorldParent(parent);
	auto target=b.getSettings();target.new_terrain_layer=true;target.terrain_layer.clear();b.setSettings(target);
	for(int i:{0,1}){
		if(i)setProfile(a,s.folder);
		const auto copied=a.presetSettings();
		AT_REQUIRE(!copied.contains("terrain_layer") && !copied.contains("new_terrain_layer"));
		AT_REQUIRE(b.applyPreset(copied).isEmpty() && b.presetSettings()==copied);
		AT_REQUIRE(positions(path)==curve && b.root_->getParent()==parent && b.getSettings().new_terrain_layer);
	}
});
run("OBJ-10","Перебор .node в папке с одним и двумя ассетами. До и во время установки проверены замена, трансформ и отмена.",[](EditorScene &s){
	s.prepareFolder();ObjectPlacer p;
	const auto a=s.makePole("A");p.asset_=a;p.setEnabled(true);
	p.switch_asset(1);AT_REQUIRE(p.asset_.path==a.path);
	const auto b=s.makePole("B");p.switch_asset(1);AT_REQUIRE(p.asset_.path==b.path);
	SurfaceHit hit;hit.found=hit.allowed=true;hit.point={1.,2.,3.};
	AT_REQUIRE(p.place(hit) && p.drag_node_);const auto old=p.drag_node_;const auto mat=old->getWorldTransform();
	p.switch_asset(-1);const auto n=p.drag_node_;s.keep(n);p.end_drag();p.setEnabled(false);
	AT_REQUIRE(n!=old && n->getWorldTransform()==mat && p.asset_.path==a.path);
	Undo::undo();AT_REQUIRE(!isNodeAlive(n));Undo::redo();AT_REQUIRE(isNodeAlive(n));
});

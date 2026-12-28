run("WIRE-07","Шесть опор, два Pattern, Start, End, Corner и по два изолятора. Сверены реальные ассеты на открытой линии, петле и после повторного размыкания.",[](EditorScene &s){
	s.prepareFolder();WireBuilder w;WireSettings settings;
	settings.pole_on_ground=false;settings.folder=s.folder;
	for(auto role:{WIRE_POLE_START,WIRE_POLE_PATTERN,WIRE_POLE_PATTERN,WIRE_POLE_CORNER,WIRE_POLE_END,WIRE_POLE_INSULATOR}){
		const auto asset=s.makePole("part"+QString::number(settings.pole_parts.size()));
		WirePolePart part;
		part.role=role;part.source=QString::fromUtf8(asset.path.get());part.source_kind=asset.kind;part.source_name=asset.name;
		settings.pole_parts.append(part);
	}
	w.createLine(settings);s.keep(w.root_);
	AT_REQUIRE(w.setFolderFromDisk(dataPath()+s.folder));w.setAddingPoints(true);
	int index=0;
	for(const auto &pt:{QPointF(0,0),QPointF(10,0),QPointF(20,0),QPointF(25,10),QPointF(15,20),QPointF(0,20)})
		AT_REQUIRE(w.editor_.add_point({pt.x(),pt.y(),20.},index++==3));
	w.setAddingPoints(false);
	for(bool closed:{false,true,false}){
		auto params=w.getSettings();params.closed=closed;
		w.setSettings(params);AT_REQUIRE(w.generate() && w.getNumPoles()==6);
		const QVector<int> expected=closed?QVector<int>{1,2,1,3,2,1}:QVector<int>{0,1,2,3,1,4};
		for(int j=0;j<6;++j){
			const auto pole=w.poles_node()->getChild(j);
			AT_REQUIRE(QString::fromUtf8(pole->getData("artist_tool_wire_pole"))==settings.pole_parts[expected[j]].source);
			QSet<int> pins;
			for(int k=0;k<pole->getNumChildren();++k){
				const auto pin=pole->getChild(k);
				if(!pin->hasData("artist_tool_wire_insulator"))continue;
				AT_REQUIRE(QString::fromUtf8(pin->getData("artist_tool_wire_insulator"))==settings.pole_parts[5].source);
				pins.insert(QByteArray(pin->getData("artist_tool_wire_insulator_point")).toInt());
			}
			AT_REQUIRE(pins==QSet<int>({1,2}));
		}
		AT_REQUIRE(w.getWires().size()==(closed?12:10));
	}
});
lineTest("WIRE-23","Материал применён и сброшен. Проверены поворот UV на 90°, удвоение ширины и длины повтора при неизменных вершинах.",[&](WireBuilder &w,EditorScene &){
	materialCheck(w,w.mesh_node()->getChild(0));
	auto settings=w.getSettings();settings.shape=WIRE_SHAPE_RIBBON;
	const auto geometry=[&](float factor,float degrees){
		settings.uv_length=factor;settings.uv_width=factor;settings.uv_rotation=degrees;
		w.setSettings(settings);AT_REQUIRE(w.generate() && !w.getWires().empty());
		const auto &span=w.getWires().first();
		auto mesh=Mesh::create();const int index=mesh->addSurface("uv");
		addWireGeometry(span,w.look(),span.from,mesh,index);
		AT_REQUIRE(mesh->getNumTexCoords0(0)==mesh->getNumVertex(0) && mesh->getNumVertex(0)>5);
		return mesh;
	};
	const auto first=geometry(1.f,0.f),second=geometry(2.f,90.f);
	AT_REQUIRE(first->getNumVertex(0)==second->getNumVertex(0));
	for(int i=0;i<first->getNumVertex(0);++i){
		const auto a=first->getTexCoord0(i,0),b=second->getTexCoord0(i,0);
		AT_REQUIRE(nearValue(b.x,-a.y*.5,.001) && nearValue(b.y,a.x*2.,.001));
		AT_REQUIRE(first->getVertex(i,0)==second->getVertex(i,0));
	}
});
// Test both kinds of ownership with the same checks for the output and Undo.
const auto removeCurve=[](WireBuilder &w,EditorScene &scene,const QVector<NodePtr> &external){
	const NodePtr root=w.root_,holder=w.mesh_node();
	AT_REQUIRE(w.getNumPieces()==1 && isNodeAlive(holder));
	const auto piece=holder->getChild(0);
	const auto pose=piece->getWorldTransform();
	const auto id=w.getLineId();
	const QDir folder(dataPath()+scene.folder);
	const auto files=folder.entryList({"*.mesh"},QDir::Files);
	AT_REQUIRE(files.size()==1 && w.removeLineCurve());
	const auto group=piece->getParent();
	AT_REQUIRE(group && group!=holder);scene.keep(group);
	AT_REQUIRE(!isNodeAlive(root) && isNodeAlive(piece) && piece->isShowInEditorEnabled());
	AT_REQUIRE(piece->getWorldTransform()==pose && group->getNumChildren()==(external.isEmpty()?4:1));
	AT_REQUIRE(QFileInfo::exists(folder.filePath(files.first())));
	Undo::undo();
	AT_REQUIRE(isNodeAlive(root) && !isNodeAlive(group) && piece->getParent()==holder);
	AT_REQUIRE(w.selectLine(id) && w.getNumPoles()==3 && w.removeLine(true));
	AT_REQUIRE(!isNodeAlive(root) && !isNodeAlive(piece) && !QFileInfo::exists(folder.filePath(files.first())));
	for(const auto &n:external)AT_REQUIRE(isNodeAlive(n) && !n->getParent());
};
lineTest("WIRE-27","Снятие кривой сохранило геометрию, Undo вернул линию. Полное удаление убрало файл. В Connect Poles все три внешних столба целы.",[&](WireBuilder &w,EditorScene &s){
	removeCurve(w,s,{});
	connectPoles(s,[&](WireBuilder &link,const auto &posts,auto){
		AT_REQUIRE(link.generate());removeCurve(link,s,posts);
	});
});
lineTest("WIRE-08","После смены Forward/Up проверены локальные оси опор. Reset Turns и Undo не сдвигают точку.",[](WireBuilder &w,EditorScene &){
	auto opt=w.getSettings();opt.pole_forward=AXIS_X_POSITIVE;opt.pole_up=AXIS_Y_POSITIVE;
	w.setSettings(opt);w.resetPoleTurns();AT_REQUIRE(w.generate() && w.getNumPoles()==3);
	const auto pole=w.poles_node()->getChild(1)->getWorldTransform();
	AT_REQUIRE(pole.getColumn3(0).x>.99 && pole.getColumn3(1).z>.99);
	const auto pt=w.editor_.getPathNode()->getChild(1);const auto pos=pt->getWorldPosition();
	const auto tilted=Math::translate(pos)*Math::rotateZ(47.);
	pt->setWorldTransform(tilted);w.resetPoleTurns();
	AT_REQUIRE(pt->getWorldTransform()!=tilted && pt->getWorldPosition()==pos);
	Undo::undo();AT_REQUIRE(pt->getWorldTransform()==tilted && pt->getWorldPosition()==pos);
});
lineTest("WIRE-19","Проверены центральное ребро Ribbon с изгибом ±10 см, плоские концы, поворот сечения и Random.",[](WireBuilder &w,EditorScene &){
	auto opt=w.getSettings();opt.shape=WIRE_SHAPE_RIBBON;opt.sag=0;opt.min_segments=8;opt.ribbon_center_edge=true;
	const auto section=[&](float bend,float angle,bool random=false){
		opt.ribbon_bend=bend;opt.rotation=angle;opt.random_rotation=random;
		w.setSettings(opt);AT_REQUIRE(w.generate() && !w.getWires().empty());
		const auto &span=w.getWires().first();
		auto mesh=Mesh::create();const int surface=mesh->addSurface("test");
		addWireGeometry(span,w.look(),span.from,mesh,surface);
		const int rows=span.samples.size();AT_REQUIRE(rows>=9 && mesh->getNumVertex(surface)==3*rows);
		for(int j:{0,rows/2,rows-1}){
			const auto d=mesh->getVertex(3*j+1)-.5f*(mesh->getVertex(3*j)+mesh->getVertex(3*j+2));
			const auto f=wireFrame(span,span.distances[j]);
			AT_REQUIRE(nearValue(Math::dot(d,f.up),j==rows/2?bend:0.,.002));
		}
		return Math::normalize(mesh->getVertex(2)-mesh->getVertex(0));
	};
	const auto a=section(.1f,0),b=section(-.1f,90),c=section(.1f,0,true);
	AT_REQUIRE(std::abs(Math::dot(a,b))<.01 && c!=a);
});
const auto customMesh=[](WireSettings &opt,EditorScene &s){
	const auto mesh=s.primitiveMesh();opt.shape=WIRE_SHAPE_MESH;
	opt.mesh_source=QString::fromUtf8(mesh.path.get());opt.mesh_kind=mesh.kind;opt.mesh_name=mesh.name;
};
lineTest("WIRE-17","Сетка провода построена из секций .mesh. Проверены ось, масштаб, Mesh Angle, материал и изменение числа копий.",[&](WireBuilder &w,EditorScene &s){
	auto opt=w.getSettings();customMesh(opt,s);opt.sag=0;
	const auto generate=[&](float scale,AxisDirection axis,float angle){
		opt.mesh_scale=scale;opt.mesh_forward=axis;opt.mesh_angle=angle;
		w.setSettings(opt);AT_REQUIRE(w.generate() && w.getNumPieces()==1);
		const auto mesh=checked_ptr_cast<ObjectMeshStatic>(w.mesh_node()->getChild(0));
		AT_REQUIRE(mesh && mesh->getNumSurfaces()>0 && mesh->getMaterial(0));
		auto data=mesh->getMeshForceRAM();AT_REQUIRE(data && data->getNumSurfaces()>0);
		return data->getNumIndices(0);
	};
	const int n=generate(1.f,AXIS_Y_POSITIVE,0);
	const int small=generate(.5f,AXIS_Y_POSITIVE,15);
	const int other=generate(1.f,AXIS_X_POSITIVE,45);
	if(!(n>0 && small>n && other>n))throw std::runtime_error(QString("indices %1/%2/%3").arg(n).arg(small).arg(other).toStdString());
});
lineTest("WIRE-24","Проверены wire_lod1, треугольники, минимальные и максимальные дистанции обеих поверхностей. Mesh сохраняет собственную структуру.",[&](WireBuilder &w,EditorScene &s){
	auto opt=w.getSettings();opt.shape=WIRE_SHAPE_TUBE;opt.min_segments=48;
	opt.lod=true;opt.lod_factor=4;opt.lod_distance=42;opt.lod_fade=5;opt.visible_distance=111;opt.fade_distance=8;
	w.setSettings(opt);AT_REQUIRE(w.generate() && w.getNumPieces()==1);
	const auto tube=checked_ptr_cast<ObjectMeshStatic>(w.mesh_node()->getChild(0));
	AT_REQUIRE(tube && tube->getNumSurfaces()==2);
	const int coarse=tube->findSurface("wire_lod1"),fine=1-coarse;AT_REQUIRE(coarse>=0);
	const auto data=tube->getMeshForceRAM();AT_REQUIRE(data && data->getNumSurfaces()==2);
	AT_REQUIRE(data->getNumIndices(coarse)>0 && data->getNumIndices(coarse)<data->getNumIndices(fine));
	AT_REQUIRE(tube->getMaxVisibleDistance(fine)==42 && tube->getMaxFadeDistance(fine)==5);
	AT_REQUIRE(tube->getMinVisibleDistance(coarse)==42 && tube->getMinFadeDistance(coarse)==5);
	AT_REQUIRE(tube->getMaxVisibleDistance(coarse)==111 && tube->getMaxFadeDistance(coarse)==8);
	customMesh(opt,s);w.setSettings(opt);AT_REQUIRE(w.generate() && w.getNumPieces()==1);
	const auto custom=checked_ptr_cast<ObjectMeshStatic>(w.mesh_node()->getChild(0));
	AT_REQUIRE(custom && custom->getNumSurfaces()==1 && custom->findSurface("wire_lod1")<0);
});

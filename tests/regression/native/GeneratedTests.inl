// Objects and paths are private to each call. The same assets go through the
// normal importer, baker, generator and editor history as in the actual panel.
const auto bake=[&](const char *id,const char *detail,auto test){
	run(id,detail,[&](EditorScene &s){
		// A plane has a single projection depth. Side faces of a box
		// overlap the footprint at a range of Z values.
		s.prepareFolder();const auto asset=s.primitiveMesh(QString::fromLatin1(id)=="BAKE-09");
		const auto mesh=[&](const char *name){
			auto o=ObjectMeshStatic::create(asset.path.get());
			AT_REQUIRE(o && o->getNumSurfaces()>0);
			o->setName(name);
			o->setWorldPosition({10.,10.,10000.});
			Undo::apply(new ::UnigineEditor::CreateNodesAction(o));s.keep(o);
			return o;
		};
		const auto high=mesh("e2e_high"),low=mesh("e2e_low");
		const auto material=high->getMaterial(0);const auto pose=high->getWorldTransform();
		std::vector<BakeCore::BakeGroup> groups{{{high},{low}}};
		BakeCore::Settings settings;settings.resolution=64;settings.supersamples=1;
		settings.outputName="e2e";settings.bakeNormal=settings.bakeShading=false;
		const auto progress=[](int,const char *){return true;};
		const auto result=BakeCore::bake(groups,settings,progress,[](const auto &existing){return existing.empty();});
		if(!result.success)throw std::runtime_error(result.error.get());
		const auto file=QString::fromUtf8(result.albedoPath.get());
		AT_REQUIRE(file==s.folder+"/e2e_alb.png" && result.shadingPath.empty() && result.normalPath.empty() && result.emissionPath.empty());
		AT_REQUIRE(QImage(dataPath()+file).size()==QSize(64,64));
		AT_REQUIRE(AssetManager::importAssetSync(result.albedoPath.get()));
		test(groups,settings,result,progress);
		AT_REQUIRE(high->getMaterial(0)==material && high->getWorldTransform()==pose);
	});
};
const auto fileBytes=[](const String &p){
	QFile file(dataPath()+QString::fromUtf8(p.get()));
	AT_REQUIRE(file.open(QIODevice::ReadOnly));
	return file.readAll();
};
bake("BAKE-01","Выполнены трассировка High → Low, создание и импорт Albedo 64 × 64 и назначение материала. High не изменён.",
	[](const auto &g,auto,BakeCore::Result result,auto){
		const auto low=g[0].lows.front();const auto old=low->getMaterial(0);
		BakeCore::assignMaterial(g,result);
		AT_REQUIRE(!result.materialPath.empty() && low->getMaterial(0) && low->getMaterial(0)!=old);
		AT_REQUIRE(QFileInfo(dataPath()+QString::fromUtf8(result.materialPath.get())).size()>0);
	});
bake("BAKE-07","Создана чёрная Skew Mask. Проверены конфликт с назначением Low, отказ, применение, Undo, Redo и повторное использование.",
	[&](const auto &g,auto settings,const auto &first,auto progress){
		const auto low=g[0].lows.front();
		String error;
		const auto mask=BakeCore::createSkewMask(low,64,error);
		AT_REQUIRE(!mask.empty() && error.empty());
		const auto before=fileBytes(mask);
		const auto black=QImage::fromData(before);
		AT_REQUIRE(black.size()==QSize(64,64));
		for(int y=0;y<64;y++)for(int x=0;x<64;x++)AT_REQUIRE(qGray(black.pixel(x,y))==0);
		AT_REQUIRE(AssetManager::isAsset(mask.get()) || AssetManager::importAssetSync(mask.get()));
		verifySkew(low,first.albedoPath.get(),mask.get());
		AT_REQUIRE(BakeCore::createSkewMask(low,128,error)==mask && fileBytes(mask)==before);
		settings.useSkewMask=true;settings.outputName="masked";
		const auto result=BakeCore::bake(g,settings,progress,[](const auto &existing){return existing.empty();});
		AT_REQUIRE(result.success && fileBytes(mask)==before);
	});
bake("BAKE-09","Вложенная выключенная DecalMesh. Проверены исключение, две дистанции SP и совпадение явного и автоматического выбора по пикселям.",
	[&](const auto &g,auto settings,const auto &first,auto progress){
		const auto high=g[0].highs.front();
		const auto base=Materials::findManualMaterial("Unigine::decal_base");
		AT_REQUIRE(base);
		const char *tint=base->findParameter("albedo_color")>=0?"albedo_color":"albedo";
		AT_REQUIRE(base->findParameter(tint)>=0);
		const auto mat=base->inherit();
		mat->setParameterFloat4(tint,Math::vec4(1.f,0.f,0.f,1.f));
		const auto decal=DecalMesh::create(high->getMeshPath());AT_REQUIRE(decal);
		decal->setParent(high);decal->setPosition({0.,0.,.04});decal->setName("artist_e2e_decal");
		decal->setMaterial(mat);decal->setRadius(.2f);decal->setOpacity(1.f);decal->setEnabled(false);
		World::updateSpatial();
		const auto clean=QImage::fromData(fileBytes(first.albedoPath));
		const auto render=[&]{
			const auto result=BakeCore::bake(g,settings,progress,[](const auto &){return true;});
			if(!result.success)throw std::runtime_error(result.error.get());
			return QImage::fromData(fileBytes(result.albedoPath));
		};
		AT_REQUIRE(render()==clean);
		settings.bakeDecals=true;settings.decalDistance=.01f;
		AT_REQUIRE(render()==clean);
		settings.decalDistance=.07f;settings.decalNodeIds={decal->getID()};
		const auto projected=render();AT_REQUIRE(projected.size()==clean.size());
		int red=0;
		for(int y=0;y<64;y++)for(int x=0;x<64;x++){
			const auto color=projected.pixel(x,y);
			red+=color!=clean.pixel(x,y) && qRed(color)>qGreen(color)+50;
		}
		AT_REQUIRE(red>20);
		settings.decalNodeIds.clear();AT_REQUIRE(render()==projected);
	});
bake("BAKE-08","Запечены четыре канала. Проверены отключённая и красная эмиссия, повтор только Normal 128 × 128 с четырьмя сэмплами и неизменность трёх остальных PNG.",
	[&](const auto &g,auto settings,const auto &,auto progress){
		const auto high=g[0].highs.front();
		const auto original=high->getMaterial(0);
		AT_REQUIRE(original && original->findState("emission")>=0);
		const auto mat=original->inherit();
		AT_REQUIRE(mat && mat->findParameter("emission_color")>=0);
		high->setMaterial(mat,0);
		settings.bakeShading=settings.bakeNormal=settings.bakeEmission=true;
		auto render=[&]{
			auto out=BakeCore::bake(g,settings,progress,[](const auto &){return true;});
			if(!out.success)throw std::runtime_error(out.error.get());
			return out;
		};
		mat->setState("emission",0);
		const auto dark=QImage::fromData(fileBytes(render().emissionPath));
		AT_REQUIRE(dark.size()==QSize(64,64));
		mat->setState("emission",1);
		mat->setParameterFloat4("emission_color",Math::vec4(1.f,0.f,0.f,1.f));
		if(mat->findParameter("emission_scale")>=0)mat->setParameterFloat("emission_scale",1.f);
		const auto all=render();
		high->setMaterial(original,0);
		const auto alb=fileBytes(all.albedoPath),sh=fileBytes(all.shadingPath),light=fileBytes(all.emissionPath);
		const auto lit=QImage::fromData(light);
		for(const auto &data:{alb,sh,light,fileBytes(all.normalPath)})
			AT_REQUIRE(QImage::fromData(data).size()==QSize(64,64));
		int red=0;
		for(int y=0;y<64;y++)for(int x=0;x<64;x++){
			AT_REQUIRE(qRed(dark.pixel(x,y))<3);
			red+=qRed(lit.pixel(x,y))>120 && qGreen(lit.pixel(x,y))<3;
		}
		AT_REQUIRE(red>100);
		settings.bakeAlbedo=settings.bakeShading=settings.bakeEmission=false;
		settings.resolution=128;settings.supersamples=4;
		const auto normal=render();
		AT_REQUIRE(normal.normalPath==all.normalPath && normal.albedoPath.empty() && normal.shadingPath.empty() && normal.emissionPath.empty());
		AT_REQUIRE(QImage::fromData(fileBytes(normal.normalPath)).size()==QSize(128,128));
		AT_REQUIRE(fileBytes(all.albedoPath)==alb && fileBytes(all.shadingPath)==sh && fileBytes(all.emissionPath)==light);
	});
run("BAKE-03","Две пары с совпадающими координатами и разными UV. После удаления и возврата второй группы каждая половина атласа получила только свой цвет.",[](EditorScene &s){
	s.prepareFolder();
	std::vector<BakeCore::BakeGroup> groups;
	for(int i:{0,1}){
		auto mesh=Mesh::create();mesh->addPlaneSurface("tile",1.f,1.f,1);
		AT_REQUIRE(mesh->getNumSurfaces()==1 && mesh->getNumTexCoords0(0)>0);
		for(int j=0;j<mesh->getNumTexCoords0(0);++j){
			auto uv=mesh->getTexCoord0(j,0);uv.x=(uv.x+i)*.5f;mesh->setTexCoord0(j,uv,0);
		}
		const auto file=(s.folder+"/tile"+QString::number(i)+".mesh").toUtf8();
		AT_REQUIRE(mesh->save((dataPath()+QString::fromUtf8(file)).toUtf8().constData()) && AssetManager::importAssetSync(file.constData()));
		auto part=[&](double z){
			auto node=ObjectMeshStatic::create(file.constData());
			AT_REQUIRE(node && node->getNumSurfaces()==1 && node->getMaterial(0));
			node->setWorldPosition({10.,10.,z});Undo::apply(new ::UnigineEditor::CreateNodesAction(node));s.keep(node);
			return node;
		};
		const auto high=part(10000.05),low=part(10000.);
		const auto mat=high->getMaterial(0)->inherit();AT_REQUIRE(mat && mat->findParameter("albedo_color")>=0);
		mat->setParameterFloat4("albedo_color",Math::vec4(i?0.f:1.f,i?1.f:0.f,0.f,1.f));high->setMaterial(mat,0);
		groups.push_back({{high},{low}});
	}
	BakeCore::Settings settings;settings.resolution=64;settings.supersamples=1;
	settings.outputName="paired";settings.bakeNormal=settings.bakeShading=false;
	const auto render=[&]{
		const auto out=BakeCore::bake(groups,settings,[](int,const char *){return true;},[](const auto &){return true;});
		AT_REQUIRE(out.success);
		QImage result(dataPath()+QString::fromUtf8(out.albedoPath.get()));
		AT_REQUIRE(result.size()==QSize(64,64));return result;
	};
	const auto second=groups.back();groups.pop_back();
	const auto first=render();groups.push_back(second);
	const auto both=render();
	for(int x:{8,16,24})for(int y:{8,32,55}){
		const auto left=both.pixel(x,y),right=both.pixel(x+32,y);
		AT_REQUIRE(left==first.pixel(x,y) && qRed(left)>120 && qGreen(left)<3 && qRed(right)<3 && qGreen(right)>120);
	}
});
bake("BAKE-11","На наклонённой High проверены все пиксели Normal до и после Invert G, окраска зон попаданий и смена направления лучей.",
	[&](const auto &g,auto settings,const auto &,auto progress){
		const auto high=g[0].highs.front();const auto pose=high->getWorldTransform();
		high->setWorldRotation(Math::quat(8.f,5.f,0.f));settings.bakeNormal=true;
		const auto render=[&]{
			const auto out=BakeCore::bake(g,settings,progress,[](const auto &){return true;});
			AT_REQUIRE(out.success);
			return std::make_pair(QImage::fromData(fileBytes(out.normalPath)),QImage::fromData(fileBytes(out.albedoPath)));
		};
		const auto original=render();
		settings.flipNormalY=true;const auto flip=render();
		settings.debugZones=true;const auto debug=render();
		settings.raysAlongShading=true;const auto shading=render();
		high->setWorldTransform(pose);
		AT_REQUIRE(original.first.size()==QSize(64,64) && flip.first.size()==original.first.size());
		AT_REQUIRE(flip.second==original.second && debug.second!=flip.second && debug.second.size()==QSize(64,64));
		int changed=0,hits=0;
		for(int y=0;y<64;y++)for(int x=0;x<64;x++){
			const auto a=original.first.pixel(x,y),b=flip.first.pixel(x,y),c=debug.second.pixel(x,y);
			AT_REQUIRE(qRed(a)==qRed(b) && qBlue(a)==qBlue(b) && std::abs(qGreen(a)+qGreen(b)-255)<=1);
			changed+=std::abs(qGreen(a)-qGreen(b))>5;
			hits+=(qRed(c)>245)+(qGreen(c)>245)+(qBlue(c)>245)==1;
		}
		AT_REQUIRE(changed>50 && hits>50 && shading!=debug);
	});
bake("BAKE-04","Сопоставлены _high/_low и _hp/_lp с разным регистром и порядком. Удаление одной High возвращает имя пропущенной Low и пустой результат.",
	[](const auto &g,auto,const auto &,auto){
		auto parts=g[0];
		auto hi=checked_ptr_cast<ObjectMeshStatic>(parts.highs.front()->clone());
		auto lo=checked_ptr_cast<ObjectMeshStatic>(parts.lows.front()->clone());
		AT_REQUIRE(hi && lo);
		hi->setName("Axle_hp");lo->setName("AXLE_lp");
		parts.highs.insert(parts.highs.begin(),hi);parts.lows.push_back(lo);
		std::vector<BakeCore::BakeGroup> groups;
		const auto missing=BakerWindow::groupByName(parts,groups);
		const bool valid=missing.isEmpty() && groups.size()==2 && groups[0].highs==g[0].highs && groups[0].lows==g[0].lows
			&& groups[1].highs.size()==1 && groups[1].highs.front()==hi && groups[1].lows.size()==1 && groups[1].lows.front()==lo;
		parts.highs.erase(parts.highs.begin());
		const auto failed=BakerWindow::groupByName(parts,groups);
		hi.deleteLater();lo.deleteLater();
		AT_REQUIRE(valid && failed==QStringList{"AXLE_lp"} && groups.empty());
	});
bake("BAKE-12","Проверено содержимое существующего PNG после отказа от перезаписи, затем подтверждены замена и повторный импорт.",
	[&](const auto &g,auto settings,const auto &first,auto progress){
		const auto before=fileBytes(first.albedoPath);
		settings.resolution=128;
		int prompts=0;bool correct=true;
		for(bool agree:{false,true}){
			const auto r=BakeCore::bake(g,settings,progress,[&](const auto &files){
				correct=correct && files.size()==1 && files.front()==first.albedoPath;
				++prompts;return agree;
			});
			AT_REQUIRE(r.cancelled!=agree && r.success==agree && correct);
			AT_REQUIRE((fileBytes(first.albedoPath)==before)!=agree);
			if(agree)AT_REQUIRE(AssetManager::reimportAssetSync(r.albedoPath.get()));
		}
		AT_REQUIRE(prompts==2);
	});
QString bakeStats;
bake("BAKE-18","Повтор запекания после Cancel.",[&](const auto &g,auto settings,const auto &first,auto){
	const auto original=fileBytes(first.albedoPath);
	const auto confirm=[](const auto &){return true;};
	settings.resolution=256;
	const auto cancelled=BakeCore::bake(g,settings,[](int progress,const char *){return progress<50;},confirm);
	AT_REQUIRE(cancelled.cancelled && fileBytes(first.albedoPath)==original);
	long long ram=0,vram=0;
	QVector<double> times;
	QByteArray previous;
	for(int i=0;i<3;i++){
		QElapsedTimer timer;timer.start();
		const auto result=BakeCore::bake(g,settings,[&](int,const char *){
			ram=std::max(ram,SystemInfo::getRamUsage());
			vram=std::max(vram,SystemInfo::getGpuVRamUsage());
			return true;
		},confirm);
		times.append(timer.nsecsElapsed()/1.e6);
		AT_REQUIRE(result.success && result.albedoPath==first.albedoPath);
		const auto current=fileBytes(result.albedoPath);
		AT_REQUIRE(i?current==previous:current!=original);
		previous=current;
	}
	std::sort(times.begin(),times.end());
	bakeStats=QString("Три запекания 256 × 256 после Cancel дали одинаковые PNG. Медиана %1 мс. Максимум по замерам в ходе Bake для процесса редактора — %2 МиБ RAM, %3 МиБ VRAM.")
		.arg(times[1],0,'f',2).arg(ram/1048576).arg(vram/1048576);
});
if(!bakeStats.isEmpty() && results_.value("BAKE-18").toObject()["status"]=="pass")
	record("BAKE-18","pass",bakeStats);
bake("BAKE-13","Отмена на границе записи и перед финальной заменой PNG. Исходные байты остаются неизменными.",
	[&](const auto &g,auto settings,const auto &first,auto){
		const auto before=fileBytes(first.albedoPath);
		settings.resolution=256;settings.bakeNormal=true;
		for(int stage:{92,99}){
			bool called=false;
			auto r=BakeCore::bake(g,settings,[&](int p,const char *){return p<stage;},[&](const auto &){called=true;return true;});
			AT_REQUIRE(r.cancelled && !r.success && !called && fileBytes(first.albedoPath)==before);
			AT_REQUIRE(!QFileInfo::exists(dataPath()+QString::fromUtf8(first.albedoPath.get()).replace("_alb.png","_n.png")));
		}
	});
bake("BAKE-17","Undo и Redo меняют материал Low, импортированный PNG и его байты сохраняются.",
	[&](const auto &g,auto,BakeCore::Result result,auto){
		const auto low=g[0].lows.front();const auto old=low->getMaterial(0);
		const auto png=fileBytes(result.albedoPath);
		BakeCore::assignMaterial(g,result);
		const auto next=low->getMaterial(0);AT_REQUIRE(next && next!=old);
		Undo::undo();AT_REQUIRE(low->getMaterial(0)==old && fileBytes(result.albedoPath)==png);
		Undo::redo();AT_REQUIRE(low->getMaterial(0)==next && fileBytes(result.albedoPath)==png);
	});
bake("BAKE-16","Пустой High и пустой Low отклонены без замены готовых текстур.",
	[&](const auto &g,auto settings,const auto &first,auto progress){
		const auto before=fileBytes(first.albedoPath);
		for(bool high:{true,false}){
			auto broken=g;
			if(high)broken.front().highs.clear();else broken.front().lows.clear();
			const auto result=BakeCore::bake(broken,settings,progress,[](const auto &){return true;});
			AT_REQUIRE(!result.success && !result.error.empty() && fileBytes(first.albedoPath)==before);
		}
	});
bake("BAKE-14","Текстура после назначения материалу High защищена от перезаписи. Результат исходного запекания цел.",
	[&](const auto &g,auto settings,BakeCore::Result first,auto progress){
		const auto before=fileBytes(first.albedoPath);
		BakeCore::assignMaterial(g,first);
		auto other=g;other.front().highs.swap(other.front().lows);
		auto retry=BakeCore::bake(other,settings,progress,[](const auto &){return true;});
		AT_REQUIRE(!retry.success && !retry.error.empty() && fileBytes(first.albedoPath)==before);
	});
run("COL-05","Созданы коллизии Box, Capsule и Cylinder. Повтор защищён от дублей. Изменён шаг, удаление и Undo сохраняют исходники.",[](EditorScene &s){
	auto parent=NodeDummy::create();parent->setName("build");
	int i=0;
	for(const char *name:{"box","capsule","cylinder"}){
		auto shape=Primitives::createBox(Math::vec3(2.f,2.f,4.f));
		auto data=Mesh::create();const bool copied=shape->getMesh(data)!=0;shape.deleteLater();
		AT_REQUIRE(copied && data->getNumSurfaces()==1);
		data->setSurfaceName(0,name);
		auto mesh=ObjectMeshDynamic::create(data);
		AT_REQUIRE(mesh && QByteArray(mesh->getSurfaceName(0))==name);
		mesh->setParent(parent);mesh->setPosition({5.*i++,0.,3.});
	}
	Undo::apply(new ::UnigineEditor::CreateNodesAction(parent));s.keep(parent);
	using namespace CollisionShapes;
	for(int steps:{1,3}){
		AT_REQUIRE(createBlockShapes(parent,steps).level==CollisionReport::MSG_SUCCESS);
		const auto group=blocksCollisions(parent);
		AT_REQUIRE(group && parent->getNumChildren()==4);
		AT_REQUIRE(createBlockShapes(parent,steps).level==CollisionReport::MSG_WARNING && parent->getNumChildren()==4);
		int box=0,cylinder=0,capsule=0;
		for(int j=0;j<group->getNumChildren();++j){
			auto holder=checked_ptr_cast<Object>(group->getChild(j));AT_REQUIRE(holder && holder->getBody());
			auto body=holder->getBody();
			for(int k=0;k<body->getNumShapes();++k){
				auto shape=body->getShape(k);
				if(auto b=checked_ptr_cast<ShapeBox>(shape)){++box;AT_REQUIRE(nearValue(b->getSize().z,4));}
				if(auto c=checked_ptr_cast<ShapeCylinder>(shape)){++cylinder;AT_REQUIRE(nearValue(c->getRadius(),1));}
				if(auto c=checked_ptr_cast<ShapeCapsule>(shape)){++capsule;AT_REQUIRE(nearValue(c->getRadius(),1));}
			}
		}
		AT_REQUIRE(box==1 && cylinder==1 && capsule==1);
		removeBlockShapes(parent);AT_REQUIRE(!blocksCollisions(parent) && parent->getNumChildren()==3);
		Undo::undo();AT_REQUIRE(blocksCollisions(parent)==group);
		Undo::redo();AT_REQUIRE(!blocksCollisions(parent));
	}
});
const auto bend=[&](const char *id,const char *detail,auto test){
	run(id,detail,[&](EditorScene &s){
		s.prepareFolder();
		const auto asset=s.primitiveMesh();const auto before=fileBytes(asset.asset_path);
		RoadBuilder r;
		auto path=makeRoad(s,r,3);
		moveTo(path->getChild(1),{10.,4.,20.});
		auto settings=r.getSettings();settings.output=ROAD_OUTPUT_BENT;
		for(auto role:{ROAD_BEND_START,ROAD_BEND_PATTERN,ROAD_BEND_END}){
			RoadBendPart part;part.role=role;part.source=QString::fromUtf8(asset.path.get());
			part.source_kind=asset.kind;part.source_name=asset.name;settings.bend_parts.append(part);
		}
		r.setSettings(settings);AT_REQUIRE(r.getFolder()==s.folder && r.generate());
		AT_REQUIRE(r.getNumPieces()==1 && r.getBend().copies.size()>3 && r.getBend().length>20.);
		test(r);
		AT_REQUIRE(fileBytes(asset.asset_path)==before);
	});
};
bend("ROAD-17","Реальная генерация Bent Mesh на изгибе с отдельными началом и концом. Сверены примыкания и длина.",[](RoadBuilder &r){
	const auto &b=r.getBend();
	AT_REQUIRE(b.copies.first().part==0 && b.copies.last().part==2 && nearValue(b.copies.first().start,0));
	for(int k=1;k<b.copies.size();++k){
		const auto &prev=b.copies[k-1];
		AT_REQUIRE(nearValue(b.copies[k].start,prev.start+prev.length,.001));
	}
	AT_REQUIRE(nearValue(b.copies.last().start+b.copies.last().length,b.length,.001));
});
bend("ROAD-18","Настройки длины и повтора секций, Mesh Angle, объединение поверхностей. Меш-источник сохранён.",[](RoadBuilder &r){
	const int before=r.getBend().copies.size();auto settings=r.getSettings();
	auto &part=settings.bend_parts[1];part.auto_length=false;part.length=1.f;part.count=2;
	settings.bend_mesh_angle=3.f;settings.bend_merge_materials=false;r.setSettings(settings);
	AT_REQUIRE(r.generate() && r.getBend().copies.size()>before);
	const auto count=checked_ptr_cast<Object>(r.mesh_node()->getChild(0))->getNumSurfaces();
	settings.bend_merge_materials=true;r.setSettings(settings);
	AT_REQUIRE(r.generate() && checked_ptr_cast<Object>(r.mesh_node()->getChild(0))->getNumSurfaces()<=count);
});

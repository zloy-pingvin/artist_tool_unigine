// Real Generate and Undo, including the on-disk cutout archive. Do not let
// any of the test roads find foliage belonging to the open scene.
const auto cutTest=[&](const char *id,const char *detail,auto test,bool complete=true){
	run(id,detail,[&](EditorScene &s){
		QTemporaryDir temp;AT_REQUIRE(temp.isValid());s.prepareFolder();
		CutoutFixture f;f.directory=temp.path();
		RoadBuilder r;r.cutout_fixture_=&f;makeRoad(s,r,3);
		f.roads.insert(r.getRoadId());
		auto settings=r.getSettings();settings.cut_clusters=true;settings.ground_offset=0;
		r.setSettings(settings);AT_REQUIRE(r.getFolder()==s.folder);
		auto group=NodeDummy::create();
		group->setName("artist_e2e_cluster_test");
		const auto mesh=s.primitiveMesh();
		for(int i:{0,1}){
			auto c=ObjectMeshCluster::create(mesh.path.get());
			AT_REQUIRE(c && c->getNumSurfaces()>0);
			c->setParent(group);c->setWorldPosition({10.,0.,20.});c->setEnabled(!i);
			f.clusters.append(c);
		}
		auto brush=ObjectMeshClutter::create(mesh.path.get());AT_REQUIRE(brush);
		brush->setParent(group);brush->setWorldPosition({10.,0.,20.});
		brush->setSizeX(12);brush->setSizeY(12);brush->setIntersection(true);
		brush->setCutoutInverse(0);brush->setCutoutIntersectionMask(4);f.clutters.append(brush);
		group->setSaveToWorldEnabledRecursive(true);group->setShowInEditorEnabledRecursive(true);
		Undo::apply(new ::UnigineEditor::CreateNodesAction(group));s.keep(group);
		test(r,f,checked_ptr_cast<ObjectMeshCluster>(f.clusters[0]),s);
	},complete);
};
const auto tree=[](const ObjectMeshClusterPtr &c,float x,float y,float z=0.f){
	auto m=Math::scale(1.f,.9f,1.1f);
	m.setColumn3(3,{x,y,z});c->setMeshTransform(c->addMeshTransform(),m);
	c->updateSpatialTree();World::updateSpatial();
	return m;
};
cutTest("CUT-02","После Generate проверены трансформы внутри и снаружи полосы и полностью отключённый кластер.",[&](RoadBuilder &r,CutoutFixture &f,const auto &c,EditorScene &){
	auto off=checked_ptr_cast<ObjectMeshCluster>(f.clusters[1]);
	const auto keep=tree(c,0,4);tree(c,0,0);const auto untouched=tree(off,0,0);
	AT_REQUIRE(r.generate() && c->getNumMeshes()==1 && c->getMeshTransform(0)==keep);
	AT_REQUIRE(!off->isEnabled() && off->getNumMeshes()==1 && off->getMeshTransform(0)==untouched);
});
cutTest("CUT-03","При ширине 4 м проверены четыре значения Margin от +1 до −2 и возврат всех экземпляров.",[&](RoadBuilder &r,CutoutFixture &,const auto &c,EditorScene &){
	for(float y:{.5f,1.5f,2.5f,3.5f})tree(c,0,y);
	for(int margin:{1,0,-1,-2}){
		auto opt=r.getSettings();opt.cut_margin=float(margin);r.setSettings(opt,false);
		AT_REQUIRE(r.generate() && c->getNumMeshes()==2-margin);
		for(int i=0;i<c->getNumMeshes();++i)AT_REQUIRE(c->getMeshTransform(i).getColumn3(3).y>2+margin);
	}
});
cutTest("CUT-04","Три уровня в одной XY. Проверено изменение Height с двух до четырёх метров.",[&](RoadBuilder &r,CutoutFixture &,const auto &c,EditorScene &){
	for(float z:{-3.f,0.f,3.f})tree(c,0,0,z);
	AT_REQUIRE(r.generate() && c->getNumMeshes()==2);
	for(int i=0;i<2;++i)AT_REQUIRE(nearValue(std::abs(c->getMeshTransform(i).getColumn3(3).z),3.));
	auto opt=r.getSettings();opt.cut_height=4;r.setSettings(opt,false);AT_REQUIRE(r.generate() && !c->getNumMeshes());
});
cutTest("CUT-05","Перенос дороги, выключение вырезания, Undo и Redo. Сверены исходные матрицы и количество экземпляров.",[&](RoadBuilder &r,CutoutFixture &,const auto &c,EditorScene &){
	const auto a=tree(c,0,0),b=tree(c,0,6);
	AT_REQUIRE(r.generate() && c->getNumMeshes()==1 && c->getMeshTransform(0)==b);
	const auto path=r.editor_.getPathNode();
	for(int i=0;i<3;++i)moveTo(path->getChild(i),{10.*i,6.,20.});
	AT_REQUIRE(r.generate() && c->getNumMeshes()==1 && c->getMeshTransform(0)==a);
	auto opt=r.getSettings();opt.cut_clusters=false;r.setSettings(opt,false);
	const auto both=[&]{
		AT_REQUIRE(c->getNumMeshes()==2);
		auto x=c->getMeshTransform(0),y=c->getMeshTransform(1);
		AT_REQUIRE((x==a && y==b)||(x==b && y==a));
	};
	AT_REQUIRE(r.generate());both();Undo::undo();
	AT_REQUIRE(c->getNumMeshes()==1 && c->getMeshTransform(0)==a);Undo::redo();both();
});
cutTest("CUT-08","После Generate проверены единственная служебная декаль, бит 27, видимый меш и возврат ручного бита после отключения.",[](RoadBuilder &r,CutoutFixture &f,const auto &,EditorScene &){
	auto c=checked_ptr_cast<ObjectMeshClutter>(f.clutters[0]);
	auto opt=r.getSettings();opt.cut_clusters=false;opt.cut_clutter=true;opt.cut_bit=27;r.setSettings(opt,false);
	const auto count=[&]{
		int n=0;for(int i=0;i<r.root_->getNumChildren();++i)n+=r.root_->getChild(i)->hasData(cutoutDecalKey);
		return n;
	};
	AT_REQUIRE(r.generate() && count()==1 && c->getCutoutIntersectionMask()==(4|(1<<27)));
	auto piece=checked_ptr_cast<Object>(r.mesh_node()->getChild(0));
	AT_REQUIRE(piece && !piece->hasData(cutoutDecalKey));
	const int mask=piece->getIntersectionMask(0);
	opt.cut_clutter=false;r.setSettings(opt,false);
	AT_REQUIRE(r.generate() && !count() && c->getCutoutIntersectionMask()==4);
	auto visible=checked_ptr_cast<Object>(r.mesh_node()->getChild(0));
	AT_REQUIRE(visible && visible->getIntersectionMask(0)==mask);
});
const auto recut=[&](const char *id,const char *detail,auto test){
	cutTest(id,detail,[&](RoadBuilder &r,CutoutFixture &f,const auto &c,EditorScene &s){
		RoadBuilder b;b.cutout_fixture_=&f;auto path=makeRoad(s,b,3);
		s.roots.move(s.roots.size()-1,0);
		for(int i=0;i<3;++i)moveTo(path->getChild(i),{10.*i,6.,20.});
		f.roads.insert(b.getRoadId());b.setSettings(r.getSettings());
		tree(c,0,0);tree(c,0,6);tree(c,0,10);
		AT_REQUIRE(r.generate() && b.getFolder()==s.folder && b.generate() && c->getNumMeshes()==1);
		const auto files=[&]{
			QMap<QString,QByteArray> data;QDir dir(dataPath()+s.folder);
			for(const auto &name:dir.entryList({"*.mesh","*.lmap"},QDir::Files)){
				QFile file(dir.filePath(name));AT_REQUIRE(file.open(QIODevice::ReadOnly));
				data.insert(name,file.readAll());
			}
			return data;
		};
		const auto before=files();AT_REQUIRE(before.size()>=3);
		const auto first=r.mesh_node()->getChild(0),second=b.mesh_node()->getChild(0);
		tree(c,1,0);tree(c,1,6);tree(c,1,10);
		RoadCutout batch;batch.fixture=&f;int roads=0;
		test(r,b,c,batch,roads);
		AT_REQUIRE(before==files() && isNodeAlive(first) && isNodeAlive(second));
		AT_REQUIRE(checked_ptr_cast<ObjectMeshClutter>(f.clutters[0])->getCutoutIntersectionMask()==4);
	});
};
QString recutStats;
recut("CUT-18","Три прохода Recut на 10 004 экземплярах.",[&](RoadBuilder &,RoadBuilder &,const auto &c,RoadCutout &batch,int &){
	for(int i=0;i<10000;++i){
		auto m=Math::scale(1.f,1.f,1.f);
		m.setColumn3(3,{(i%100)*.15f-7.5f,(i/100)*.01f+(i%2?12.f:0.f),0.f});
		c->setMeshTransform(c->addMeshTransform(),m);
	}
	c->updateSpatialTree();World::updateSpatial();
	AT_REQUIRE(c->getNumMeshes()==10004);
	QStringList series;
	QByteArray link;
	QStringList archives;
	auto peak=SystemInfo::getRamUsage();
	for(int i=0;i<3;i++){
		RoadCutout pass;pass.fixture=batch.fixture;int count=0;
		QElapsedTimer clock;clock.start();
		AT_REQUIRE(pass.prepareRecut(count) && count==2 && pass.commit());
		series.append(QString::number(clock.nsecsElapsed()/1.e6,'f',2));
		peak=std::max(peak,SystemInfo::getRamUsage());
		AT_REQUIRE(pass.removed==(i?0:5002) && pass.duplicates==0 && c->getNumMeshes()==5002);
		const QByteArray current(c->getData("artist_tool_cluster_cutout"));
		const auto files=QDir(pass.fixture->directory).entryList({"*.bin"},QDir::Files,QDir::Name);
		if(!i){link=current;archives=files;AT_REQUIRE(link.size()==64 && !files.empty());}
		else AT_REQUIRE(current==link && files==archives);
	}
	RoadCutout restore;restore.fixture=batch.fixture;
	QElapsedTimer clock;clock.start();
	AT_REQUIRE(restore.prepareRestoreAll() && restore.restored==5004 && !restore.already_visible && restore.commit());
	const auto duration=clock.nsecsElapsed();
	AT_REQUIRE(c->getNumMeshes()==10006);
	Undo::undo();
	AT_REQUIRE(c->getNumMeshes()==5002 && QByteArray(c->getData("artist_tool_cluster_cutout"))==link);
	Undo::redo();
	AT_REQUIRE(c->getNumMeshes()==10006 && QByteArray(c->getData("artist_tool_cluster_cutout")).isEmpty());
	recutStats=QString("10 004 видимых и 2 в архиве. Убрано 5002 / 0 / 0 за %1 мс. RAM до %2 МиБ. Restore All вернул 5004 за %3 мс. После Undo и Redo на месте 10 006.")
		.arg(series.join(" / ")).arg(peak/1048576).arg(duration/1.e6,0,'f',2);
});
if(!recutStats.isEmpty() && results_.value("CUT-18").toObject()["status"]=="pass")
	record("CUT-18","pass",recutStats);
recut("CUT-11","После дорисовки Recut двух дорог удалил только новые деревья в полосах. Байты мешей и исходный бит клаттера сохранились.",[](RoadBuilder &,RoadBuilder &,const auto &c,RoadCutout &batch,int &roads){
	AT_REQUIRE(batch.prepareRecut(roads) && roads==2 && batch.removed==2 && batch.commit());
	AT_REQUIRE(c->getNumMeshes()==2);
	for(int i=0;i<2;++i)AT_REQUIRE(nearValue(c->getMeshTransform(i).getColumn3(3).y,10.));
});
recut("CUT-12","После Recut найден один дубль. Повторный запуск ничего не вырезал. Отключение на двух дорогах восстановило шесть уникальных экземпляров.",[&](RoadBuilder &r,RoadBuilder &b,const auto &c,RoadCutout &batch,int &roads){
	tree(c,0,0);AT_REQUIRE(batch.prepareRecut(roads) && roads==2 && batch.duplicates==1 && batch.commit());
	RoadCutout again;again.fixture=batch.fixture;
	AT_REQUIRE(again.prepareRecut(roads) && again.removed==0 && !again.duplicates && again.commit());
	auto opt=r.getSettings();opt.cut_clusters=false;r.setSettings(opt);b.setSettings(opt);
	AT_REQUIRE(r.generate() && b.generate() && c->getNumMeshes()==6);
	QSet<QPair<int,int>> points;
	for(int i=0;i<6;++i){
		const auto v=c->getMeshTransform(i).getColumn3(3);points.insert({int(v.x),int(v.y)});
	}
	AT_REQUIRE(points.size()==6);
});
recut("CUT-19","Generate и Recut на двух живых дорогах. Restore All вернул три дерева, пропустил видимую копию, сохранил дорисовку. Повтор, Undo, Redo и последующий Recut прошли.",[&](RoadBuilder &r,RoadBuilder &b,const auto &c,RoadCutout &batch,int &roads){
	AT_REQUIRE(batch.prepareRecut(roads) && roads==2 && batch.removed==2 && batch.commit());
	const auto linkKey="artist_tool_cluster_cutout";
	const auto indexKey="artist_tool_cluster_cutout_index";
	const QByteArray link(c->getData(linkKey)), index(c->getData(indexKey));
	AT_REQUIRE(link.size()==64 && !index.isEmpty());
	tree(c,0,0); // already restored by a merge
	tree(c,2,10); // painted outside the cut since the last Recut
	const auto check=[&](bool restored){
		QSet<QPair<int,int>> points{{0,10},{1,10},{2,10},{0,0}};
		if(restored){points.insert({1,0});points.insert({0,6});points.insert({1,6});}
		AT_REQUIRE(c->getNumMeshes()==points.size());
		for(int i=0;i<c->getNumMeshes();++i){
			const auto m=c->getMeshTransform(i);
			const auto v=m.getColumn3(3);
			AT_REQUIRE(points.remove({int(v.x),int(v.y)}) && v.z==0.f);
			AT_REQUIRE(nearValue(m.m00,1.) && nearValue(m.m11,.9) && nearValue(m.m22,1.1));
		}
		AT_REQUIRE(QByteArray(c->getData(linkKey))==(restored?QByteArray():link));
		AT_REQUIRE(QByteArray(c->getData(indexKey))==(restored?QByteArray():index));
		AT_REQUIRE(r.hasRoad() && b.hasRoad() && r.getSettings().cut_clusters && b.getSettings().cut_clusters);
	};
	RoadCutout restore;restore.fixture=batch.fixture;
	AT_REQUIRE(restore.prepareRestoreAll() && restore.restored==3 && restore.already_visible==1);
	check(false);
	AT_REQUIRE(restore.commit());check(true);
	RoadCutout again;again.fixture=batch.fixture;
	AT_REQUIRE(again.prepareRestoreAll() && !again.restored && again.commit());check(true);
	Undo::undo();check(false);
	Undo::redo();check(true);
	RoadCutout recut;recut.fixture=batch.fixture;
	AT_REQUIRE(recut.prepareRecut(roads) && roads==2 && recut.removed==4 && recut.commit());
	AT_REQUIRE(c->getNumMeshes()==3);
	Undo::undo();check(true);
});
cutTest("CUT-20","Две дороги на одном участке. При недоступном втором архиве оба кластера сохранены. После возврата архива восстановлено по одному экземпляру, включая отключённый кластер.",[&](RoadBuilder &r,CutoutFixture &f,const auto &c,EditorScene &s){
	RoadBuilder other;other.cutout_fixture_=&f;makeRoad(s,other,3);s.roots.move(s.roots.size()-1,0);
	f.roads.insert(other.getRoadId());other.setSettings(r.getSettings());
	auto b=checked_ptr_cast<ObjectMeshCluster>(f.clusters[1]);b->setEnabled(true);
	const auto aTree=tree(c,0,0),bTree=tree(b,1,0);
	RoadCutout batch;batch.fixture=&f;int roads=0;
	AT_REQUIRE(batch.prepareRecut(roads) && roads==2 && batch.removed==2 && batch.commit());
	const auto key="artist_tool_cluster_cutout";
	const QByteArray aLink(c->getData(key)),bLink(b->getData(key));
	AT_REQUIRE(!aLink.isEmpty() && !bLink.isEmpty() && aLink!=bLink);
	b->setEnabled(false);
	b->removeData(key);
	RoadCutout unlinked;unlinked.fixture=&f;
	AT_REQUIRE(!unlinked.prepareRestoreAll() && !unlinked.error.isEmpty() && !c->getNumMeshes() && !b->getNumMeshes());
	b->setData(key,bLink.constData());
	b->removeData("artist_tool_cluster_cutout_index"); // legacy archive
	const auto file=QDir(f.directory).filePath(QString::fromLatin1(bLink)+".bin");
	AT_REQUIRE(QFile::rename(file,file+".hidden"));
	RoadCutout broken;broken.fixture=&f;
	const bool ok=broken.prepareRestoreAll();
	AT_REQUIRE(QFile::rename(file+".hidden",file));
	AT_REQUIRE(!ok && !broken.error.isEmpty() && !c->getNumMeshes() && !b->getNumMeshes());
	AT_REQUIRE(QByteArray(c->getData(key))==aLink && QByteArray(b->getData(key))==bLink);
	RoadCutout restore;restore.fixture=&f;
	AT_REQUIRE(restore.prepareRestoreAll() && restore.restored==2 && restore.commit());
	AT_REQUIRE(c->getNumMeshes()==1 && c->getMeshTransform(0)==aTree && !b->isEnabled());
	AT_REQUIRE(b->getNumMeshes()==1 && b->getMeshTransform(0)==bTree);
	Undo::undo();
	AT_REQUIRE(!c->getNumMeshes() && !b->getNumMeshes());
	AT_REQUIRE(QByteArray(c->getData(key))==aLink && QByteArray(b->getData(key))==bLink);
});
recut("CUT-15","Архив тестового кластера временно недоступен. Команда отклонена до записи, ссылка и все экземпляры сохранены.",[](RoadBuilder &,RoadBuilder &,const auto &c,RoadCutout &batch,int &roads){
	const auto key="artist_tool_cluster_cutout";
	const QByteArray link(c->getData(key));AT_REQUIRE(!link.isEmpty());
	const auto file=QDir(batch.fixture->directory).filePath(QString::fromLatin1(link)+".bin");
	AT_REQUIRE(QFile::rename(file,file+".hidden"));
	const bool ok=batch.prepareRecut(roads);
	AT_REQUIRE(QFile::rename(file+".hidden",file));
	AT_REQUIRE(!ok && !batch.error.isEmpty() && c->getNumMeshes()==4 && QByteArray(c->getData(key))==link);
});
const auto recutReload=[&](bool repainted){
cutTest(repainted?"FILES-06":"CUT-14",repainted
	?"Повторная покраска двух кластеров, дубли, Recut, запись и загрузка слоя, восстановление всех трансформов. Один проект и одна сборка."
	:"Recut двух дорог вернул оба кластера за один Undo. После Redo слой сохранён и перечитан. Из архивов восстановлены обе пары.",[&](RoadBuilder &r,CutoutFixture &f,const auto &c,EditorScene &s){
	RoadBuilder other;other.cutout_fixture_=&f;auto path=makeRoad(s,other,3);s.roots.move(s.roots.size()-1,0);
	for(int i=0;i<3;++i)moveTo(path->getChild(i),{10.*i,6.,20.});
	f.roads.insert(other.getRoadId());other.setSettings(r.getSettings());
	auto b=checked_ptr_cast<ObjectMeshCluster>(f.clusters[1]);b->setEnabled(true);
	for(const auto &n:{c,b}){tree(n,0,0);tree(n,0,6);tree(n,0,10);}
	RoadCutout batch;batch.fixture=&f;int roads=0;
	AT_REQUIRE(batch.prepareRecut(roads) && roads==2 && batch.removed==4 && batch.commit());
	const auto key="artist_tool_cluster_cutout";
	auto link=QByteArray(c->getData(key));AT_REQUIRE(!link.isEmpty());
	Undo::undo();
	for(const auto &n:{c,b})AT_REQUIRE(n->getNumMeshes()==3 && QByteArray(n->getData(key)).isEmpty());
	Undo::redo();
	for(const auto &n:{c,b})AT_REQUIRE(n->getNumMeshes()==1 && QByteArray(n->getData(key))==link);
	if(repainted){
		for(const auto &n:{c,b}){tree(n,0,0);tree(n,1,6);tree(n,1,10);}
		RoadCutout edited;edited.fixture=&f;
		AT_REQUIRE(edited.prepareRecut(roads) && roads==2 && edited.duplicates==2 && edited.commit());
		link=QByteArray(c->getData(key));AT_REQUIRE(!link.isEmpty());
		RoadCutout next;next.fixture=&f;
		AT_REQUIRE(next.prepareRecut(roads) && !next.duplicates && !next.removed && next.commit());
	}
	const auto file=(s.folder+"/foliage.node").toUtf8();
	AT_REQUIRE(World::saveNodes(file.constData(),f.clusters));
	AT_REQUIRE(AssetManager::isAsset(file.constData()) || AssetManager::importAssetSync(file.constData()));
	CutoutFixture saved;saved.directory=f.directory;
	AT_REQUIRE(World::loadNodes(file.constData(),saved.clusters));
	for(const auto &node:saved.clusters){
		s.keep(node);node->setSaveToWorldEnabled(true);node->setShowInEditorEnabled(true);
	}
	AT_REQUIRE(saved.clusters.size()==2);
	Undo::apply(new ::UnigineEditor::CreateNodesAction(saved.clusters));
	for(const auto &node:saved.clusters){
		AT_REQUIRE(QByteArray(node->getData(key))==link);
		auto copy=checked_ptr_cast<ObjectMeshCluster>(node);
		AT_REQUIRE(copy && copy->getNumMeshes()==(repainted?2:1) && copy->isEnabled());
		for(int i=0;i<copy->getNumMeshes();++i)AT_REQUIRE(copy->getMeshTransform(i).getColumn3(3).y==10.f);
	}
	RoadCutout all;all.fixture=&saved;
	AT_REQUIRE(all.prepareRestoreAll() && all.restored==(repainted?6:4) && all.commit());
	for(const auto &node:saved.clusters){
		const auto copy=checked_ptr_cast<ObjectMeshCluster>(node);
		AT_REQUIRE(copy->getNumMeshes()==(repainted?5:3) && QByteArray(node->getData(key)).isEmpty());
	}
	Undo::undo();
	for(const auto &node:saved.clusters)AT_REQUIRE(QByteArray(node->getData(key))==link);
	for(const auto &root:{r.root_,other.root_}){
		RoadCutout restore;restore.fixture=&saved;
		if(!restore.prepare(root))throw std::runtime_error(restore.error.toStdString());
		AT_REQUIRE(restore.restored==(repainted && root==other.root_?4:2));AT_REQUIRE(restore.commit());
	}
	for(const auto &n:saved.clusters){
		auto copy=checked_ptr_cast<ObjectMeshCluster>(n);AT_REQUIRE(copy && copy->getNumMeshes()==(repainted?5:3));
		AT_REQUIRE(QByteArray(copy->getData(key)).isEmpty());
		QSet<QPair<int,int>> expected{{0,0},{0,6},{0,10}};
		if(repainted){expected.insert({1,6});expected.insert({1,10});}
		for(int i=0;i<copy->getNumMeshes();++i){
			const auto m=copy->getMeshTransform(i);
			const auto v=m.getColumn3(3);
			AT_REQUIRE(expected.remove({int(v.x),int(v.y)}) && v.z==0.f);
			AT_REQUIRE(nearValue(m.m00,1.) && nearValue(m.m11,.9) && nearValue(m.m22,1.1));
		}
	}
},!repainted);
};
recutReload(false);
recutReload(true);
cutTest("CUT-16","Подготовка восстановления без подтверждения оставила сцену без изменений. После подтверждения вернулся только экземпляр без владельца.",[&](RoadBuilder &r,CutoutFixture &f,const auto &c,EditorScene &s){
	tree(c,0,1.5f);const auto orphan=tree(c,0,3.f);
	AT_REQUIRE(r.generate() && c->getNumMeshes()==1);
	auto dummy=NodeDummy::create();s.keep(dummy);
	auto moved=r.cutout_;for(auto &v:moved.vertices)v.y+=2.;
	RoadCutout overlap;overlap.fixture=&f;
	AT_REQUIRE(overlap.prepare(dummy,&moved,&r.getSettings()) && overlap.commit() && !c->getNumMeshes());
	dummy->removeData("artist_tool_road_cutout_owner");
	Undo::apply(new RemoveNodesAction(dummy));
	{
		RoadCutout cancel;cancel.fixture=&f;
		AT_REQUIRE(cancel.prepare({}) && cancel.restored==1);
	}
	AT_REQUIRE(!c->getNumMeshes());
	RoadCutout repair;repair.fixture=&f;
	AT_REQUIRE(repair.prepare({}) && repair.restored==1 && repair.commit());
	AT_REQUIRE(c->getNumMeshes()==1 && c->getMeshTransform(0)==orphan);
});

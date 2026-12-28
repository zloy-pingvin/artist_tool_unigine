// Use a real indexed .node in the private directory so the reference has
// to be found on disk, even while no second instance exists in the world.
const auto sharedAssets=[&](EditorScene &s,QString &timings){
	s.prepareFolder();const auto pole=s.makePole();
	RoadBuilder road;makeRoad(s,road,3);AT_REQUIRE(road.getFolder()==s.folder);
	WireSettings opt;opt.pole_on_ground=false;WirePolePart part;
	part.source=QString::fromUtf8(pole.path.get());part.source_kind=pole.kind;part.source_name=pole.name;
	opt.pole_parts.append(part);
	WireBuilder wire;wire.createLine(opt);s.keep(wire.root_);
	AT_REQUIRE(wire.setFolderFromDisk(dataPath()+s.folder) && wire.getFolder()==s.folder);
	for(int i=0;i<3;++i)wire.editor_.add_point({10.*i,5.,20.},false);
	wire.setAddingPoints(false);
	auto timed=[&](const QString &phase){
		QElapsedTimer timer;timer.start();
		AT_REQUIRE(road.generate() && road.getNumPieces()==1);
		const double r=timer.nsecsElapsed()*1.e-6;timer.restart();
		AT_REQUIRE(wire.generate() && wire.getNumPieces()==1);
		timings+=QString(" %1 · %2 / %3 мс.").arg(phase).arg(r,0,'f',1).arg(timer.nsecsElapsed()*1.e-6,0,'f',1);
	};
	timed("Первый");
	auto dummy=NodeDummy::create();s.keep(dummy);s.saveNode(dummy,"consumer");
	timed("Повтор");
	const auto consumers=(s.folder+"/consumer.node").toUtf8();
	Vector<NodePtr> refs;
	refs.append(road.mesh_node()->getChild(0));refs.append(wire.mesh_node()->getChild(0));
	const auto files=QDir(dataPath()+s.folder).entryList({"*.mesh"},QDir::Files);
	AT_REQUIRE(files.size()==2);
	QMap<QString,QByteArray> before;
	for(const auto &file:files){
		const auto full=s.folder+"/"+file;
		before[full]=fileBytes(full.toUtf8().constData());
	}
	AT_REQUIRE(World::saveNodes(consumers.constData(),refs));
	AT_REQUIRE(AssetManager::reimportAssetSync(consumers.constData()));
	auto rs=road.getSettings();rs.width=6.;road.setSettings(rs);
	auto ws=wire.getSettings();ws.thickness=.16f;wire.setSettings(ws);
	timed("После изменения внешнего .node");
	AT_REQUIRE(QDir(dataPath()+s.folder).entryList({"*.mesh"},QDir::Files).size()==4);
	AT_REQUIRE(road.removeRoad(true) && wire.removeLine(true));
	for(auto it=before.cbegin();it!=before.cend();++it)AT_REQUIRE(fileBytes(it.key().toUtf8().constData())==it.value());
	Vector<NodePtr> loaded;AT_REQUIRE(World::loadNodes(consumers.constData(),loaded));
	for(const auto &node:loaded)s.keep(node);
	AT_REQUIRE(loaded.size()==2);
	for(const auto &node:loaded){
		const auto mesh=checked_ptr_cast<ObjectMeshStatic>(node);
		AT_REQUIRE(mesh && mesh->getNumSurfaces()>0 && mesh->getMaterial(0));
	}
};
run("FILES-02","Общие .mesh дороги и проводов не изменены при повторной генерации и удалении. Ссылки загружены из .node. Второй мир не открывался.",[&](EditorScene &s){
	QString unused;sharedAssets(s,unused);
},false);
QString timings;
run("FILES-07","Замер времени Road и Wires.",[&](EditorScene &s){sharedAssets(s,timings);});
if(results_.value("FILES-07").toObject().value("status")=="pass")
	record("FILES-07","pass","Generate Road / Wires в текущем проекте. Оба общих файла защищены."+timings);
run("FILES-04","Экспорт прерван на втором куске из-за занятого пути. Первый файл восстановлен побайтно. Проверена операция записи Generate.",[&](EditorScene &s){
	s.prepareFolder();
	auto mesh=[](float size){
		auto box=Primitives::createBox(Math::vec3(size,1.f,1.f));auto m=Mesh::create();
		const bool ok=box->getMesh(m)!=0;box.deleteLater();AT_REQUIRE(ok);return m;
	};
	const auto first=assetFile(s.folder,"block",0),second=assetFile(s.folder,"block",1);
	const auto original=mesh(1.f);AT_REQUIRE(original->save((dataPath()+first).toUtf8().constData()));
	AT_REQUIRE(AssetManager::importAssetSync(first.toUtf8().constData()));
	const auto before=fileBytes(first.toUtf8().constData());
	// The importer is paused. The second file belongs to someone else.
	AT_REQUIRE(QFile::copy(dataPath()+first,dataPath()+second));
	MeshFileHistory history;QStringList written;QString error;
	const bool ok=writeMeshFiles(s.folder,"block",{mesh(2.f),mesh(3.f)},history,written,error);
	AT_REQUIRE(AssetManager::isAsset(second.toUtf8().constData()) || AssetManager::importAssetSync(second.toUtf8().constData()));
	AT_REQUIRE(!ok && written.size()==1 && error.contains(second));
	for(const auto &path:{first,second})AT_REQUIRE(fileBytes(path.toUtf8().constData())==before);
});

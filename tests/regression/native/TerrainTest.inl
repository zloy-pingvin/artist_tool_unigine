namespace RoadLayer {
	void raiseTestBase(const UGUID &id, std::function<void(bool)> done);
	bool interruptTestWrite(const NodePtr &root,const LandscapeLayerMapPtr &layer);
	bool testJournalEmpty(const QString &id);
}
// A fresh terrain at a remote location in the test world. Leave all the
// existing maps, if any, alone. Real draws and saves finish across frames.
bool Regression::startTerrain(QObject *owner,std::function<void(const QJsonObject &)> done)
{
	if(requested_.isEmpty() || !terrainCases.contains(requested_.first()))return false;
	struct Run
	{
		EditorScene scene;
		CutoutFixture vegetation;
		QTemporaryDir archive;
		ObjectMeshClusterPtr cluster;
		NodePtr piece,group;
		RoadBuilder road,side;
		QVector<double> junction;
		ObjectLandscapeTerrainPtr terrain;
		LandscapeLayerMapPtr base,layer;
		NodePtr removed;
		QString error,guid;
		QJsonObject results;
		QStringList requested;
		QElapsedTimer elapsed;
		QElapsedTimer generating;
		QVector<qint64> saved,unchanged;
		long long peakRam=0;
		int stage=0;
		double height=0.;
		::UnigineEditor::Selector *previous=nullptr;
		bool hadDefault=false;
		bool raised=false;
		QByteArray original;
		QByteArray originalRemovals;
		bool hadRemovals=false;
		void result(const QString &id,const QString &text,const char *status="pass")
		{
			if(requested.contains(id))results.insert(id,QJsonObject{{"status",status},{"note",text}});
		}
		void findLayer()
		{
			Vector<NodePtr> maps;
			World::getNodesByType(Node::LANDSCAPE_LAYER_MAP,maps);
			for(const auto &n:maps){
				if(!isNodeAlive(n) || n==base)continue;
				const auto l=checked_ptr_cast<LandscapeLayerMap>(n);
				if(!l || !l->getGUID().isValid())continue;
				const auto path=QString::fromUtf8(FileSystem::getAbsolutePath(l->getGUID()).get());
				if(QFileInfo(path).absolutePath()!=QDir(dataPath()+scene.folder).absolutePath())continue;
				scene.keep(n);
				if(!layer)layer=l;
			}
		}
		double read(double y,double x=32.)
		{
			auto f=LandscapeFetch::create();
			f->setUses(0);f->setUsesHeight(true);
			AT_REQUIRE(f->fetchForce(Math::Vec2(10000.+x,10000.+y)) && f->isIntersection());
			return f->getPosition().z;
		}
		double mask(int index,double y)
		{
			auto f=LandscapeFetch::create();
			f->setUses(0);f->setUsesHeight(true);f->setUsesMask(index,true);
			AT_REQUIRE(f->fetchForce(Math::Vec2(10032.,10000.+y)) && f->isIntersection());
			return f->getMask(index);
		}
		void verify(double z,bool compressed=true)
		{
			AT_REQUIRE(layer && layer->isInit() && !layer->hasData("artist_tool_road_pending"));
			auto meta=LandscapeMapFileSettings::create();
			AT_REQUIRE(meta->load(layer->getGUID()) && meta->isCompressed()==compressed);
			AT_REQUIRE(!meta->isEnabledHeightTextureCompression() && !meta->isEnabledOpacityHeightTextureCompression());
			AT_REQUIRE(meta->getResolution().x==512 && meta->isEnabledHeight() && meta->isEnabledOpacityHeight());
			const auto actual=read(32.);
			if(!nearValue(actual,z,.035))throw std::runtime_error(QString("Z %1 m, expected %2 m").arg(actual).arg(z).toStdString());
			AT_REQUIRE(nearValue(read(12.),height,.01));
		}
		// Isolated from the rest of the terrain suite. Only convert the
		// disposable layer found in this run's own asset directory.
		void convertMap(bool lossy)
		{
			QTemporaryDir cache;AT_REQUIRE(cache.isValid());
			auto codec=LandscapeMapFileCompression::create();
			codec->setGUID(layer->getGUID());
			codec->setCacheDirectory(cache.path().toUtf8().constData());
			if(lossy){
				codec->setCompressorAll(Landscape::COMPRESSOR_TYPE_JACKALLESS);
				codec->setEnabledHeightTextureCompression(true);
				AT_REQUIRE(codec->compress(true));
			}else AT_REQUIRE(codec->decompress(true));
		}
		void rejectWrite(bool readOnly)
		{
			const auto path=QString::fromUtf8(FileSystem::getAbsolutePath(layer->getGUID()).get());
			AT_REQUIRE(QFileInfo(path).absolutePath()==QDir(dataPath()+scene.folder).absolutePath());
			QFile file(path);AT_REQUIRE(file.open(QIODevice::ReadOnly));
			const auto before=file.readAll();file.close();AT_REQUIRE(!before.isEmpty());
			AT_REQUIRE(road.measure_terrain());
			RoadLayer::Plan plan;
			const auto perms=file.permissions();
			if(readOnly)AT_REQUIRE(file.setPermissions(QFileDevice::ReadOwner|QFileDevice::ReadUser));
			const bool accepted=plan.prepare(road.root_,&road.terrain_,guid,scene.folder);
			if(readOnly)AT_REQUIRE(file.setPermissions(perms));
			AT_REQUIRE(!accepted && !plan.error.isEmpty());
			AT_REQUIRE(file.open(QIODevice::ReadOnly) && file.readAll()==before);
		}
		void verifyColors(bool enabled)
		{
			AT_REQUIRE(road.getNumPieces()==1);
			const auto piece=checked_ptr_cast<DecalMesh>(road.mesh_node()->getChild(0));AT_REQUIRE(piece);
			const auto mesh=piece->getMeshForceRAM();AT_REQUIRE(mesh && mesh->getNumSurfaces()>0);
			const auto &grid=road.getGrid();
			AT_REQUIRE(!grid.masks.isEmpty() && mesh->getNumColors()==grid.masks.size());
			bool varied=false;
			for(int i=0;i<grid.masks.size();++i){
				const auto white=Math::vec4(1.f,1.f,1.f,1.f);
				if(!Math::compare(grid.masks[i],white,.01f))varied=true;
				AT_REQUIRE(Math::compare(mesh->getColor(i),enabled?grid.masks[i]:white,.005f));
			}
			AT_REQUIRE(varied);
		}
	};
	auto a=std::make_shared<Run>();
	a->requested=requested_;
	Vector<NodePtr> layers;
	World::getNodesByType(Node::LANDSCAPE_LAYER_MAP,layers);
	if(Landscape::getActiveTerrain() || layers.size()){
		for(const auto &id:a->requested)a->result(id,"В мире уже есть Terrain или LMap. Существующий рельеф не затронут.","blocked");
		done(a->results);return true;
	}
	a->previous=Selection::copySelector();Selection::clear();Undo::reset();
	a->hadDefault=World::hasData(RoadLayer::worldKey);
	a->original=QByteArray(World::getData(RoadLayer::worldKey));
	a->hadRemovals=World::hasData("artist_tool_road_removed_profiles");
	a->originalRemovals=QByteArray(World::getData("artist_tool_road_removed_profiles"));
	a->road.on_message=[p=a.get()](int,const QString &text){if(!text.isEmpty())p->error=text;};
	a->side.on_message=a->road.on_message;
	auto *timer=new QTimer(owner);timer->setInterval(100);a->elapsed.start();
	QObject::connect(timer,&QTimer::timeout,timer,[a,timer,owner,done]{
		if(a->generating.isValid())a->peakRam=std::max(a->peakRam,SystemInfo::getRamUsage());
		if(qApp->property("artist_tool_landscape_busy").toBool())return;
		auto &r=a->road;
		try{
			AT_REQUIRE(World::isLoaded() && QByteArray(World::getPath())=="empty_cpp.world");
			AT_REQUIRE(a->stage>=0);
			AT_REQUIRE(a->elapsed.elapsed()<45000);
			if(a->stage==0){
				a->scene.prepareFolder();
				const auto file=(a->scene.folder+"/base.lmap").toUtf8();
				auto creator=LandscapeMapFileCreator::create();
				creator->setResolution(Math::ivec2(512,512));creator->setPath(file.constData());
				AT_REQUIRE(creator->run(true));
				auto settings=LandscapeMapFileSettings::create();
				AT_REQUIRE(settings->load(FileSystem::getGUID(file.constData())));
				settings->setEnabledHeight(true);settings->setEnabledOpacityHeight(true);settings->setEnabledAlbedo(false);
				for(int i:{3,12}){
					settings->setEnabledMask(i,true);settings->setEnabledOpacityMask(i,true);
					settings->setMaskBlending(i,Landscape::ALPHA_BLEND);
				}
				AT_REQUIRE(settings->apply());
				a->terrain=ObjectLandscapeTerrain::create();a->terrain->setActiveTerrain(true);
				a->base=LandscapeLayerMap::create();a->base->setParent(a->terrain);
				a->base->setPath(file.constData());a->base->setSize(Math::Vec2(64.,64.));
				a->base->setHeightScale(1);a->base->setOrder(0);a->base->setIntersection(true);
				a->base->setWorldPosition({10000.,10000.,0.});
				Undo::apply(new ::UnigineEditor::CreateNodesAction(a->terrain));a->scene.keep(a->terrain);
				++a->stage;return;
			}
			if(!a->base->isInit())return;
			if(a->stage==1){
				a->height=a->read(32.);
				AT_REQUIRE(RoadLayer::worldDefault().isEmpty());
				RoadSettings s;s.output=ROAD_OUTPUT_TERRAIN;s.terrain_mode=TerrainMode::Full;s.new_terrain_layer=true;
				s.width=6;s.folder=a->scene.folder;s.surface.enabled=true;s.surface.green=s.surface.blue=0;
				s.surface.curves[0]={{-1,0},{-.6,25},{.6,25},{1,0}};
				r.createRoad(s);a->scene.keep(r.root_);
				for(double x:{10012.,10032.,10052.})r.editor_.add_point({x,10032.,a->height},false);
				r.rebuild_grid();
				AT_REQUIRE(r.getFolder()==a->scene.folder && r.getSettings().terrain_layer.isEmpty());
				RoadLayer::Plan foreign;
				AT_REQUIRE(r.measure_terrain());
				AT_REQUIRE(!foreign.prepare(r.root_,&r.terrain_,QString::fromUtf8(a->base->getGUID().makeString().get()),a->scene.folder));
				AT_REQUIRE(!foreign.error.isEmpty() && !RoadLayer::hasBinding(r.root_));
				a->result("LAND-06","Нижний слой не предложен по умолчанию. Запись без назначения слоя отклонена, привязка не создана.");
				AT_REQUIRE(r.generate(512));a->findLayer();
				a->guid=r.getSettings().terrain_layer;
				AT_REQUIRE(a->layer && !a->guid.isEmpty() && r.getNumPieces()==1 && r.mesh_node()->getChild(0)->getType()==Node::DECAL_MESH);
				++a->stage;return;
			}
			if(!a->layer->isInit())return;
			if(a->stage==2){
				a->verify(a->height+.25);
				if(a->requested.contains("LAND-03")){
					RoadBuilderPage page(nullptr,true);
					auto &preview=*page.builder_;
					preview.set_road(r.root_);
					page.refresh_resolution(true);
					AT_REQUIRE(page.resolution_row_->isHidden());
					preview.settings_.terrain_layer.clear();
					page.refresh_resolution(true);
					const int index=page.resolution_->findData(4096);
					AT_REQUIRE(!page.resolution_row_->isHidden() && index>0);
					AT_REQUIRE(page.resolution_->itemText(0).contains("512") && page.resolution_->itemText(index).contains("4096"));
					const auto hint=page.resolution_->itemData(index,Qt::ToolTipRole).toString();
					AT_REQUIRE(hint.contains("64") && hint.contains(RoadLayer::texelSizeText(64./4096,64./4096)));
					AT_REQUIRE(page.map_size_->text().contains(RoadLayer::texelSizeText(64./512,64./512)));
					preview.forget_removed_road(r.root_);
					a->result("LAND-03","Auto и 4K для реальных 64 м. Сверены подсказки, плотность и скрытие выбора разрешения для готовой карты.");
				}
				if(a->requested.contains("LAND-18") || a->requested.contains("LAND-19")){
					QFile file(QString::fromUtf8(FileSystem::getAbsolutePath(a->layer->getGUID()).get()));
					AT_REQUIRE(file.open(QIODevice::ReadOnly));const auto before=file.readAll();file.close();
					const auto original=r.mesh_node()->getChild(0);
					const auto reject=[&](const char *id){
						a->error.clear();
						AT_REQUIRE(!r.generate() && !a->error.isEmpty());
						AT_REQUIRE(!qApp->property("artist_tool_landscape_busy").toBool() && r.mesh_node()->getChild(0)==original);
						AT_REQUIRE(!before.isEmpty() && file.open(QIODevice::ReadOnly) && file.readAll()==before);file.close();
						a->result(id,"Generate отклонён до записи. Сохранены исходная декаль, привязка и все байты LMap. "+a->error);
						a->error.clear();
					};
					if(a->requested.contains("LAND-19")){
						const auto scale=a->layer->getHeightScale();
						a->layer->setHeightScale(scale*2);reject("LAND-19");a->layer->setHeightScale(scale);
					}
					if(a->requested.contains("LAND-18")){
						const auto end=r.editor_.getPathNode()->getChild(2);
						const auto position=end->getWorldPosition();
						moveTo(end,{10070.,10042.,a->height});r.rebuild_grid();
						reject("LAND-18");
						moveTo(end,position);r.rebuild_grid();
					}
					AT_REQUIRE(r.getSettings().terrain_layer==a->guid);a->verify(a->height+.25);
				}
				if(a->requested.contains("LAND-26")){
					AT_REQUIRE(a->requested.size()==1);
					for(int row=0;row<5;row++){
						const double y=10038.+row*5.;
						for(double x:{row%2?10006.:10058.,row%2?10058.:10006.})
							AT_REQUIRE(r.editor_.add_point({x,y,a->height},true));
					}
					r.rebuild_grid();AT_REQUIRE(r.getLength()>300);
					auto s=r.getSettings();s.width=3;s.terrain_mode=TerrainMode::Off;
					r.setSettings(s,false);timer->setInterval(10);
					a->stage=60;
				}
			}
			if(a->stage>=60 && a->stage<=66){
				if(a->stage>60){
					const bool repeat=(a->stage%2)==0;
					(repeat?a->unchanged:a->saved).append(a->generating.elapsed());
					const double dz=a->saved.size()%2?-.20:.25;
					a->verify(a->height+dz);
					AT_REQUIRE(r.getSettings().terrain_layer==a->guid && QDir(dataPath()+a->scene.folder).entryList({"*.lmap"},QDir::Files).size()==2);
				}
				if(a->stage<66){
					if(a->stage%2==0){
						auto s=r.getSettings();const double cm=a->saved.size()%2?25.:-20.;
						s.surface.curves[0]={{-1,0},{-.6,cm},{.6,cm},{1,0}};r.setSettings(s,false);
					}
					a->generating.start();AT_REQUIRE(r.generate());++a->stage;return;
				}
				std::sort(a->saved.begin(),a->saved.end());std::sort(a->unchanged.begin(),a->unchanged.end());
				const auto bytes=QFileInfo(QString::fromUtf8(FileSystem::getAbsolutePath(a->layer->getGUID()).get())).size();
				AT_REQUIRE(bytes>0 && a->saved.size()==3 && a->unchanged.size()==3);
				a->result("LAND-26",QString("Дорога %1 м, LMap 512², %2 байт. Медиана трёх записей %3 мс, трёх повторов %4 мс. Максимум по замерам RAM %5 МиБ. Высоты стабильны.")
					.arg(r.getLength(),0,'f',1).arg(bytes).arg(a->saved[1]).arg(a->unchanged[1]).arg(a->peakRam/1048576));
			}
			if(a->stage==2){
				if(a->requested.contains("LAND-23")){
					AT_REQUIRE(a->requested.size()==1 && RoadLayer::interruptTestWrite(r.root_,a->layer));
					a->stage=44;return;
				}
				if(a->requested.contains("LAND-21")){
					AT_REQUIRE(a->requested.size()==1);
					a->convertMap(false);a->stage=40;return;
				}
				a->result("LAND-01","Decal + Terrain записал LMap 512. Контроль высоты на дороге и вне полосы через LandscapeFetch.");
				RoadSettings next;next.output=ROAD_OUTPUT_TERRAIN;next.resolveTerrainLayer();
				AT_REQUIRE(next.terrain_layer==a->guid);
				RoadBuilder fresh;QTemporaryDir tmp;AT_REQUIRE(tmp.isValid());
				QWidget host;RoadPresetBar bar(&fresh,QDir(tmp.path()),&host);bar.reload();
				AT_REQUIRE(fresh.applyPreset(RoadSettings{}.presetJson()).isEmpty());
				bar.refresh();AT_REQUIRE(bar.picker()->currentIndex()==0 && bar.displayName()!=bar.picker()->itemText(0));
				auto def=fresh.getSettings();def.output=ROAD_OUTPUT_TERRAIN;fresh.setSettings(def);
				AT_REQUIRE(fresh.getSettings().terrain_layer==a->guid);
				a->result("VIEW-11","Default и Restore Defaults различаются. При переходе на Decal + Terrain выбран GUID уже созданной карты.");
				if(a->requested.contains("LAND-08")){
					const auto path=QString::fromUtf8(FileSystem::getAbsolutePath(a->layer->getGUID()).get());
					QFile file(path);AT_REQUIRE(file.open(QIODevice::ReadOnly));const auto before=file.readAll();file.close();
					r.setView(ROAD_VIEW_TERRAIN);AT_REQUIRE(r.measure_terrain());
					for(auto field:{&RoadSmoothing::distance,&RoadSmoothing::strength,&RoadSmoothing::sensitivity}){
						const double value=r.getSettings().smoothing.*field;
						r.setSmoothing(field,value*.8,false);
						r.update_terrain(true);
						AT_REQUIRE(!r.visible_terrain_.target.isEmpty());
						for(int i=0;i<64 && (r.terrain_dirty_ || r.terrain_filter_dirty_ || !r.terrain_.pending.isEmpty());++i)
							r.update_terrain(false);
						AT_REQUIRE(!r.terrain_dirty_ && !r.terrain_filter_dirty_ && r.terrain_.pending.isEmpty());
						AT_REQUIRE(!r.visible_terrain_.target.isEmpty() && r.terrain_error_.isEmpty());
						r.setSmoothing(field,value,false);
					}
					AT_REQUIRE(file.open(QIODevice::ReadOnly) && file.readAll()==before);file.close();
					a->result("LAND-08","Distance, Strength и Sensitivity. Предпросмотр остаётся доступным, выборка завершается. Файл LMap не изменился.");
				}
				if(a->requested.contains("SURF-17"))a->verifyColors(false);
				auto s=r.getSettings();s.terrain_mode=TerrainMode::Off;s.vertex_colors=a->requested.contains("SURF-17");
				s.surface.curves[0]={{-1,0},{-.6,-20},{.6,-20},{1,0}};
				r.setSettings(s,false);AT_REQUIRE(r.generate());
				++a->stage;return;
			}
			if(a->stage==3){
				a->verify(a->height-.20);
				if(a->requested.contains("SURF-17")){
					a->verifyColors(true);
					a->result("SURF-17","Сопоставлены RGB каждого цвета меша декали и масок профиля. Без записи цвета белые, маски и рельеф остаются рабочими.");
				}
				AT_REQUIRE(r.getSettings().terrain_layer==a->guid && QDir(dataPath()+a->scene.folder).entryList({"*.lmap"},QDir::Files).size()==2);
				a->result("LAND-04","Новая конфигурация подхватила существующую карту, повторная генерация не создала другую. Перезагрузка с привязкой отдельно не проверена.","partial");
				a->result("SURF-01","С Terrain Smoothing Off при повторной генерации получен заданный профиль −20 см.");
				Undo::undo();++a->stage;return;
			}
			if(a->stage==4){a->verify(a->height+.25);Undo::redo();++a->stage;return;}
			if(a->stage==5){
				a->verify(a->height-.20);
				a->result("LAND-20","Для lossless проверены высоты после записи, Undo и Redo, формат сжатия и завершение журнала.");
				Undo::undo();Undo::redo();++a->stage;return;
			}
			if(a->stage==6){
				a->verify(a->height-.20);
				a->result("LAND-22","Проверена очередь Undo и Redo без промежуточного ожидания. Итоговый рельеф совпал, запись завершена.");
				RoadLayer::raiseTestBase(a->base->getGUID(),[a](bool ok){a->raised=ok;});
				++a->stage;return;
			}
			if(a->stage==7){
				a->height+=.6;
				AT_REQUIRE(a->raised && nearValue(a->read(12.),a->height,.01));
				r.refreshGround();AT_REQUIRE(r.generate());++a->stage;return;
			}
			if(a->stage==8){
				a->verify(a->height-.20);AT_REQUIRE(r.generate());++a->stage;return;
			}
			if(a->stage==40){
				a->verify(a->height+.25,false);
				auto s=r.getSettings();s.surface.curves[0]={{-1,0},{-.6,-20},{.6,-20},{1,0}};
				r.setSettings(s,false);AT_REQUIRE(r.generate());++a->stage;return;
			}
			if(a->stage==41){
				a->verify(a->height-.20,false);Undo::undo();++a->stage;return;
			}
			if(a->stage==42){
				a->verify(a->height+.25,false);
				a->rejectWrite(true);a->convertMap(true);++a->stage;return;
			}
			if(a->stage==44){
				a->verify(a->height+.25,false);
				AT_REQUIRE(!RoadLayer::testJournalEmpty(a->guid));
				r.refreshGround();AT_REQUIRE(r.generate());++a->stage;return;
			}
			if(a->stage==45){
				a->verify(a->height+.25);
				AT_REQUIRE(RoadLayer::testJournalEmpty(a->guid));
				a->result("LAND-23","После распаковки оставлена запись только в журнале на диске. Повторный Generate восстановил lossless и очистил журнал. Процесс не перезапускался.","partial");
			}else if(a->stage==43){
				auto meta=LandscapeMapFileSettings::create();
				AT_REQUIRE(meta->load(a->layer->getGUID()) && meta->isCompressed() && meta->isEnabledHeightTextureCompression());
				a->rejectWrite(false);
				a->result("LAND-21","Высоты +25 → −20 → +25 см при Generate и Undo без сжатия. Запись в read-only и lossy отклонена, файлы не изменились.");
			}else if(a->stage>=12 && a->stage<=19){
				const QScopedValueRollback<const CutoutFixture *> fixture(RoadCutout::removalFixture,&a->vegetation);
				const bool restored=a->stage==13 || a->stage==15 || a->stage==17 || a->stage==18;
				AT_REQUIRE(isNodeAlive(a->removed)==restored);
				AT_REQUIRE(a->cluster && a->cluster->getNumMeshes()==(restored?0:1));
				AT_REQUIRE(QByteArray(a->cluster->getData("artist_tool_cluster_cutout")).isEmpty()!=restored);
				a->verify(restored?a->height-.20:a->height);
				if(a->stage==12 || a->stage==14 || a->stage==16){Undo::undo();++a->stage;return;}
				if(a->stage==13){
					Undo::begin();Undo::apply(new RemoveNodesAction(a->removed));Undo::commit();++a->stage;return;
				}
				if(a->stage==15){Undo::redo();++a->stage;return;}
				if(a->stage==17){
					a->removed->setEnabled(false);
					a->group=NodeDummy::create();
					Undo::apply(new ::UnigineEditor::CreateNodesAction(a->group));a->scene.keep(a->group);
					Vector<NodePtr> nodes;nodes.append(a->removed);
					Undo::apply(new ::UnigineEditor::ReparentNodesAction(nodes,a->group));++a->stage;return;
				}
				if(a->stage==18){
					AT_REQUIRE(a->removed->getParent()==a->group && !a->removed->isEnabledSelf());
					Undo::begin();Undo::apply(new RemoveNodesAction(a->group));Undo::commit();++a->stage;return;
				}
				a->result("LAND-24","Дерево, архив выреза и высота проверены вместе после удаления через Road и иерархию, Undo, Redo, переноса и удаления родителя отключённой дороги.");
			}else a->verify((a->stage==53 || a->stage==26)?a->height:a->height-.20);
			if(a->stage==9){
				a->result("LAND-07","Поднят нижний слой на 60 см. После двух Generate профиль сохраняет глубину 20 см относительно новой поверхности.");
				const auto before=r.getSettings().surface.curves[1];
				r.active_=true;
				r.setProfileCapture(1,false);r.capture_profile_point({10032.,10028.,0.});
				AT_REQUIRE(r.hasProfileStart());r.setProfileCapture(-1);AT_REQUIRE(!r.hasProfileStart());
				r.setProfileCapture(1,false);r.capture_profile_point({10032.,10028.,0.});r.capture_profile_point({10032.,10028.,0.});
				AT_REQUIRE(r.hasProfileStart() && r.getSettings().surface.curves[1]==before);
				r.setProfileCapture(-1);r.setProfileCapture(1,false);
				a->result("SURF-11","Прерванное сечение и совпавшие концы не изменили исходную кривую. Новый захват доступен.");
				r.capture_profile_point({10032.,10028.,0.});r.capture_profile_point({10032.,10036.,0.});
				const auto curve=r.getSettings().surface.curves[1];
				AT_REQUIRE(r.capture_layer_==-1 && curve!=before && nearValue(RoadSurface::evaluate(curve,0,3.),-20.,4.));
				a->result("SURF-09","Снят профиль рельефа между двумя точками живого Terrain. Проверен прогиб в середине кривой G.");
				const bool testMasks=a->requested.contains("SURF-19") || a->requested.contains("SURF-21") || a->requested.contains("SURF-23");
				if(a->requested.contains("SURF-10") || testMasks){
					AT_REQUIRE(nearValue(a->mask(3,32.),.5,.015) && nearValue(a->mask(12,32.),1.,.01));
					r.setProfileCapture(2,true);
					r.capture_profile_point({10032.,10028.,0.});r.capture_profile_point({10032.,10036.,0.});
					const auto b=r.getSettings().surface.curves[2];
					AT_REQUIRE(nearValue(RoadSurface::evaluate(b,0,3.),-20.,4.) && !RoadSurface::assignedMasks(b).contains(9));
					AT_REQUIRE(nearValue(RoadSurface::maskAt(b,3,0.),50.,1.) && nearValue(RoadSurface::maskAt(b,12,0.),100.,1.));
					a->result("SURF-10","Capture Profile с Masks сохранил прогиб, 50% маски 3 и 100% маски 12. Пустая маска 9 отсутствует.");
					if(testMasks){
						auto opt=r.getSettings();
						for(auto &curve:opt.surface.curves)for(auto &point:curve)point.masks.clear();
						for(auto &point:opt.surface.curves[0]){
							point.masks.insert(12,0);point.masks.insert(9,80);
							if(a->requested.contains("SURF-23")){
								point.masks.insert(0,30);point.masks.insert(19,65);
							}
						}
						r.setSettings(opt,false);AT_REQUIRE(r.generate());++a->stage;return;
					}
				}
			}else if(a->stage==10 || a->stage==37){
				AT_REQUIRE(nearValue(a->mask(12,32.),a->stage==10?0.:1.,.01) && nearValue(a->mask(12,12.),1.,.01));
				AT_REQUIRE(nearValue(a->mask(3,32.),.5,.015));
				AT_REQUIRE(nearValue(a->mask(9,32.),.8,.01));
				auto opt=r.getSettings();
				if(a->requested.contains("SURF-23")){
					AT_REQUIRE(nearValue(a->mask(0,32.),.30,.01) && nearValue(a->mask(19,32.),.65,.01));
					if(a->stage==10){
						for(auto &point:opt.surface.curves[0])point.masks.remove(12);
						r.setSettings(opt,false);AT_REQUIRE(r.generate());a->stage=37;return;
					}
					a->result("SURF-23","На LMap маски 0 и 19 сохранили 30% и 65% после удаления маски 12. Соседние 3 и 9 проверены отдельно.");
				}
				for(auto &point:opt.surface.curves[0])point.masks.clear();
				r.setSettings(opt,false);AT_REQUIRE(r.generate());a->stage=11;return;
			}else if(a->stage==11){
				AT_REQUIRE(nearValue(a->mask(12,32.),1.,.01) && nearValue(a->mask(3,32.),.5,.015));
				AT_REQUIRE(nearValue(a->mask(9,32.),0.,.01));
				for(const auto &curve:r.getSettings().surface.curves)AT_REQUIRE(RoadSurface::assignedMasks(curve).isEmpty());
				a->result("SURF-21","После очистки кривых и Generate исчезла маска 9. У слоя сохранились исходные веса 3 и 12 и прогиб профиля.");
				a->result("SURF-19","На LMap маска 12 менялась 100% → 0% → 100% после удаления назначения. За дорогой и в маске 3 изменений нет.");
			}
			auto &side=a->side;
			const bool moveSide=a->requested.contains("LAND-17") || a->requested.contains("LAND-05");
			if((moveSide || a->requested.contains("LAND-15")) && a->stage<12){
				auto opt=r.getSettings();opt.new_terrain_layer=false;opt.terrain_layer=a->guid;
				opt.surface.curves[0]={{-1,0},{-.6,20},{.6,20},{1,0}};
				side.createRoad(opt);a->scene.keep(side.root_);
				for(double y:{10032.,10042.,10052.})AT_REQUIRE(side.editor_.add_point({10044.,y,a->height},false));
				side.rebuild_grid();
				AT_REQUIRE(side.generate());a->stage=30;return;
			}
			if(a->stage==30 || a->stage==31){
				AT_REQUIRE(side.getSettings().terrain_layer==a->guid && RoadLayer::hasBinding(side.root_));
				AT_REQUIRE(nearValue(a->read(48.,44.),a->height+.20,.035));
				AT_REQUIRE(nearValue(a->read(32.,26.),a->height-.20,.035));
				QVector<double> section;
				for(int j=0;j<=48;++j){
					const double z=a->read(29.+j*.25,44.);
					AT_REQUIRE(z>=a->height-.23 && z<=a->height+.23);
					if(j)AT_REQUIRE(std::abs(z-section.last())<.125);
					section.append(z);
				}
				if(a->stage==30){
					a->junction=section;
					AT_REQUIRE(r.generate());a->stage=31;return;
				}
				for(int j=0;j<section.size();++j)AT_REQUIRE(nearValue(section[j],a->junction[j],.02));
				if(moveSide){
					const auto path=side.editor_.getPathNode();
					for(int i=0;i<3;i++)moveTo(path->getChild(i),{10052.,10040.+6.*i,a->height});
					auto settings=side.getSettings();settings.width=4.;side.setSettings(settings,false);
					side.rebuild_grid();AT_REQUIRE(side.generate());a->stage=35;return;
				}
				AT_REQUIRE(side.removeRoad(false));a->stage=32;return;
			}
			if(a->stage==35){
				AT_REQUIRE(nearValue(a->read(48.,44.),a->height,.02) && nearValue(a->read(32.,44.),a->height-.20,.035));
				AT_REQUIRE(nearValue(a->read(48.,52.),a->height+.20,.035));
				auto settings=side.getSettings();settings.terrain_layer.clear();settings.new_terrain_layer=true;
				side.setSettings(settings,false);AT_REQUIRE(side.generate(512));a->findLayer();a->stage=36;return;
			}
			if(a->stage==36){
				const auto guid=side.getSettings().terrain_layer;
				AT_REQUIRE(!guid.isEmpty() && guid!=a->guid && RoadLayer::worldDefault()==guid);
				AT_REQUIRE(nearValue(a->read(48.,52.),a->height+.20,.035) && nearValue(a->read(32.,44.),a->height-.20,.035));
				World::setData(RoadLayer::worldKey,a->guid.toUtf8().constData());
				AT_REQUIRE(RoadLayer::worldDefault()==a->guid);
				QComboBox picker;RoadLayer::fillPicker(&picker,a->guid);
				AT_REQUIRE(picker.currentData().toString()==a->guid);
				for(const auto &key:{a->guid,guid}){
					const int index=picker.findData(key);
					AT_REQUIRE(index>0 && !picker.itemText(index).contains(key) && picker.itemText(index).contains('/'));
				}
				World::removeData(RoadLayer::worldKey);
				AT_REQUIRE(RoadLayer::worldDefault()==guid);
				World::setData(RoadLayer::worldKey,a->guid.toUtf8().constData());
				a->result("LAND-05","Проверены две карты, выбор мира, плотность и автоматический выбор новой после сброса. Повторное открытие мира с двумя картами не проверено.","partial");
				AT_REQUIRE(side.removeRoad(false));a->stage=32;return;
			}
			if(a->stage==32){
				AT_REQUIRE(nearValue(a->read(48.,44.),a->height,.02) && nearValue(a->read(32.,44.),a->height-.20,.035));
				if(moveSide){
					AT_REQUIRE(nearValue(a->read(48.,52.),a->height,.02) && nearValue(a->read(32.,26.),a->height-.2,.035));
					a->result("LAND-17","Боковая дорога смещена на 8 м, сужена и перенесена на другую LMap. После удаления обе карты чистые на прежних местах, сосед сохранился.");
				}
				a->result("LAND-15","Две дороги на общей LMap. Сверены 49 высот на Т-стыке после Generate каждой дороги, дальний участок и очистка бокового следа.");
			}
			auto placeCluster=[&](double x,double y){
				AT_REQUIRE(a->archive.isValid());
				if(!a->cluster){
					const auto asset=a->scene.primitiveMesh();
					a->cluster=ObjectMeshCluster::create(asset.path.get());AT_REQUIRE(a->cluster);
					a->cluster->setSaveToWorldEnabled(true);a->cluster->setShowInEditorEnabled(true);
					Undo::apply(new ::UnigineEditor::CreateNodesAction(a->cluster));a->scene.keep(a->cluster);
					a->vegetation.directory=a->archive.path();a->vegetation.clusters.append(a->cluster);
				}
				AT_REQUIRE(a->cluster->getNumMeshes()==0);
				a->cluster->setWorldPosition({10000.+x,10000.+y,a->read(y,x)});
				a->cluster->setMeshTransform(a->cluster->addMeshTransform(),Math::scale(1.f,1.f,1.f));
				a->cluster->updateSpatialTree();World::updateSpatial();
			};
			if(a->requested.contains("LAND-25")){
				if(a->stage==9){
					AT_REQUIRE(a->requested.size()==1);
					placeCluster(32.,32.);
					a->cluster->setName("artist_e2e_missing_archive");
					a->vegetation.roads.insert(r.getRoadId());
					r.cutout_fixture_=&a->vegetation;
					auto settings=r.getSettings();settings.cut_clusters=true;r.setSettings(settings,false);
					AT_REQUIRE(r.generate());a->stage=50;return;
				}
				if(a->stage==50){
					AT_REQUIRE(a->cluster->getNumMeshes()==0);
					auto opt=r.getSettings();opt.new_terrain_layer=false;opt.terrain_layer=a->guid;
					opt.cut_clusters=false;
					side.cutout_fixture_=&a->vegetation;
					side.createRoad(opt);a->scene.keep(side.root_);
					for(double x:{10012.,10032.,10052.})AT_REQUIRE(side.editor_.add_point({x,10048.,a->height},false));
					side.rebuild_grid();AT_REQUIRE(side.generate());++a->stage;return;
				}
				if(a->stage==51){
					AT_REQUIRE(nearValue(a->read(48.),a->height-.20,.035));
					a->removed=r.root_;
					const QScopedValueRollback<QString> missing(a->vegetation.directory,a->archive.filePath("missing"));
					const QScopedValueRollback<const CutoutFixture *> fixture(RoadCutout::removalFixture,&a->vegetation);
					Undo::begin();Undo::apply(new RemoveNodesAction(a->removed));Undo::commit();++a->stage;return;
				}
				if(a->stage==52){
					AT_REQUIRE(!isNodeAlive(a->removed) && a->cluster->getNumMeshes()==0);
					AT_REQUIRE(QByteArray(World::getData("artist_tool_road_removed_profiles"))!=a->originalRemovals);
					AT_REQUIRE(side.generate());++a->stage;return;
				}
				if(a->stage==53){
					AT_REQUIRE(nearValue(a->read(48.),a->height-.20,.035) && a->cluster->getNumMeshes()==0);
					AT_REQUIRE(QByteArray(World::getData("artist_tool_road_removed_profiles"))==a->originalRemovals);
					a->result("LAND-25","Недоступный архив не изменён. Генерация соседней дороги убрала только отложенный след и сохранила соседний профиль.");
				}
			}
			if(a->requested.contains("LAND-14") && (a->stage<12 || a->stage==32)){
				placeCluster(16.,16.);
				AT_REQUIRE(a->read(16.,16.)>a->height+.65);
				side.cutout_fixture_=&a->vegetation;
				RoadSettings opt;opt.output=ROAD_OUTPUT_TERRAIN;opt.terrain_mode=TerrainMode::Auto;
				opt.smoothing.sensitivity=100;opt.width=5.;opt.folder=a->scene.folder;opt.terrain_layer=a->guid;opt.cut_clusters=true;
				side.createRoad(opt);a->scene.keep(side.root_);
				for(auto xy:{QPointF(6.,16.),QPointF(16.,16.),QPointF(17.,22.)})
					AT_REQUIRE(side.editor_.add_point({10000.+xy.x(),10000.+xy.y(),a->read(xy.y(),xy.x())},false));
				const auto path=side.editor_.getPathNode();
				side.editor_.select_point(path->getChild(0),false);
				side.editor_.select_point(path->getChild(1),true);
				side.setSelectedPointsRoll(-10.);side.rebuild_grid();
				double roll=0;AT_REQUIRE(side.getSelectedPointsRoll(roll) && nearValue(roll,-10.,.001));
				AT_REQUIRE(side.generate());a->stage=33;return;
			}
			if(a->stage==33){
				AT_REQUIRE(side.getSettings().terrain_layer==a->guid && a->cluster->getNumMeshes()==0);
				AT_REQUIRE(a->read(16.,16.)<a->height+.5);
				const auto &t=side.terrain_;
				int banked=0;
				for(int i=1;i+1<t.rows.size();++i){
					const auto &row=t.rows[i];
					if(row.amount<.9)continue;
					const int mid=i*t.Across+t.Mid;
					for(int offset=-1;offset<=1;++offset){
						const auto &pt=t.samples[mid+offset];
						const double z=a->read(pt.y-10000.,pt.x-10000.);
						AT_REQUIRE(nearValue(z,t.target[mid+offset],.12));
					}
					if(std::abs(t.target[mid-1]-t.target[mid+1])>.2)++banked;
				}
				AT_REQUIRE(banked>=5);
				AT_REQUIRE(side.removeRoad(false));a->stage=34;return;
			}
			if(a->stage==34){
				AT_REQUIRE(a->cluster->getNumMeshes()==1 && a->read(16.,16.)>a->height+.65);
				a->result("LAND-14","На перегибе 80 см и Roll −10° проверены три продольных ряда LMap, наклон, вырез и возврат кластера после удаления.");
			}
			if((a->requested.contains("ROAD-23") || a->requested.contains("LAND-24")) && (a->stage<12 || a->stage==32 || a->stage==34)){
				if(!a->cluster)placeCluster(32.,32.);
				else {a->cluster->setWorldPosition({10032.,10032.,a->height});a->cluster->updateSpatialTree();World::updateSpatial();}
				a->vegetation.roads.insert(r.getRoadId());
				r.cutout_fixture_=&a->vegetation;
				auto opt=r.getSettings();opt.cut_clusters=true;r.setSettings(opt,false);
				AT_REQUIRE(r.generate());a->stage=a->requested.contains("ROAD-23")?20:23;return;
			}
			if(a->stage==20){
				AT_REQUIRE(a->cluster->getNumMeshes()==0 && r.getNumPieces()==1);
				a->piece=r.mesh_node()->getChild(0);a->removed=r.root_;
				AT_REQUIRE(r.removeRoadCurve());a->group=a->piece->getParent();a->scene.keep(a->group);
				a->stage=21;return;
			}
			if(a->stage==26){
				AT_REQUIRE(!isNodeAlive(a->group) && !RoadLayer::hasBinding(a->group));
				Undo::undo();a->stage=27;return;
			}
			if(a->stage==21 || a->stage==24 || a->stage==27){
				AT_REQUIRE(a->cluster->getNumMeshes()==1 && !isNodeAlive(a->removed) && isNodeAlive(a->piece));
				AT_REQUIRE(a->piece->getParent()==a->group);
				AT_REQUIRE(RoadLayer::hasBinding(a->group) && !a->group->hasData("artist_tool_road"));
				if(a->stage==24){
					Undo::begin();Undo::apply(new RemoveNodesAction(a->group));Undo::commit();a->stage=26;return;
				}
				Undo::undo();a->stage=a->stage==21?22:25;return;
			}
			if(a->stage==22 || a->stage==25){
				AT_REQUIRE(isNodeAlive(a->removed) && !isNodeAlive(a->group) && a->cluster->getNumMeshes()==0);
				if(a->stage==22){Undo::redo();a->stage=24;return;}
				r.set_road(a->removed,false);AT_REQUIRE(r.getNumPoints()==3 && RoadLayer::hasBinding(r.root_));
				AT_REQUIRE(a->piece->getParent()==r.mesh_node());
				a->result("ROAD-23","Remove Curve сохранил декаль и LMap. Удаление её группы очистило высоту. Две отмены вернули группу, затем кривую и вырез.");
				a->stage=23;
			}
			if(a->requested.contains("LAND-24") && a->stage==23){
				AT_REQUIRE(!a->cluster->getNumMeshes() && !QByteArray(a->cluster->getData("artist_tool_cluster_cutout")).isEmpty());
				a->removed=r.root_;AT_REQUIRE(r.removeRoad(false));a->stage=12;return;
			}
		}catch(const std::exception &e){
			auto why=QString("Этап %1. %2. %3").arg(a->stage).arg(QString::fromUtf8(e.what()),a->error);
			if(a->stage==14)why="После удаления через иерархию. "+why;
			bool first=true;
			for(const auto &id:a->requested)if(!a->results.contains(id)){
				a->result(id,why,first?"fail":"blocked");first=false;
			}
			if(first)a->result(a->requested.first(),why,"fail");
		}
		timer->stop();
		// If a Generate started writing before an assertion failed, always wait
		// for completion. Never remove an open or in-flight map.
		if(qApp->property("artist_tool_landscape_busy").toBool()){a->stage=-1;timer->start();return;}
		a->findLayer();r.shutdown();a->side.shutdown();
		if(a->side.hasRoad()){
			const auto root=a->side.root_;a->side.forget_removed_road(root);
		}
		if(r.hasRoad()){
			const auto root=r.root_;
			r.forget_removed_road(root);
		}
		if(a->terrain)a->terrain->setActiveTerrain(false);
		a->scene.cleanup();a->layer={};a->terrain={};a->base={};
		if(a->hadDefault)World::setData(RoadLayer::worldKey,a->original.constData());
		else World::removeData(RoadLayer::worldKey);
		if(a->hadRemovals)World::setData("artist_tool_road_removed_profiles",a->originalRemovals.constData());
		else World::removeData("artist_tool_road_removed_profiles");
		Selection::setSelector(a->previous);
		timer->deleteLater();
		QTimer::singleShot(400,owner,[a,done]{
			const bool close=!Landscape::isFilesClosed();
			if(close)Landscape::filesClose();
			const bool cleaned=!a->scene.directory || EditorScene::cleanupFolder(a->scene.folder);
			if(close)Landscape::filesOpen();
			if(!cleaned)
				a->result(a->requested.first(),"Не выполнена очистка "+a->scene.folder,"fail");
			done(a->results);
		});
	});
	timer->start();return true;
}

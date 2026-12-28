// All parent keys belong to World, not QSettings. Restore the exact previous
// bytes even if an assertion fails, including the distinction absent / empty.
struct ParentSetting
{
	const CurveParent &owner;
	bool exists=World::hasData(owner.key);
	QByteArray original=World::getData(owner.key);
	void set(const NodePtr &node){World::setData(owner.key,QByteArray::number(node->getID()).constData());}
	~ParentSetting(){
		if(exists)World::setData(owner.key,original.constData());
		else World::removeData(owner.key);
	}
};
const auto newParent=[](EditorScene &s){
	auto node=NodeDummy::create();node->setName("artist_e2e_parent");
	node->setShowInEditorEnabled(true);node->setSaveToWorldEnabled(true);
	Undo::apply(new ::UnigineEditor::CreateNodesAction(node));s.keep(node);return NodePtr(node);
};
run("CRV-07","Три независимых ключа World, создание Road, Path, Wires и смена пресета. Перезапуск под другим профилем не выполнялся.",[&](EditorScene &s){
	ParentSetting road{RoadBuilder::curveParent},path{PathPlacer::curveParent},wire{WireBuilder::curveParent};
	const auto a=newParent(s),b=newParent(s),c=newParent(s);
	road.set(a);path.set(b);wire.set(c);
	RoadBuilder r;makeRoad(s,r,3);
	PathPlacer p;p.createPath();s.keep(p.root_);
	WireBuilder w;w.createLine({});s.keep(w.root_);
	AT_REQUIRE(r.applyPreset(RoadSettings{}.presetJson()).isEmpty());
	AT_REQUIRE(r.root_->getParent()==a && p.root_->getParent()==b && w.root_->getParent()==c);
},false);
roadTest("CRV-08","После переноса корня под Dummy и в NodeLayer повторная генерация сохранила иерархию. Следующая дорога взяла новый Parent.",
	[&](RoadBuilder &r,const NodePtr &,const NodePtr &,const QString &,EditorScene &s){
		ParentSetting setting{RoadBuilder::curveParent};const auto shared=newParent(s),manual=newParent(s);
		setting.set(shared);
		r.root_->setWorldParent(manual);AT_REQUIRE(r.generate() && r.root_->getParent()==manual);
		const auto file=(s.folder+"/roads.node").toUtf8();
		auto layer=NodeLayer::create(file.constData());AT_REQUIRE(layer);
		layer->setShowInEditorEnabled(true);layer->setSaveToWorldEnabled(true);s.keep(layer);
		r.root_->setWorldParent(layer);AT_REQUIRE(r.generate() && r.root_->getParent()==layer);
		RoadBuilder next;makeRoad(s,next,2);
		AT_REQUIRE(next.root_->getParent()==shared && r.root_->getParent()==layer);
		r.root_->setWorldParent({});
	});
run("CRV-09","Проверены временно отсутствующий Parent, безопасный корень, восстановление родителя через Undo и отказ при попытке цикла. Выгрузка слоя не выполнялась.",[&](EditorScene &s){
	ParentSetting setting{RoadBuilder::curveParent};const auto parent=newParent(s);
	setting.set(parent);AT_REQUIRE(setting.owner.node()==parent);
	Undo::apply(new RemoveNodesAction(parent));AT_REQUIRE(!setting.owner.node());
	Undo::undo();AT_REQUIRE(setting.owner.node()==parent);
	RoadBuilder r;auto path=makeRoad(s,r,2);setting.set(path->getChild(0));
	AT_REQUIRE(!setting.owner.node());RoadBuilder next;makeRoad(s,next,2);AT_REQUIRE(!next.root_->getParent());
},false);
run("CRV-10","Изменены точки, Width, Roll и профиль. Данные записаны в отдельный .node слоя и загружены заново. Сохранение мировых ключей в этом тесте не проверено.",[&](EditorScene &s){
	s.prepareFolder();const auto file=(s.folder+"/roads.node").toUtf8();
	auto layer=NodeLayer::create(file.constData());s.keep(layer);
	RoadBuilder r;auto path=makeRoad(s,r,3);
	r.root_->setWorldParent(layer);
	moveTo(path->getChild(1),{11.,2.,24.});choose(r.editor_,{1});
	r.setSelectedPointsRoll(-10.);r.setSelectedPointsWidth(1.75);
	auto opts=r.getSettings();opts.width=8;opts.surface.enabled=true;
	opts.surface.curves[2][1].masks[12]=64;r.setSettings(opts,false);
	const auto original=positions(path);const auto preset=r.presetSettings();
	Vector<NodePtr> nodes;
	for(int i=0;i<layer->getNumChildren();++i)nodes.append(layer->getChild(i));
	AT_REQUIRE(nodes.size()==1 && World::saveNodes(layer->getNodePath(),nodes));
	AT_REQUIRE(AssetManager::isAsset(file.constData()) || AssetManager::importAssetSync(file.constData()));
	r.root_->setWorldParent({});moveTo(path->getChild(1),{2.,2.,20.});
	Vector<NodePtr> loaded;AT_REQUIRE(World::loadNodes(layer->getNodePath(),loaded));
	for(const auto &n:loaded)s.keep(n);
	AT_REQUIRE(loaded.size()==1 && loaded[0]!=r.root_);
	RoadBuilder saved;saved.set_road(loaded[0],false);
	AT_REQUIRE(saved.presetSettings()==preset && positions(saved.editor_.getPathNode())==original);
	choose(saved.editor_,{1});double width=0,roll=0;
	AT_REQUIRE(saved.getSelectedPointsWidth(width) && saved.getSelectedPointsRoll(roll));
	AT_REQUIRE(nearValue(width,1.75) && nearValue(roll,-10.,.001));
},false);
roadTest("ROAD-20","Для Mesh, Decal и Decal + Terrain после переноса точек проверены активное превью, оба состояния Hide Outdated и сохранность Terrain.",
	[](RoadBuilder &r,const NodePtr &path,const NodePtr &piece,const QString &,EditorScene &){
		const auto mesh=checked_ptr_cast<Object>(piece);AT_REQUIRE(mesh);
		const int original=mesh->getViewportMask(0);AT_REQUIRE(original!=0);
		r.active_=true;int i=0;
		for(auto mode:{ROAD_OUTPUT_MESH,ROAD_OUTPUT_DECAL,ROAD_OUTPUT_TERRAIN}){
			auto opt=r.getSettings();opt.output=mode;r.setSettings(opt,false);r.setView(ROAD_VIEW_TERRAIN);
			for(bool hide:{true,false}){
				r.setHideOutdated(hide);moveTo(path->getChild(1),{10.,double(++i),20.});
				r.rebuild_grid();r.update_hidden_pieces();r.update_preview();
				AT_REQUIRE(r.getView()==ROAD_VIEW_TERRAIN && piece->isEnabled());
				AT_REQUIRE(mesh->getViewportMask(0)==(hide?0:original));
				if(mode==ROAD_OUTPUT_MESH)AT_REQUIRE(r.preview_ && r.preview_->isEnabled());
				else AT_REQUIRE(!r.decal_previews_.isEmpty() && r.decal_previews_.first()->isEnabled());
			}
		}
		r.shutdown();
	});

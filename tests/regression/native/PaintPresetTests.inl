// The native brush reads its filter via a mouse event. Stay on the command
// side of that boundary and keep this controller out of the user's panel.
void Regression::paintPreset(const QString &id,const Unigine::NodePtr &first,const Unigine::NodePtr &second)
{
	using Presets=ClusterPaintPresets;
	using Edit=Presets::Edit;
	using UnigineEditor::Undo;
	const auto world=worldPath();
	AT_REQUIRE(!world.isEmpty());
	if(id=="PAINT-03"){
		QTemporaryDir tmp;AT_REQUIRE(tmp.isValid());
		const QDir dir(tmp.path());
		const QJsonObject a{{"id",first->getID()},{"spacing_radius",1.}},b{{"id",second->getID()},{"spacing_radius",2.}};
		QJsonObject data{{"clusters",QJsonArray{a,b}},{"brush",QJsonObject{{"density_multiplier",.25}}}};
		AT_REQUIRE(Presets::commitEdit(dir,Edit::Create,"a.json",world,"Trees",{},data).isEmpty());
		const auto before=readPreset("a.json",dir);
		AT_REQUIRE(belongsTo(before,world) && !belongsTo(before,world+".copy"));
		auto changed=a;changed["spacing_radius"]=5.;
		data["clusters"]=QJsonArray{changed};
		data["brush"]=QJsonObject{{"density_multiplier",.9}};
		AT_REQUIRE(Presets::commitEdit(dir,Edit::Update,"a.json",world,"Trees",before,data).isEmpty());
		const auto after=readPreset("a.json",dir);
		AT_REQUIRE(after["clusters"].toArray()==QJsonArray({changed,b}) && after["brush"]==data["brush"]);
		AT_REQUIRE(!Presets::commitEdit(dir,Edit::Rename,"a.json",world,"Old",before,before).isEmpty());
		AT_REQUIRE(Presets::commitEdit(dir,Edit::Rename,"a.json",world,"Forest",after,after).isEmpty());
		const auto renamed=readPreset("a.json",dir);
		AT_REQUIRE(renamed["name"]=="Forest" && renamed["clusters"]==after["clusters"]);
		AT_REQUIRE(!Presets::commitEdit(dir,Edit::Create,"b.json",world,"FOREST",{},data).isEmpty());
		AT_REQUIRE(!dir.exists("b.json") && Presets::commitEdit(dir,Edit::Remove,"a.json",world,"Forest",renamed,renamed).isEmpty());
		AT_REQUIRE(!dir.exists("a.json") && isNodeAlive(first) && isNodeAlive(second));return;
	}
	QWidget host;
	QVBoxLayout layout(&host);layout.addWidget(new QLabel(&host));
	Presets controller;
	controller.attach(&host);
	if(id=="PAINT-01"){
		const auto count=[&]{return host.findChildren<QWidget *>("ArtistToolClusterPresets").size();};
		AT_REQUIRE(count()==1);
		const auto row=controller.row_;
		controller.attach(&host);AT_REQUIRE(count()==1 && row==controller.row_);
		controller.detach();AT_REQUIRE(!row && count()==0 && !controller.combo_);
		controller.attach(&host);AT_REQUIRE(count()==1);return;
	}
	const char *key="unigine_editor";
	const QByteArray on="<cluster_editor><is_draw>1</is_draw></cluster_editor>";
	const QByteArray off="<cluster_editor><is_draw>0</is_draw></cluster_editor>";
	first->setData(key,on.constData());second->setData(key,off.constData());
	controller.combo_->addItem("Test A","test_a");controller.combo_->addItem("Test B","test_b");
	controller.selected_file_="test_a";
	controller.combo_->setCurrentIndex(controller.combo_->findData("test_a"));
	if(id=="PAINT-04"){
		auto *change=new SetNodeDataAction;
		change->set(first,key,off);change->set(second,key,on);
		Undo::begin();Undo::apply(change);controller.selectFile("test_b");Undo::commit();
		const auto verify=[&](bool selected){
			AT_REQUIRE(controller.selected_file_==(selected?"test_b":"test_a"));
			AT_REQUIRE(controller.combo_->currentData().toString()==controller.selected_file_);
			AT_REQUIRE(QByteArray(first->getData(key))==(selected?off:on));
			AT_REQUIRE(QByteArray(second->getData(key))==(selected?on:off));
		};
		verify(true);Undo::undo();verify(false);Undo::redo();verify(true);return;
	}
	AT_REQUIRE(id=="PAINT-05");
	auto c=Unigine::checked_ptr_cast<Unigine::ObjectMeshCluster>(first);
	AT_REQUIRE(c);c->setMeshTransform(c->addMeshTransform(),Unigine::Math::scale(1.f,1.f,1.f));
	const auto pose=c->getMeshTransform(0);
	for(bool reset:{false,true}){
		controller.closing_ids_={first->getID()};controller.closing_world_=world;
		controller.reset_on_close_=reset;controller.paintModeClosed();
		auto xml=Unigine::Xml::create();
		AT_REQUIRE(xml->parse(first->getData(key)) && xml->getChild("is_draw") && xml->getChild("is_draw")->getBoolData()!=reset);
		AT_REQUIRE(controller.selected_file_==(reset?EMPTY_PRESET:"test_a"));
		AT_REQUIRE(c->getNumMeshes()==1 && c->getMeshTransform(0)==pose);
	}
}

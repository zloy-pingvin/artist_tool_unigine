// Exercise the real asynchronous spawn and recycle pool. Never pump the
// event loop from inside the editor's console callback.
bool Regression::startClutter(QObject *owner,std::function<void(const QJsonObject &)> done)
{
	if(requested_.size()!=1 || !clutterCases.contains(requested_.first()))return false;
	const auto id=requested_.first();
	struct Run {
		EditorScene scene;
		ClutterUnpacker tool;
		NodePtr parent;
		WorldClutterPtr source;
		QVector<Math::Mat4> expected;
		Vector<::UnigineEditor::ViewportWindowPtr> views;
		QVector<PlayerPtr> players;
		bool streaming=Render::isForceStreaming();
		::UnigineEditor::Selector *previous=Selection::copySelector();
		QElapsedTimer elapsed;
		int stage=0;
		QString message;
	};
	auto a=std::make_shared<Run>();
	auto *timer=new QTimer(owner);timer->setInterval(35);
	a->elapsed.start();
	QObject::connect(&a->tool,&ClutterUnpacker::message,timer,[p=a.get()](int level,const QString &text){
		if(level==ClutterUnpacker::MSG_ERROR || level==ClutterUnpacker::MSG_WARNING)p->message=text;
	});
	QObject::connect(timer,&QTimer::timeout,timer,[a,timer,owner,done,id]{
		QString error,detail;
		auto &tool=a->tool;
		try{
			AT_REQUIRE(World::isLoaded() && QByteArray(World::getPath())=="empty_cpp.world");
			AT_REQUIRE(a->elapsed.elapsed()<15000);
			if(a->stage==0){
				Selection::clear();Undo::reset();a->scene.prepareFolder();
				::UnigineEditor::ViewportManager::getViewports(a->views);
				for(const auto &view:a->views)a->players.append(view->getPlayer());
				a->parent=NodeDummy::create();
				a->parent->setName("artist_e2e_scatter");
				Undo::apply(new ::UnigineEditor::CreateNodesAction(a->parent));a->scene.keep(a->parent);
				auto c=WorldClutter::create();a->source=c;
				c->setParent(a->parent);c->setName("grove");c->setWorldPosition({600.,600.,500.});
				c->setSizeX(8.f);c->setSizeY(8.f);c->setStep(2.f);c->setDensity(1.f);c->setSeed(178);
				c->setIntersection(0);c->setVisibleDistance(20.f);
				for(int j:{0,1}){
					RegressionCurve source{};
					const auto node=source.add({},j && id!="UNP-06"?"test_fir":"test_oak");
					const auto asset=a->scene.saveNode(node,j?"fir":"oak");
					const int index=c->addReference(asset.path.get());AT_REQUIRE(index>=0 && index<c->getNumReferences());
					c->setReferenceProbability(index,.5f);
				}
				c->setShowInEditorEnabled(true);c->setSaveToWorldEnabled(true);
				Undo::apply(new ::UnigineEditor::CreateNodesAction(c));World::updateSpatial();
				// Observe exactly the transforms the engine produced, before conversion.
				tool.setConfirmFunc([p=a.get()](const QString &,int){
					const auto &state=p->tool.bake_;
					Vector<NodePtr> nodes;World::getNodes(nodes,true,true);
					for(const auto &node:nodes)
						if(node->getPossessor()==state.clutter && !state.stale_ids.contains(node->getID()))
							p->expected.append(node->getWorldTransform());
					return true;
				});
			}
			if(a->stage==0 || a->stage==2){
				UnpackOptions options;options.confirm_threshold=1;options.suffix="_out";
				Vector<NodePtr> sources;sources.append(a->source);
				a->message.clear();tool.start(sources,options);
				AT_REQUIRE(tool.isBusy());tool.dispatch_.stop();tool.process_next();
				if(id=="UNP-08"){
					AT_REQUIRE(tool.bake_.clutter);
					if(!a->stage)a->source->setDensity(.4f);
					else Undo::apply(new RemoveNodesAction(a->source));
				}
				++a->stage;return;
			}
			if(tool.isBusy())return;
			AT_REQUIRE(!tool.bake_.camera && !tool.bake_.clutter && Render::isForceStreaming()==a->streaming);
			for(int i=0;i<a->views.size();++i)AT_REQUIRE(a->views[i] && a->views[i]->getPlayer()==a->players[i]);
			const auto result=findChildNode(a->parent,"grove_out");
			if(id=="UNP-03"){
				AT_REQUIRE(result && !a->source->isEnabled() && tool.instances_>1 && tool.instances_==a->expected.size());
				const auto *selection=Selection::getSelectorNodes();
				AT_REQUIRE(selection && selection->getNodes().size()==1 && selection->getNodes()[0]==result);
				AT_REQUIRE(result->getNumChildren()==2);
				QSet<QString> names;
				for(int j=0;j<2;j++){
					const auto group=result->getChild(j);names.insert(QString::fromUtf8(group->getName()));
					for(int k=0;k<group->getNumChildren();++k){
						const auto ref=checked_ptr_cast<NodeReference>(group->getChild(k));
						AT_REQUIRE(ref && ref->getReference() && QByteArray(ref->getReference()->getName())==group->getName());
						AT_REQUIRE(a->expected.removeOne(ref->getWorldTransform()));
					}
				}
				AT_REQUIRE(names.size()==2 && a->expected.isEmpty());
				detail=QString("WorldClutter. Сверены %1 трансформов, две группы ссылок, выделение, камеры и стриминг.").arg(tool.instances_);
			}else{
				AT_REQUIRE(!result && !tool.succeeded_ && tool.failed_==1 && !a->message.isEmpty());
				if(a->stage==1){
					AT_REQUIRE(a->source->isEnabled() && a->expected.size()>1);
					if(id=="UNP-06"){
						AT_REQUIRE(a->message.contains("same name") || a->message.contains("одинаково"));
						a->source->setEnabled(false);
					}else AT_REQUIRE(nearValue(a->source->getDensity(),.4));
					++a->stage;return;
				}
				if(id=="UNP-06")AT_REQUIRE(!a->source->isEnabled());
				else AT_REQUIRE(!isNodeAlive(a->source));
				detail=id=="UNP-06"?"Совпадающие имена корней и выключенный источник отклонены без подмены объектов.":"Изменение плотности и удаление во время генерации. Результат пропущен, камеры восстановлены.";
			}
		}catch(const std::exception &e){error=QString::fromUtf8(e.what())+" "+a->message;}
		timer->stop();timer->deleteLater();tool.cancel();
		a->scene.cleanup();a->parent={};a->source={};
		Selection::setSelector(a->previous);
		QTimer::singleShot(400,owner,[a,id,detail,error,done]()mutable{
			if(a->scene.directory && !EditorScene::cleanupFolder(a->scene.folder))error+=" Ошибка очистки "+a->scene.folder;
			done({{id,QJsonObject{{"status",error.isEmpty()?"pass":"fail"},{"note",error.isEmpty()?detail:error}}}});
		});
	});
	timer->start();return true;
}

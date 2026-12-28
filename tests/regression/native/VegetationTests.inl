// Real creation, publication, Undo and cleanup. The parent owns both the
// source and all the unpacked groups, even if an assertion fails midway.
const auto vegetation=[&](const char *id,const char *detail,auto test){
	run(id,detail,[&](EditorScene &s){
		auto parent=NodeDummy::create();
		parent->setName("artist_e2e_vegetation");
		const auto mesh=sampleMesh();
		auto cluster=ObjectMeshCluster::create(mesh.path.get());
		AT_REQUIRE(cluster && cluster->getNumSurfaces()>0);
		cluster->setName("trees");cluster->setParent(parent);cluster->setWorldPosition({1.,3.,10000.});
		for(int i=1;i<=3;++i){
			auto pose=Math::scale(float(i),float(i),float(i));
			pose.setColumn3(3,{float(3*i),0.f,0.f});
			cluster->setMeshTransform(cluster->addMeshTransform(),pose);
		}
		cluster->updateSpatialTree();
		parent->setSaveToWorldEnabledRecursive(true);parent->setShowInEditorEnabledRecursive(true);
		Undo::apply(new ::UnigineEditor::CreateNodesAction(parent));s.keep(parent);
		test(cluster,NodePtr(parent),s);
	});
};
const auto newClutter=[](const NodePtr &parent){
	const auto mesh=sampleMesh();
	auto c=ObjectMeshClutter::create(mesh.path.get());
	AT_REQUIRE(c && c->getNumSurfaces()>0);
	c->setName("bushes");c->setParent(parent);c->setWorldPosition({20.,20.,10000.});
	c->setIntersection(false);c->setSizeX(4);c->setSizeY(4);c->setStep(1);c->setSeed(17);
	c->setSaveToWorldEnabled(true);c->setShowInEditorEnabled(true);
	Undo::apply(new ::UnigineEditor::CreateNodesAction(c));
	World::updateSpatial();c->createClutterTransforms();
	return c;
};
const auto unpack=[](ClutterUnpacker &tool,const NodePtr &source,UnpackOptions::SourceMode mode){
	Vector<NodePtr> selected;selected.append(source);
	UnpackOptions options;options.source_mode=mode;options.select_result=false;options.suffix="_result";
	tool.start(selected,options);
	AT_REQUIRE(tool.isBusy());
	tool.process_next();tool.process_next();
	AT_REQUIRE(!tool.isBusy() && tool.succeeded_==1 && tool.failed_==0);
};
vegetation("UNP-01","Распакованы три экземпляра в меши. Сверены матрицы, материалы, состояние источника, Undo и Redo.",[&](const ObjectMeshClusterPtr &c,const NodePtr &parent,EditorScene &){
	ClutterUnpacker u;
	unpack(u,c,UnpackOptions::SOURCE_DISABLE);
	auto result=findChildNode(parent,"trees_result");
	AT_REQUIRE(!c->isEnabled() && result && result->getNumChildren()==3 && u.instances_==3);
	for(int i=0;i<3;++i){
		const auto mesh=checked_ptr_cast<Object>(result->getChild(i));
		AT_REQUIRE(mesh && mesh->getWorldTransform()==c->getWorldTransform()*Math::Mat4(c->getMeshTransform(i)));
		AT_REQUIRE(Clusters::sameSurfaces(c,mesh));
	}
	Undo::undo();AT_REQUIRE(c->isEnabled() && !isNodeAlive(result));
	Undo::redo();AT_REQUIRE(!c->isEnabled() && isNodeAlive(result) && result->getNumChildren()==3);
});
vegetation("UNP-02","MeshClutter с фиксированным seed распакован с Keep. Проверены суффикс, число и мировые матрицы.",[&](const auto &,const NodePtr &parent,EditorScene &){
	auto c=newClutter(parent);
	Vector<Math::Mat4> before;
	c->getClutterWorldTransforms(before);AT_REQUIRE(before.size()>0);
	ClutterUnpacker u;
	unpack(u,c,UnpackOptions::SOURCE_KEEP);
	auto result=findChildNode(parent,"bushes_result");
	AT_REQUIRE(isNodeAlive(c) && c->isEnabled() && result && result->getNumChildren()==before.size());
	for(int i=0;i<before.size();++i)AT_REQUIRE(result->getChild(i)->getWorldTransform()==before[i]);
});
vegetation("UNP-04","Delete простого кластера с отменой и защита кластера с дочерним объектом.",[&](const auto &c,const NodePtr &,EditorScene &){
	ClutterUnpacker u;
	unpack(u,c,UnpackOptions::SOURCE_DELETE);
	AT_REQUIRE(!isNodeAlive(c));Undo::undo();AT_REQUIRE(isNodeAlive(c));
	auto child=NodeDummy::create();child->setParent(c);Undo::apply(new ::UnigineEditor::CreateNodesAction(child));
	bool warned=false;
	QObject::connect(&u,&ClutterUnpacker::message,[&](int level,const QString &){warned|=level==ClutterUnpacker::MSG_WARNING;});
	unpack(u,c,UnpackOptions::SOURCE_DELETE);
	AT_REQUIRE(warned && !c->isEnabled() && isNodeAlive(c) && child->getParent()==c);
});
vegetation("UNP-05","Delete защищает непустую ссылку на архив. После очистки ссылки удаление и Undo доступны.",[&](const auto &c,const NodePtr &,EditorScene &){
	ClutterUnpacker u;
	c->setData("artist_tool_cluster_cutout","artist_test");
	unpack(u,c,UnpackOptions::SOURCE_DELETE);
	AT_REQUIRE(isNodeAlive(c) && !c->isEnabled());
	Undo::undo();AT_REQUIRE(c->isEnabled());
	c->setData("artist_tool_cluster_cutout","");
	unpack(u,c,UnpackOptions::SOURCE_DELETE);
	AT_REQUIRE(!isNodeAlive(c));Undo::undo();AT_REQUIRE(isNodeAlive(c));
});
vegetation("UNP-07","Отмена очереди до обработки, повторный запуск с другим источником. Первая группа осталась без изменений.",[&](const auto &c,const NodePtr &parent,EditorScene &){
	const auto next=newClutter(parent);
	Vector<NodePtr> queue;queue.append(c);queue.append(next);
	ClutterUnpacker u;u.start(queue,{});AT_REQUIRE(u.isBusy());u.cancel();
	AT_REQUIRE(!u.isBusy() && c->isEnabled() && !findChildNode(parent,"trees_unpacked"));
	unpack(u,next,UnpackOptions::SOURCE_DISABLE);
	AT_REQUIRE(c->isEnabled() && !next->isEnabled() && findChildNode(parent,"bushes_result"));
});
vegetation("UNP-09","Смешанная очередь и выборочный отказ по порогу. Сверены группы и счётчики завершения.",[&](const auto &c,const NodePtr &parent,EditorScene &){
	const auto next=newClutter(parent);
	Vector<NodePtr> queue;queue.append(c);queue.append(next);
	ClutterUnpacker u;UnpackOptions o;o.confirm_threshold=2;o.select_result=false;
	int calls=0;
	u.setConfirmFunc([&](const QString &name,int){++calls;return name=="trees";});
	u.start(queue,o);
	for(int i=0;i<3;++i)u.process_next();
	AT_REQUIRE(!u.isBusy() && calls==2 && u.succeeded_==1 && u.failed_==1 && u.instances_==3);
	AT_REQUIRE(!c->isEnabled() && next->isEnabled() && !findChildNode(parent,"bushes_unpacked"));
});
const auto shapeSource=[](EditorScene &s){
	s.prepareFolder();RegressionCurve source{};
	auto object=ObjectDummy::create();source.nodes.append(object);
	auto body=BodyDummy::create(object);body->addShape(ShapeSphere::create(.25f));
	return s.saveNode(object,"collider");
};
vegetation("COL-01","Создан .node со сферой. Для каждого экземпляра проверены радиус и позиция коллизии, удаление и отмена.",[&](const ObjectMeshClusterPtr &c,const NodePtr &,EditorScene &s){
	const auto asset=shapeSource(s);
	AT_REQUIRE(CollisionShapes::createCopyShapes(c,asset.path.get()).level==CollisionReport::MSG_SUCCESS);
	auto body=c->getBody();AT_REQUIRE(body && body->getNumShapes()==3);
	for(int i=0;i<3;++i){
		const auto shape=checked_ptr_cast<ShapeSphere>(body->getShape(i));const auto pose=c->getMeshTransform(i);
		AT_REQUIRE(shape && nearValue(shape->getRadius(),.25*pose.getColumn3(0).length()));
		AT_REQUIRE(body->getShapeTransform(i).getTranslate()==pose.getTranslate());
	}
	CollisionShapes::removeCopyShapes(c);AT_REQUIRE(!c->getBody());
	Undo::undo();AT_REQUIRE(c->getBody()==body);
	Undo::redo();AT_REQUIRE(!c->getBody());
});
vegetation("COL-02","Создание шейпов на клаттере и защита существующего тела при повторном вызове.",[&](const auto &,const NodePtr &parent,EditorScene &s){
	const auto asset=shapeSource(s);
	auto c=newClutter(parent);
	Vector<Math::Mat4> items;c->getClutterWorldTransforms(items);
	AT_REQUIRE(items.size()>0 && CollisionShapes::createCopyShapes(c,asset.path.get()).level==CollisionReport::MSG_SUCCESS);
	auto body=c->getBody();AT_REQUIRE(body && body->getNumShapes()==items.size());
	AT_REQUIRE(CollisionShapes::createCopyShapes(c,"").level==CollisionReport::MSG_WARNING && c->getBody()==body);
	CollisionShapes::removeCopyShapes(c);AT_REQUIRE(!c->getBody());
});
vegetation("COL-03","Create Copy, Refresh с другим масштабом, Remove и Undo. Сверены размеры формы дочернего объекта и видимость оригинала.",[](const auto &,const NodePtr &parent,EditorScene &){
	using namespace CollisionShapes;
	auto model=NodeDummy::create();model->setParent(parent);model->setName("test_model");
	auto part=ObjectDummy::create();part->setParent(model);
	auto body=BodyDummy::create(part);body->addShape(ShapeBox::create(Math::vec3(1.f,2.f,3.f)));
	for(float x:{2.f,4.f}){
		model->setScale(Math::vec3(x,3.f,2.f));
		AT_REQUIRE(createNormalizedCopy(model).level==CollisionReport::MSG_SUCCESS);
		auto copy=normalizedCopy(model);AT_REQUIRE(copy && !model->isEnabled() && copy->isEnabled());
		int shapes=0;
		for(int j=0;j<copy->getNumChildren();++j){
			auto holder=checked_ptr_cast<Object>(copy->getChild(j));
			if(!holder || !holder->getBody())continue;
			const auto b=holder->getBody();shapes+=b->getNumShapes();
			AT_REQUIRE(b->getNumShapes()==1);
			const auto box=checked_ptr_cast<ShapeBox>(b->getShape(0));AT_REQUIRE(box);
			const auto size=box->getSize();AT_REQUIRE(nearValue(size.x,x) && nearValue(size.y,6.) && nearValue(size.z,6.));
		}
		AT_REQUIRE(shapes==1);
	}
	AT_REQUIRE(removeNormalizedCopy(model).level==CollisionReport::MSG_SUCCESS && model->isEnabled());
	Undo::undo();AT_REQUIRE(!model->isEnabled() && normalizedCopy(model));
	Undo::redo();AT_REQUIRE(model->isEnabled() && !normalizedCopy(model));
});
run("COL-06","Две поверхности одного меша по разные стороны центра. Проверены мировые центры шейпов после поворота и масштаба.",[](EditorScene &s){
	using namespace CollisionShapes;
	auto parent=NodeDummy::create();s.keep(parent);
	parent->setWorldTransform(Math::translate(10.,2.,5.)*Math::rotateZ(90.));
	auto shape=Primitives::createBox(Math::vec3(2.f,2.f,4.f));
	auto source=Mesh::create();const bool copied=shape->getMesh(source)!=0;shape.deleteLater();
	AT_REQUIRE(copied && source->getNumSurfaces()==1);
	auto data=Mesh::create();
	for(int i:{0,1}){
		data->addMeshSurface(i?"cylinder":"box",source,0);
		AT_REQUIRE(data->getNumSurfaces()==i+1);
		data->setSurfaceTransform(Math::translate(i?3.f:-3.f,0.f,0.f),i);
	}
	auto mesh=ObjectMeshDynamic::create(data);AT_REQUIRE(mesh && mesh->getNumSurfaces()==2);
	mesh->setParent(parent);mesh->setPosition({0.,0.,0.});mesh->setScale(Math::vec3(2.f,3.f,1.f));
	Undo::apply(new ::UnigineEditor::CreateNodesAction(parent));
	AT_REQUIRE(createBlockShapes(parent,2).level==CollisionReport::MSG_SUCCESS);
	const auto group=blocksCollisions(parent);AT_REQUIRE(group);int count=0;
	for(int j=0;j<group->getNumChildren();++j){
		auto holder=checked_ptr_cast<Object>(group->getChild(j));AT_REQUIRE(holder && holder->getBody());
		const auto body=holder->getBody();
		for(int k=0;k<body->getNumShapes();++k){
			const double x=checked_ptr_cast<ShapeBox>(body->getShape(k))?-3.:3.;
			const auto pos=holder->getWorldTransform()*Math::Vec3(body->getShapeTransform(k).getTranslate());
			AT_REQUIRE((pos-mesh->getWorldTransform()*Math::Vec3(x,0.,0.)).length()<.001);++count;
		}
	}
	AT_REQUIRE(count==2);
});
vegetation("COL-07","Split, Unite, Undo и Redo на кластере с разным масштабом экземпляров. Сверены центры, радиусы и сохранность чужого потомка.",[&](const ObjectMeshClusterPtr &c,const NodePtr &,EditorScene &s){
	using namespace CollisionShapes;
	auto asset=shapeSource(s);AT_REQUIRE(createCopyShapes(c,asset.path.get()).level==CollisionReport::MSG_SUCCESS);
	auto other=NodeDummy::create();other->setParent(c);
	Vector<ObjectMeshClusterPtr> only;only.append(c);
	AT_REQUIRE(splitClusters(2.f,only).level==CollisionReport::MSG_SUCCESS && !c->getBody() && c->getNumChildren()>1);
	const int groups=c->getNumChildren();
	const auto check=[&]{
		const auto b=c->getBody();AT_REQUIRE(b && b->getNumShapes()==3 && c->getNumChildren()==1 && c->getChild(0)==other);
		QSet<int> found;
		for(int i=0;i<3;++i){
			const auto t=b->getShapeTransform(i).getTranslate();
			const auto sphere=checked_ptr_cast<ShapeSphere>(b->getShape(i));AT_REQUIRE(sphere);
			const auto k=qRound(t.x/3.f);AT_REQUIRE(k>=1 && k<=3 && nearValue(t.x,k*3) && nearValue(t.y,0.) && nearValue(t.z,0.));
			AT_REQUIRE(nearValue(sphere->getRadius(),k*.25));found.insert(k);
		}
		AT_REQUIRE(found.size()==3);
	};
	AT_REQUIRE(uniteClusters(only).level==CollisionReport::MSG_SUCCESS);check();
	Undo::undo();AT_REQUIRE(!c->getBody() && c->getNumChildren()==groups);
	Undo::redo();check();
});
vegetation("COL-08","Удаление тела под отключённым родителем и восстановление собственного Enabled при отмене.",[&](const auto &c,const NodePtr &parent,EditorScene &s){
	const auto asset=shapeSource(s);
	AT_REQUIRE(CollisionShapes::createCopyShapes(c,asset.path.get()).level==CollisionReport::MSG_SUCCESS);
	auto body=c->getBody();AT_REQUIRE(body && body->isEnabled());
	parent->setEnabled(false);CollisionShapes::removeCopyShapes(c);AT_REQUIRE(!c->getBody());
	Undo::undo();parent->setEnabled(true);AT_REQUIRE(c->getBody()==body && body->isEnabled());
});

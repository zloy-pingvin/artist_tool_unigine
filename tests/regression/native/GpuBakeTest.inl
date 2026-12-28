// Use the baker's own end-update render and async readbacks. Never pump
// the Qt event loop from the console command or block the render thread.
void Regression::gpuBake(QObject *owner,std::function<void(const QJsonObject &)> done)
{
	struct Run {
		EditorScene scene;
		ObjectMeshStaticPtr high,low;
		::UnigineEditor::Selector *previous=Selection::copySelector();
		BakeGpu::PendingCapturePtr pending;
		EventConnections connections;
		QElapsedTimer elapsed;
		int mode=-1;
		bool requested=false,flushed=false;
		QImage reference;
		QVector<int> channels;
		long long hits=0;
		QImage bake(const std::vector<BakeGpu::SurfaceCapture> *captures)
		{
			BakeCore::Settings settings;
			settings.outputName=captures?"captured":"reference";
			settings.gpuMode=captures!=nullptr;settings.gpuCaptures=captures;
			settings.resolution=64;settings.supersamples=1;
			settings.bakeNormal=settings.bakeShading=false;
			const std::vector<BakeCore::BakeGroup> groups{{{high},{low}}};
			const auto result=BakeCore::bake(groups,settings,[](int,const char *){return true;},[](const auto &){return true;});
			if(!result.success)throw std::runtime_error(result.error.get());
			AT_REQUIRE(result.surfaceSamples>0);
			if(captures){
				AT_REQUIRE(result.surfaceSamples==hits && result.gpuSamples==hits);
			}else{
				AT_REQUIRE(result.gpuSamples==0);
				hits=result.surfaceSamples;
			}
			const QImage image(dataPath()+QString::fromUtf8(result.albedoPath.get()));
			AT_REQUIRE(image.size()==QSize(64,64));
			return image;
		}
	};
	auto a=std::make_shared<Run>();
	auto *timer=new QTimer(owner);timer->setInterval(30);
	a->elapsed.start();
	QObject::connect(timer,&QTimer::timeout,timer,[a,timer,owner,done]{
		QString error,detail;
		try{
			AT_REQUIRE(World::isLoaded() && QByteArray(World::getPath())=="empty_cpp.world" && a->elapsed.elapsed()<20000);
			if(!a->high){
				AT_REQUIRE(!BakeGpu::transfersInFlight());
				Selection::clear();Undo::reset();a->scene.prepareFolder();
				const auto asset=a->scene.primitiveMesh(true);
				for(auto *out:{&a->high,&a->low}){
					*out=ObjectMeshStatic::create(asset.path.get());AT_REQUIRE(*out);
					(*out)->setWorldPosition({10.,10.,10000.});
					Undo::apply(new ::UnigineEditor::CreateNodesAction(*out));a->scene.keep(*out);
				}
				AT_REQUIRE(a->high->getMaterial(0));
				const auto mat=a->high->getMaterial(0)->inherit();
				AT_REQUIRE(mat && mat->findParameter("albedo_color")>=0);
				mat->setParameterFloat4("albedo_color",Math::vec4(.75f,.25f,.125f,1.f));
				a->high->setMaterial(mat,0);
				AT_REQUIRE(BakeGpu::isSurfaceCapturable(a->high,0));
				a->reference=a->bake(nullptr);
				Engine::get()->getEventEndUpdate().connect(a->connections,[p=a.get()]{
					if(p->requested){
						if(!p->flushed && p->pending && !p->pending->ready()){
							p->flushed=true;BakeGpu::flushTransfers();
						}
						return;
					}
					p->requested=true;
					const auto mesh=p->high->getMeshForceRAM();if(!mesh)return;
					const auto streaming=Render::isForceStreaming();
					const auto compile=Render::getShadersCompileMode();
					Render::setForceStreaming(true);Render::setShadersCompileMode(Render::SHADERS_COMPILE_MODE_FORCE);
					p->pending=BakeGpu::requestSurfaceCapture(p->high,mesh,0,p->mode==0?256:128,p->mode);
					Render::setShadersCompileMode(compile);Render::setForceStreaming(streaming);
				});
				return;
			}
			if(!a->requested || BakeGpu::transfersInFlight())return;
			AT_REQUIRE(a->pending && a->pending->ready());
			const std::vector<BakeGpu::SurfaceCapture> captures{BakeGpu::finishCapture(a->pending)};
			const auto &cap=captures.front();
			AT_REQUIRE(cap.valid() && !cap.atlasUV.empty() && cap.coverageWidth==(a->mode==0?256:128));
			AT_REQUIRE(std::count(cap.coverage.begin(),cap.coverage.end(),1)>100);
			AT_REQUIRE((cap.uvChannel==0 || cap.uvChannel==1) && (a->mode!=0 || cap.uvChannel==0));
			a->channels.append(cap.uvChannel);
			const auto image=a->bake(&captures);
			int maxDiff=0;
			for(int y=4;y<60;y++)for(int x=4;x<60;x++){
				const auto c=image.pixel(x,y),ref=a->reference.pixel(x,y);
				AT_REQUIRE(qRed(ref)>qBlue(ref)+40);
				maxDiff=std::max({maxDiff,std::abs(qRed(c)-qRed(ref)),std::abs(qGreen(c)-qGreen(ref)),std::abs(qBlue(c)-qBlue(ref))});
			}
			if(maxDiff>4)throw std::runtime_error(QString("GPU / CPU, UV %1, max ΔRGB %2").arg(a->mode).arg(maxDiff).toStdString());
			a->pending.reset();
			if(++a->mode<2){a->requested=a->flushed=false;return;}
			detail=QString("Auto / UV0 / UV1 выбрали %1 / %2 / %3. Все %4 образцов в каждом режиме получены с GPU. RGB отличается от CPU максимум на 4/255. Отключение GPU не проверено.")
				.arg(a->channels[0]).arg(a->channels[1]).arg(a->channels[2]).arg(a->hits);
		}catch(const std::exception &e){error=QString::fromUtf8(e.what());}
		a->connections.disconnectAll();timer->stop();timer->deleteLater();
		a->scene.cleanup();a->high={};a->low={};Selection::setSelector(a->previous);
		QTimer::singleShot(500,owner,[a,done,detail,error]()mutable{
			if(a->scene.directory && !EditorScene::cleanupFolder(a->scene.folder))error+=" Ошибка очистки "+a->scene.folder;
			done({{"BAKE-10",QJsonObject{{"status",error.isEmpty()?"partial":"fail"},{"note",error.isEmpty()?detail:error}}}});
		});
	});
	timer->start();
}

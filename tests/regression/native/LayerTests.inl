// Leave only the durable journal, just as on opening a world last saved
// before the interrupted write. No async draws or files are left in flight.
bool interruptTestWrite(const NodePtr &root, const LandscapeLayerMapPtr &layer)
{
	Plan plan;
	if (!plan.prepare(root) || !plan.pixels) return false;
	auto &paint = *static_cast<Paint *>(plan.pixels.get());
	Job job{paint.updates,true,{},paint.repack,paint.tickets};
	const auto guid = layer->getGUID();
	const auto id = key(guid);
	WriteJournal journal(id);
	if (!journal.records().isEmpty() || !job.repack.contains(id)) return false;
	trackWrites(job,paint.owner);
	MapCompression compression;
	if (!journal.record(job,id) || !compression.begin(guid,false))
	{
		journal.complete({job.token});
		return false;
	}
	layer->removeData(pendingWrites);
	return WriteJournal(id).records().contains(job.token);
}
bool testJournalEmpty(const QString &id) { return WriteJournal(id).records().isEmpty(); }

// Only called with the private, uncompressed 512 x 512 base map created by
// the E2E test. Change the actual source pixels, keeping the layer transform.
void raiseTestBase(const UGUID &id, std::function<void(bool)> done)
{
	Paint edit;
	edit.owner="e2e";
	edit.done=std::move(done);
	for(int y=0;y<512;y+=Tile)
		for(int x=0;x<512;x+=Tile){
			Rect rect{0,0,Tile,Tile,{}};
			rect.pixels.fill(Change{{},{.6f,1.f}},Tile*Tile);
			// A ridge at local X=16 m for the banking and inside bend test.
			for(int col=0;col<Tile;++col){
				const float ridge=std::max(0.f,1.f-std::abs(x+col-128)/16.f);
				if(ridge>0)for(int row=0;row<Tile;++row)
					rect.pixels[row*Tile+col].after.height+=.8f*ridge;
			}
			Patch patch{id,x,y,{rect},{},(1u<<3)|(1u<<12)};
			for(int channel:{3,12}){
				MaskRect plane{channel/4,0,0,Tile,Tile,{},{}};
				plane.after.value.fill(0,Tile*Tile*4);
				plane.after.opacity.fill(0,Tile*Tile*4);
				for(int i=channel%4;i<Tile*Tile*4;i+=4){
					plane.after.value[i]=char(channel==3?128:255);
					plane.after.opacity[i]=char(255);
				}
				patch.masks.append(plane);
			}
			edit.updates.append(patch);
		}
	edit.apply();
}

// The ordinary batch only exercises the private CPU rasterizer.
void testRaster(Regression &run)
{
	const Grid grid{Math::Mat4_identity,1.,1.,1.,1024,512};
	constexpr quint32 channels=1u | (1u<<12) | (1u<<19);
	auto strip=[&](int from,int to,int y,int z,int value){
		Profile rows;
		for(int x:{from,to})
		{
			Section s;
			s.x=x;s.y=y;s.ry=1;s.width=s.core=2.;s.valid=true;s.amount=1.;s.z=z;
			s.columns={-1.,1.};s.channels=channels;
			SurfaceSample sample;
			sample.masks[0]={quint8(value),255};
			sample.masks[12]={0,211};
			sample.masks[19]={quint8(value+1),143};
			s.surface={sample,sample};
			rows.append(s);
		}
		return rows;
	};
	run.check("LAND-16","Стык внутри тайла и на границе. 336 пикселей высот и масок совпадают при обоих порядках.",[&]{
		auto junction=[&](int cx,bool reverse){
			Raster test(grid);
			auto horizontal=strip(cx-20,cx+20,64,7,30);
			auto vertical=strip(0,1,0,9,60);
			for(int i=0;i<2;++i)
			{
				auto &s=vertical[i];s.x=cx;s.y=40+i*48;s.rx=1;s.ry=0;
			}
			if(!reverse) AT_REQUIRE(raster(grid,horizontal,"A",Pass::After,true,test));
			AT_REQUIRE(raster(grid,vertical,"B",Pass::After,true,test));
			if(reverse) AT_REQUIRE(raster(grid,horizontal,"A",Pass::After,true,test));
			Updates edits;
			AT_REQUIRE(resolve(test,UGUID(),edits,channels));
			AT_REQUIRE(edits.size()==(cx==128?2:1));
			QMap<int,QByteArray> result;
			for(const auto &p:edits)
			{
				for(const auto &r:p.rects)
					for(int i=0;i<r.w*r.h;++i)
					{
						int key=(p.y+r.y+i/r.w)*1024+p.x+r.x+i%r.w-cx;
						const auto pixel=r.pixels[i].after;
						AT_REQUIRE(!r.pixels[i].before.opacity);
						result[key]=QByteArray(reinterpret_cast<const char*>(&pixel),sizeof(pixel));
					}
				for(const auto &r:p.masks)
					for(int i=0;i<r.w*r.h;++i)
					{
						int key=(p.y+r.y+i/r.w)*1024+p.x+r.x+i%r.w-cx;
						result[key].append(r.after.value.mid(4*i,4)).append(r.after.opacity.mid(4*i,4));
					}
			}
			AT_REQUIRE(result.size()==336);
			return result;
		};
		const auto reference=junction(64,false);
		AT_REQUIRE(reference==junction(128,false));
		AT_REQUIRE(reference==junction(64,true));
		AT_REQUIRE(reference==junction(128,true));
	});
	run.check("LAND-01","В памяти создан первый патч высот для подъёма на 2 м. Полное покрытие внутри следа, снаружи нет изменений. Файл LMap и декаль не создавались.",[&]{
		Raster test(grid);
		auto slope=strip(44,52,64,7,30);
		slope.last().z=9;
		AT_REQUIRE(raster(grid,slope,"A",Pass::After,true,test));
		Updates out;
		AT_REQUIRE(resolve(test,UGUID(),out,channels) && out.size()==1);
		const auto &patch=out.first();
		QSet<int> pixels;
		for(const auto &rect:patch.rects)
			for(int i=0;i<rect.pixels.size();++i)
			{
				const int x=patch.x+rect.x+i%rect.w,y=patch.y+rect.y+i/rect.w;
				AT_REQUIRE(x>=44 && x<52 && y>=62 && y<66);
				const auto &pixel=rect.pixels[i];
				AT_REQUIRE(pixel.before.opacity==0 && pixel.after.opacity==1);
				AT_REQUIRE(nearValue(pixel.after.height,7.+(x+.5-44)*.25));
				pixels.insert(y*1024+x);
			}
		AT_REQUIRE(pixels.size()==32);
	},false);
	run.check("LAND-15","На Т-стыке проверена независимость результата от порядка двух дорог и сохранность дальнего участка. Реальная запись слоя не выполнялась.",[&]{
		auto join=[&](bool reverse){
			Raster test(grid);
			auto main=strip(12,116,64,7,30);
			auto side=strip(0,1,0,9,60);
			for(int i=0;i<2;++i)
			{
				auto &s=side[i];s.x=64;s.y=64+i*30;s.rx=1;s.ry=0;
			}
			// The edited strip allocates the dirty tiles. Its neighbour contributes to both passes.
			if (reverse)
			{
				AT_REQUIRE(raster(grid,main,"A",Pass::After,true,test));
				AT_REQUIRE(raster(grid,side,"B",Pass::Both,true,test));
			}
			else
			{
				AT_REQUIRE(raster(grid,side,"B",Pass::After,true,test));
				AT_REQUIRE(raster(grid,main,"A",Pass::Both,true,test));
			}
			Updates out;
			AT_REQUIRE(resolve(test,UGUID(),out,channels));
			QMap<int,float> heights;
			for(const auto &patch:out)
				for(const auto &r:patch.rects)
					for(int i=0;i<r.pixels.size();++i)
					{
						const int x=patch.x+r.x+i%r.w,y=patch.y+r.y+i/r.w;
						const auto &p=r.pixels[i];
						if(p.before.height==p.after.height && p.before.opacity==p.after.opacity)continue;
						if(reverse) { AT_REQUIRE(y<86); }
						else { AT_REQUIRE(x>20 && x<108); }
						AT_REQUIRE(p.after.opacity>0 && p.after.height>=6.9999f && p.after.height<=9.0001f);
						if(x>=62 && x<66 && y>=64 && y<66) heights.insert(y*1024+x,p.after.height);
					}
			AT_REQUIRE(heights.size()==8 && heights.contains(64*1024+64));
			AT_REQUIRE(heights[64*1024+64]>7.f && heights[64*1024+64]<9.f);
			return heights;
		};
		AT_REQUIRE(join(true)==join(false));
	},false);
	run.check("LAND-17","Перенос между тайлами очищает старый след и не касается дальних тайлов. Запись файла не выполнялась.",[&]{
		Raster test(grid);
		AT_REQUIRE(raster(grid,strip(124,133,64,7,30),"A",Pass::Before,true,test));
		AT_REQUIRE(raster(grid,strip(650,658,64,9,60),"A",Pass::After,true,test));
		AT_REQUIRE(raster(grid,strip(905,922,64,8,90),"B",Pass::Both,true,test));
		Updates out;
		AT_REQUIRE(resolve(test,UGUID(),out,channels));
		int previous=0,next=0;
		for(const auto &patch:out)
			for(const auto &r:patch.rects)
				for(int i=0;i<r.pixels.size();++i)
				{
					const int x=patch.x+r.x+i%r.w;
					const auto &pixel=r.pixels[i];
					if(x>=124&&x<133) { AT_REQUIRE(pixel.before.opacity==1 && pixel.after.opacity==0);++previous; }
					else { AT_REQUIRE(x>=650 && x<658 && pixel.before.opacity==0 && pixel.after.opacity==1);++next; }
				}
		AT_REQUIRE(previous==36 && next==32);
	},false);
	run.check("LAND-18","Растеризатор отказал для выхода за левую и правую границы до загрузки текстур. Диалог не проверен.",[&]{
		for(int x:{-1,1020})
		{
			Raster test(grid);
			AT_REQUIRE(!raster(grid,strip(x,x+8,64,8,90),"A",Pass::After,true,test));
		}
	},false);
	run.check("LAND-19","Проверена совместимость сохранённого размера и масштаба сетки. Изменения мира не создавались.",[&]{
		const auto key=grid.indexKey();
		AT_REQUIRE(grid.compatible(key) && !grid.compatible("broken"));
		auto changed=grid;
		changed.scale=2.;
		AT_REQUIRE(!changed.compatible(key));
		changed=grid;
		changed.nx+=128;
		AT_REQUIRE(!changed.compatible(key));
	},false);
	run.check("SURF-21","Обнуление покрытия ранее назначенных масок без изменения высоты проверено в буферах записи.",[&]{
		Raster test(grid);
		auto before=strip(44,52,64,7,30);
		auto after=before;
		for(auto &s:after) { s.channels=0; for(auto &sample:s.surface) sample.masks={}; }
		AT_REQUIRE(raster(grid,before,"A",Pass::Before,true,test));
		AT_REQUIRE(raster(grid,after,"A",Pass::After,true,test));
		Updates out;
		AT_REQUIRE(resolve(test,UGUID(),out,channels));
		AT_REQUIRE(out.size()==1 && out[0].rects.isEmpty() && out[0].masks.size()==3);
		for(const auto &m:out[0].masks) AT_REQUIRE(m.after.opacity==QByteArray(m.w*m.h*4,0));
	},false);
	run.check("SURF-23","Проверены каналы 0, 12, 19. Удаление 12 оставляет каналы 0 и 19 без патчей. Проверка в памяти.",[&]{
		Raster test(grid);
		auto before=strip(44,52,64,7,30);
		auto after=before;
		for(auto &s:after) {s.channels&=~(1u<<12);for(auto &sample:s.surface) sample.masks[12]={};}
		AT_REQUIRE(raster(grid,before,"A",Pass::Before,true,test));
		AT_REQUIRE(raster(grid,after,"A",Pass::After,true,test));
		Updates out;
		AT_REQUIRE(resolve(test,UGUID(),out,channels));
		AT_REQUIRE(out.size()==1 && out[0].masks.size()==1);
		const auto &m=out[0].masks.first();
		AT_REQUIRE(m.block==3 && m.w*m.h==32 && m.after.opacity==QByteArray(128,0));
		for(int i=0;i<32;++i) AT_REQUIRE(uchar(m.before.opacity.at(i*4))==211);
	},false);
}

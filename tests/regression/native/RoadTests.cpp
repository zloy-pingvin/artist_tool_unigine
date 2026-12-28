#include "Regression.h"
#include "RoadBuilder.h"

#include <QJsonDocument>
#include <QTemporaryDir>
#include <algorithm>

namespace ArtistTool
{
using namespace Unigine;
namespace
{
RoadSettings profileSettings()
{
	RoadSettings s;
	s.output = ROAD_OUTPUT_TERRAIN;
	s.terrain_mode = TerrainMode::Off;
	s.surface.enabled = true;
	s.vertex_colors = false;
	for (int i=0; i<3; ++i)
	{
		auto &curve = s.surface.curves[i];
		curve = {{-1.,0.},{0.,i==0 ? 0. : i==1 ? 10. : -20.},{1.,0.}};
		for (auto &k : curve) k.masks[i==0 ? 3 : i==1 ? 9 : 12] = 100;
	}
	return s;
}

// Synthetic survey, identical height inputs on every machine.
void ground(RoadTerrainPreview &terrain, bool hill = false)
{
	for (int i : terrain.pending)
	{
		const auto y = double(terrain.samples[i].y);
		terrain.ground[i] = hill ? 3.+.01*y+std::max(0.,2.-std::abs(y-20.))*.075 : 3.;
	}
	terrain.pending.clear();
}

RoadTerrainPreview grade(TerrainMode mode,double strength,double distance,double sensitivity,double offset=0.)
{
	RoadTerrainPreview t;
	t.prepare({{0.,0.,0.},{0.,40.,0.}},{0,1},{2.,2.},{2.,2.},{0.,0.},{false,false},false);
	ground(t,true);
	RoadSmoothing p{distance,sensitivity,strength,offset,3.,1.};
	t.configure({p,p},mode);
	ground(t,true);
	t.finish();
	return t;
}
}

void Regression::roads()
{
	if (!wants({"ROAD","SURF","LAND","VIEW","CUT","CRV"})) return;
	RoadLayer::testRaster(*this);

	// Use a real path and the same grid generator as Generate, without picking
	// a scene node or publishing assets. Each invocation has a fresh builder.
	auto straight = [](const RoadSettings &s, bool closed=false) {
		RegressionCurve curve{{0.,0.,0.},{0.,20.,0.},{0.,40.,0.}};
		if (closed) curve.path->getChild(2)->setPosition({20.,20.,0.});
		RoadBuilder road;
		road.root_ = curve.root;
		road.editor_.setRoot(curve.root);
		road.editor_.setClosed(closed);
		road.settings_ = s;
		road.settings_.closed = closed;
		road.rebuild_grid(false);
		return road.grid_;
	};

	check("ROAD-11","На S-образном повороте уменьшение угла добавляет сечения. Проверены ширина и непрерывность кромок, без визуального контроля.",[] {
		RegressionCurve curve{{0.,0.,0.},{0.,12.,0.},{12.,15.,0.},{12.,27.,0.},{0.,30.,0.}};
		RoadBuilder road;
		road.root_=curve.root;
		road.editor_.setRoot(curve.root);
		int previous=0;
		for(int angle:{15,3})
		{
			road.settings_.max_angle=float(angle);
			road.settings_.inner_round=angle==15?0.f:2.f;
			road.rebuild_grid(false);
			const auto &g=road.grid_;
			AT_REQUIRE(!g.isEmpty() && g.stations>previous);
			previous=g.stations;
			for(int i=1;i<g.stations;i++)
			{
				const auto width=g.vertices[g.index(i,g.columns)]-g.vertices[g.index(i,0)];
				const auto last=g.vertices[g.index(i-1,g.columns)]-g.vertices[g.index(i-1,0)];
				AT_REQUIRE(Math::length(width)>0 && Math::length(width)<8. && Math::dot(width,last)>0);
			}
		}
	},false);
	check("ROAD-01","Временный .mesh сохранён и прочитан. Импорт в проект и назначение материала не проверены.",[] {
		QTemporaryDir dir;
		AT_REQUIRE(dir.isValid());
		RegressionCurve curve{{0.,0.,0.},{0.,20.,0.},{0.,40.,0.}};
		RoadBuilder road;
		road.root_=curve.root;
		road.editor_.setRoot(curve.root);
		road.rebuild_grid(false);
		const auto &g=road.grid_;
		AT_REQUIRE(road.canGenerate() && g.piece_starts.size()==1);
		Math::Vec3 pivot;
		auto mesh=road.make_grid_mesh(0,g.stations-1,pivot,true);
		const auto name=dir.filePath("regression.mesh").toUtf8();
		AT_REQUIRE(mesh && mesh->save(name.constData()));
		auto copy=Mesh::create();
		AT_REQUIRE(copy->load(name.constData()) && copy->getNumSurfaces()==1);
		AT_REQUIRE(copy->getNumIndices(0)==g.numTriangles()*3);
	},false);
	check("ROAD-02","Позиция середины и наклон превью проверены без ввода.",[] {
		RegressionCurve curve{{0.,0.,0.},{0.,10.,0.}};
		RoadBuilder r;
		r.editor_.setRoot(curve.root);
		r.settings_.roll=-10.f;
		r.rebuild_grid(false);
		AT_REQUIRE(nearValue(r.editor_.getPoints().spanPoint(0,.5).y,5));
		AT_REQUIRE(r.midpoint_normals_.size()==1 && nearValue(r.midpoint_normals_[0].z,std::cos(std::acos(-1.)/18)));
	},false);
	check("ROAD-05","При делении унаследована ширина 1,5. Проверен крен −10°. Сброс через панель не проверен.",[] {
		RegressionCurve curve{{0.,0.,0.},{0.,10.,0.}};
		auto a=curve.path->getChild(0),b=curve.path->getChild(1);
		a->setData("artist_tool_width","1.5");
		b->setData("artist_tool_width","1.5");
		RoadBuilder r;
		r.editor_.setRoot(curve.root);
		r.settings_.roll=-10;
		r.rebuild_grid(false);
		auto point=curve.add(curve.root,"mid");
		r.editor_.on_subdivide(a,b,point);
		AT_REQUIRE(nearValue(QByteArray(point->getData("artist_tool_width")).toDouble(),1.5));
		AT_REQUIRE(nearValue(r.grid_.vertices[r.grid_.columns].z-r.grid_.vertices[0].z,6.*std::sin(std::acos(-1.)/18)));
	},false);
	check("ROAD-09","Ширина 8 м на каждом сечении. Между смещениями ±2 м разница 4 м.",[&] {
		RoadSettings s;
		s.width=8; s.step=5; s.columns=2; s.side_offset=2;
		auto a=straight(s);
		s.side_offset=-2;
		auto b=straight(s);
		AT_REQUIRE(a.stations==9 && b.stations==9);
		for (int i=0;i<9;++i)
		{
			const int j=a.index(i,0);
			AT_REQUIRE(nearValue(a.vertices[j+2].x-a.vertices[j].x,8));
			AT_REQUIRE(nearValue(a.vertices[j].x-b.vertices[j].x,4));
		}
	});
	check("ROAD-10","При смене шага 5 → 1 и полос 2 → 6 получено 32 → 480 треугольников.",[&] {
		RoadSettings s;
		s.width=8;s.step=5;s.columns=2;
		const auto a=straight(s);
		s.step=1;s.columns=6;
		const auto b=straight(s);
		AT_REQUIRE(a.stations==9 && a.numTriangles()==32 && b.stations==41 && b.numTriangles()==480);
		AT_REQUIRE(nearValue(b.vertices[6].x-b.vertices[0].x,8));
	});
	check("ROAD-12","Границы кусков и UV проверены. Удаление прежних результатов в мире не проверено.",[&] {
		RoadSettings s;
		s.step=1;s.piece_length=10;
		const auto g=straight(s);
		AT_REQUIRE(g.piece_starts.size()==4);
		for (int i=0;i<4;++i)
		{
			// A cut can add a station. Measure the physical interval, not the row count.
			const auto &a=g.vertices[g.index(g.piece_starts[i],0)];
			const auto &b=g.vertices[g.index(g.pieceEnd(i),0)];
			AT_REQUIRE(nearValue(b.y-a.y,10.,.0001));
			AT_REQUIRE(nearValue(g.uvs[g.index(g.pieceEnd(i),0)].y,-(i+1)*10./s.uv_length));
		}
		s.piece_length=100;
		AT_REQUIRE(straight(s).piece_starts.size()==1);
	},false);
	check("ROAD-16","Повторы UV и поворот 90° проверены по координатам всех трёх сеток.",[&] {
		RoadSettings s;
		s.uv_length=4;s.uv_width=1;s.uv_rotation=0;
		const auto a=straight(s);
		s.uv_length=8;s.uv_width=2;
		const auto b=straight(s);
		s.uv_rotation=90;
		const auto c=straight(s);
		AT_REQUIRE(!a.isEmpty() && a.vertices==b.vertices && b.vertices==c.vertices);
		AT_REQUIRE(nearValue(a.uvs.last().x,1) && nearValue(a.uvs.last().y,-10));
		AT_REQUIRE(nearValue(b.uvs.last().x,2) && nearValue(b.uvs.last().y,-5));
		AT_REQUIRE(nearValue(std::abs(c.uvs.last().x),5) && nearValue(std::abs(c.uvs.last().y),2));
	});
	check("ROAD-25","Совмещённые точки не создают NaN. Пустая и чрезмерная сетки отклонены до записи.",[] {
		RegressionCurve curve{{0.,0.,0.},{0.,0.,0.},{0.,5.,0.}};
		RoadBuilder r;
		r.editor_.setRoot(curve.root);
		r.rebuild_grid(false);
		for (auto &v:r.grid_.vertices) AT_REQUIRE(std::isfinite(v.x)&&std::isfinite(v.y)&&std::isfinite(v.z));
		curve.path->getChild(2)->setPosition({0.,0.,0.});
		r.rebuild_grid(false);
		AT_REQUIRE(!r.canGenerate());
		bool warned=false;
		r.on_message=[&](int,const QString &text){warned=!text.isEmpty();};
		curve.path->getChild(2)->setPosition({0.,2000.,0.});
		r.settings_.step=.05f;
		r.rebuild_grid(false);
		AT_REQUIRE(warned && !r.canGenerate());
	});
	check("LAND-11","При смещениях −0,5 и 1 м проверены ширина участка полного влияния, переход 1–3 м и точное примыкание к исходным высотам с обеих сторон.",[]{
		for(auto mode:{TerrainMode::Auto,TerrainMode::Full})
			for(double offset:{-.5,1.})
			{
				const auto t=grade(mode,100,5,100,offset);
				AT_REQUIRE(t.rows.size()>12 && t.target.size()==t.samples.size());
				for(int i:{5,int(t.rows.size()/2)})for(int sign:{-1,1})
				{
					const int mid=i*t.Across+t.Mid;
					const int core=mid+t.Core*sign,outer=mid+t.Outer*sign;
					const double width=2.+offset,fade=mode==TerrainMode::Auto && i==5?1.:3.;
					AT_REQUIRE(nearValue(t.opacity[core],1.) && nearValue(t.opacity[outer],0.));
					AT_REQUIRE(nearValue(std::abs(t.samples[core].x),width));
					AT_REQUIRE(nearValue(std::abs(t.samples[outer].x),width+fade));
					AT_REQUIRE(nearValue(t.target[outer],t.ground[outer]));
					for(int j=t.Core;j<t.Outer;j++) AT_REQUIRE(t.opacity[mid+j*sign]>t.opacity[mid+(j+1)*sign]);
				}
			}
	});
	check("LAND-13","У четырёх контрольных точек проверен переход 0 → 80 → 80 → 0% и независимость длины окна. Групповое выделение не проверялось.",[]{
		RoadTerrainPreview t;
		t.prepare({{0.,0.,0.},{0.,10.,0.},{0.,20.,0.},{0.,30.,0.}},{0,1,2,3},
			{2.,2.,2.,2.},{2.,2.,2.,2.},{0.,0.,0.,0.},{false,false,false,false},false);
		ground(t);
		RoadSmoothing base{},left{},right{};
		base.strength=0;left.strength=right.strength=80;left.distance=8;right.distance=12;
		t.configure({base,left,right,base},TerrainMode::Full);
		AT_REQUIRE(t.valid_rows>20);
		// At quarter span smoothstep gives 5/32. Check the actual world positions
		// independently of the blend factors calculated by the preview.
		const double strengths[]={0,12.5,40,67.5,80,80,80,80,80,67.5,40,12.5,0};
		for(int j=0;j<=12;++j)
		{
			const int i=qRound(2.5*j/t.step);
			AT_REQUIRE(i<t.rows.size() && nearValue(t.samples[i*t.Across+t.Mid].y,2.5*j));
			AT_REQUIRE(nearValue(t.rows[i].smoothing.strength,strengths[j],.001));
		}
		AT_REQUIRE(nearValue(t.rows[qRound(15./t.step)].smoothing.distance,10.));
	},false);

	auto profile=[](const RoadSettings &settings,Math::vec4 mask) {
		RoadBuilder road;
		road.settings_=settings;
		auto &t=road.terrain_;
		t.prepare({{0.,0.,0.},{0.,10.,0.}},{0,1},{2.,2.},{2.,2.},{0.,0.},{false,false},false);
		ground(t);
		t.configure({},settings.terrain_mode);
		auto &g=road.grid_;
		g.columns=1;g.stations=2;
		g.color_along={0.,1.};g.color_across={0.,1.,0.,1.};g.masks.fill(mask,4);
		road.apply_surface_profile();
		ground(t);
		t.finish();
		AT_REQUIRE(t.rows.size()>6 && t.surfaceCount()>0 && t.relief.size()==t.surfaceCount()*t.rows.size());
		return t;
	};
	check("SURF-01","В режиме Off разница Flat и Base −10 см равна −0,10 м. Публикация LMap не выполнялась.",[&] {
		auto s=profileSettings();
		AT_REQUIRE(s.usesSurfaceProfile()&&s.usesTerrainLayer()&&s.usesColorMasks());
		AT_REQUIRE(nearValue(profile(s,{1,0,0,1}).displacement(6,0),0));
		s.surface.curves[0][1].pos.setY(-10);
		auto t=profile(s,{1,0,0,1});
		AT_REQUIRE(nearValue(t.displacement(6,0),-.1) && nearValue(t.max_cut,.1));
		s.surface.enabled=false;
		AT_REQUIRE(!s.usesTerrainLayer()&&!s.usesColorMasks());
	},false);
	check("SURF-04","Узкая колея в четырёх положениях. По 201 образцу на интервал без скачков и петель.",[] {
		for(double x:{-.7,-.5,-.05,.6})
		{
			RoadSurface::Curve c={{-1,0},{x,0},{x+.02,-32},{x+.04,-1},{1,0}};
			for(int i=0;i<4;i++)
			{
				auto a=c[i].pos,b=c[i+1].pos;
				auto h=RoadSurface::handles(c,i,4.);
				AT_REQUIRE(a.x()<=h.first.x() && h.first.x()<=h.second.x()+1e-10 && h.second.x()<=b.x());
				for(int k=0;k<=200;k++)
				{
					double z=RoadSurface::evaluate(c,a.x()+(b.x()-a.x())*k/200.,4.);
					AT_REQUIRE(z>=qMin(a.y(),b.y())-.0001 && z<=qMax(a.y(),b.y())+.0001);
				}
			}
		}
	});
	check("SURF-12","Base 0, G +10 см, B −20 см при весах 0,5 дают −7,5 см.",[&] {
		AT_REQUIRE(nearValue(profile(profileSettings(),{1,.5f,.5f,1}).displacement(6,0),-.075));
	});
	check("SURF-13","Прозрачность G и B 100 → 50 → 0 → 100%. Проверены маски, высоты и сохранность кривых.",[&] {
		for(int i=1;i<=2;++i)
		{
			auto s=profileSettings();
			const auto orig=s.surface.curves;
			for(int v:{100,50,0,100})
			{
				(i==1?s.surface.green:s.surface.blue)=v;
				s.surface=RoadSurface::read(s.surface.json());
				AT_REQUIRE(orig==s.surface.curves);
				auto t=profile(s,{1,float(i==1),float(i==2),1});
				AT_REQUIRE(nearValue(t.displacement(6,0),v*.01*(i==1?.1:-.2)));
				int id=i==1?9:12;
				AT_REQUIRE(t.masks.contains(id)==(v!=0));
				if(v) AT_REQUIRE(t.masks[id].size()>1 && t.masks[id][1].value==(v*255+50)/100);
			}
		}
	});
	check("SURF-14","R гасит края и торцы открытой дороги. Замыкание отключает торцевое затухание.",[&] {
		auto s=profileSettings();s.color_start_fade=s.color_end_fade=2;s.step=1;
		auto a=straight(s),b=straight(s,true);
		for(double u:{0.,1.}) AT_REQUIRE(a.surfaceWeights(1.,u).x==0);
		for(double x:{0.,2.}) AT_REQUIRE(a.surfaceWeights(x,.5).x==0);
		for(double x:{0.,3.}) AT_REQUIRE(b.surfaceWeights(x,.5).x==1);
		AT_REQUIRE(nearValue(a.surfaceWeights(.05,.5).x,.5));
	});
	check("SURF-15","Point To Point даёт 1,0,1. To Middle даёт 1 на узлах и 0 между ними.",[&] {
		auto s=profileSettings();
		auto a=straight(s);s.color_green=ROAD_GREEN_TO_MIDDLE;auto b=straight(s);
		for(int i=0;i<3;++i) AT_REQUIRE(a.surfaceWeights(i,.5).y==1-i%2 && b.surfaceWeights(i,.5).y==1);
		for(double x:{.5,1.5}) AT_REQUIRE(nearValue(b.surfaceWeights(x,.5).y,0));
	});
	check("SURF-16","Noise Size меняет распределение. Clip 0, 60 и 100% увеличивает долю чёрного. На 100% нет грязи и ямы B.",[&] {
		auto s=profileSettings();s.step=.5f;s.color_noise_size=1;
		auto a=straight(s);
		s.color_noise_size=3;
		AT_REQUIRE(a.masks!=straight(s).masks);
		int zero=-1;
		for(int value:{0,60,100})
		{
			s.color_noise_clip=float(value);
			auto g=straight(s);
			int n=0;
			for(auto &v:g.masks) if(v.z==0) ++n;
			AT_REQUIRE(n>zero);
			zero=n;
			if(value!=100) continue;
			AT_REQUIRE(n==g.masks.size());
			auto t=profile(s,g.surfaceWeights(.55,.5));
			AT_REQUIRE(!t.masks.value(12).isEmpty() && t.masks[12][0].value==0 && t.displacement(3,0)>=0);
		}
	});
	check("SURF-17","Поля RGB независимы от записи в вершины. Визуальный режим не проверялся.",[&] {
		auto s=profileSettings();auto a=straight(s);
		s.vertex_colors=true;auto b=straight(s);
		AT_REQUIRE(!a.masks.isEmpty() && a.masks==b.masks && a.masks!=a.colors && b.masks==b.colors);
	},false);
	check("SURF-19","Явный ноль имеет opacity 255, без назначения нет канала. Нижний слой не менялся.",[&] {
		auto s=profileSettings();s.surface.blue=0;
		for(auto &k:s.surface.curves[0]) k.masks[12]=0;
		auto t=profile(s,{1,0,0,1});
		AT_REQUIRE(!t.masks.value(12).isEmpty() && t.masks[12][0].value==0 && t.masks[12][0].opacity==255);
		for(auto &k:s.surface.curves[0]) k.masks.remove(12);
		AT_REQUIRE(!profile(s,{1,0,0,1}).masks.contains(12));
	},false);
	check("SURF-20","При B 0 / 0,5 / 1 маска 12 равна 0 / 128 / 255. В Base задана 3, в G задана 9.",[&] {
		for(float b:{0.f,.5f,1.f})
		{
			auto t=profile(profileSettings(),{1,.5f,b,1});
			AT_REQUIRE(!t.masks.value(12).isEmpty() && t.masks[12][0].value==qRound(255*b) && t.masks[12][0].opacity==255);
		}
	});
	check("SURF-22","JSON пресета сохраняет три кривые, маски, Opacity и Clip. Перезагрузка мира не проверена.",[] {
		auto s=profileSettings();s.terrain_layer="test";s.surface.blue=65;s.color_noise_clip=70;
		auto j=s.presetJson();
		AT_REQUIRE(!j.contains("terrain_layer")&&!j.contains("new_terrain_layer")&&!j.contains("closed"));
		auto data=QJsonDocument::fromJson(QJsonDocument(j).toJson()).object();
		auto p=RoadSurface::read(data.value("surface").toObject());
		AT_REQUIRE(p.curves==s.surface.curves && p.blue==65 && p.enabled && data["color_noise_clip"].toInt()==70);
	},false);
	check("LAND-09","На тестовом бугре сила 0 не меняет высоту. Сила 100 и рост Distance увеличивают срез и длину перехода.",[] {
		auto a=grade(TerrainMode::Full,0,4,50),b=grade(TerrainMode::Full,100,4,50),c=grade(TerrainMode::Full,100,16,50);
		AT_REQUIRE(nearValue(a.max_cut,0.) && b.max_cut>0 && c.max_cut>b.max_cut);
		const auto touched=[](const RoadTerrainPreview &t) {
			int count=0;
			for(int i=0;i<t.rows.size();++i)
			{
				const double y=i*t.step;
				const double z=3.+.01*y+std::max(0.,2.-std::abs(y-20.))*.075;
				if(t.rows[i].amount>.00001 && std::abs(t.rows[i].center_height-z)>1.e-5) ++count;
			}
			return count;
		};
		AT_REQUIRE(touched(c)>touched(b));
	});
	check("LAND-10","Чувствительность Auto увеличивает коррекцию на изломе относительно ровного уклона.",[] {
		auto a=grade(TerrainMode::Auto,100,5,0),b=grade(TerrainMode::Auto,100,5,100);
		AT_REQUIRE(b.rows.size()>10 && b.max_cut>a.max_cut);
		AT_REQUIRE(nearValue(b.rows[5].left_falloff,1.) && nearValue(b.rows[b.rows.size()/2].left_falloff,3.));
	});
}
}

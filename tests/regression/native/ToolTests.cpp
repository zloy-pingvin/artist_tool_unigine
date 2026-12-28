#include "Regression.h"
#include "AlbedoData.h"
#include "PathPlacer.h"
#include "MeasureTool.h"
#include "AssetBrowserJump.h"
#include "ReloadPolicy.h"
#include <QStandardItemModel>
#include "PhysicsShapeFit.h"
#include "WireBuilder.h"
#include "WireShape.h"
#include <algorithm>
#include <vector>

namespace ArtistTool
{
using namespace Unigine;
void Regression::tools()
{
	check("APP-13","Загрузчик дождался стабильной версии и готовности редактора. За десять проверок загрузил один раз. Модальное окно не открывалось.",[]{
		ReloadPolicy policy;
		bool idle=true;
		int count=0;
		const auto tick=[&](int revision){
			return policy.check(QDateTime::fromSecsSinceEpoch(revision),[&]{return idle;},[&]{++count;return true;});
		};
		for(int n:{1,2,2,2,3,3,3})AT_REQUIRE(tick(n)==ReloadPolicy::Waiting);
		idle=false;
		for(int i=0;i<10;++i)AT_REQUIRE(tick(3)==ReloadPolicy::Waiting);
		AT_REQUIRE(!count);
		idle=true;AT_REQUIRE(tick(3)==ReloadPolicy::Loaded);
		for(int i=0;i<10;++i)AT_REQUIRE(tick(3)==ReloadPolicy::Waiting);
		AT_REQUIRE(count==1);
	},false);
	check("APP-14","Три отказа, остановка повторов и возврат старого файла с исходной датой. Проверены повторный вход и переход на новую версию. Отказ смоделирован.",[]{
		ReloadPolicy policy;
		int attempts=0,stops=0,success=0;
		for(int n:{1,2,1,3}){
			for(int i=0;i<20;++i){
				const auto time=QDateTime::fromSecsSinceEpoch(n);
				const auto result=policy.check(time,[]{return true;},[&]{
					++attempts;
					AT_REQUIRE(policy.check(time,[]{return true;},[]{return true;})==ReloadPolicy::Waiting);
					return n!=2;
				});
				stops+=result==ReloadPolicy::Exhausted;
				success+=result==ReloadPolicy::Loaded;
			}
			if(n==2)AT_REQUIRE(attempts==3 && stops==1 && !success);
			if(n==1 && stops)AT_REQUIRE(attempts==4 && success==1);
		}
		AT_REQUIRE(attempts==5 && stops==1 && success==2);
	},false);
	check("MEAS-07","Проверены режимы, переключение лупы и расчёт замедления. Указатель, его системная скорость и камера не менялись.",[]{
		MeasureTool tool;
		for(bool enabled:{false,true,false}){
			tool.setLoupe(enabled);
			AT_REQUIRE(tool.isLoupe()==enabled);
		}
		for(auto mode:{MeasureTool::MODE_ANGLE,MeasureTool::MODE_FIGURE,MeasureTool::MODE_DISTANCE}){
			tool.setMode(mode);
			AT_REQUIRE(tool.getMode()==mode && !tool.isMeasuring());
		}
#ifdef _WIN32
		int previous=1;
		for(int speed=1;speed<=20;++speed){
			const int slow=MeasureTool::slow_mouse_speed(speed);
			AT_REQUIRE(slow>=previous && slow<=speed);
			previous=slow;
		}
		AT_REQUIRE(MeasureTool::slow_mouse_speed(10)==5 && previous==11);
#endif
	},false);
	check("DBG-02","На модели папок проверен поиск по полному пути, включая одинаковые имена, корень и отсутствующий путь. Диалоги не открывались.",[]{
		QStandardItemModel model;
		auto *root=new QStandardItem("data");
		model.appendRow(root);
		for(const auto *name:{"a","b"}){
			auto *folder=new QStandardItem(name);
			root->appendRow(folder);
			folder->appendRow(new QStandardItem("same"));
		}
		AT_REQUIRE(AssetBrowserJump::find_folder(&model,{})==root->index());
		AT_REQUIRE(AssetBrowserJump::find_folder(&model,{"b","same"})==root->child(1)->child(0)->index());
		AT_REQUIRE(!AssetBrowserJump::find_folder(&model,{"a","missing","same"}).isValid());
	},false);
	check("CRV-03","Флаг Corner меняет изгиб и снимается без сдвига точек. Групповое выделение не проверялось.",[] {
		RegressionCurve curve{{0.,0.,0.},{0.,10.,0.},{10.,10.,0.}};
		auto before=CurvePoints::collect(curve.path,false);
		auto point=curve.path->getChild(1);
		point->setData(CURVE_CORNER_DATA,"1");
		auto corner=CurvePoints::collect(curve.path,false);
		point->removeData(CURVE_CORNER_DATA);
		auto after=CurvePoints::collect(curve.path,false);
		AT_REQUIRE(corner.corners[1] && !after.corners[1]);
		AT_REQUIRE(before.positions==corner.positions && before.positions==after.positions);
		AT_REQUIRE(before.spanPoint(0,.5)!=corner.spanPoint(0,.5) && before.spanPoint(0,.5)==after.spanPoint(0,.5));
	},false);
	check("CRV-04","Середина пролёта 10 м находится на 5 м. Правила выбора пар не проверены.",[] {
		RegressionCurve c{{0.,0.,0.},{10.,0.,0.}};
		auto points=CurvePoints::collect(c.path,false);
		AT_REQUIRE(points.spans()==1 && nearValue(points.spanPoint(0,.5).x,5));
	},false);
	check("CRV-05","У замкнутой кривой есть ровно один пролёт между последней и первой точками. Вставка в сцену не проверена.",[] {
		RegressionCurve c{{0.,0.,0.},{10.,0.,0.},{0.,10.,0.}};
		auto points=CurvePoints::collect(c.path,true);
		AT_REQUIRE(points.spans()==3 && points.spanPoint(2,1.)==points.positions[0]);
		AT_REQUIRE(CurvePoints::collect(c.path,false).spans()==2);
	},false);
	if (wants({"PATH"}))
	{
		auto pathTest=[](double length,auto test) {
			RegressionCurve c{{0.,0.,0.},{length,0.,0.}};
			c.root->setData("artist_tool_path","{}");
			c.add(c.root,"objects");
			PathPlacer path;
			path.root_=c.root;
			path.editor_.setRoot(c.root);
			AT_REQUIRE(path.hasPath());
			path.pattern_.resize(1);
			path.pattern_[0].length=2;
			test(path);
		};
		check("PATH-01","Вычислено пять секций по 2 м, прогноз совпал. Запись выбранного ассета и Undo не выполнялись.",[&] {
			pathTest(10.,[](PathPlacer &p){
				auto plan=p.compute_slots(p.build_curve(),{2,2,2,2,2,2},true);
				AT_REQUIRE(p.countFill()==5 && plan.size()==5);
				for (int i=0;i<5;++i) AT_REQUIRE(nearValue(plan[i].start.x,2*i) && nearValue(plan[i].end.x,2*i+2));
			});
		},false);
		check("PATH-03","Порядок AAB изменяется на BAA после перестановки. Проверены удаление и очистка паттерна, без выбора файлов.",[&] {
			pathTest(12.,[](PathPlacer &p){
				p.pattern_.append(p.pattern_.first());
				p.pattern_[0].count=2;
				AT_REQUIRE(p.fill_sequence()==QVector<int>({0,0,1,0,0,1}));
				p.pattern_.swapItemsAt(0,1);
				AT_REQUIRE(p.fill_sequence()==QVector<int>({0,1,1,0,1,1}));
				p.pattern_.removeLast();
				AT_REQUIRE(p.countFill()==6);
				p.pattern_.clear();
				AT_REQUIRE(p.countFill()==0);
			});
		},false);
		check("PATH-04","Старт, четыре одинаковых секции и один конец на прямой 10 м.",[&] {
			pathTest(10.,[](PathPlacer &p){
				p.pattern_.resize(3);
				p.pattern_[0].role=PATH_PATTERN_START;
				p.pattern_[1].length=2;
				p.pattern_[2].role=PATH_PATTERN_END;
				p.pattern_[2].length=0;
				AT_REQUIRE(p.fill_sequence()==QVector<int>({0,1,1,1,1,2}));
			});
		});
		check("PATH-05","Измеренная длина меняет прогноз. Шаг применяется к объекту без длины, значение 0 сохранено. Перестановка в мире не проверена.",[&] {
			pathTest(12.,[](PathPlacer &p){
				AT_REQUIRE(p.countFill()==6);
				p.pattern_[0].length=3;
				AT_REQUIRE(p.countFill()==4);
				auto object=p.root_->getChild(1);
				p.settings_.step=1.5f;
				AT_REQUIRE(nearValue(p.object_length(object),1.5));
				object->setData("artist_tool_length","0");
				AT_REQUIRE(p.object_length(object)==0);
				object->setData("artist_tool_length","4");
				AT_REQUIRE(p.object_length(object)==4);
			});
		},false);
		auto onSlope=[](PathPlacer &p) {
			return p.slot_transform({{1.,0.,0.},{1.,4.,3.}},4.f,Math::vec3(1.f,1.f,1.f));
		};
		check("PATH-06","Проверены смена направления и восстановление перпендикулярных осей при конфликте в настройках.",[&] {
			pathTest(10.,[&](PathPlacer &p){
				p.root_->setData("artist_tool_path",R"({"forward_axis":3,"up_axis":2})");
				p.load_settings();
				AT_REQUIRE(p.settings_.up_axis==AXIS_Z_POSITIVE && p.settings_.forward_axis==AXIS_Y_NEGATIVE);
				const auto basis=onSlope(p);
				AT_REQUIRE(basis.getColumn3(1).y<0 && nearValue(Math::length(basis.getColumn3(0)),1.));
				p.settings_.forward_axis=AXIS_Y_POSITIVE;
				AT_REQUIRE(onSlope(p).getColumn3(1)==-basis.getColumn3(1));
			});
		});
		check("PATH-07","На подъёме 3 к 4 проверены наклон и вертикаль в режиме Yaw Only.",[&] {
			PathPlacer p;
			p.settings_.skew=false;
			p.settings_.yaw_only=false;
			const auto tilted=onSlope(p);
			AT_REQUIRE(nearValue(tilted.getColumn3(1).z,.6) && nearValue(tilted.getColumn3(2).z,.8));
			p.settings_.yaw_only=true;
			const auto upright=onSlope(p);
			AT_REQUIRE(nearValue(upright.getColumn3(1).z,0.) && nearValue(upright.getColumn3(2).z,1.));
		});
		check("PATH-08","Skew сохраняет вертикаль и даёт точное примыкание при перепаде 3 м. Проверен возврат, без Undo.",[&] {
			PathPlacer p;
			p.settings_.skew=false;
			const auto before=onSlope(p);
			p.settings_.skew=true;
			const auto skew=onSlope(p);
			AT_REQUIRE(nearValue(skew.getColumn3(1).y,1.) && nearValue(skew.getColumn3(1).z,.75));
			AT_REQUIRE(nearValue(skew.getColumn3(2).z,1.));
			p.settings_.skew=false;
			AT_REQUIRE(onSlope(p).getColumn3(1)==before.getColumn3(1));
		},false);
		check("PATH-16","Заполнение на 6 000 секций ограничено до 5 000. Проверен сигнал отсечения, без создания объектов и Undo.",[&] {
			pathTest(12000.,[](PathPlacer &p){
				bool cut=false;
				AT_REQUIRE(p.fill_sequence(&cut).size()==5000 && cut);
			});
		},false);
	}

	check("MEAS-01","В модели рулетки зафиксированы точки, длина 13 м, горизонталь 5 м и перепад 12 м. Захват вершины и подписи не проверены.",[]{
		MeasureTool m;
		m.add_point({1.,2.,3.});
		m.add_point({4.,6.,15.});
		bool preview=false;
		MeasureTool::Measurement shown;
		AT_REQUIRE(m.getShown(shown,preview) && shown.finished && !preview && shown.points.size()==2);
		auto delta=shown.points.last()-shown.points.first();
		AT_REQUIRE(nearValue(Math::length(delta),13) && nearValue(std::hypot(delta.x,delta.y),5) && delta.z==12);
	},false);
	check("MEAS-03","Изменена высота первой из двух фигур на два шага. Основание и вторая фигура сохранены.",[]{
		MeasureTool m;m.setMode(MeasureTool::MODE_FIGURE);
		m.add_point({1.,2.,3.});m.add_point({4.,6.,15.});
		const auto before=m.measurements_;AT_REQUIRE(before.size()==2);
		m.adjust_figure_height(0,2);
		AT_REQUIRE(m.selected_==0 && nearValue(m.measurements_[0].height,before[0].height+.1));
		AT_REQUIRE(m.measurements_[0].points==before[0].points && m.measurements_[1].points==before[1].points);
		AT_REQUIRE(m.measurements_[1].height==before[1].height);
	});
	check("MEAS-06","Проверены три оси и три плоскости, повтор команды и снятие ограничения после замера.",[]{
		const Math::Vec3 start(1.,2.,3.),end(4.,6.,15.);
		MeasureTool m;
		MeasureTool::SnapPoint target;
		target.kind=MeasureTool::SNAPPED_VERTEX;
		target.target=end;
		for (auto lock:{MeasureTool::LOCK_AXIS,MeasureTool::LOCK_PLANE})
			for(int axis=0;axis<3;++axis)
			{
				m.add_point(start);
				m.set_lock(lock,axis);m.set_lock(lock,axis);
				AT_REQUIRE(m.getLock()==MeasureTool::LOCK_NONE);
				m.set_lock(lock,axis);
				Math::Vec3 point;
				AT_REQUIRE(m.apply_lock(start,target,start,end,point));
				for(int j=0;j<3;++j) AT_REQUIRE(point[j]==((j==axis)==(lock==MeasureTool::LOCK_AXIS)?end[j]:start[j]));
				m.add_point(point);
				AT_REQUIRE(m.getLock()==MeasureTool::LOCK_NONE);
			}
	});
	check("MEAS-08","Повтор точки отфильтрован. Удаление незавершённого размера сохранило первый. Перетаскивание не проверено.",[]{
		MeasureTool m;
		m.add_point({0.,0.,0.});m.add_point({1.,0.,0.});
		m.add_point({2.,0.,0.});m.add_point({2.,0.,0.});
		AT_REQUIRE(m.isMeasurementInProgress() && m.getNumMeasurements()==2);
		m.removeLastPoint();
		AT_REQUIRE(!m.isMeasurementInProgress() && m.getNumMeasurements()==1);
		AT_REQUIRE(m.measurements_.first().finished && m.measurements_.first().points.last().x==1);
	},false);
	check("MEAS-02","Угол между контрольными рёбрами равен 90° и 60°, дополнительный угол равен 120°.",[]{
		AT_REQUIRE(nearValue(MeasureTool::angleAt({1.,0.,0.},{0.,0.,0.},{0.,1.,0.}),90.));
		const double angle=MeasureTool::angleAt({1.,0.,0.},{0.,0.,0.},{.5,std::sqrt(.75),0.});
		AT_REQUIRE(nearValue(angle,60.) && nearValue(180.-angle,120.));
	});
	check("COLOR-06","Яркость 40 проходит Tolerant и отклоняется в Strict. Проверены границы металла. Фильтр мокрых материалов не проверен.",[]{
		using namespace Albedo;
		AT_REQUIRE(nearValue(brightness(40,40,40),40.) && Albedo::check(40,false,limits(false))==VERDICT_OK);
		AT_REQUIRE(Albedo::check(40,false,limits(true))==VERDICT_TOO_DARK);
		AT_REQUIRE(Albedo::check(255,false,limits(false))==VERDICT_TOO_BRIGHT && Albedo::check(179,true,limits(true))==VERDICT_TOO_DARK);
	},false);
	check("PHYS-04","Для точек коробки проверены Auto, Box, Sphere, Cylinder и Capsule. Симуляция и полые шейпы не проверены.",[]{
		std::vector<Math::vec3> p;
		for(float x:{-1.f,1.f})for(float y:{-2.f,2.f})for(float z:{-3.f,3.f})p.emplace_back(x,y,z);
		PrimitiveFit f;
		AT_REQUIRE(chooseBestPrimitive(p,48.,f) && f.kind==PrimitiveFit::BOX && nearValue(f.volume,48.));
		for(auto k:{PrimitiveFit::BOX,PrimitiveFit::CAPSULE,PrimitiveFit::SPHERE,PrimitiveFit::CYLINDER})
		{
			auto fit=fitPrimitive(p,k);
			AT_REQUIRE(fit.kind==k && fit.volume>=47.999 && extraVolume(fit,48.)>=-1.e-6);
		}
	},false);

	if (!wants({"WIRE"})) return;

	// Populate the normal pole cache, without importing assets or touching editor selection.
	auto line = [](int poleCount, int attachments, auto test) {
		RegressionCurve curve{};
		curve.add(curve.root,"mesh");
		WireBuilder w;
		w.root_=curve.root;
		w.poles_cached_=true;
		w.settings_.sag_random=0;
		for(int i=0;i<poleCount;i++)
		{
			WireBuilder::Pole pole;
			pole.id=i+1;
			pole.pivot={10.*i,0.,0.};
			for(int k=1;k<=attachments;++k)
				pole.points.append(WireBuilder::AttachPoint{k,{10.*i,double(k),0.}});
			w.poles_cache_.append(pole);
		}
		test(w);
	};
	check("WIRE-01","Три опоры по два крепления дали четыре провода. Ввод точек и запись ассетов не выполнялись.",[&] {
		line(3,2,[](WireBuilder &w){
			QString error;
			auto ends=w.wire_ends(error);
			AT_REQUIRE(error.isEmpty() && ends.size()==4);
			w.rebuild(ends,error);
			AT_REQUIRE(w.getWires().size()==4 && w.triangles_>0);
		});
	},false);
	check("WIRE-04","Крепления 1/3/5 и 2/3/5, непересекающиеся номера и пустой конец.",[&] {
		line(2,5,[](WireBuilder &w){
			QString error;
			auto &a=w.poles_cache_[0].points;
			auto &b=w.poles_cache_[1].points;
			a.removeAt(3);a.removeAt(1);
			b.removeAt(3);b.removeAt(0);
			auto ends=w.wire_ends(error);
			AT_REQUIRE(error.isEmpty() && ends.size()==2 && ends[0].number==3 && ends[1].number==5);
			b.resize(1);
			AT_REQUIRE(w.wire_ends(error).isEmpty());
			b.clear();
			ends=w.wire_ends(error);
			AT_REQUIRE(ends.size()==3);
			for (const auto &end:ends) AT_REQUIRE(end.to==w.poles_cache_[1].pivot);
		});
	});
	check("WIRE-05","Переключены два префикса, проверены вложенные крепления и возврат старого набора.",[] {
		RegressionCurve c{};
		c.add(c.root,"wire_1");
		c.add(c.path,"wire_2");
		c.add(c.path,"hook_3");
		WireBuilder w;
		auto a=w.attach_points(c.root);
		w.settings_.attach_name="hook";
		auto b=w.attach_points(c.root);
		w.settings_.attach_name="wire";
		auto d=w.attach_points(c.root);
		AT_REQUIRE(a.size()==2 && b.size()==1 && b.first().number==3);
		AT_REQUIRE(d.size()==2 && d[0].number==1 && d[1].number==2);
	});
	auto layout=[](double length,double spacing,int expected){
		RegressionCurve c{{0.,0.,0.},{length,0.,0.}};
		WireBuilder w;
		w.settings_.pole_every=spacing>0.;
		w.settings_.pole_spacing=float(spacing);
		QVector<WireBuilder::PoleSlot> places;
		bool ok=w.layout_poles(CurvePoints::collect(c.path,false),places);
		if (expected==0) { AT_REQUIRE(!ok); return; }
		AT_REQUIRE(ok && places.size()==expected);
		for(int i=0;i<expected;++i) AT_REQUIRE(nearValue(places[i].position.x,length*i/(expected-1),.0001));
	};
	check("WIRE-06","20 м с режимом At Points, шагом 5 и 6 м. Проверены все положения и крайние опоры.",[&] {
		layout(20,0,2);layout(20,5,5);layout(20,6,4);
	});
	check("WIRE-28","При шаге 0,1 м получено 5 000 опор на 499,9 м. На 500 и 600 м получен отказ до записи.",[&] {
		layout(499.9,.1,5000);layout(500,.1,0);layout(600,.1,0);
	});
	check("WIRE-29","20 000 и 19 998 проводов допускаются, 20 005 и 20 004 отклонены.",[&] {
		for(int n:{5,6}) line(20000/n+1,n,[&](WireBuilder &w){
			QString error;
			AT_REQUIRE(w.wire_ends(error).size()==(20000/n)*n && error.isEmpty());
			auto extra=w.poles_cache_.last();
			w.poles_cache_.append(extra);
			AT_REQUIRE(w.wire_ends(error).isEmpty() && !error.isEmpty());
		});
	});
	auto span=[](WireSettings settings,double chord){
		WireBuilder w;
		w.settings_=settings;
		w.rebuild({WireBuilder::WireEnds{1,2,1,{0.,0.,0.},{chord,0.,0.}}},QString());
		AT_REQUIRE(w.getWires().size()==1 && !w.getWires().first().isEmpty());
		return w.getWires().first();
	};
	check("WIRE-11","Отношения провисания на 20 м к 10 м по 128 сегментам равны 1, 2 и 4.",[&] {
		WireSettings s;
		s.sag=1;s.min_segments=128;s.sag_random=0;
		int ratio=1;
		for(auto mode:{WIRE_SAG_UNITS,WIRE_SAG_PERCENT,WIRE_SAG_TENSION})
		{
			s.sag_mode=mode;
			auto a=span(s,10.),b=span(s,20.);
			AT_REQUIRE(a.samples.size()==129 && b.samples.size()==129 && a.samples[64].z<0);
			AT_REQUIRE(nearValue(b.samples[64].z/a.samples[64].z,ratio));
			ratio*=2;
		}
	});
	check("WIRE-12","У средней опоры проверены четыре локальных параметра и их раздельный сброс. Первый пролёт не изменился.",[&] {
		line(3,1,[](WireBuilder &w){
			RegressionCurve curve{{0.,0.,0.},{10.,0.,0.},{20.,0.,0.}};
			w.editor_.setRoot(curve.root);
			w.poles_cache_[0].span=0;
			w.poles_cache_[1].span=1;
			const auto point=curve.path->getChild(1);
			const char *keys[]={"artist_tool_wire_sag","artist_tool_wire_random","artist_tool_wire_thickness","artist_tool_wire_twist"};
			const char *values[]={"1.5","55","2","-0.25"};
			for(int j=0;j<4;++j) point->setData(keys[j],values[j]);
			for(int n=0;n<=4;++n)
			{
				if(n) point->removeData(keys[n-1]);
				QString error;
				auto ends=w.wire_ends(error);
				AT_REQUIRE(ends.size()==2 && error.isEmpty());
				const auto &a=ends[0],&b=ends[1];
				AT_REQUIRE(a.sag_scale==1 && a.sag_random==-1 && a.thickness_scale==1 && a.twist_add==0);
				AT_REQUIRE(b.sag_scale==(n>0?1:1.5) && b.sag_random==(n>1?-1:55));
				AT_REQUIRE(b.thickness_scale==(n>2?1:2) && b.twist_add==(n>3?0:-.25));
			}
			w.editor_.setRoot({});
		});
	});
	check("WIRE-13","Форма воспроизводится с исходным Seed после изменения и обратной смены.",[&] {
		WireSettings s;
		s.sag_random=60;s.seed=42;
		auto a=span(s,15.);
		AT_REQUIRE(a.samples==span(s,15.).samples);
		s.seed=71;
		AT_REQUIRE(a.samples!=span(s,15.).samples);
		s.seed=42;
		AT_REQUIRE(a.samples==span(s,15.).samples);
	});
	check("WIRE-15","Углы 45°, 10° и 2°, минимум 10 и длина 0,75 м. Проверены фактические длины отрезков.",[&] {
		auto count=[&](float degrees,int n,float limit){
			WireSettings s;
			s.sag_mode=WIRE_SAG_UNITS;s.sag=3;s.sag_random=0;
			s.segment_angle=degrees;s.min_segments=n;s.max_segment_length=limit;
			const auto w=span(s,20.);
			AT_REQUIRE(w.samples.size()>n && w.distances.size()==w.samples.size());
			if(limit>0)for(int i=1;i<w.distances.size();i++) AT_REQUIRE(w.distances[i]-w.distances[i-1]<=limit+.00001);
			return w.samples.size()-1;
		};
		AT_REQUIRE(count(45.,10,0.)==10 && count(2.,2,0.)>count(10.,2,0.) && count(10.,1,.75)>count(10.,1,0.));
	});
	check("WIRE-16","Сетка Cross, Ribbon и Tube собрана в памяти. Видимость полей и замена в мире не проверены.",[&] {
		auto w=span(WireSettings{},10.);
		for (auto kind : {WIRE_SHAPE_CROSS,WIRE_SHAPE_RIBBON,WIRE_SHAPE_TUBE})
		{
			WireLook look;
			look.shape=kind;
			auto mesh=Mesh::create();
			const int surface=mesh->addSurface("test");
			addWireGeometry(w,look,{0.,0.,0.},mesh,surface);
			AT_REQUIRE(wireTriangles(w,look)>0 && mesh->getNumIndices(surface)==wireTriangles(w,look)*3);
		}
	},false);
	auto turns=[](const WireSpan &s) { return s.twist_rate*s.length/(2.*std::acos(-1.)); };
	check("WIRE-20","Пролёты 10 и 20 м, оба способа задания оборотов, отрицательное вращение, шаг и воспроизводимость по Seed.",[&] {
		WireSettings s;
		s.shape=WIRE_SHAPE_RIBBON;s.sag=0;s.twist=1;
		AT_REQUIRE(nearValue(turns(span(s,10.)),1.) && nearValue(turns(span(s,20.)),1.));
		s.twist_mode=WIRE_TWIST_PER_UNIT;
		s.twist=-.25f;
		auto a=span(s,10.);
		AT_REQUIRE(nearValue(turns(a),-2.5) && nearValue(turns(span(s,20.)),-5.));
		s.twist_step=15;
		AT_REQUIRE(span(s,10.).samples.size()>a.samples.size());
		s.random_twist=true;
		bool on=false,off=false;
		for(int i=1;i<=32;++i)
		{
			s.seed=i;
			const auto t=turns(span(s,10.));
			AT_REQUIRE(t==turns(span(s,10.)) && (nearValue(t,-2.5) || t==0));
			on|=t!=0;off|=t==0;
		}
		AT_REQUIRE(on && off);
	});
	check("WIRE-21","Для ленты с 1,2 оборота проверены Free, Same и Flipped в обоих направлениях.",[&] {
		WireSettings s;
		s.shape=WIRE_SHAPE_RIBBON;
		for(int sign:{-1,1})
		{
			s.twist=1.2f*sign;
			s.end_orientation=WIRE_END_FREE;
			AT_REQUIRE(nearValue(turns(span(s,10.)),1.2*sign));
			s.end_orientation=WIRE_END_SAME;
			AT_REQUIRE(nearValue(turns(span(s,10.)),sign));
			s.end_orientation=WIRE_END_FLIPPED;
			AT_REQUIRE(nearValue(turns(span(s,10.)),1.5*sign));
		}
	});
	check("WIRE-24","Упрощение Tube снижает число треугольников и сохраняет концы. Дистанции и LOD пользовательского Mesh не проверены.",[&] {
		WireSettings s;
		s.shape=WIRE_SHAPE_TUBE;s.min_segments=80;
		auto w=span(s,20.);
		auto lod=simplifyWire(w,4,false);
		WireLook look;
		look.shape=WIRE_SHAPE_TUBE;
		AT_REQUIRE(lod.samples.size()>=2 && lod.samples.first()==w.samples.first() && lod.samples.last()==w.samples.last());
		AT_REQUIRE(wireTriangles(lod,look)>0 && wireTriangles(lod,look)<wireTriangles(w,look));
	},false);
	check("WIRE-22","Отступы концов суммируются. При коротком пролёте смещения ограничены до 45% длины.",[&] {
		line(2,1,[](WireBuilder &w){
			w.settings_.end_offset=1.;
			w.poles_cache_[0].end_offset=.5;
			QString error;
			auto ends=w.wire_ends(error);
			AT_REQUIRE(ends.size()==1 && nearValue(ends[0].offset_from.x,1.5) && nearValue(ends[0].offset_to.x,-1.));
			w.settings_.end_offset=100;
			ends=w.wire_ends(error);
			AT_REQUIRE(ends.size()==1 && nearValue(ends[0].offset_from.x,4.5) && nearValue(ends[0].offset_to.x,-4.5));
		});
	});
}
}

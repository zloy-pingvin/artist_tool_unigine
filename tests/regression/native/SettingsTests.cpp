#include "Regression.h"
#include "RoadBuilder.h"
#include "RoadSurfaceEditor.h"
#include "RoadLayer.h"
#include "WireBuilder.h"
#include "MeasureTool.h"
#include "ColorMeasurePage.h"
#include "AlbedoOptions.h"
#include "AlbedoData.h"
#include "Localization.h"
#include "UiHelpers.h"
#include <QTemporaryDir>
#include <QSettings>
#include <QLineEdit>
#include <QTreeWidget>
#include "PathPlacer.h"
#include <QComboBox>
#include <QJsonDocument>
#include <QCheckBox>
#include <QDoubleSpinBox>
#include <QSlider>
#include <QToolButton>
#include <QLabel>

namespace ArtistTool
{
using namespace Unigine;
void Regression::settings()
{
	check("DBG-03","Сброс Object Placer и Path в отдельном INI удалил проектные и общие поля, сохранил соседний проект и данные кривой. Общее подтверждение не вызывалось.",[]{
		QTemporaryDir dir;AT_REQUIRE(dir.isValid());
		QSettings ini(dir.filePath("reset.ini"),QSettings::IniFormat);
		RegressionCurve curve{{0.,0.,0.},{0.,10.,0.}};
		const QByteArray data=QJsonDocument(RoadSettings{}.presetJson()).toJson(QJsonDocument::Compact);
		curve.root->setData("artist_tool_road",data.constData());
		for(const char *tool:{"object_placer","path_placer"}){
			const QStringList global{"hotkeys_expanded"};
			const auto prefix=QString::fromLatin1(tool)+"/";
			ini.setValue(prefix+global.first(),true);
			ini.setValue(prefix+"projects/other/step",21);
			beginProjectGroup(ini,tool,global);
			ini.setValue("step",35);
			const auto current=ini.group();
			ini.endGroup();ini.endGroup();
			removeProjectSettings(ini,tool,global);
			AT_REQUIRE(!ini.contains(current+"/step") && !ini.contains(prefix+global.first()));
			AT_REQUIRE(ini.value(prefix+"projects/other/step").toInt()==21 && ini.group().isEmpty());
		}
		AT_REQUIRE(QByteArray(curve.root->getData("artist_tool_road"))==data);
	},false);
	check("DBG-04","Временные настройки двух проектов. Старые поля переносятся однократно, общие и соседние значения сохранены. Второй проект не запускался.",[]{
		QTemporaryDir dir;AT_REQUIRE(dir.isValid());
		const auto file=dir.filePath("projects.ini");
		const QStringList global{"hotkeys_expanded"};
		QString group;
		{
			QSettings ini(file,QSettings::IniFormat);
			ini.setValue("path_placer/hotkeys_expanded",true);
			ini.setValue("path_placer/step",7);
			ini.setValue("path_placer/projects/other/step",5);
			beginProjectGroup(ini,"path_placer",global);
			group=ini.group();
			AT_REQUIRE(group.startsWith("path_placer/projects/") && !ini.contains(global.first()));
			AT_REQUIRE(ini.value("step").toInt()==7);
			ini.setValue("step",12);ini.sync();AT_REQUIRE(ini.status()==QSettings::NoError);
		}
		QSettings other(file,QSettings::IniFormat);
		AT_REQUIRE(!other.contains("path_placer/step") && other.value("path_placer/hotkeys_expanded").toBool());
		AT_REQUIRE(other.value("path_placer/projects/other/step").toInt()==5);
		other.setValue("path_placer/step",99);
		beginProjectGroup(other,"path_placer",global);
		AT_REQUIRE(other.group()==group && other.value("step").toInt()==12);
	},false);
	check("APP-10","Проверены подписи, перенос строк и замена имён в подсказках и горячих клавишах для трёх языковых режимов. Редактор язык не менял.",[]{
		Localization loc;
		for(int mode:{0,1,2}){
			loc.ru_tooltips_=mode!=0;loc.ru_labels_=mode==2;
			const char *ru="[[Add Points|Добавить точки]] и [[New Road|Новая дорога]]";
			const QString expected=mode==0?"Add Points and New Road":mode==1?"Add Points и New Road":"Добавить точки и Новая дорога";
			AT_REQUIRE(loc.hotkeys("Add Points and New Road",ru)==expected);
			AT_REQUIRE(loc.tip("Add Points and New Road",ru).simplified()==expected);
		}
	},false);
	check("COLOR-04","Поиск по английскому и русскому названию. Для закреплённого материала новые пробы изменили только разницу. После открепления панель скрылась.",[]{
		ColorMeasurePage page(std::make_shared<AlbedoOptions>());
		const auto visible=[&](const QString &query){
			page.search_->setText(query);page.filter_references();int count=0;
			for(QTreeWidgetItemIterator it(page.references_);*it;++it)
				if(!(*it)->isHidden() && !(*it)->childCount())++count;
			return count;
		};
		const int all=visible({}),found=visible("maple");
		AT_REQUIRE(all>found && found>0 && visible("клен")==visible("КЛЁН") && visible("клен")>0);
		AT_REQUIRE(visible("no_match_e2e")==0 && visible({})==all);
		const auto &refs=Albedo::references();AT_REQUIRE(!refs.empty());
		// Pin only in this page. Do not write the artist's saved preference.
		page.pinned_=0;
		AlbedoPicker::Sample sample;sample.ok=true;sample.pixels=1;
		sample.r=sample.g=sample.b=42;page.show_sample(sample);
		auto *name=page.pinned_values_[ColorMeasurePage::PIN_NAME],*difference=page.pinned_values_[ColorMeasurePage::PIN_DIFFERENCE];
		const auto pinned=name->text(),before=difference->text();
		sample.r=sample.g=sample.b=212;page.show_sample(sample);
		AT_REQUIRE(!pinned.isEmpty() && page.pinned_==0 && name->text()==pinned && difference->text()!=before);
		page.pinned_=-1;page.update_texts();AT_REQUIRE(difference->isHidden() && !page.pinned_hint_->isHidden());
	});
	check("CRV-12","Повреждённые записи обнаружены у Path, Road и Wires. Прежние значения сброшены и приостановлен Live Update.",[]{
		RegressionCurve c{{0.,0.,0.},{0.,10.,0.}};
		c.root->setData("artist_tool_road","{!");
		c.root->setData("artist_tool_path","{!");
		c.root->setData("artist_tool_wire","{!");
		PathPlacer path;
		path.root_=c.root;
		path.settings_.step=55;
		path.pattern_.resize(3);
		path.load_settings();
		AT_REQUIRE(!path.isLiveUpdate() && path.getPattern().isEmpty() && path.getSettings().step==PathSettings{}.step);
		RoadBuilder road;
		road.root_=c.root;
		road.settings_.width=55;
		road.load_settings();
		AT_REQUIRE(road.damaged_settings_ && road.settings_.width==RoadSettings{}.width);
		WireBuilder wire;
		wire.root_=c.root;
		wire.settings_.sag=55;
		wire.load_settings();
		AT_REQUIRE(wire.damaged_settings_ && wire.settings_.sag==WireSettings{}.sag);
		road.save_settings(false,false);
		road.load_settings();
		AT_REQUIRE(!road.damaged_settings_);
	});
	check("ROAD-22","Сброшены ширина и смещение. Сохранились замыкание, точки, результат, материал, папка и LMap.",[] {
		RegressionCurve curve{{0.,0.,0.},{0.,10.,0.},{10.,0.,0.}};
		RoadBuilder r;
		r.editor_.setRoot(curve.root);
		RoadSettings s;
		s.closed=true;s.output=ROAD_OUTPUT_TERRAIN;s.material="example";s.folder="roads";s.terrain_layer="layer";
		s.width=12;s.side_offset=1;
		r.setSettings(s);
		auto before=r.editor_.getPoints().positions;
		r.resetSettings();
		const auto &t=r.getSettings();
		AT_REQUIRE(t.width==RoadSettings{}.width && t.side_offset==0 && t.output==s.output && t.closed);
		AT_REQUIRE(t.folder==s.folder && t.material==s.material && t.terrain_layer==s.terrain_layer);
		AT_REQUIRE(r.editor_.getPoints().positions==before);
	});
	auto preset=[] {
		RoadSettings s;
		s.width=7;s.side_offset=-.5f;s.terrain_mode=TerrainMode::Full;s.output=ROAD_OUTPUT_TERRAIN;
		s.terrain_layer="layer-A";s.folder="roads/regression";s.surface.enabled=true;s.vertex_colors=true;
		s.smoothing.distance=14;s.smoothing.strength=75;
		s.surface.curves[2][1].masks[12]=64;
		s.surface.green=36;s.surface.blue=47;
		return s;
	};
	check("VIEW-07","Проверено применение сериализованного пресета к независимому контроллеру без редакторского Undo.",[&]{
		auto s=preset();
		auto json=QJsonDocument::fromJson(QJsonDocument(s.presetJson()).toJson()).object();
		RoadBuilder b;
		b.settings_.closed=true;b.settings_.terrain_layer="layer-B";
		AT_REQUIRE(b.applyPreset(json).isEmpty());
		AT_REQUIRE(b.settings_.closed && b.settings_.terrain_layer=="layer-B" && b.settings_.presetJson()==json);
	},false);
	check("VIEW-08","Выбранный до создания дороги пресет доступен без активной дороги. Само создание в мире не выполнялось.",[&]{
		RoadBuilder b;
		auto s=preset();
		AT_REQUIRE(!b.hasRoad() && b.applyPreset(s.presetJson()).isEmpty());
		AT_REQUIRE(!b.hasRoad() && b.getSettings().width==7 && b.settings_.folder==s.folder);
	},false);
	check("VIEW-10","Два набора Shape, Folder, профилей и сглаживания перенесены. Точки, замыкание и привязка слоя сохранены.",[&]{
		RegressionCurve c{{1.,2.,3.},{4.,5.,6.},{7.,8.,9.}};
		RoadBuilder target;
		target.editor_.setRoot(c.root);
		target.settings_.terrain_layer="layer-B";target.settings_.closed=true;
		auto points=target.editor_.getPoints().positions;
		for(float width:{7.f,13.f})
		{
			auto source=preset();source.width=width;
			auto json=source.presetJson();
			AT_REQUIRE(target.applyPreset(json).isEmpty());
			AT_REQUIRE(target.presetSettings()==json && target.settings_.closed);
			AT_REQUIRE(target.settings_.terrain_layer=="layer-B" && target.editor_.getPoints().positions==points);
		}
	},false);
	check("VIEW-11","Проверен сброс формы с существующей LMap. Автовыбор в другом мире и надписи не проверены.",[&]{
		RoadBuilder r;
		r.settings_=preset();r.resetSettings();
		AT_REQUIRE(r.settings_.terrain_layer=="layer-A" && r.settings_.width==RoadSettings{}.width);
	},false);
	check("VIEW-12","Проверены исключение GUID слоя из пресета и сохранение привязки второй дороги в Node Data. Другой мир не загружался.",[&]{
		auto source=preset();
		auto json=source.presetJson();
		AT_REQUIRE(!json.contains("terrain_layer") && !json.contains("new_terrain_layer") && !json.contains("parent"));
		RegressionCurve c{};
		RoadBuilder r;
		r.settings_.terrain_layer="B";
		AT_REQUIRE(r.applyPreset(json).isEmpty());
		r.root_=c.root;
		r.save_settings(false,false);
		r.settings_=RoadSettings{};
		r.load_settings();
		AT_REQUIRE(r.settings_.terrain_layer=="B" && r.settings_.surface.curves==source.surface.curves);
	},false);
	check("LAND-03","Для 512 м и 4096 пикселей получено 12,5 см/пиксель. Auto берёт исходную плотность. Видимость подсказки не проверялась.",[]{
		RoadLayer::NewMapSize size{{512.,512.},{8192,8192}};
		AT_REQUIRE(size.resolution(0)==size.native && size.resolution(4096)==QSize(4096,4096));
		AT_REQUIRE(RoadLayer::texelSizeText(512./4096,512./4096).startsWith("12.50"));
	},false);
	check("LAND-12","Через Node Data проверены шесть полей Override, переход к соседям и отключение. Видимость полей не проверена.",[]{
		RegressionCurve c{{0.,0.,0.},{0.,5.,0.},{0.,10.,0.}};
		auto mid=c.path->getChild(1);
		RoadSmoothing base{},custom{14.,80.,25.,2.,6.,2.};
		mid->setData(RoadBuilder::POINT_TERRAIN_DATA,RoadBuilder::smoothing_data(custom).constData());
		auto at=[&](int i){return RoadBuilder::point_smoothing(c.path->getChild(i),base);};
		AT_REQUIRE(at(1).json()==custom.json() && at(0).json()==base.json() && at(2).json()==base.json());
		AT_REQUIRE(nearValue(RoadSmoothing::blend(at(0),at(1),.5).strength,(base.strength+custom.strength)*.5));
		mid->removeData(RoadBuilder::POINT_TERRAIN_DATA);
		AT_REQUIRE(at(1).json()==base.json());
	},false);

	auto editor=[](auto test){
		RoadBuilder b;
		b.settings_.width=8.;
		b.settings_.output=ROAD_OUTPUT_TERRAIN;
		b.settings_.terrain_layer="sample";
		b.settings_.surface.enabled=true;
		b.settings_.surface.curves[0]={{-1,0},{-.6,-1},{-.3,-5},{0.,2},{.3,-5},{.6,-1},{1,0}};
		RoadSurfaceEditor e(&b);
		e.refresh();
		test(e,b);
	};
	check("SURF-02","Ширина 8 м. Проверены координаты ±4 м и вертикальное увеличение ×1, ×2, ×4, ×8 без изменения данных.",[&]{
		editor([](RoadSurfaceEditor &e,RoadBuilder &b){
			const auto orig=b.settings_.surface.json();
			e.canvas_->resize(760,240);
			AT_REQUIRE(e.half_==4 && e.height_scale_->count()==4);
			double px=0;
			for(int i=0;i<4;i++)
			{
				e.height_zoom_=e.height_scale_->itemData(i).toDouble();
				AT_REQUIRE(e.height_zoom_==(1<<i));
				auto origin=e.screen({0,0});
				const double metre=e.screen({.25,0}).x()-origin.x();
				if(!i) px=metre;
				AT_REQUIRE(px>0 && nearValue(metre,px) && nearValue(origin.y()-e.screen({0,100}).y(),px*(1<<i)));
				AT_REQUIRE(nearValue(e.screen({1,0}).x()-e.screen({-1,0}).x(),px*8));
			}
			AT_REQUIRE(orig==b.settings_.surface.json());
		});
	});
	check("SURF-03","Временный профиль обработал численные X и Z, ограничение порядка и неподвижные края. Интерактивная вставка и смена касательной не проверены.",[&]{
		editor([](RoadSurfaceEditor &e,RoadBuilder &b){
			e.mirror_->setChecked(false);
			e.selected_=2;e.refresh();
			e.position_->setValue(-1.);
			e.height_->setValue(-8.);
			const auto &curve=b.settings_.surface.curves[0];
			AT_REQUIRE(curve[2].pos==QPointF(-.25,-8.));
			e.movePoint(.5,-8.);
			AT_REQUIRE(curve[2].pos.x()<curve[3].pos.x() && curve[2].pos.x()>curve[1].pos.x());
			AT_REQUIRE(curve.first().pos==QPointF(-1,0) && curve.last().pos==QPointF(1,0));
		});
	},false);
	check("SURF-18","Смешанные веса, назначение 35% двум точкам и сохранность остальных проверены на скрытой модели. Undo не выполнялся.",[&]{
		editor([](RoadSurfaceEditor &e,RoadBuilder &b){
			e.mirror_->setChecked(false);
			auto &p=b.settings_.surface.curves[0];
			p.first().masks[9]=0;p.last().masks[9]=100;
			e.selected_=1;e.group_={2};
			e.refresh();
			e.mask_header_->setChecked(true);
			auto &row=e.mask_rows_[9];
			AT_REQUIRE(row.mixed && row.weight->value()==50);
			row.weight->setValue(35);
			e.refresh();
			AT_REQUIRE(!row.mixed && row.percent->text()=="35%");
			AT_REQUIRE(p[1].masks.value(9)==35 && p[2].masks.value(9)==35 && !p[3].masks.contains(9));
			AT_REQUIRE(p.first().masks.value(9)==0 && p.last().masks.value(9)==100);
		});
	},false);
	check("SURF-05","Перенос группы сохраняет взаимное расстояние. Удаление проверено без ввода и редакторского Undo.",[&]{
		editor([](RoadSurfaceEditor &e,RoadBuilder &){
			e.selected_=1;e.group_={2};
			auto d=e.curve()[2].pos-e.curve()[1].pos;
			auto moving=e.affectedPoints();
			e.movePoint(-.55,-4.);
			AT_REQUIRE((e.curve()[2].pos-e.curve()[1].pos-d).manhattanLength()<1.e-6);
			e.removePoint();
			AT_REQUIRE(e.curve().size()==7-moving.size());
		});
	},false);
	check("SURF-06","Симметричное перемещение и удаление. Осевая точка осталась одна. Вставка не проверена.",[&]{
		editor([](RoadSurfaceEditor &e,RoadBuilder &){
			e.selected_=2;e.group_.clear();
			AT_REQUIRE(e.mirror_->isChecked());
			e.movePoint(-.25,-8.);
			AT_REQUIRE(e.curve()[2].pos==QPointF(-.25,-8.) && e.curve()[4].pos==QPointF(.25,-8.));
			e.removePoint();
			AT_REQUIRE(e.curve().size()==5 && e.curve()[2].pos.x()==0);
		});
	},false);
	check("SURF-07","Проверены перенос G в B и копирование трёх кривых между наборами двух дорог, включая маски и сохранность исходника.",[&]{
		editor([](RoadSurfaceEditor &e,RoadBuilder &b){
			auto source=b.settings_.surface;
			for(int i=0;i<3;i++)
			{
				source.curves[i][1].masks[i+1]=15+i;
				source.curves[i][1].pos.setY(-8.-i);
			}
			const auto snapshot=source.json();
			auto target=RoadSurface();
			target.enabled=true;
			for(bool all:{false,true})
			{
				b.settings_.surface=source;
				e.layer_=1;e.refresh();e.copyCurves(all);
				b.settings_.surface=target;
				e.layer_=2;e.refresh();e.pasteCurves();
				const auto &dest=b.settings_.surface;
				if(all) AT_REQUIRE(dest.curves==source.curves);
				else
				{
					AT_REQUIRE(dest.curves[2]==source.curves[1] && dest.curves[2][1].masks.value(2)==16);
					AT_REQUIRE(dest.curves[0]==target.curves[0] && dest.curves[1]==target.curves[1]);
				}
				e.clearCurve(false);
				AT_REQUIRE(source.json()==snapshot);
			}
		});
	});
	check("SURF-08","Flat обнуляет высоты и сохраняет маски. Сброс восстанавливает только текущий канал для Base, G и B.",[&]{
		editor([](RoadSurfaceEditor &e,RoadBuilder &b){
			auto &s=b.settings_.surface;
			for(int i=0;i<3;i++)
			{
				s.curves[i][1].pos.setY(-13.);
				s.curves[i][1].masks[12]=75;
				auto expected=s.curves;
				e.layer_=i;e.refresh();e.clearCurve(false);
				for(auto &p:expected[i])p.pos.setY(0);
				AT_REQUIRE(s.curves==expected && s.curves[i][1].masks.value(12)==75);
				e.clearCurve(true);
				expected[i]=RoadSurface().curves[i];
				AT_REQUIRE(s.curves==expected && RoadSurface::assignedMasks(s.curves[i]).isEmpty());
			}
		});
	});
	check("SURF-09","Захват высоты без масок сохранил веса прежней кривой в 257 точках. Выбор концов не проверен.",[]{
		RoadSurface::Curve c{{-1.,0.},{1.,0.}};
		c[0].masks[12]=0;c[1].masks[12]=100;
		QVector<double> heights(129,1.);
		heights[64]=.89;
		auto result=RoadSurface::capture(heights,4,c);
		AT_REQUIRE(result.size()>2 && nearValue(RoadSurface::evaluate(result,0.,4.),-11.));
		for(int i=0;i<257;++i)
		{
			auto x=i/128.-1.;
			AT_REQUIRE(nearValue(RoadSurface::maskAt(c,12,x),RoadSurface::maskAt(result,12,x)));
		}
	},false);
	check("SURF-10","Высоты и пики масок 3 и 12 проверены после выборки, без чтения настоящего ландшафта.",[]{
		QVector<double> heights(129,2.);heights[64]=1.8;
		RoadSurface::MaskSamples m;
		m[3].fill(0,129);m[12].fill(0,129);m[3][32]=40;m[12][96]=100;
		auto c=RoadSurface::capture(heights,4,{},&m);
		AT_REQUIRE(!c.isEmpty() && nearValue(RoadSurface::evaluate(c,0.,4.),-20.));
		AT_REQUIRE(nearValue(RoadSurface::maskAt(c,3,-.5),40.) && nearValue(RoadSurface::maskAt(c,12,.5),100.));
		AT_REQUIRE(!RoadSurface::assignedMasks(c).contains(9));
	},false);
	check("SURF-11","Разрывы в высотах, недостаток точек и перепад больше метра отклонены. Отмена ввода не проверялась.",[]{
		RoadSurface::Curve c{{-1.,0.},{1.,0.}};
		for(double z:{NO_GROUND,3.1}) AT_REQUIRE(RoadSurface::capture({2.,z,2.},4,c).isEmpty());
		AT_REQUIRE(RoadSurface::capture({2.,2.},4,c).isEmpty());
		AT_REQUIRE(!RoadSurface::capture({2.,1.95,2.},4,c).isEmpty());
	},false);

	check("MEAS-09","Проверены выбор, удаление и очистка списка. Буфер обмена не изменялся.",[]{
		MeasureTool m;
		MeasureTool::Measurement a;
		a.finished=true;a.points={{0.,0.,0.},{3.,4.,12.}};
		m.measurements_.append(a);
		a.points.last()={0.,0.,5.};m.measurements_.append(a);
		m.selected_=0;
		bool preview=false;
		MeasureTool::Measurement shown;
		AT_REQUIRE(m.getShown(shown,preview) && !preview && nearValue(Math::length(shown.points.last()),13));
		m.deleteShown();
		AT_REQUIRE(m.getNumMeasurements()==1 && m.getShown(shown,preview) && nearValue(shown.points.last().z,5));
		m.clear();
		AT_REQUIRE(!m.getShown(shown,preview) && m.getNumMeasurements()==0);
	},false);
}
}

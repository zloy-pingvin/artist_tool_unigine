#include "Regression.h"
#include "RoadBuilderPage.h"
#include "RoadBuilder.h"
#include "Localization.h"
#include <QCheckBox>
#include <QComboBox>
#include <QDoubleSpinBox>
#include <QFrame>
#include <QLabel>
#include <QPushButton>
#include <QToolButton>

namespace ArtistTool
{
void Regression::roadPanel()
{
	// No show(), event injection, live viewport, selection or persisted page preferences.
	const auto panel=[&](const char *id,const char *detail,auto test,bool full=false){
		check(id,detail,[&]{
			QWidget viewport;
			RoadBuilderPage page(nullptr,true);
			page.refresh();
			if (QString::fromLatin1(id).startsWith("VIEW-"))
			{
				page.makeOverlay(&viewport);
				for(const auto &sync:page.overlay_sync_)sync();
			}
			test(page,page.builder_->settings_);
		},full);
	};

	panel("APP-07","На отдельной странице проверены пять заголовков, направление стрелок и фокус. Смена темы и контраст не проверялись.",[](RoadBuilderPage &p,RoadSettings &){
		for(auto *header:{p.shape_more_header_,p.texture_header_,p.mask_header_,p.distance_header_,p.terrain_header_})
		{
			AT_REQUIRE(header->objectName()=="artistSectionHeader" && header->isCheckable() && header->focusPolicy()==Qt::NoFocus);
			for(bool open:{true,false,true}){
				header->setChecked(open);
				AT_REQUIRE(header->arrowType()==(open?Qt::DownArrow:Qt::RightArrow));
			}
		}
	});
	panel("CUT-01","В четырёх комбинациях MeshCluster и MeshClutter проверены общие поля, Clutter bit и доступность Recut без дороги.",[](RoadBuilderPage &p,RoadSettings &s){
		QPushButton *recut=nullptr;
		for(auto *b:p.findChildren<QPushButton *>())
			if(b->text()==uiText("Recut All Roads","Вырезать на всех дорогах"))recut=b;
		AT_REQUIRE(recut && !p.cut_shared_fields_.isEmpty() && !p.cut_clutter_fields_.isEmpty());
		for(int mask:{0,1,2,3,0})
		{
			s.cut_clusters=(mask&1)!=0;
			s.cut_clutter=(mask&2)!=0;
			p.refresh();
			AT_REQUIRE(recut->isEnabled() && !recut->isHidden());
			AT_REQUIRE(p.cut_clusters_->isChecked()==s.cut_clusters && p.cut_clutter_->isChecked()==s.cut_clutter);
			for(auto *w:p.cut_shared_fields_)AT_REQUIRE(w->isHidden()==(mask==0));
			for(auto *w:p.cut_clutter_fields_)AT_REQUIRE(w->isHidden()!=s.cut_clutter);
		}
	},true);
	panel("LAND-02","Четыре Make Into, три режима сглаживания и независимый профиль. Проверена видимость полей и необходимость LMap.",[](RoadBuilderPage &p,RoadSettings &s){
		p.terrain_header_->setChecked(true);
		for(auto output:{ROAD_OUTPUT_MESH,ROAD_OUTPUT_DECAL,ROAD_OUTPUT_BENT,ROAD_OUTPUT_TERRAIN})
			for(auto mode:{TerrainMode::Off,TerrainMode::Auto,TerrainMode::Full})
				for(bool enabled:{true,false})
				{
					s.output=output;s.terrain_mode=mode;s.surface.enabled=enabled;
					p.refresh();
					const bool terrain=output==ROAD_OUTPUT_TERRAIN;
					AT_REQUIRE(s.usesSurfaceProfile()==(terrain && enabled));
					AT_REQUIRE(s.usesTerrainLayer()==(terrain && (enabled||mode!=TerrainMode::Off)));
					AT_REQUIRE(p.layer_row_->isHidden()!=s.usesTerrainLayer());
					AT_REQUIRE(p.terrain_header_->isHidden()!=terrain && p.surface_header_->isHidden()!=terrain);
					if(!terrain)continue;
					AT_REQUIRE(!p.terrain_fields_.fields.isEmpty());
					for(const auto &f:p.terrain_fields_.fields)
					{
						const bool autoOnly=f.member==&RoadSmoothing::sensitivity || f.member==&RoadSmoothing::base_falloff;
						const bool visible=mode==TerrainMode::Auto || (mode==TerrainMode::Full && !autoOnly);
						AT_REQUIRE(f.spin->isHidden()!=visible && f.reset->isHidden()!=visible);
					}
				}
	},true);
	panel("ROAD-14","Проверены строки глубины проекции и подъёма на четырёх типах результата. Дальность отрисовки не измерялась.",[](RoadBuilderPage &p,RoadSettings &s){
		for(auto out:{ROAD_OUTPUT_MESH,ROAD_OUTPUT_DECAL,ROAD_OUTPUT_BENT,ROAD_OUTPUT_TERRAIN})
		{
			s.output=out;p.refresh();
			AT_REQUIRE(p.decal_depth_->isHidden()==(out==ROAD_OUTPUT_MESH||out==ROAD_OUTPUT_BENT));
			AT_REQUIRE(p.decal_lift_->isHidden()==(out==ROAD_OUTPUT_BENT));
		}
	});
	panel("VIEW-01","На скрытой странице созданы три группы оверлея и прозрачные для мыши подсказки. Реальное положение и проход клика не проверены.",[](RoadBuilderPage &p,RoadSettings &){
		AT_REQUIRE(p.overlay_ && p.overlay_keys_ && p.overlay_->testAttribute(Qt::WA_TranslucentBackground));
		AT_REQUIRE(p.overlay_->findChildren<QFrame *>("roadGroup",Qt::FindDirectChildrenOnly).size()==3);
		AT_REQUIRE(p.overlay_keys_->testAttribute(Qt::WA_TransparentForMouseEvents));
		AT_REQUIRE(p.overlay_keys_->windowFlags().testFlag(Qt::WindowTransparentForInput));
	});
	panel("VIEW-03","Сверены Width, Roll, сбросы и начальные состояния Smooth и Corner. Ввод в активной сцене не выполнялся.",[](RoadBuilderPage &p,RoadSettings &){
		auto fields=p.overlay_->findChildren<QDoubleSpinBox *>();
		AT_REQUIRE(fields.size()==2 && p.overlay_->findChildren<QToolButton *>().size()==2);
		int i=0;
		for(auto *source:{p.point_width_,p.roll_})
		{
			const auto *f=fields[i++];
			AT_REQUIRE(f->minimum()==source->minimum() && f->maximum()==source->maximum());
			AT_REQUIRE(f->value()==source->value() && f->isEnabled()==source->isEnabled());
		}
		for(auto *source:{p.smooth_button_,p.corner_button_}){
			int matches=0;
			for(auto *b:p.overlay_->findChildren<QPushButton *>())
				if(b->text()==source->text() && b->isEnabled()==source->isEnabled())++matches;
			AT_REQUIRE(matches==1);
		}
	});
	panel("VIEW-04","Проверены доступность New Road, два меню, синхронизация Generate без дороги. Создание и запись дороги не запускались.",[](RoadBuilderPage &p,RoadSettings &){
		auto *create=p.overlay_->findChild<QPushButton *>("roadNew");
		auto *generate=p.overlay_->findChild<QPushButton *>("roadGenerate");
		AT_REQUIRE(create && create->isEnabled() && generate && !generate->isEnabled());
		AT_REQUIRE(p.overlay_->findChildren<QPushButton *>("choice").size()==2);
	});
	panel("VIEW-05","Проверены все девять режимов и возврат Mask B после отключения цветов. ПКМ и линии во вьюпорте не проверены.",[](RoadBuilderPage &p,RoadSettings &){
		p.refresh_view_items(false);
		for(auto v:{ROAD_VIEW_GRID,ROAD_VIEW_CURVE,ROAD_VIEW_MARGIN,ROAD_VIEW_ROAD,ROAD_VIEW_TERRAIN})
			AT_REQUIRE(p.view_->findData(int(v))>=0);
		p.wanted_view_=ROAD_VIEW_COLOR_B;
		for(bool enabled:{true,false,true})
		{
			p.refresh_view_items(enabled);
			AT_REQUIRE(p.view_->count()==(enabled?9:5));
			AT_REQUIRE(p.view_->currentData().toInt()==(enabled?ROAD_VIEW_COLOR_B:ROAD_VIEW_GRID));
		}
	});
}
}

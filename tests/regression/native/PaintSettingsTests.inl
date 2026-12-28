// Included beside the native cluster_editor reader. No live brush, preferences,
// files or selection are accessed by these tests.
void Regression::paintSettings()
{
	check("PAINT-02","Два набора параметров прочитаны из XML и проверены после записи в JSON. Не проверены общая кисть и применение к открытой панели.",[]{
		QByteArray xml="<cluster_editor><density>32</density><seed>17</seed><scale_type>0</scale_type>"
			"<is_draw>1</is_draw><is_normal_orientation>false</is_normal_orientation>"
			"<scale>0.5 2</scale><scale_min>0.2 0.3 0.4</scale_min><scale_max>2 3 4</scale_max>"
			"<local_offset_min>-1 -2 -3</local_offset_min><local_offset_max>1 2 3</local_offset_max>"
			"<world_offset_min>-4 -5 -6</world_offset_min><world_offset_max>4 5 6</world_offset_max>"
			"<local_rotate_min>0 0 -90</local_rotate_min><local_rotate_max>0 0 90</local_rotate_max>"
			"<world_rotate_min>-5 0 0</world_rotate_min><world_rotate_max>5 0 0</world_rotate_max></cluster_editor>";
		auto a=readSettings(xml.constData());
		AT_REQUIRE(a.value("is_draw").toBool() && a.value("density").toInt()==32);
		AT_REQUIRE(a.value("local_offset_min").toArray().at(2).toDouble()==-3);
		AT_REQUIRE(a.value("scale").toArray().at(0).toDouble()==.5);
		xml.replace("<density>32","<density>7").replace("<is_draw>1","<is_draw>0");
		auto b=readSettings(("<body><other/>"+xml+"</body>").constData());
		AT_REQUIRE(valid(b) && b.value("density").toInt()==7 && !b.value("is_draw").toBool());
		const auto saved=QJsonDocument(QJsonArray{a,b}).toJson(QJsonDocument::Compact);
		const auto data=QJsonDocument::fromJson(saved).array();
		AT_REQUIRE(data.size()==2 && differingSetting(a,data.at(0).toObject()).isEmpty());
		AT_REQUIRE(differingSetting(b,data.at(1).toObject()).isEmpty() && !differingSetting(a,b).isEmpty());
		xml.replace("<scale>0.5 2","<scale>0.5");
		AT_REQUIRE(readSettings(xml.constData()).isEmpty());
	},false);
	check("PAINT-06","Из модели четырёх кластеров получены только ID двух активных строк. Выделение текущего мира не изменялось.",[]{
		QStandardItemModel model(4,1);
		for(int i=0;i<4;i++)
		{
			model.setData(model.index(i,0),100+i,NodeIdRole);
			model.setData(model.index(i,0),i==0 || i==2,DrawRole);
		}
		AT_REQUIRE(activeClusterPaintIds(&model)==QList<int>({100,102}));
		model.setData(model.index(0,0),false,DrawRole);
		AT_REQUIRE(activeClusterPaintIds(&model)==QList<int>({102}));
	},false);
	check("PAINT-07","Отрицательный радиус отклонён до обращения к рабочей кисти. Отдельно проверены верхняя граница и неверный тип.",[]{
		for (const QJsonValue radius:{QJsonValue(-.1),QJsonValue(1000001),QJsonValue("bad")})
		{
			int missing=-1;
			QString error;
			QJsonArray items{QJsonObject{{"id",1},{"spacing_radius",radius}}};
			AT_REQUIRE(!applyClusterPaint(nullptr,items,missing,error));
			AT_REQUIRE(missing==-1 && error==uiText("Invalid spacing radius.","Некорректный радиус свободного места."));
		}
	});
}

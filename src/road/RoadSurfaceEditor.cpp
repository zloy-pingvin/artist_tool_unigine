#include "RoadSurfaceEditor.h"
#include "RoadBuilder.h"
#include "Localization.h"
#include "UiHelpers.h"
#include "ArtistStyle.h"
#include <UnigineObjects.h>

#include <QApplication>
#include <QButtonGroup>
#include <QCheckBox>
#include <QComboBox>
#include <QSettings>
#include <QDoubleSpinBox>
#include <QHBoxLayout>
#include <QLabel>
#include <QMenu>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QPushButton>
#include <QSignalBlocker>
#include <QSpinBox>
#include <QSlider>
#include <QToolButton>
#include <QVBoxLayout>
#include <algorithm>
#include <cmath>

namespace ArtistTool
{
namespace
{

QString maskName(int id)
{
	const auto terrain = Unigine::Landscape::getActiveTerrain();
	QString name;
	if (terrain && id < terrain->getNumDetailMasks())
		if (const auto mask = terrain->getDetailMask(id)) name = QString::fromUtf8(mask->getName());
	return QString("%1 · %2").arg(id).arg(name.isEmpty() ? uiText("Mask","Маска") : name);
}
}

RoadSurfaceEditor::RoadSurfaceEditor(RoadBuilder *builder) : builder_(builder)
	, layers_(new QButtonGroup(this)), layer_names_{uiText("Base","База"),"G","B"}
{
	auto *layout = new QVBoxLayout(this);
	layout->setContentsMargins(0,2,0,2);
	enabled_ = new QCheckBox(uiText("Use Surface Profile","Применять профиль"));
	auto *top = new QHBoxLayout;
	layout->addLayout(top);
	top->addWidget(enabled_);
	top->addStretch();
	top->addWidget(new QLabel(uiText("Height Scale", "Масштаб высоты")));
	height_scale_ = new ArtistStyle::Picker;
	for (int factor : {1, 2, 4, 8})
		height_scale_->addItem(QStringLiteral("×%1").arg(factor), factor);
	height_scale_->setToolTip(uiText(
		"Vertical display magnification. ×1 uses the same metre scale on both axes.",
		"Увеличение отображения по высоте. При ×1 масштаб метра одинаковый по обеим осям."));
	const QSettings settings("zloy_pingvin", "artist_tool");
	const int savedScale = height_scale_->findData(settings.value("road_builder/profile_height_scale", 1));
	height_scale_->setCurrentIndex(std::max(0, savedScale));
	height_zoom_ = height_scale_->currentData().toDouble();
	connect(height_scale_, &QComboBox::currentIndexChanged, this, [this]() {
		height_zoom_ = height_scale_->currentData().toDouble();
		QSettings("zloy_pingvin", "artist_tool").setValue("road_builder/profile_height_scale", int(height_zoom_));
		canvas_->update();
	});
	top->addWidget(height_scale_);
	flat_ = new QPushButton(uiText("Flat","Плоский"));
	flat_->setToolTip(uiText("Set the whole current curve to zero height.","Выровнять всю текущую кривую до нулевой высоты."));
	top->addWidget(flat_);
	reset_ = makeResetButton(uiText("Restore the default curve and clear masks in this channel only.",
		"Вернуть стандартную кривую и убрать маски только в этом канале."),this,[this](){
		clearCurve(true);
	});
	top->addWidget(reset_);
	body_ = new QWidget;
	layout->addWidget(body_);
	auto *box = new QVBoxLayout(body_);
	box->setContentsMargins(0,0,0,0);
	auto *bar = new QHBoxLayout;
	box->addLayout(bar);
	for (int i = 0; i < layer_names_.size(); ++i)
	{
		auto *button = new QPushButton(layer_names_[i]);
		button->setCheckable(true);
		button->setChecked(!i);
		button->setMinimumWidth(button->fontMetrics().horizontalAdvance(layer_names_[i]+" (20)")+14);
		button->setToolTip(i == 0 ? uiText("Base height across the road.","Основное сечение дороги.")
			: i == 1 ? uiText("Blend over Base using the green gradient.","Поверх базы по градиенту G.")
			: uiText("Blend over Base and G using blue noise.","Поверх базы и G по шуму B."));
		layers_->addButton(button,i);
		bar->addWidget(button);
	}
	opacity_label_ = new QLabel(uiText("Opacity, %","Непрозрачность, %"));
	bar->addWidget(opacity_label_);
	opacity_ = new QSpinBox;
	opacity_->setRange(0,100);
	opacity_->setToolTip(uiText("At 0%, this profile contributes neither height nor terrain masks. Its settings are kept.",
		"При 0% профиль не влияет на высоту и маски рельефа. Его настройки сохраняются."));
	opacity_label_->setToolTip(opacity_->toolTip());
	opacity_->setKeyboardTracking(false);
	bar->addWidget(opacity_);
	capture_ = new QPushButton(uiText("Capture Profile","Снять профиль"));
	capture_->setCheckable(true);
	capture_->setToolTip(uiText("Click the left and right edges on Landscape Terrain. Fits the relief to the road width and removes the overall slope.",
		"Щёлкните по левому и правому краям на Landscape Terrain. Сечение растянется на ширину дороги без общего уклона."));
	bar->addWidget(capture_);
	capture_masks_ = new QCheckBox(uiText("Masks","Маски"));
	capture_masks_->setChecked(true);
	capture_masks_->setToolTip(uiText("Replace this channel's masks with nonzero terrain masks along the section. Uncheck to keep the current masks.",
		"Заменить маски канала ненулевыми масками рельефа вдоль сечения. Снимите галочку, чтобы сохранить текущие маски."));
	bar->addWidget(capture_masks_);
	connect(capture_,&QPushButton::clicked,this,[this](bool on){
		builder_->setProfileCapture(on ? layer_ : -1,capture_masks_->isChecked());
	});
	mirror_ = new QCheckBox(uiText("Mirror","Симметрия"));
	mirror_->setChecked(true);
	mirror_->setToolTip(uiText("Mirror the selected side across the centre.","Отразить выбранную сторону относительно оси."));
	bar->addWidget(mirror_);
	bar->addStretch();
	canvas_ = new QWidget;
	canvas_->setMinimumSize(220,172);
	canvas_->setCursor(Qt::CrossCursor);
	canvas_->setToolTip(uiText("Drag across empty space to select points. Drag a selected point to move the group. Edges stay at zero.",
		"Потяните по пустому месту для выделения рамкой. Потяните за любую выделенную точку, чтобы сдвинуть группу. Края закреплены на нуле."));
	canvas_->setContextMenuPolicy(Qt::CustomContextMenu);
	connect(canvas_,&QWidget::customContextMenuRequested,this,[this](const QPoint &pos){
		if (dragging_) return;
		QMenu menu(this);
		const auto &channel = layer_names_[layer_];
		menu.addAction(uiText("Copy Curve (%1)","Копировать кривую (%1)").arg(channel),this,[this](){
			copyCurves(false);
		});
		menu.addAction(uiText("Copy All Curves (Base, G, B)","Копировать все кривые (База, G, B)"),this,[this](){
			copyCurves(true);
		});
		menu.addSeparator();
		const auto title = clipboard_.size() == 3
			? uiText("Paste All Curves (Base, G, B)","Вставить все кривые (База, G, B)")
			: uiText("Paste Curve into %1","Вставить кривую в %1").arg(channel);
		auto *paste = menu.addAction(title,this,&RoadSurfaceEditor::pasteCurves);
		paste->setEnabled(!clipboard_.isEmpty());
		menu.exec(canvas_->mapToGlobal(pos));
	});
	canvas_->installEventFilter(this);
	box->addWidget(canvas_);
	help_ = new QLabel;
	help_->setWordWrap(true);
	auto *fields = new QHBoxLayout;
	fields->setSpacing(4);
	box->addLayout(fields);
	position_ = new QDoubleSpinBox;
	height_ = new QDoubleSpinBox;
	position_->setDecimals(3);
	position_->setSingleStep(.05);
	height_->setDecimals(1);
	height_->setRange(-100,100);
	for (auto *spin : {position_,height_}) spin->setKeyboardTracking(false);
	fields->addWidget(new QLabel("X"));
	fields->addWidget(position_,1);
	fields->addWidget(new QLabel(uiText("Z, cm","Z, см")));
	fields->addWidget(height_,1);
	smooth_ = new QPushButton(uiText("Smooth","Плавная"));
	corner_ = new QPushButton(uiText("Corner","Угловая"));
	auto *modes = new QButtonGroup(this);
	for (auto *button : {smooth_,corner_})
	{
		button->setCheckable(true);
		modes->addButton(button);
		fields->addWidget(button);
	}
	connect(modes,&QButtonGroup::buttonClicked,this,[this](QAbstractButton *button){
		setCorner(button == corner_);
	});
	remove_ = new QPushButton(uiText("Delete","Удалить"));
	fields->addWidget(remove_);
	box->addWidget(help_);
	connect(enabled_,&QCheckBox::clicked,this,[this](bool on){ surface_.enabled = on; apply(); });
	connect(layers_,&QButtonGroup::idClicked,this,[this](int i){
		if (layer_ != i) builder_->setProfileCapture(-1);
		group_.clear(); layer_ = i; selected_ = 1; refresh();
	});
	connect(opacity_,&QSpinBox::valueChanged,this,[this](int v){ (layer_ == 1 ? surface_.green : surface_.blue) = v; apply(); });
	connect(remove_,&QPushButton::clicked,this,&RoadSurfaceEditor::removePoint);
	connect(flat_,&QPushButton::clicked,this,[this](){
		clearCurve(false);
	});
	connect(position_,&QDoubleSpinBox::valueChanged,this,[this](double x){ movePoint(x/half_,curve()[selected_].pos.y()); });
	connect(height_,&QDoubleSpinBox::valueChanged,this,[this](double z){ movePoint(curve()[selected_].pos.x(),z); });
	connect(mirror_,&QCheckBox::clicked,this,&RoadSurfaceEditor::mirrorSide);
	auto *masks = new QWidget;
	mask_header_ = makeFramedSectionHeader(uiText("Terrain Masks","Маски рельефа"),masks);
	mask_header_->setToolTip(uiText("Paint the selected points in this channel. R fades the result. Generate writes to Road Heights.",
		"Задайте веса выделенным точкам текущего канала. R затухает по краям. Маски записываются в Road Heights при генерации."));
	box->addLayout(framedSectionLayout(mask_header_, masks));
	auto *rows = new QVBoxLayout(masks);
	rows->setContentsMargins(0,0,0,0);
	auto *add = new QPushButton(uiText("+ Add Mask","+ Добавить маску"));
	rows->addWidget(add,0,Qt::AlignLeft);
	connect(add,&QPushButton::clicked,this,[this,add](){
		QMenu menu(this);
		for (int id=0; id<RoadSurface::MaskCount; ++id)
		{
			auto *action = menu.addAction(maskName(id),this,[this,id](){
				for (auto &point : curve()) point.masks.insert(id,0);
				apply();
			});
			action->setEnabled(mask_rows_[id].row->isHidden());
		}
		menu.exec(add->mapToGlobal(QPoint(0,add->height())));
	});
	for (int id=0; id<RoadSurface::MaskCount; ++id)
	{
		auto &item = mask_rows_[id];
		item.row = new QWidget;
		auto *line = new QHBoxLayout(item.row);
		line->setContentsMargins(0,0,0,0);
		item.name = new QLabel;
		item.name->setTextFormat(Qt::PlainText);
		item.name->setSizePolicy(QSizePolicy::Ignored,QSizePolicy::Preferred);
		item.strip = new QLabel;
		item.strip->setScaledContents(true);
		item.strip->setFixedHeight(14);
		item.strip->setSizePolicy(QSizePolicy::Ignored,QSizePolicy::Fixed);
		item.weight = new QSlider(Qt::Horizontal);
		item.weight->setRange(0,100);
		item.weight->setTracking(false);
		item.weight->setFocusPolicy(Qt::StrongFocus);
		item.percent = new QLabel;
		item.percent->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
		item.percent->setFixedWidth(item.percent->fontMetrics().horizontalAdvance("100%") + 4);
		item.weight->setToolTip(uiText("A 0% mask paints zero. Set the profile opacity to 0% to skip the entire G or B profile.",
			"Вес маски 0% записывает ноль. Чтобы отключить весь профиль G или B, выставьте его непрозрачность в 0%."));
		auto *remove = new QToolButton;
		remove->setText("×");
		remove->setToolTip(uiText("Remove mask from this curve","Убрать маску с этой кривой"));
		line->addWidget(item.name,2);
		line->addWidget(item.strip,3);
		line->addWidget(item.weight,2);
		line->addWidget(item.percent);
		line->addWidget(remove);
		rows->addWidget(item.row);
		connect(remove,&QToolButton::clicked,this,[this,id](){
			for (auto &point : curve()) point.masks.remove(id);
			apply();
		});
		connect(item.weight,&QSlider::sliderMoved,this,[label=item.percent](int v){
			label->setText(QString::number(v) + "%");
		});
		const auto setWeight = [this,id](int v) {
			for (int i : affectedPoints()) curve()[i].masks.insert(id,v);
			apply();
		};
		connect(item.weight, &QSlider::valueChanged, this, setWeight);
		connect(item.weight, &QSlider::sliderReleased, this, [this,id,setWeight]() {
			// Returning to the mixed placeholder (50) does not emit valueChanged.
			const auto &row = mask_rows_[id];
			if (row.mixed && row.weight->sliderPosition() == row.weight->value())
				setWeight(row.weight->value());
		});
	}
	connect(mask_header_,&QToolButton::toggled,this,[this](bool on){ if (on) refreshMasks(); });
	mask_header_->setChecked(false);
	refresh();
}

void RoadSurfaceEditor::resetView()
{
	height_scale_->setCurrentIndex(0);
	mask_header_->setChecked(false);
}

void RoadSurfaceEditor::refreshMasks()
{
	if (!surface_.enabled) return;
	QSet<int> current;
	for (int i=0; i<layer_names_.size(); ++i)
	{
		const auto ids = RoadSurface::assignedMasks(surface_.curves[i]);
		auto *button = layers_->button(i);
		const auto label = QString("%1 (%2)").arg(layer_names_[i]).arg(ids.size());
		if (button->text()!=label) button->setText(label);
		if (i==layer_) current = ids;
	}
	if (!mask_header_->isChecked()) return;
	const auto &p = surface_.curves[layer_];
	const auto selected = affectedPoints();
	for (int id=0; id<RoadSurface::MaskCount; ++id)
	{
		auto &item = mask_rows_[id];
		const bool active = current.contains(id);
		item.row->setVisible(active);
		if (!active) continue;
		const auto name = maskName(id);
		const QSignalBlocker block(item.weight);
		const auto weight = [&](int i){ return qRound(RoadSurface::maskAt(p,id,p[i].pos.x())); };
		const int v = weight(selected_);
		item.mixed = std::any_of(selected.begin(),selected.end(),[&](int i){return weight(i)!=v;});
		const auto caption = item.mixed ? name + uiText(" (mixed)"," (разные значения)") : name;
		item.name->setText(caption);
		item.name->setToolTip(caption);
		if (!item.weight->isSliderDown())
		{
			item.weight->setValue(item.mixed ? 50 : v);
			item.percent->setText(item.mixed ? QStringLiteral("—") : QString::number(v) + "%");
		}
		QPixmap pix(192,14);
		QPainter paint(&pix);
		const auto color = QColor::fromHsv((id*137+34)%360,155,255);
		for (int j=0; j<pix.width(); ++j)
		{
			const double x = 2.*j/(pix.width()-1)-1.;
			const double a = RoadSurface::maskAt(p,id,x)*.01;
			paint.setPen(QColor::fromRgbF(.1+(color.redF()-.1)*a,.1+(color.greenF()-.1)*a,.1+(color.blueF()-.1)*a));
			paint.drawLine(j,0,j,13);
		}
		for (int i : selected)
		{
			const int j = qRound((p[i].pos.x()+1)*.5*(pix.width()-1));
			paint.setPen(Qt::white);
			paint.drawLine(j,0,j,4);
		}
		paint.end();
		item.strip->setPixmap(pix);
	}
}

void RoadSurfaceEditor::refresh()
{
	const auto &s = builder_->getSettings();
	if (road_ != builder_->getRoadId() || !s.surface.enabled)
	{
		dragging_ = box_pending_ = boxing_ = false;
		group_.clear();
		road_ = builder_->getRoadId();
		selected_ = 2;
	}
	if (curve().size() != s.surface.curves[layer_].size()) group_.clear();
	const bool capturing = builder_->profileCaptureLayer() == layer_;
	if (capture_->isChecked() && !capturing && curve()!=s.surface.curves[layer_])
	{
		group_.clear();
		selected_ = int(s.surface.curves[layer_].size())/2;
	}
	capture_->setChecked(capturing);
	capture_masks_->setEnabled(!capturing);
	help_->setText(!capturing ? uiText("LMB — add / box select / move   ·   MMB — delete   ·   RMB — copy / paste",
			"ЛКМ — добавить / рамка / сдвиг   ·   СКМ — удалить   ·   ПКМ — копировать / вставить")
		: builder_->hasProfileStart() ? uiText("Click the right edge on the terrain   ·   Esc — cancel",
			"Укажите правый край на рельефе   ·   Esc — отмена")
		: uiText("Click the left edge on the terrain   ·   Esc — cancel",
			"Укажите левый край на рельефе   ·   Esc — отмена"));
	surface_ = s.surface;
	enabled_->setChecked(surface_.enabled);
	flat_->setVisible(surface_.enabled);
	reset_->setVisible(surface_.enabled);
	body_->setVisible(surface_.enabled);
	if (!surface_.enabled) return;
	const QSignalBlocker bx(position_), bz(height_), bo(opacity_);
	opacity_label_->setVisible(layer_ != 0);
	opacity_->setVisible(layer_ != 0);
	opacity_->setValue(layer_ == 1 ? surface_.green : surface_.blue);
	half_ = std::max(.001,double(s.width)*.5);
	const auto &p = surface_.curves[layer_];
	const int last = int(p.size())-1;
	for (int i = 0; i <= last/2; ++i)
		if (p[i].pos.x() != -p[last-i].pos.x() || p[i].pos.y() != p[last-i].pos.y()
			|| p[i].corner != p[last-i].corner || p[i].masks != p[last-i].masks) mirror_->setChecked(false);
	selected_ = std::clamp(selected_,0,last);
	const bool inner = selected_ > 0 && selected_ < last;
	const bool centre = mirror_->isChecked() && p[selected_].pos.x() == 0;
	smooth_->setEnabled(inner);
	corner_->setEnabled(inner);
	(p[selected_].corner ? corner_ : smooth_)->setChecked(true);
	remove_->setEnabled(inner);
	position_->setEnabled(inner && !centre);
	height_->setEnabled(inner);
	position_->setRange(-half_,half_);
	position_->setValue(p[selected_].pos.x()*half_);
	height_->setValue(p[selected_].pos.y());
	refreshMasks();
	if (!dragging_)
	{
		extent_m_ = 0.01;
		for (int channel : {0, layer_})
			for (const auto &point : surface_.curves[channel])
				extent_m_ = std::max(extent_m_, std::abs(point.pos.y()) * .01);
	}
	canvas_->update();
}

void RoadSurfaceEditor::clearCurve(bool restore_defaults)
{
	if (restore_defaults)
	{
		curve() = RoadSurface().curves[layer_];
		group_.clear();
		selected_ = 2;
	}
	else
		for (auto &point : curve()) point.pos.setY(0);
	apply();
}

void RoadSurfaceEditor::copyCurves(bool all)
{
	if (all) clipboard_ = QVector<RoadSurface::Curve>(surface_.curves.begin(),surface_.curves.end());
	else clipboard_ = {curve()};
}

void RoadSurfaceEditor::pasteCurves()
{
	if (clipboard_.isEmpty()) return;
	if (clipboard_.size() == 1) curve() = clipboard_.first();
	else std::copy(clipboard_.cbegin(),clipboard_.cend(),surface_.curves.begin());
	group_.clear();
	selected_ = 1;
	apply();
}

void RoadSurfaceEditor::apply()
{
	auto s = builder_->getSettings();
	s.surface = surface_;
	const bool merge = dragging_ && continuing_drag_;
	continuing_drag_ = dragging_;
	builder_->setSettings(s,merge); // on_changed refreshes the whole page.
}

QSet<int> RoadSurfaceEditor::affectedPoints() const
{
	const int last = int(surface_.curves[layer_].size())-1;
	auto points = group_;
	points.insert(selected_);
	if (mirror_->isChecked())
	{
		const auto source = points;
		for (int i : source) points.insert(last-i);
	}
	return points;
}

void RoadSurfaceEditor::movePoint(double x,double cm)
{
	auto &p = curve();
	const int i = selected_, last = int(p.size())-1;
	if (i <= 0 || i >= last) return;
	const auto moving = affectedPoints();
	const bool mirror = mirror_->isChecked();
	const auto anchor = p[i].pos;
	double dx = x-anchor.x(), dz = std::round((cm-anchor.y())*10.)/10.;
	QVector<int> direction(p.size());
	for (int j : moving)
	{
		dz = std::clamp(dz,-100.-p[j].pos.y(),100.-p[j].pos.y());
		if (!mirror) direction[j] = 1;
		else if (p[j].pos.x() && anchor.x()) direction[j] = p[j].pos.x()*anchor.x() > 0 ? 1 : -1;
	}
	// Limit the common translation once, so points never bunch up against a neighbour.
	for (int j = 0; j < last; ++j)
	{
		const int closing = direction[j]-direction[j+1];
		const double room = std::max(0.,p[j+1].pos.x()-p[j].pos.x()-RoadSurface::MinGap);
		if (closing*dx > room) dx = room/closing;
	}
	for (int j : moving) p[j].pos += QPointF(direction[j]*dx,dz);
	apply();
}

void RoadSurfaceEditor::mirrorSide(bool on)
{
	if (!on) { refresh(); return; }
	const double x = curve()[selected_].pos.x();
	auto points = curve();
	points.removeIf([x](const auto &p){ return x < 0 ? p.pos.x() > 0 : p.pos.x() < 0; });
	const auto source = points;
	for (auto p : source) if (p.pos.x() != 0) { p.pos.setX(-p.pos.x()); points.append(p); }
	if (points.size() > RoadSurface::MaxKnots) { mirror_->setChecked(false); return; }
	std::sort(points.begin(),points.end(),[](const auto &a,const auto &b){return a.pos.x()<b.pos.x();});
	group_.clear();
	selected_ = int(points.indexOf(curve()[selected_]));
	curve() = points;
	apply();
}

void RoadSurfaceEditor::setCorner(bool sharp)
{
	for (int i : affectedPoints()) curve()[i].corner = sharp;
	apply();
}

void RoadSurfaceEditor::selectBox(const QRectF &box)
{
	group_.clear();
	for (int j=1; j+1<curve().size(); ++j)
		if (box.contains(screen(curve()[j].pos)))
		{
			if (group_.isEmpty()) selected_ = j;
			group_.insert(j);
		}
	refresh();
}

void RoadSurfaceEditor::insertPoint(double x, double cm)
{
	group_.clear();
	auto &p = curve();
	if (std::abs(x)<RoadSurface::MinGap) x = 0;
	const bool pair = mirror_->isChecked() && x!=0;
	if (p.size()+1+int(pair)>RoadSurface::MaxKnots) return;
	for (const auto &pt : std::as_const(p)) if (std::abs(pt.pos.x()-x)<RoadSurface::MinGap) return;
	auto incoming = RoadSurface::interpolatedKnot(p,x,0);
	p.append(incoming);
	if (pair) { auto other=incoming; other.pos.setX(-x); p.append(other); }
	std::sort(p.begin(),p.end(),[](const auto &a,const auto &b){return a.pos.x()<b.pos.x();});
	selected_ = int(p.indexOf(incoming));
	movePoint(x,cm);
}

void RoadSurfaceEditor::removePoint()
{
	auto &p = curve();
	const auto remove = affectedPoints();
	for (int i = int(p.size())-2; i > 0; --i) if (remove.contains(i)) p.removeAt(i);
	group_.clear();
	selected_ = std::min(selected_,int(p.size())-2);
	apply();
}

QRectF RoadSurfaceEditor::plot() const
{
	const auto area = QRectF(canvas_->rect()).adjusted(64,22,-28,-27);
	const double width = std::min(area.width(), area.height() * half_ / extent_m_);
	return QRectF(area.center().x() - width * .5, area.top(), width, area.height());
}

QPointF RoadSurfaceEditor::screen(QPointF p) const
{
	const auto r = plot();
	// X is normalized to the half-width, Z is stored in centimetres.
	const double pixelsPerMetre = r.width() / (2 * half_);
	return r.center() + QPointF(p.x() * half_, -p.y() * .01 * height_zoom_) * pixelsPerMetre;
}

void RoadSurfaceEditor::paint()
{
	QPainter painter(canvas_);
	painter.fillRect(canvas_->rect(),QColor(33,35,38));
	const auto r = plot();
	const QColor line(68,73,79), axis(124,130,136), text(205,211,217);
	const double pixelsPerMetre = r.width() / (2 * half_);
	double step = 1.;
	while (step * pixelsPerMetre < 28) step *= 2;
	while (step * pixelsPerMetre > 110) step *= .5;
	const double spacing = pixelsPerMetre * step;
	double heightStep = step;
	while (heightStep * pixelsPerMetre * height_zoom_ > 55) heightStep *= .5;
	const double heightSpacing = pixelsPerMetre * height_zoom_ * heightStep;
	const int rows = int(r.height() / (2 * heightSpacing));
	const int columns = int(r.width() / (2 * spacing));
	const double heightLimit = r.height() / (2 * pixelsPerMetre * height_zoom_);
	const auto heightLabel = [&](double y, double metres) {
		painter.setPen(text);
		painter.drawText(QRectF(r.left()-62,y-10,56,20), Qt::AlignRight|Qt::AlignVCenter,
			QString::number(metres, 'g', 3));
	};
	heightLabel(r.top(), heightLimit);
	heightLabel(r.bottom(), -heightLimit);
	for (int j = -rows; j <= rows; ++j)
	{
		const double y = r.center().y() - j * heightSpacing;
		painter.setPen(j ? line : axis);
		painter.drawLine(QPointF(r.left(),y), QPointF(r.right(),y));
		if (j == 0 || (y-r.top() >= 20 && r.bottom()-y >= 20))
			heightLabel(y, j*heightStep);
	}
	for (int j = -columns; j <= columns; ++j)
	{
		const double x = r.center().x() + j * spacing;
		if (j && (x-r.left() < 36 || r.right()-x < 36)) continue;
		painter.setPen(j ? line : axis);
		painter.drawLine(QPointF(x,r.top()), QPointF(x,r.bottom()));
		painter.setPen(text);
		painter.drawText(QRectF(x-spacing*.5,r.bottom()+3,spacing,20),
			Qt::AlignCenter, QString::number(j*step,'g',4));
	}
	painter.setPen(text);
	painter.drawText(QRectF(0,0,58,18), Qt::AlignRight, uiText("Z, m","Z, м"));
	painter.drawText(QRectF(r.right()-58,0,58,18), Qt::AlignRight, uiText("X, m","X, м"));
	for (int side : {-1,1})
	{
		if (side && r.width() < 96) continue;
		const double x = r.center().x() + side * r.width() * .5;
		painter.drawText(QRectF(x-26,r.bottom()+3,52,20), Qt::AlignCenter, QString::number(side*half_,'g',4));
	}
	painter.setRenderHint(QPainter::Antialiasing);
	const auto draw = [&](int layer,QPen pen) {
		const auto &points = surface_.curves[layer];
		QPainterPath path;
		path.moveTo(screen({-1,0}));
		for (int j=0; j+1<points.size(); ++j)
		{
			const auto [a,b] = RoadSurface::handles(points,j,half_);
			path.cubicTo(screen(a),screen(b),screen(points[j+1].pos));
			if (layer == layer_ && (selected_ == j || selected_ == j+1))
			{
				const auto end = screen(selected_ == j ? a : b);
				painter.setPen(QPen(text,1));
				painter.drawLine(screen(points[selected_].pos),end);
				painter.drawEllipse(end,2.,2.);
			}
		}
		painter.setPen(pen);
		painter.drawPath(path);
	};
	painter.setClipRect(r.adjusted(-9,-9,9,9));
	if (layer_) draw(0,QPen(QColor(160,167,174),1,Qt::DashLine));
	const QColor colors[]{QColor(255,164,58),QColor(103,218,135),QColor(93,187,255)};
	draw(layer_,QPen(colors[layer_],2));
	for (int i=0; i<curve().size(); ++i)
	{
		const auto pos = screen(curve()[i].pos);
		painter.setPen(Qt::NoPen);
		painter.setBrush(colors[layer_]);
		if (!i || i == curve().size()-1 || curve()[i].corner) painter.drawRect(QRectF(pos.x()-3,pos.y()-3,6,6));
		else painter.drawEllipse(pos,4.,4.);
		const bool inside = boxing_ && i>0 && i+1<curve().size()
			&& QRectF(press_,cursor_).normalized().contains(pos);
		if (boxing_ ? inside : (i == selected_ || group_.contains(i)))
		{
			painter.setBrush(Qt::NoBrush);
			painter.setPen(QPen(i == selected_ ? QColor(Qt::white) : QColor(89,196,255),1.5));
			painter.drawEllipse(pos,7.,7.);
		}
	}
	if (boxing_)
	{
		painter.setPen(QPen(QColor(89,196,255),1));
		painter.setBrush(QColor(89,196,255,42));
		painter.drawRect(QRectF(press_,cursor_).normalized());
	}
}

bool RoadSurfaceEditor::eventFilter(QObject *watched,QEvent *event)
{
	if (watched != canvas_) return false;
	if (event->type() == QEvent::Hide || event->type() == QEvent::UngrabMouse)
		dragging_ = box_pending_ = boxing_ = false;
	if (event->type() == QEvent::Paint) { paint(); return true; }
	if (event->type() != QEvent::MouseButtonPress && event->type() != QEvent::MouseMove
		&& event->type() != QEvent::MouseButtonRelease) return false;
	auto *mouse = static_cast<QMouseEvent *>(event);
	const auto r = plot();
	const auto heightCm = [&](double y) {
		return (r.center().y() - y) * 200 * half_ / (r.width() * height_zoom_);
	};
	if (event->type() == QEvent::MouseButtonPress)
	{
		continuing_drag_ = false;
		if (mouse->button()!=Qt::LeftButton && mouse->button()!=Qt::MiddleButton) return false;
		auto &p = curve();
		int hit = -1;
		double nearest = 10.;
		for (int i=0; i<p.size(); ++i)
		{
			const double d = QLineF(screen(p[i].pos),mouse->position()).length();
			if (d < nearest) { hit = i; nearest = d; }
		}
		if (hit >= 0)
		{
			if (mouse->button()==Qt::MiddleButton)
			{
				if (hit > 0 && hit+1 < p.size())
				{
					selected_ = hit;
					group_.clear();
					removePoint();
				}
				return true;
			}
			if (!group_.contains(hit)) group_.clear();
			selected_ = hit;
			grab_ = mouse->position()-screen(p[hit].pos);
			dragging_ = hit > 0 && hit+1 < p.size();
			refresh();
			return true;
		}
		if (mouse->button()!=Qt::LeftButton || !r.contains(mouse->position())) return true;
		press_ = mouse->position();
		box_pending_ = true;
		return true;
	}
	if (event->type() == QEvent::MouseButtonRelease && mouse->button() != Qt::LeftButton) return false;
	if (box_pending_)
	{
		cursor_ = mouse->position();
		boxing_ |= (cursor_-press_).manhattanLength() >= QApplication::startDragDistance();
		if (event->type() == QEvent::MouseMove) { canvas_->update(); return true; }
		box_pending_ = false;
		if (boxing_)
		{
			boxing_ = false;
			selectBox(QRectF(press_,cursor_).normalized());
			return true;
		}
		canvas_->update();
		insertPoint(2.*(press_.x()-r.center().x())/r.width(),heightCm(press_.y()));
		return true;
	}
	if (event->type() == QEvent::MouseButtonRelease && dragging_)
	{
		if (!continuing_drag_) group_.clear();
		dragging_ = false;
		refresh();
		return true;
	}
	if (!dragging_ || !(mouse->buttons() & Qt::LeftButton)) return false;
	const auto pos = mouse->position()-grab_;
	movePoint(2.*(pos.x()-r.center().x())/r.width(),heightCm(pos.y()));
	return true;
}
}

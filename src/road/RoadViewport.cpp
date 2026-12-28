#include "RoadBuilderPage.h"
#include "RoadPresets.h"
#include "ArtistStyle.h"
#include "UiHelpers.h"
#include <QPainter>
#include <QFrame>
#include "ViewportPicking.h"
#include <editor/UnigineViewportManager.h>
#include <UnigineWorld.h>
#include <QApplication>
#include <QCheckBox>
#include <QComboBox>
#include <QBoxLayout>
#include <QDoubleSpinBox>
#include <QLabel>
#include <QMenu>
#include <QPushButton>
#include <QTimer>
#include <QStyle>
#include <QToolButton>
#include <algorithm>

namespace ArtistTool
{
namespace
{
constexpr auto flags = Qt::Tool | Qt::FramelessWindowHint | Qt::WindowDoesNotAcceptFocus;

enum class Symbol { Preset, View, Focus, Edit, Generate, Left, Right, Down };

QIcon symbolIcon(Symbol symbol)
{
	QPixmap image(36, 36);
	image.fill(Qt::transparent);
	QPainter p(&image);
	p.scale(2, 2);
	p.setRenderHint(QPainter::Antialiasing);
	p.setPen(QPen(QColor("#eaf1f7"), 1.5, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
	switch (symbol)
	{
	case Symbol::Left:
		p.drawPolyline(QPolygonF{{11,4},{6,9},{11,14}});
		break;
	case Symbol::Right:
		p.drawPolyline(QPolygonF{{7,4},{12,9},{7,14}});
		break;
	case Symbol::Down:
		p.drawPolyline(QPolygonF{{4,7},{9,12},{14,7}});
		break;
	case Symbol::Preset:
		p.drawPolygon(QPolygonF{{1,6},{9,2},{17,6},{9,10}});
		for (int y : {9, 12})
			p.drawPolyline(QPolygonF{{1.,double(y)},{9.,double(y+4)},{17.,double(y)}});
		break;
	case Symbol::View:
		p.drawEllipse(QRectF(1,4,16,10));
		p.drawEllipse(QPointF(9,9), 2.5, 2.5);
		break;
	case Symbol::Focus:
		for (int i = 0; i < 4; ++i)
		{
			p.drawPolyline(QPolygonF{{2,6},{2,2},{6,2}});
			p.translate(18,0);
			p.rotate(90);
		}
		p.drawEllipse(QPointF(9,9), 2., 2.);
		break;
	case Symbol::Edit:
		p.drawPolygon(QPolygonF{{2,2},{16,8},{10,10},{8,16}});
		break;
	case Symbol::Generate:
		p.drawPolyline(QPolygonF{{2,9},{7,14},{16,4}});
		break;
	}
	return QIcon(image);
}

void showChoices(QPushButton *button, QComboBox *source)
{
	auto *menu = new QMenu(button);
	menu->setAttribute(Qt::WA_DeleteOnClose);
	menu->setMinimumWidth(button->width());
	menu->setStyleSheet(ArtistStyle::menus());
	QAction *current = nullptr;
	for (int i = 0; i < source->count(); ++i)
	{
		const auto data = source->itemData(i);
		const auto label = source->itemText(i);
		auto *action = menu->addAction(QString(label).replace("&", "&&"));
		if (source->currentIndex() == i) current = action;
		QObject::connect(action, &QAction::triggered, source, [source,i,data,label]() {
			if (source->itemData(i) != data || source->itemText(i) != label) return;
			source->setCurrentIndex(i);
			emit source->activated(i);
		});
	}
	menu->popup(button->mapToGlobal(QPoint(-menu->sizeHint().width()-5, 0)));
	if (current) menu->setActiveAction(current);
}

QVBoxLayout *addGroup(QBoxLayout *parent)
{
	auto *frame = new QFrame;
	frame->setObjectName("roadGroup");
	auto *layout = new QVBoxLayout(frame);
	layout->setContentsMargins(6,6,6,6);
	layout->setSpacing(4);
	parent->addWidget(frame);
	return layout;
}

QHBoxLayout *addRow(QVBoxLayout *parent)
{
	auto *row = new QHBoxLayout;
	row->setSpacing(4);
	parent->addLayout(row);
	return row;
}

void stylePicker(QPushButton *button, Symbol symbol)
{
	button->setObjectName("choice");
	button->setIcon(symbolIcon(symbol));
	auto *layout = new QHBoxLayout(button);
	layout->setContentsMargins(0,0,6,0);
	auto *arrow = new QLabel;
	arrow->setAttribute(Qt::WA_TransparentForMouseEvents);
	arrow->setPixmap(symbolIcon(Symbol::Down).pixmap(14,14));
	layout->addWidget(arrow, 0, Qt::AlignVCenter | Qt::AlignRight);
}

void setCaption(QPushButton *button, const QString &name, const QString &tip)
{
	const QString caption = button->fontMetrics().elidedText(name, Qt::ElideRight,
		qMax(1,button->width() - (button->objectName() == "choice" ? 62 : 40)));
	const QString text = QString(caption).replace("&","&&");
	if (button->text() != text) button->setText(text);
	button->setToolTip(name + "   " + tip);
}
}

void RoadBuilderPage::makeOverlay(QWidget *viewport)
{
	overlay_sync_.clear();
	auto *panel = new QWidget(viewport, flags);
	overlay_ = panel;
	panel->setObjectName("ArtistRoadOverlay");
	panel->setAttribute(Qt::WA_TranslucentBackground);
	panel->setAttribute(Qt::WA_ShowWithoutActivating);
	panel->setStyleSheet(ArtistStyle::buttons() + QStringLiteral(R"(
		QFrame#roadGroup { background: rgba(28,31,35,165); border-radius: 6px; }
		QPushButton { padding: 2px 3px; background-color: rgba(51,56,62,218); }
		QPushButton#choice { background: rgba(21,24,28,218); border-color: #42484e; text-align: left; padding-left: 8px; }
		QPushButton#choice:hover { background: #424b55; }
		QLabel#pointLabel { color: #e2e7ed; }
		QDoubleSpinBox { background-color: #191c20; color: #f1f3f5; }
		QPushButton#roadGenerate[stale=true]:enabled { border: 2px solid #ffac42; }
	)"));
	auto *main = new QVBoxLayout(panel);
	main->setContentsMargins(0,0,0,0);
	main->setSpacing(7);
	main->setSizeConstraint(QLayout::SetNoConstraint);
	auto *roads = addGroup(main);
	auto *modes = addGroup(main);
	auto *output = addGroup(main);

	const auto button = [this](QBoxLayout *layout, const QString &text, QAbstractButton *source = nullptr) {
		auto *b = new QPushButton(text);
		b->setFocusPolicy(Qt::NoFocus);
		b->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Fixed);
		b->setIconSize(QSize(17,17));
		layout->addWidget(b);
		if (source)
		{
			b->setIcon(source->icon());
			b->setCheckable(source->isCheckable());
			b->setToolTip(source->toolTip());
			connect(b, &QPushButton::clicked, source, &QAbstractButton::click);
			overlay_sync_.append([this,b,source]() {
				const bool available = source != snap_to_ground_ || (builder_->hasRoad() && !source->isHidden());
				b->setEnabled(source->isEnabled() && available);
				b->setChecked(source->isChecked());
			});
		}
		return b;
	};
	auto *navigation = addRow(roads);
	auto *prev = button(navigation, {}, previous_road_);
	auto *focus = button(navigation, {});
	auto *next = button(navigation, {}, next_road_);
	prev->setIcon(symbolIcon(Symbol::Left));
	next->setIcon(symbolIcon(Symbol::Right));
	for (auto *arrow : {prev, next})
	{
		arrow->setFixedWidth(28);
		arrow->setAccessibleName(arrow->toolTip());
	}
	focus->setIcon(symbolIcon(Symbol::Focus));
	button(roads, new_road_button_->text(), new_road_button_)->setObjectName("roadNew");
	auto *preset = button(roads, {});
	stylePicker(preset, Symbol::Preset);
	connect(preset, &QPushButton::clicked, this, [this,preset]() {
		presets_->reload();
		showChoices(preset, presets_->picker());
	});
	auto *mode = addRow(modes);
	auto *edit = button(mode, uiText("Edit","Правка"));
	edit->setIcon(symbolIcon(Symbol::Edit));
	auto *add = button(mode, uiText("Add","Добавить"));
	add->setIcon(add_points_button_->icon());
	add->setToolTip(add_points_button_->toolTip());
	edit->setCheckable(true);
	add->setCheckable(true);
	connect(edit, &QPushButton::clicked, this, [this]() { builder_->setAddingPoints(false); });
	connect(add, &QPushButton::clicked, this, [this]() { builder_->setAddingPoints(true); });
	connect(focus, &QPushButton::clicked, this, [this, viewport]() {
		const auto points = builder_->focusNodes();
		if (points.empty()) return;
		if (auto window = matchViewport(viewport))
			window->focusOnNodeList(points);
	});
	auto *shape = addRow(modes);
	button(shape, smooth_button_->text(), smooth_button_);
	button(shape, corner_button_->text(), corner_button_);
	auto *values = addRow(modes);
	for (auto *source : {point_width_, roll_})
	{
		auto *column = new QVBoxLayout;
		column->setSpacing(1);
		values->addLayout(column, 1);
		auto *label = new QLabel(source == roll_ ? uiText("Roll, °","Крен, °") : uiText("Width","Ширина"));
		label->setObjectName("pointLabel");
		label->setAlignment(Qt::AlignCenter);
		column->addWidget(label);
		auto *spin = new QDoubleSpinBox;
		spin->setDecimals(source->decimals());
		spin->setRange(source->minimum(), source->maximum());
		spin->setSingleStep(source->singleStep());
		spin->setValue(source->value());
		spin->setToolTip(source->toolTip());
		spin->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Fixed);
		spin->setFocusPolicy(Qt::NoFocus);
		enableSpinBoxDrag(spin);
		auto *input = addRow(column);
		input->setSpacing(1);
		input->addWidget(spin, 1);
		auto *reset = makePointReset(source);
		input->addWidget(reset);
		connect(source, &QDoubleSpinBox::valueChanged, spin, &QDoubleSpinBox::setValue);
		connect(spin, &QDoubleSpinBox::valueChanged, source, &QDoubleSpinBox::setValue);
		overlay_sync_.append([spin,reset,source]() {
			spin->setEnabled(source->isEnabled());
			reset->setEnabled(source->isEnabled());
		});
	}

	auto *snap = button(modes, snap_to_ground_->text(), snap_to_ground_);
	snap->setIcon(on_ground_button_->icon());
	auto *view = button(output, {});
	stylePicker(view, Symbol::View);
	connect(view,&QPushButton::clicked,this,[this,view]() { showChoices(view,view_); });
	view->setContextMenuPolicy(Qt::CustomContextMenu);
	connect(view,&QWidget::customContextMenuRequested,this,[this,view]() {
		const int i = view_->findData(previous_view_);
		if (i >= 0) view_->setCurrentIndex(i);
		else showChoices(view,view_);
	});
	auto *generate = button(output, generate_button_->text(), generate_button_);
	generate->setIcon(symbolIcon(Symbol::Generate));
	generate->setObjectName("roadGenerate");
	overlay_sync_.append([this,edit,add,focus,generate,preset,view]() {
		const bool road = builder_->hasRoad();
		const bool adding = builder_->isAddingPoints();
		setCaption(preset, presets_->displayName(), uiText("Road presets","Пресеты дорог"));
		setCaption(view, view_->currentText(), uiText("RMB · Previous view","ПКМ · Предыдущий вид"));
		setCaption(focus, road ? builder_->getRoadName() : uiText("No road","Нет дороги"),
			uiText("Focus on road","Показать дорогу целиком"));
		add->setEnabled(road);
		edit->setEnabled(road);
		edit->setChecked(road && !adding);
		add->setChecked(adding);
		focus->setEnabled(road && builder_->getNumPoints() > 0);
		const bool stale = builder_->isOutdated();
		if (generate->property("stale").toBool() != stale)
		{
			generate->setProperty("stale",stale);
			generate->style()->unpolish(generate);
			generate->style()->polish(generate);
		}
	});
	overlay_keys_ = new QLabel(viewport, flags | Qt::WindowTransparentForInput);
	overlay_keys_->setAttribute(Qt::WA_ShowWithoutActivating);
	overlay_keys_->setAttribute(Qt::WA_TransparentForMouseEvents);
	overlay_keys_->setStyleSheet("background: #23262b; color: #eeeeee; padding: 4px 9px;");
	overlay_keys_->setWindowOpacity(.91);
}

void RoadBuilderPage::syncOverlay()
{
	if (!overlay_timer_) return;
	// A stacked page is explicitly hidden when another tool is picked.
	// Hiding its dock or displaying Parameters only hides its ancestors.
	overlay_active_ = overlay_enabled_->isChecked() && !isHidden();
	builder_->setActive(isVisible() || overlay_active_);
	if (!overlay_active_) overlay_timer_->stop();
	else if (!overlay_timer_->isActive()) overlay_timer_->start();

	QWidget *viewport = nullptr;
	if (overlay_active_ && QApplication::applicationState() == Qt::ApplicationActive
		&& !QApplication::activeModalWidget() && Unigine::World::isLoaded())
	{
		auto *current = overlay_ ? overlay_->parentWidget() : nullptr;
		if (current && current->isVisible()) viewport = current;
		auto *hover = findViewportWidget(QApplication::widgetAt(QCursor::pos()));
		if (!viewport || (hover && hover != viewport && !viewport->isAncestorOf(hover)))
		{
			for (auto *w : QApplication::allWidgets())
			{
				if (!w->isVisible() || !w->objectName().startsWith("SceneViewport_") || !isViewportWidget(w)) continue;
				if (hover && (hover == w || w->isAncestorOf(hover))) { viewport = w; break; }
				if (!viewport) viewport = w;
			}
		}
	}
	if (!viewport || viewport->window()->isMinimized())
	{
		if (overlay_) overlay_->hide();
		if (overlay_keys_) overlay_keys_->hide();
		return;
	}
	if (!overlay_ || overlay_->parentWidget() != viewport)
	{
		delete overlay_.data();
		delete overlay_keys_.data();
		makeOverlay(viewport);
	}
	const auto *scene = viewportSceneWidget(viewport);
	layoutOverlay(scene ? scene : viewport);
}

void RoadBuilderPage::layoutOverlay(const QWidget *scene)
{
	const int h = scene->height(), w = scene->width();
	const bool selected = smooth_button_->isEnabled();
	const int height = qBound(23, (h - 180) / 8, 32);
	const bool resized = overlay_->property("buttonHeight").toInt() != height;
	if (resized)
	{
		overlay_->setProperty("buttonHeight", height);
		for (auto *b : overlay_->findChildren<QPushButton *>())
			b->setFixedHeight(height);
	}
	const auto metrics = overlay_->fontMetrics();
	const int panelWidth = std::max({202, metrics.horizontalAdvance(snap_to_ground_->text()) + 66,
		2 * metrics.horizontalAdvance(uiText("Add", "Добавить")) + 88,
		2 * metrics.horizontalAdvance(smooth_button_->text()) + 90});
	overlay_->setFixedWidth(panelWidth);
	if (resized)
	{
		for (auto *group : overlay_->findChildren<QFrame *>("roadGroup", Qt::FindDirectChildrenOnly))
			group->layout()->activate();
	}
	overlay_->layout()->activate();
	overlay_->resize(overlay_->width(), overlay_->sizeHint().height());
	for (const auto &sync : overlay_sync_) sync();
	overlay_->move(scene->mapToGlobal(QPoint(w - overlay_->width() - 12, 10)));
	overlay_->setVisible(h >= overlay_->height()+20 && w > panelWidth+24);

	QString keys;
	if (builder_->profileCaptureLayer() >= 0)
		keys = uiText("LMB  Pick edge     Esc  Cancel","ЛКМ  Выбрать край     Esc  Отмена");
	else if (builder_->isAddingPoints())
		keys = uiText("Esc  Finish     LMB  Add     Ctrl+LMB  Corner     LMB on curve  Split",
			"Esc  Завершить     ЛКМ  Добавить     Ctrl+ЛКМ  Угол     ЛКМ на кривой  Разделить");
	else if (builder_->canSubdivide())
		keys = uiText("Click + to split     Del  Delete selected points","ЛКМ по плюсу  Разделить     Del  Удалить выделенные точки");
	else if (selected)
		keys = uiText("Drag  Move     Ctrl / Shift+LMB  Add to selection     Del  Delete",
			"Перетащить  Двигать     Ctrl / Shift+ЛКМ  Добавить к выбору     Del  Удалить");
	else
		keys = uiText("LMB  Select point     Ctrl / Shift+LMB  Add to selection",
			"ЛКМ  Выбрать точку     Ctrl / Shift+ЛКМ  Добавить к выбору");
	const int width = qMax(0,w-32);
	overlay_keys_->setText(overlay_keys_->fontMetrics().elidedText(keys,Qt::ElideRight,qMax(0,width-24)));
	overlay_keys_->adjustSize();
	overlay_keys_->move(scene->mapToGlobal(QPoint((w-overlay_keys_->width())/2,h-overlay_keys_->height()-12)));
	overlay_keys_->setVisible(builder_->hasRoad() && h > overlay_->height()+100 && width > 170);
}
}


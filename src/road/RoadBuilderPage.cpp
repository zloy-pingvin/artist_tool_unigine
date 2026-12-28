#include "RoadBuilderPage.h"
#include "CurveParent.h"
#include "RoadPresets.h"
#include "ArtistStyle.h"
#include "ShapeDiagram.h"
#include "RoadSurfaceEditor.h"
#include "RoadCutout.h"
#include <editor/UnigineUndo.h>
#include "RoadLayer.h"
#include "AssetField.h"
#include "PlaceableAsset.h"
#include "SurfaceFilterButton.h"
#include "UiHelpers.h"

#include <editor/UnigineSelection.h>

#include <UnigineEngine.h>

#include <QAction>
#include <QApplication>
#include <QButtonGroup>
#include <QCheckBox>
#include <QComboBox>
#include <QDial>
#include <QDir>
#include <QDoubleSpinBox>
#include <QEvent>
#include <QFileDialog>
#include <QGridLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QLabel>
#include <QListWidget>
#include <QMessageBox>
#include <QPushButton>
#include <QSettings>
#include <QScopedValueRollback>
#include <QSignalBlocker>
#include <QSpinBox>
#include <QTimer>
#include <QToolButton>
#include <QVBoxLayout>

#include <cmath>
#include <functional>

using ::UnigineEditor::Selection;

namespace ArtistTool
{

namespace
{

const char SETTINGS_ORGANIZATION[] = "zloy_pingvin";
const char SETTINGS_APPLICATION[] = "artist_tool";
const char SETTINGS_GROUP[] = "road_builder";

const int BUTTON_HEIGHT = 28;
const QSize BUTTON_ICON_SIZE(16, 16);
const int MAX_VISIBLE_ROADS = 4;
const int ROAD_ARROW_GAP = 2;
// A road of more triangles than this asks before it is generated.
const int TRIANGLES_WARNING_COUNT = 200000;

const int NARROW_FIELD_WIDTH = 50;

// Let the right reset buttons reach the same edge as the ones in Shape.
// Full-width asset rows keep the original inset around their browser buttons.
int align_number_grid(QGridLayout *grid)
{
	auto *group = grid->parentWidget();
	group->ensurePolished();
	const int right = grid->contentsMargins().right();
	grid->setContentsMargins(-1, -1, 0, -1);
	grid->setColumnStretch(1, 1);
	grid->setColumnStretch(4, 1);
	return right;
}

QString road_item_text(const RoadInfo &road)
{
	return uiText("%1  -  %2 points, %3 pieces", "%1  -  точек: %2, кусков: %3")
		.arg(road.name).arg(road.points).arg(road.pieces);
}

} // namespace

RoadBuilderPage::RoadBuilderPage(QWidget *parent, bool standalone)
	: QWidget(parent), standalone_(standalone)
{
	builder_ = new RoadBuilder(this);

	build_ui();
	// A detached page has no editor selection, timers or persistent preferences.
	if (standalone_) return;
	overlay_timer_ = new QTimer(this);
	overlay_timer_->setInterval(100);
	connect(overlay_timer_, &QTimer::timeout, this, &RoadBuilderPage::syncOverlay);
	load_settings();
	connect(overlay_enabled_, &QToolButton::toggled, this, [this](bool on) {
		QSettings(SETTINGS_ORGANIZATION, SETTINGS_APPLICATION).setValue("road_builder/viewport_overlay", on);
		syncOverlay();
	});

	builder_->on_changed = [this]() { refresh(); };
	builder_->on_message = [this](int, const QString &text) {
		message_ = text;
		refresh();
	};
	builder_->on_roads_changed = [this]() { rescan_roads(); };

	connect(Selection::instance(), &Selection::changed, this, [this]() {
		if (isVisible() || overlay_active_)
			builder_->updateFromSelection();
	});

	refresh();
}

RoadBuilderPage::~RoadBuilderPage()
{
	delete overlay_keys_.data();
	delete overlay_.data();
	builder_->on_changed = nullptr;
	builder_->on_message = nullptr;
	builder_->on_roads_changed = nullptr;
	if (!standalone_) save_settings();
}

void RoadBuilderPage::stop()
{
	if (!overlay_timer_) return;
	overlay_timer_->stop();
	overlay_timer_ = nullptr;
	overlay_active_ = false;
	overlay_sync_.clear();
	delete overlay_keys_.data();
	delete overlay_.data();
	builder_->shutdown();
}

void RoadBuilderPage::showEvent(QShowEvent *event)
{
	QWidget::showEvent(event);
	if (!overlay_timer_) return;
	builder_->setActive(true);
	presets_->reload();
	rescan_roads();
	syncOverlay();
}

void RoadBuilderPage::hideEvent(QHideEvent *event)
{
	QWidget::hideEvent(event);
	syncOverlay();
}

bool RoadBuilderPage::eventFilter(QObject *watched, QEvent *event)
{
	return filterFieldEvent(watched, event) || QWidget::eventFilter(watched, event);
}

void RoadBuilderPage::build_ui()
{
	QVBoxLayout *layout = makeScrollablePage(this);

	auto *description = new QLabel(uiText("Draw a curve and generate a road.", "Нарисуйте кривую и создайте дорогу."));
	description->setWordWrap(true);
	auto *intro = new QHBoxLayout;
	overlay_enabled_ = new QToolButton;
	overlay_enabled_->setText(uiText("Viewport Overlay", "Панель во вьюпорте"));
	overlay_enabled_->setCheckable(true);
	overlay_enabled_->setMinimumHeight(BUTTON_HEIGHT);
	overlay_enabled_->setStyleSheet(QStringLiteral(
		"QToolButton { font-weight: bold; padding: 4px 10px; }"));
	overlay_enabled_->setToolTip(uiText("Keep road controls and shortcuts in the viewport until another Artist Tool is selected.",
		"Оставлять кнопки и подсказки во вьюпорте до выбора другого инструмента Artist Tools."));
	intro->addWidget(overlay_enabled_);
	intro->addWidget(description, 1);
	layout->addLayout(intro);

	layout->addWidget(build_road_group());
	const QDir data(QString::fromUtf8(Unigine::Engine::get()->getDataPath()));
	presets_ = new RoadPresetBar(builder_, QDir(data.absoluteFilePath("../tools/artist_tool/road/presets")), this);
	layout->addWidget(presets_);
	layout->addWidget(build_shape_group());

	const QString view_tooltip = loc_.tip(
		"The curve and its points stay visible in every mode.\n"
		"Grid - road grid, piece joints and cutout margins.\n"
		"Only Road - road grid and piece joints without cutout margins.\n"
		"Only Margin - outline and hatch the side strips when vegetation cutout is on and Margin is nonzero.\n"
		"Terrain - preview smoothing and surface relief without writing to the LMap.\n"
		"Curve Only - the curve and its points.\n"
		"Mask R / G / B - one mask in grayscale. Mask RGB shows all three. "
		"Surface Profile can preview the masks without writing vertex colors.",
		"Кривая и её точки видны во всех режимах.\n"
		"[[Grid|Сетка]] - сетка дороги, стыки кусков и отступы вырезания.\n"
		"[[Only Road|Только дорога]] - сетка дороги и стыки кусков без отступов вырезания.\n"
		"[[Only Margin|Только отступ]] - контур и штриховка боковых полос при включённом вырезании и ненулевом отступе.\n"
		"[[Terrain|Рельеф]] - посмотреть сглаживание и поперечный профиль без записи в LMap.\n"
		"[[Curve Only|Только кривая]] - кривая и её точки.\n"
		"[[Mask R / G / B|Маска R / G / B]] - одна маска в оттенках серого. [[Mask RGB|Маска RGB]] показывает все три. "
		"При включённом профиле маски можно смотреть без записи цвета вершин.");
	QHBoxLayout *view_row = new QHBoxLayout;
	QLabel *view_label = new QLabel(uiText("In the viewport", "Во вьюпорте"));
	view_label->setToolTip(view_tooltip);
	view_row->addWidget(view_label);
	view_ = new ArtistStyle::Picker;
	view_->addItem(uiText("Grid", "Сетка"), int(ROAD_VIEW_GRID));
	view_->addItem(uiText("Only Road", "Только дорога"), int(ROAD_VIEW_ROAD));
	view_->addItem(uiText("Only Margin", "Только отступ"), int(ROAD_VIEW_MARGIN));
	view_->addItem(uiText("Terrain", "Рельеф"), int(ROAD_VIEW_TERRAIN));
	view_->addItem(uiText("Curve Only", "Только кривая"), int(ROAD_VIEW_CURVE));
	// The vertex colors are added while the road has them, see refresh_view_items().
	view_->setToolTip(view_tooltip);
	view_->setFocusPolicy(Qt::StrongFocus);
	view_->installEventFilter(this);
	view_row->addWidget(view_);
	view_row->addSpacing(12);
	// Made in build_shape_group().
	view_row->addWidget(hide_outdated_);
	view_row->addStretch(1);
	connect(view_, &QComboBox::currentIndexChanged, this, [this](int) {
		if (!view_items_changing_)
		{
			if (wanted_view_ != view_->currentData().toInt()) previous_view_ = wanted_view_;
			wanted_view_ = view_->currentData().toInt();
		}
		builder_->setView(RoadView(view_->currentData().toInt()));
		if (!view_items_changing_) refresh_terrain();
	});
	layout->addLayout(view_row);



	stats_label_ = new QLabel;
	stats_label_->setWordWrap(true);
	stats_label_->setToolTip(loc_.tip(
		"What the mesh is going to be, as drawn in the viewport: rows along the road, strips "
		"across it, triangles and pieces.",
		"Каким получится меш - как нарисовано во вьюпорте: рядов вдоль дороги, полос поперёк, "
		"треугольников и кусков."));
	layout->addWidget(stats_label_);

	generate_button_ = new QPushButton;
	generate_button_->setMinimumHeight(30);
	generate_button_->setIcon(QIcon(QString::fromUtf8(":/images/tools/icon_drop_to_ground.png")));
	generate_button_->setIconSize(BUTTON_ICON_SIZE);
	generate_button_->setObjectName("roadGenerate");
	generate_button_->setToolTip(loc_.tip(
		"Build the mesh of the road as it is drawn in the viewport and save it to the "
		"folder of the road. The pieces that are in \"mesh\" of the road stay and only get "
		"the new geometry - their material and whatever else was set on them by hand is "
		"kept; a longer road gets copies of its first piece, a shorter one loses the extra "
		"ones.\n"
		"The road keeps its file names: generating it again overwrites them.\n"
		"Ctrl+Z restores overwritten meshes. Newly created files stay on disk.",
		"Построить меш дороги так, как он нарисован во вьюпорте, и сохранить его в папку "
		"дороги. Куски, что уже лежат в «mesh» дороги, остаются и получают только новую "
		"геометрию - их материал и всё, что настроено на них вручную, сохраняется; длинной "
		"дороге добавляются копии первого куска, у короткой лишние убираются.\n"
		"Имена файлов у дороги постоянные: повторная генерация их перезаписывает.\n"
		"Ctrl+Z восстанавливает перезаписанные меши. Новые файлы остаются на диске."));
	layout->addWidget(generate_button_);
	connect(generate_button_, &QPushButton::clicked, this, [this]() { generate(); });

	status_label_ = new QLabel;
	status_label_->setWordWrap(true);
	layout->addWidget(status_label_);

	auto *hotkeys = new QWidget;
	auto *keys = new QGridLayout(hotkeys);
	keys->setContentsMargins(4, 2, 4, 2);
	keys->setVerticalSpacing(3);
	keys->setHorizontalSpacing(16);
	keys->setColumnStretch(1, 1);
	const auto shortcut = [&](int row, const QString &input, const QString &action) {
		auto *key = new QLabel(input);
		key->setStyleSheet("color: #aad5ff;");
		auto *description = new QLabel(action);
		description->setWordWrap(true);
		keys->addWidget(key, row, 0, Qt::AlignTop);
		keys->addWidget(description, row, 1);
	};
	shortcut(0, loc_.hotkeys("LMB on point", "ЛКМ по точке"),
		loc_.hotkeys("Select or drag a point", "Выбрать или переместить точку"));
	shortcut(1, loc_.hotkeys("Ctrl / Shift + LMB", "Ctrl / Shift + ЛКМ"),
		loc_.hotkeys("Add a point to the selection", "Добавить точку к выделению"));
	shortcut(2, loc_.hotkeys("LMB on +", "ЛКМ по плюсу"),
		loc_.hotkeys("Insert a midpoint between two selected neighbours", "Вставить точку между двумя выделенными соседними точками"));
	shortcut(3, "Del", loc_.hotkeys("Delete selected points", "Удалить выделенные точки"));
	shortcut(4, loc_.hotkeys("LMB / Ctrl + LMB", "ЛКМ / Ctrl + ЛКМ"),
		loc_.hotkeys("Add Points — extend with a smooth point or corner", "[[Add Points|Добавление точек]] — добавить плавную или угловую точку"));
	shortcut(5, loc_.hotkeys("LMB near curve", "ЛКМ у кривой"),
		loc_.hotkeys("Add Points — split the highlighted span", "[[Add Points|Добавление точек]] — разделить участок пополам"));
	shortcut(6, "Esc", loc_.hotkeys("Finish adding points or cancel profile capture", "Завершить добавление точек или отменить захват профиля"));
	auto *hotkeys_header = makeFramedSectionHeader(loc_.hotkeys("Hotkeys", "Горячие клавиши"), hotkeys);
	layout->addLayout(framedSectionLayout(hotkeys_header, hotkeys));

	sections_ = {
		{"hotkeys_expanded", hotkeys_header}, {"shape_more_expanded", shape_more_header_},
		{"texture_expanded", texture_header_}, {"mask_expanded", mask_header_},
		{"distance_expanded", distance_header_}, {"terrain_expanded", terrain_header_},
		{"surface_expanded", surface_header_}
	};
	layout->addStretch(1);

	// The narrow fields get their width when they are in the page and the style has
	// done its part.
	for (QWidget *field : narrow_fields_)
	{
		field->ensurePolished();
		keepFieldWidth(field, NARROW_FIELD_WIDTH);
	}
}

QWidget *RoadBuilderPage::build_road_group()
{
	QGroupBox *group = new QGroupBox(uiText("Road", "Дорога"));
	QVBoxLayout *layout = new QVBoxLayout(group);

	road_label_ = new QLabel;
	road_label_->setWordWrap(true);
	road_label_->setToolTip(loc_.tip(
		"The road the tool works with. Select any node of a road in the World Hierarchy "
		"(its root, a point or a piece of its mesh) to switch to it.",
		"Дорога, с которой работает инструмент. Чтобы переключиться на другую, выделите "
		"любую её ноду в World Hierarchy: корень, точку или кусок меша."));
	layout->addWidget(road_label_);

	QHBoxLayout *buttons = new QHBoxLayout;
	new_road_button_ = new QPushButton(uiText("New Road", "Новая дорога"));
	new_road_button_->setObjectName("roadNew");
	new_road_button_->setIcon(QIcon(QString::fromUtf8(":/images/icon_add.png")));
	new_road_button_->setIconSize(BUTTON_ICON_SIZE);
	new_road_button_->setMinimumHeight(BUTTON_HEIGHT);
	new_road_button_->setToolTip(loc_.tip(
		"Create an empty road in the world: a node with \"path\" (the points) and \"mesh\" "
		"(the generated pieces) inside. Then add points with Add Points. New roads use the world’s default road LMap.",
		"Создать в мире пустую дорогу: ноду, внутри которой «path» (точки) и «mesh» "
		"(сгенерированные куски). Затем добавьте точки кнопкой [[Add Points|«Добавить точки»]]. Выбирается основная дорожная LMap мира."));
	buttons->addWidget(new_road_button_);

	add_points_button_ = new QPushButton;
	add_points_button_->setCheckable(true);
	add_points_button_->setMinimumHeight(BUTTON_HEIGHT);
	add_points_button_->setIcon(QIcon(QString::fromUtf8(":/images/icons_pencil.png")));
	add_points_button_->setIconSize(BUTTON_ICON_SIZE);
	add_points_button_->setToolTip(loc_.tip(
		"Hover near the curve and click to insert the highlighted midpoint. Click a surface "
		"away from the curve to extend the road. Ctrl + click adds a corner at the end.\n"
		"Drag points with the mouse while the manipulator is hidden. Esc exits Add Points.",
		"Наведите курсор на кривую и кликните, чтобы вставить подсвеченную точку посередине участка. "
		"Клик по поверхности вдали от кривой продолжает дорогу. Ctrl + клик добавляет угловую точку в конец.\n"
		"Пока манипулятор скрыт, перетаскивайте точки мышью. Esc завершает добавление точек."));
	buttons->addWidget(add_points_button_, 1);
	layout->addLayout(buttons);

	const QString point_tooltip = loc_.tip(
		"What the selected points of the road are.\n"
		"Smooth - the road bends through the point without a break.\n"
		"Corner - a sharp bend; the edges of the road meet at an angle there.\n"
		"In the viewport the selected points are orange, corners white, smooth points "
		"blue, the last point green.",
		"Какие точки дороги выделены.\n"
		"[[Smooth|Плавная]] - дорога проходит через точку плавно, без излома.\n"
		"[[Corner|Угол]] - резкий излом; края дороги сходятся в нём под углом.\n"
		"Во вьюпорте выделенные точки оранжевые, угловые белые, обычные синие, последняя "
		"точка зелёная.");
	QHBoxLayout *point_row = new QHBoxLayout;
	point_row->setSpacing(3);
	QLabel *point_label = new QLabel(uiText("Selected point", "Выделенная точка"));
	point_label->setToolTip(point_tooltip);
	point_row->addWidget(point_label);
	point_row->addSpacing(6);

	const QString point_button_style = QStringLiteral("QToolButton { min-width: 64px; }");
	addCurvePointButtons(point_row, point_tooltip, smooth_button_, corner_button_, subdivide_button_);
	subdivide_button_->setToolTip(loc_.tip(
		"Put a new point in the middle of the road between two neighbouring points. Select "
		"both and click the plus between them in either mode. With Add Points on, "
		"hover over the curve and click to insert the highlighted midpoint without selecting the ends.",
		"Поставить новую точку посередине дороги между двумя соседними точками. Сначала "
		"выделите обе и нажмите на плюс между ними в любом режиме. Когда «[[Add Points|Добавить точки]]» "
		"включено, можно просто навести курсор на кривую и кликнуть, чтобы вставить подсвеченную точку."));
	QSize point_button_size;
	for (QToolButton *button : {smooth_button_, corner_button_, subdivide_button_})
	{
		button->setStyleSheet(point_button_style);
		point_button_size = point_button_size.expandedTo(button->sizeHint());
	}
	for (QToolButton *button : {smooth_button_, corner_button_, subdivide_button_})
		button->setFixedSize(point_button_size);
	// The rows of the selected points, in a frame of their own.
	QGroupBox *point_box = new QGroupBox(uiText("Point", "Точка"));
	QVBoxLayout *point_layout = new QVBoxLayout(point_box);
	point_layout->addLayout(point_row);
	layout->addWidget(point_box);

	// On the ground / at the height of the curve, for the selected points.
	const QString ground_tooltip = loc_.tip(
		"Where the road goes at the selected points while Snap To Ground is on.\n"
		"On Ground - it lies on the ground (the default).\n"
		"On Curve - it keeps to the height of the curve: lift or lower the point with the "
		"manipulator, e.g. the points of a bridge over a ravine. A line down to the ground "
		"shows how high such a point is.\n"
		"Between points of the two kinds the road goes smoothly from the ground to the "
		"height of the curve, a ramp with no step.",
		"Где идёт дорога у выделенных точек, пока включено [[Snap To Ground|«Прижать к земле»]].\n"
		"[[On Ground|На земле]] - лежит на земле (по умолчанию).\n"
		"[[On Curve|По кривой]] - идёт на высоте кривой: поднимите или опустите точку гизмо, "
		"например точки моста над оврагом. Линия вниз до земли показывает, насколько "
		"высоко такая точка.\n"
		"Между точками разного вида дорога плавно переходит от земли к высоте кривой - "
		"пандус без ступеньки.");
	QHBoxLayout *ground_row = new QHBoxLayout;
	ground_row->setSpacing(3);
	QLabel *ground_label = new QLabel(uiText("Point height", "Высота точки"));
	ground_label->setToolTip(ground_tooltip);
	ground_label->setMinimumWidth(point_label->sizeHint().width());
	ground_row->addWidget(ground_label);
	ground_row->addSpacing(6);
	on_ground_button_ = new QToolButton;
	on_ground_button_->setText(uiText("On Ground", "На земле"));
	on_ground_button_->setIcon(QIcon(QString::fromUtf8(":/images/tools/icon_drop_to_ground.png")));
	off_ground_button_ = new QToolButton;
	off_ground_button_->setText(uiText("On Curve", "По кривой"));
	off_ground_button_->setIcon(QIcon(QString::fromUtf8(":/images/tools/icon_snap_to_surface.png")));
	for (QToolButton *button : {on_ground_button_, off_ground_button_})
	{
		button->setCheckable(true);
		button->setFocusPolicy(Qt::NoFocus);
		button->setToolTip(ground_tooltip);
		button->setStyleSheet(point_button_style);
		button->setIconSize(BUTTON_ICON_SIZE);
		button->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
		button->setFixedSize(point_button_size.expandedTo(button->sizeHint()));
		ground_row->addWidget(button);
	}
	// The roll of the selected points, also set with the rotation manipulator.
	const QString roll_tooltip = loc_.tip(
		"How much the road leans to the side about the curve at the selected points, in "
		"degrees: a banked turn, a tilted bridge. Positive - the right edge down. Between "
		"the points it changes smoothly.\n"
		"It is the turn of the point itself. The points look along the curve by themselves: "
		"switch the manipulator of the editor to the Local basis and turn the Y ring (green) "
		"of a selected point - or type the angle here. For the whole road at once - Roll in Shape.\n"
		"It shows where the road keeps to the curve (On Curve points, or Snap To Ground "
		"off); where it lies on the ground, the ground gives its shape.",
		"Насколько дорога наклонена вбок вокруг кривой у выделенных точек, в градусах: "
		"вираж на повороте, скошенный мост. Плюс - правый край ниже. Между точками "
		"наклон меняется плавно.\n"
		"Это поворот самой точки. Точки сами смотрят вдоль кривой: переключите гизмо "
		"редактора в локальные оси (Local) и вращайте у выделенной точки кольцо Y "
		"(зелёное) - или введите угол здесь. Для всей дороги сразу - [[Roll|«Крен»]] в «Форме».\n"
		"Виден там, где дорога идёт по кривой (точки [[On Curve|«По кривой»]] или "
		"выключенное [[Snap To Ground|«Прижать к земле»]]); где дорога лежит на земле, "
		"её форму задаёт земля.");
	const QString point_width_tooltip = loc_.tip(
		"The width of the road at the selected points, a multiplier of Width in Shape: 1 - "
		"Width itself, 0.5 - half of it, 2 - twice as wide. Between the points the width "
		"changes smoothly.",
		"Ширина дороги у выделенных точек, множитель [[Width|«Ширины»]] из «Формы»: 1 - сама "
		"«Ширина», 0.5 - половина, 2 - вдвое шире. Между точками ширина меняется плавно.");
	// The width and the roll at the right end of the row.
	ground_row->addStretch(1);
	QLabel *point_width_label = new QLabel(uiText("Width", "Ширина"));
	point_width_label->setToolTip(point_width_tooltip);
	point_width_label->setContentsMargins(8, 0, 0, 0);
	ground_row->addWidget(point_width_label);
	point_width_ = make_spin_box(0.01, 100.0, 0.05, 2, point_width_tooltip);
	narrow_fields_.append(point_width_);
	ground_row->addWidget(point_width_);
	ground_row->addWidget(makePointReset(point_width_));
	connect(point_width_, &QDoubleSpinBox::valueChanged, this, [this](double value) {
		if (!updating_)
			builder_->setSelectedPointsWidth(value);
	});

	QLabel *roll_label = new QLabel(uiText("Roll, °", "Крен, °"));
	roll_label->setToolTip(roll_tooltip);
	roll_label->setContentsMargins(8, 0, 0, 0);
	ground_row->addWidget(roll_label);
	roll_ = make_spin_box(-90.0, 90.0, 1.0, 1, roll_tooltip);
	ground_row->addWidget(roll_);
	ground_row->addWidget(makePointReset(roll_));
	point_layout->addLayout(ground_row);
	point_layout->addWidget(build_terrain_group(true));
	connect(roll_, &QDoubleSpinBox::valueChanged, this, [this](double value) {
		if (!updating_)
			builder_->setSelectedPointsRoll(value);
	});


	QHBoxLayout *closed_row = new QHBoxLayout;
	closed_ = new QCheckBox(uiText("Closed Loop", "Замкнутая"));
	closed_->setToolTip(loc_.tip(
		"On: the last point is joined to the first one, the road is a ring (needs at least "
		"three points).",
		"Вкл: последняя точка соединяется с первой, дорога замыкается в кольцо (нужно "
		"минимум три точки)."));
	closed_row->addWidget(closed_);
	closed_row->addWidget(shape_icon(ShapeDiagram::Closed));
	closed_row->addStretch(1);
	closed_row->addWidget(makeResetButton(loc_.tip("Reset to default", "Сбросить на значение по умолчанию"),
		this, [this]() { closed_->setChecked(RoadSettings().closed); }));
	layout->addLayout(closed_row);

	// How the road lies on the ground, in a frame of its own under Closed Loop.
	layout->addWidget(build_ground_block());

	// All the settings of the road back to their defaults at once.
	reset_settings_button_ = new QPushButton(uiText("Reset Road Settings", "Сбросить настройки дороги"));
	reset_settings_button_->setIcon(makeResetIcon());
	reset_settings_button_->setIconSize(BUTTON_ICON_SIZE);
	// As tall as the point buttons it stands next to.
	reset_settings_button_->setFixedHeight(point_button_size.height());
	reset_settings_button_->setToolTip(loc_.tip(
		"Put all the settings of the current road back to their defaults: shape, ground, "
		"texture, decal. Its material, its folder and Closed Loop stay.\n"
		"Every road keeps its settings in itself, in the world; a new road starts with "
		"those of the road that was current.",
		"Вернуть все настройки текущей дороги к значениям по умолчанию: форму, землю, "
		"текстуру, декаль. Материал, папка и [[Closed Loop|«Замкнутая»]] остаются.\n"
		"Каждая дорога хранит свои настройки в себе, в мире; новая дорога начинает с "
		"настроек дороги, которая была текущей."));
	// In the row of Closed Loop, before its reset button: it is about the road, not
	// about the points.
	closed_row->insertWidget(closed_row->count() - 1, reset_settings_button_);
	connect(reset_settings_button_, &QPushButton::clicked, this, [this]() {
		const QMessageBox::StandardButton answer = QMessageBox::question(this,
			uiText("Reset Road Settings", "Сбросить настройки дороги"),
			uiText("Put all the settings of the road \"%1\" back to their defaults? The material, the folder and Closed Loop stay.",
				"Вернуть все настройки дороги «%1» к значениям по умолчанию? Материал, папка и «Замкнутая» останутся.")
				.arg(builder_->getRoadName()),
			QMessageBox::Yes | QMessageBox::No, QMessageBox::No);
		if (answer != QMessageBox::Yes)
			return;
		message_.clear();
		builder_->resetSettings();
	});

	const QString roads_tooltip = loc_.tip(
		"All the roads of the world. Click one to work with it: it becomes the current road "
		"and its root node is selected in the editor.",
		"Все дороги мира. Кликните по дороге, чтобы работать с ней: она становится текущей, "
		"а её корневая нода выделяется в редакторе.");
	QHBoxLayout *roads_header = new QHBoxLayout;
	QLabel *roads_label = new QLabel(uiText("Roads in the world", "Дороги в мире"));
	roads_label->setToolTip(roads_tooltip);
	roads_header->addWidget(roads_label, 1);
	QToolButton *rescan_button = new QToolButton;
	rescan_button->setText(uiText("Find Roads", "Найти дороги"));
	rescan_button->setIcon(QIcon(QString::fromUtf8(":/images/icon_go_to_asset.png")));
	rescan_button->setIconSize(BUTTON_ICON_SIZE);
	rescan_button->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
	rescan_button->setFocusPolicy(Qt::NoFocus);
	rescan_button->setStyleSheet(point_button_style);
	rescan_button->setToolTip(loc_.tip("Look through the world for roads again.", "Заново найти дороги в мире."));
	connect(rescan_button, &QToolButton::clicked, this, [this]() { rescan_roads(); });
	roads_header->addWidget(rescan_button);

	// What can be done with the current road, as small buttons after Find Roads.
	const auto make_road_button = [&](const char *icon, const QString &tooltip) {
		QToolButton *button = new QToolButton;
		button->setIcon(QIcon(QString::fromUtf8(icon)));
		button->setIconSize(BUTTON_ICON_SIZE);
		button->setFocusPolicy(Qt::NoFocus);
		button->setStyleSheet(point_button_style);
		button->setToolTip(tooltip);
		roads_header->addWidget(button);
		return button;
	};
	clone_road_button_ = make_road_button(":/images/icon_clone.png", loc_.tip(
		"Clone the current road: a new road with the same points and settings, no mesh yet. "
		"E.g. a kerb along a road: clone it, make the copy a Bent Mesh and move it with Side "
		"Offset.",
		"Клонировать текущую дорогу: новая дорога с теми же точками и настройками, меша пока "
		"нет. Например, бордюр вдоль дороги: клонируйте её, сделайте копию «Изогнутым мешем» и "
		"сдвиньте [[Side Offset|«Смещением вбок»]]."));
	remove_curve_button_ = make_road_button(":/images/icon_delete_cross.png", loc_.tip(
		"Remove the curve of the current road and keep its generated mesh: the pieces stay "
		"as ordinary nodes. This restores the cut vegetation. The road can not be edited "
		"any more. Ctrl+Z brings it back.",
		"Удалить кривую текущей дороги, оставив сгенерированный меш: куски остаются обычными "
		"нодами. Вырезанная растительность вернётся. Править дорогу больше нельзя. Ctrl+Z вернёт её."));
	remove_road_button_ = make_road_button(":/images/icon_delete_trash.png", loc_.tip(
		"Remove the current road completely: the curve, the generated mesh and its mesh files.",
		"Удалить текущую дорогу полностью: кривую, сгенерированный меш и его файлы."));
	connect(clone_road_button_, &QToolButton::clicked, this, [this]() {
		message_.clear();
		builder_->cloneRoad();
	});
	connect(remove_curve_button_, &QToolButton::clicked, this, [this]() {
		message_.clear();
		builder_->removeRoadCurve();
	});
	connect(remove_road_button_, &QToolButton::clicked, this, [this]() {
		const QMessageBox::StandardButton answer = QMessageBox::question(this,
			uiText("Remove Road", "Удалить дорогу"),
			uiText("Remove the road \"%1\" with its mesh and delete its mesh files? Ctrl+Z brings back the nodes, not the files.",
				"Удалить дорогу «%1» вместе с мешем и стереть файлы её мешей? Ctrl+Z вернёт ноды, но не файлы.")
				.arg(builder_->getRoadName()),
			QMessageBox::Yes | QMessageBox::No, QMessageBox::No);
		if (answer != QMessageBox::Yes)
			return;
		message_.clear();
		builder_->removeRoad(true);
	});
	layout->addLayout(roads_header);

	roads_list_ = new QListWidget;
	roads_list_->setToolTip(roads_tooltip);
	roads_list_->setAlternatingRowColors(true);
	roads_list_->setUniformItemSizes(true);
	roads_list_->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
	const auto select_road = [this](QListWidgetItem *item) {
		if (!item) return;
		message_.clear();
		if (!builder_->selectRoad(item->data(Qt::UserRole).toInt()))
			rescan_roads();
	};
	connect(roads_list_, &QListWidget::itemClicked, this, select_road);

	auto *road_row = new QHBoxLayout;
	auto *arrows = new QVBoxLayout;
	arrows->setSpacing(ROAD_ARROW_GAP);
	arrows->setAlignment(Qt::AlignVCenter);
	const auto road_arrow = [&](Qt::ArrowType arrow, const QString &tooltip) {
		auto *button = new QToolButton;
		button->setArrowType(arrow);
		button->setFocusPolicy(Qt::NoFocus);
		button->setStyleSheet(QStringLiteral("QToolButton { min-width: 0; padding: 0; }"));
		button->setToolTip(tooltip);
		arrows->addWidget(button);
		connect(button, &QToolButton::clicked, this, [this, arrow, select_road]() {
			const int count = int(roads_.size());
			if (!count) return;
			// Start at the active road even if keyboard focus moved in the list.
			const int row = current_road_row();
			const int step = arrow == Qt::UpArrow ? -1 : 1;
			const int target = row < 0 ? (step < 0 ? count - 1 : 0) : (row + step + count) % count;
			select_road(roads_list_->item(target));
		});
		return button;
	};
	previous_road_ = road_arrow(Qt::UpArrow, loc_.tip("Previous road", "Предыдущая дорога"));
	next_road_ = road_arrow(Qt::DownArrow, loc_.tip("Next road", "Следующая дорога"));
	road_row->addLayout(arrows);
	road_row->addWidget(roads_list_, 1);
	layout->addLayout(road_row);

	layout->addLayout(RoadBuilder::curveParent.makeRow(loc_, [this](const QString &text) {
		message_ = text;
		refresh();
	}));

	connect(new_road_button_, &QPushButton::clicked, this, [this]() {
		message_.clear();
		// A new road starts open, whatever the current one is.
		RoadSettings settings = read_settings();
		settings.closed = false;
		settings.new_terrain_layer = false;
		settings.terrain_layer = RoadLayer::worldDefault();
		builder_->createRoad(settings);
		builder_->setAddingPoints(true);
	});
	connect(add_points_button_, &QPushButton::toggled, this, [this](bool checked) {
		message_.clear();
		builder_->setAddingPoints(checked);
	});
	connect(smooth_button_, &QToolButton::clicked, this, [this]() { builder_->setSelectedPointsCorner(false); });
	connect(on_ground_button_, &QToolButton::clicked, this, [this]() { builder_->setSelectedPointsOffGround(false); });
	connect(off_ground_button_, &QToolButton::clicked, this, [this]() { builder_->setSelectedPointsOffGround(true); });
	connect(corner_button_, &QToolButton::clicked, this, [this]() { builder_->setSelectedPointsCorner(true); });
	connect(subdivide_button_, &QToolButton::clicked, this, [this]() {
		message_.clear();
		builder_->subdivide();
	});
	connect(closed_, &QCheckBox::toggled, this, [this](bool) { apply_settings(); });

	return group;
}

QWidget *RoadBuilderPage::build_shape_group()
{
	const RoadSettings defaults;
	const QString reset_tooltip = loc_.tip("Reset to default", "Сбросить на значение по умолчанию");

	// Two short fields in a row: label, field, reset button on the left half and the
	// same on the right one. The main fields on top, the rest folded under "More", in
	// the same two columns (see arrange_shape()).
	QGroupBox *group = new QGroupBox(uiText("Shape", "Форма"));
	QVBoxLayout *group_layout = new QVBoxLayout(group);
	QGridLayout *layout = new QGridLayout;
	group_layout->addLayout(layout);
	shape_layout_ = layout;
	QWidget *more = new QWidget;
	shape_more_layout_ = new QGridLayout(more);
	shape_more_layout_->setContentsMargins(0, 0, 0, 0);
	for (QGridLayout *grid : {shape_layout_, shape_more_layout_})
	{
		grid->setColumnStretch(1, 1);
		grid->setColumnStretch(4, 1);
	}
	shape_more_header_ = makeFramedSectionHeader(uiText("Advanced Settings", "Дополнительные настройки"), more);
	shape_more_header_->setToolTip(loc_.tip("The other settings of the shape.", "Остальные настройки формы."));
	group_layout->addLayout(framedSectionLayout(shape_more_header_, more));

	const auto add_field = [&](int row, int side, const QString &label_text, QWidget *field, const QString &tooltip,
		const std::function<void()> &reset, ShapeDiagram diagram) {
		QWidget *label = shape_label(label_text, diagram);
		label->setToolTip(tooltip);
		if (side == 1)
			label->setContentsMargins(8, 0, 0, 0);
		layout->addWidget(label, row, side * 3);
		layout->addWidget(field, row, side * 3 + 1);
		QToolButton *reset_button = makeResetButton(reset_tooltip, this, reset);
		layout->addWidget(reset_button, row, side * 3 + 2);
		shape_fields_.insert(field, {label, field, reset_button});
		// A bent mesh keeps only the roll and the length of the pieces: the rest is the
		// shape of the grid.
		if (field != road_roll_ && field != piece_length_ && field != side_offset_)
			grid_only_widgets_ << label << field << reset_button;
	};

	const QString width_tooltip = loc_.tip(
		"The width of the road, in units. The orange lines in the viewport are its edges.",
		"Ширина дороги, в юнитах. Оранжевые линии во вьюпорте - её края.");
	width_ = make_spin_box(0.01, 10000.0, 0.1, 2, width_tooltip);
	add_field(0, 0, uiText("Width", "Ширина"), width_, width_tooltip, [this, defaults]() { width_->setValue(defaults.width); }, ShapeDiagram::Width);

	const QString columns_tooltip = loc_.tip(
		"How many strips the grid has across the road. One strip is enough for a flat "
		"road; more let it follow the bumps of the ground under it.",
		"Сколько полос у сетки поперёк дороги. Для ровной дороги хватит одной; больше полос - "
		"дорога лучше ложится на неровности земли.");
	columns_ = new QSpinBox;
	columns_->setRange(1, 64);
	columns_->setToolTip(columns_tooltip);
	columns_->setFocusPolicy(Qt::StrongFocus);
	columns_->installEventFilter(this);
	enableSpinBoxDrag(columns_);
	add_field(1, 0, uiText("Strips Across", "Полос поперёк"), columns_, columns_tooltip,
		[this, defaults]() { columns_->setValue(defaults.columns); }, ShapeDiagram::Strips);

	const QString step_tooltip = loc_.tip(
		"The longest a row of the grid may be along the road, in units. On straight parts "
		"the rows are this long; on bends they get shorter, see Bend Angle.",
		"Самая большая длина ряда сетки вдоль дороги, в юнитах. На прямых участках ряды "
		"такой длины; на поворотах короче, см. [[Bend Angle|«Угол на поворотах»]].");
	step_ = make_spin_box(0.05, 10000.0, 0.1, 2, step_tooltip);
	add_field(2, 0, uiText("Step Along", "Шаг вдоль"), step_, step_tooltip, [this, defaults]() { step_->setValue(defaults.step); }, ShapeDiagram::Step);

	const QString offset_tooltip = loc_.tip(
		"Moves the road to the side of the curve, in units: positive - to the right, negative - "
		"to the left (looking along the curve, from its first point). The curve itself is "
		"moved and the road is built along it, nothing is stretched: on the outer side of a "
		"bend the moved curve is longer and takes more. E.g. a kerb along the edge of a road "
		"drawn by its middle - half the width of the road.",
		"Смещает дорогу вбок от кривой, в юнитах: плюс - вправо, минус - влево (если смотреть "
		"вдоль кривой от первой точки). Смещается сама кривая, и дорога строится вдоль неё, "
		"ничего не растягивается: на внешней стороне поворота смещённая кривая длиннее и "
		"вмещает больше. Например, бордюр вдоль края дороги, проведённой по середине, - "
		"половина ширины дороги.");
	side_offset_ = make_spin_box(-10000.0, 10000.0, 0.1, 2, offset_tooltip);
	add_field(2, 1, uiText("Side Offset", "Смещение вбок"), side_offset_, offset_tooltip,
		[this, defaults]() { side_offset_->setValue(defaults.side_offset); }, ShapeDiagram::Offset);

	const QString road_roll_tooltip = loc_.tip(
		"How much the whole road leans to the side about the curve, in degrees, on top of "
		"the Roll of its points. Positive - the right edge down.\n"
		"It shows where the road keeps to the curve (On Curve points, or Snap To Ground off).",
		"Насколько вся дорога наклонена вбок вокруг кривой, в градусах, - вдобавок к "
		"[[Roll|«Крену»]] её точек. Плюс - правый край ниже.\n"
		"Виден там, где дорога идёт по кривой (точки [[On Curve|«По кривой»]] или выключенное "
		"[[Snap To Ground|«Прижать к земле»]]).");
	road_roll_ = make_spin_box(-90.0, 90.0, 1.0, 1, road_roll_tooltip);
	add_field(3, 1, uiText("Roll, °", "Крен, °"), road_roll_, road_roll_tooltip, [this, defaults]() { road_roll_->setValue(defaults.roll); }, ShapeDiagram::Roll);

	hide_outdated_ = new QCheckBox(uiText("Hide Outdated Mesh", "Прятать устаревший меш"));
	hide_outdated_->setChecked(true);
	hide_outdated_->setToolTip(loc_.tip(
		"On: while the curve or the settings differ from those the mesh of the road was "
		"generated for, its pieces are hidden, so the old mesh does not overlap the preview "
		"of the new one. They come back after Generate, when the road is put "
		"back as it was (Ctrl+Z), when the tool is off and while the world is saved.\n"
		"Off: the old mesh stays seen.",
		"Вкл: пока кривая или настройки отличаются от тех, для которых меш дороги был "
		"сгенерирован, его куски спрятаны - старый меш не наслаивается на превью нового. "
		"Они возвращаются после «Сгенерировать», когда дорогу вернули как было (Ctrl+Z), "
		"когда инструмент выключен и пока мир сохраняется.\n"
		"Выкл: старый меш остаётся видимым."));
	connect(hide_outdated_, &QCheckBox::toggled, this, [this](bool checked) { builder_->setHideOutdated(checked); });
	// Every kind of road has a preview: the checkbox is in the row of "In the viewport".

	bend_merge_ = new QCheckBox(uiText("Merge Surfaces By Material", "Объединять поверхности по материалу"));
	bend_merge_->setToolTip(loc_.tip(
		"On: the surfaces of all the meshes of the list that have the same material become one "
		"surface of each piece - fewer draw calls. A LOD level and the shadow LOD stay apart "
		"(lod0 with lod0, lod1 with lod1), else all the LODs would show at once. Such a "
		"surface takes the LOD distances and the shadows of the first mesh of the pattern "
		"that has the material, and is named after the material.\n"
		"Off: every mesh keeps its own surfaces (named m0_..., m1_... - the number of the "
		"asset in the list).",
		"Вкл: поверхности всех мешей списка с одинаковым материалом становятся одной "
		"поверхностью в каждом куске - меньше draw call-ов. Уровни LOD и shadow LOD "
		"сливаются только сами с собой (lod0 с lod0, lod1 с lod1), иначе все LOD-ы были бы "
		"видны сразу. Такая поверхность берёт дистанции LOD и тени у первого меша паттерна "
		"с этим материалом и называется по материалу.\n"
		"Выкл: у каждого меша свои поверхности (m0_..., m1_... - номер ассета в списке)."));
	// Under Hide Outdated Mesh, in the place of Strips Across.
	layout->addWidget(bend_merge_, 1, 0, 1, 3);
	connect(bend_merge_, &QCheckBox::toggled, this, [this](bool checked) {
		if (updating_)
			return;
		RoadSettings settings = builder_->getSettings();
		settings.bend_merge_materials = checked;
		builder_->setSettings(settings);
	});
	bend_rows_ << bend_merge_;

	// A bent mesh only: in the place left free under Roll.
	const QString mesh_angle_tooltip = loc_.tip(
		"The meshes get more segments only where the curve bends or rolls them by more than this "
		"angle across one segment: they bend smoothly, and the straight parts get no more triangles. "
		"Set to 0 to keep the original segments.",
		"Меши получают дополнительные сегменты только там, где кривая гнёт или наклоняет их "
		"больше чем на этот угол в пределах одного сегмента: они гнутся плавно, а прямые участки "
		"лишних треугольников не получают. При 0 исходные сегменты сохраняются.");
	QLabel *mesh_angle_label = new QLabel(uiText("Mesh Angle, °", "Угол меша, °"));
	mesh_angle_label->setToolTip(mesh_angle_tooltip);
	mesh_angle_label->setContentsMargins(8, 0, 0, 0);
	bend_mesh_angle_ = make_spin_box(0.0, 90.0, 1.0, 1, mesh_angle_tooltip);
	QToolButton *mesh_angle_reset = makeResetButton(reset_tooltip, this,
		[this, defaults]() { bend_mesh_angle_->setValue(defaults.bend_mesh_angle); });
	layout->addWidget(mesh_angle_label, 2, 3);
	layout->addWidget(bend_mesh_angle_, 2, 4);
	layout->addWidget(mesh_angle_reset, 2, 5);
	bend_rows_ << mesh_angle_label << bend_mesh_angle_ << mesh_angle_reset;
	shape_fields_.insert(bend_mesh_angle_, {mesh_angle_label, bend_mesh_angle_, mesh_angle_reset});
	connect(bend_mesh_angle_, &QDoubleSpinBox::valueChanged, this, [this](double) {
		if (updating_)
			return;
		RoadSettings settings = builder_->getSettings();
		settings.bend_mesh_angle = float(bend_mesh_angle_->value());
		builder_->setSettings(settings);
	});

	const QString piece_tooltip = loc_.tip(
		"The longest one piece of the road may be, in units. A longer road is cut into "
		"pieces of about the same length, each a node and a mesh of its own: the engine "
		"then draws only the pieces that are seen. The joints are yellow in the "
		"viewport. 0 - the road is one piece.\n"
		"A piece of a decal road also gets at most %1 triangles: a mesh decal of more is "
		"slow to draw, so such a piece is cut further by itself.",
		"Самая большая длина одного куска дороги, в юнитах. Более длинная дорога режется "
		"на куски примерно равной длины, у каждого своя нода и свой меш: движок рисует "
		"только видимые куски. Стыки во вьюпорте жёлтые. 0 - дорога одним куском.\n"
		"Кусок дороги-декали к тому же не больше %1 треугольников: тяжёлая декаль-меш "
		"рисуется медленно, поэтому такой кусок дополнительно режется сам.").arg(RoadBuilder::maxDecalTriangles());
	piece_length_ = make_spin_box(0.0, 100000.0, 1.0, 1, piece_tooltip);
	// Under Step Along, on the left of Roll.
	add_field(3, 0, uiText("Max Piece Length", "Макс. длина куска"), piece_length_, piece_tooltip,
		[this]() { piece_length_->setValue(RoadBuilder::defaultPieceLength(builder_->getSettings().output)); }, ShapeDiagram::Piece);


	const QString angle_tooltip = loc_.tip(
		"How smooth the bends are, in degrees: the road turns by at most this angle from "
		"one row of the grid to the next. Smaller - more rows on bends, smoother curves; "
		"the straight parts do not get more rows.",
		"Насколько плавные повороты, в градусах: от ряда к ряду сетки дорога поворачивает "
		"не больше чем на этот угол. Меньше - больше рядов на поворотах и плавнее изгиб; "
		"на прямых рядов не прибавляется.");
	max_angle_ = make_spin_box(0.5, 90.0, 0.5, 1, angle_tooltip);
	add_field(1, 1, uiText("Bend Angle, °", "Угол на поворотах, °"), max_angle_, angle_tooltip,
		[this, defaults]() { max_angle_->setValue(defaults.max_angle); }, ShapeDiagram::Bend);

	const QString round_tooltip = loc_.tip(
		"On a tight bend the inner edge of the road gets a sharp point, and on a bend "
		"tighter than half the road it would fold over itself. Such a place is laid along "
		"a smooth arc instead, and the grid fans out evenly around it.\n"
		"The value, in units, is both how sharp the edge may get (the smallest radius it "
		"turns around) and how much of the road before and after the place the arc takes "
		"in: more - a softer, wider inner corner; 0 - only the folds are rounded.\n"
		"The outer edge is not touched: a corner point keeps its sharp outer corner.",
		"На крутом повороте внутренний край дороги заостряется, а на повороте круче "
		"половины ширины дороги сложился бы сам на себя. Такое место укладывается по "
		"плавной дуге, а сетка равномерно расходится вокруг неё веером.\n"
		"Значение, в юнитах, - это и насколько острым может быть край (самый малый радиус "
		"его поворота), и сколько дороги до и после этого места захватывает дуга: больше - "
		"мягче и шире внутренний угол; 0 - скругляются только складки.\n"
		"Внешний край не трогается: угловая точка сохраняет острый внешний угол.");
	inner_round_ = make_spin_box(0.0, 10000.0, 0.1, 2, round_tooltip);
	add_field(0, 1, uiText("Inner Edge Rounding", "Скругление внутреннего края"), inner_round_, round_tooltip,
		[this, defaults]() { inner_round_->setValue(defaults.inner_round); }, ShapeDiagram::Rounding);

	for (QDoubleSpinBox *box : {width_, step_, max_angle_, inner_round_, road_roll_, side_offset_})
		connect(box, &QDoubleSpinBox::valueChanged, this, [this](double) { apply_settings(); });
	connect(columns_, &QSpinBox::valueChanged, this, [this](int) { apply_settings(); });

	auto *cut = new QGroupBox(uiText("Vegetation Cutout", "Вырезание растительности"));
	cut_layout_ = new QGridLayout(cut);
	align_number_grid(cut_layout_);
	cut_clusters_ = new QCheckBox("MeshCluster");
	cut_clutter_ = new QCheckBox("MeshClutter");
	cut_clusters_->setToolTip(loc_.tip("Generate removes instance origins inside the road from enabled clusters. Decal + Terrain in Auto also removes instances where the ground moves by at least 10 cm. Uncheck and Generate to restore. Keep tools/artist_tool/cutouts with the project.",
		"При генерации убирает экземпляры включённых кластеров по их центрам. В Decal + Terrain с Auto также убирает экземпляры там, где высота земли меняется хотя бы на 10 см. Снимите галочку и сгенерируйте дорогу для восстановления. Храните tools/artist_tool/cutouts вместе с проектом."));
	cut_clutter_->setToolTip(loc_.tip("Generate adds a hidden mesh decal for enabled Mesh Clutters with Intersection on and inverse cutout off.",
		"При генерации добавляет невидимую декаль для включённых MeshClutter с активным Intersection без инверсии."));
	cut_bit_ = new QSpinBox;
	cut_bit_->setRange(0, 31);
	cut_bit_->setToolTip(loc_.tip("Reserve an unused Cutout Intersection bit for roads. Bit 0 is commonly used by other objects.",
		"Выберите свободный бит Cutout Intersection для дорог. Бит 0 часто используется другими объектами."));
	cut_bit_->installEventFilter(this);
	cut_margin_ = make_spin_box(-1000, 1000, 0.1, 2, loc_.tip(
		"Cutout offset on each side, in meters. Negative values leave vegetation along the road edges. "
		"At half the road width inward, cutting stops.",
		"Отступ вырезания с каждой стороны в метрах. Отрицательный отступ оставляет растительность по краям дороги. "
		"При отступе внутрь на половину ширины дороги вырезание прекращается."));
	cut_height_ = make_spin_box(0.01, 1000, 0.1, 2, loc_.tip("Vertical reach above and below the road, in meters.", "Расстояние вверх и вниз от дороги в метрах."));
	add_number_field(cut_layout_, 1, 0, shape_label(uiText("Margin", "Отступ"), ShapeDiagram::Margin), cut_margin_,
		[this, defaults]() { cut_margin_->setValue(defaults.cut_margin); }, &cut_shared_fields_);
	add_number_field(cut_layout_, 1, 1, shape_label(uiText("Height ±", "Высота ±"), ShapeDiagram::CutHeight), cut_height_,
		[this, defaults]() { cut_height_->setValue(defaults.cut_height); }, &cut_shared_fields_);
	add_number_field(cut_layout_, 2, 1, shape_label(uiText("Clutter bit", "Бит клаттера"), ShapeDiagram::ClutterBit), cut_bit_,
		[this, defaults]() { cut_bit_->setValue(defaults.cut_bit); }, &cut_clutter_fields_);
	auto *recut = new QPushButton(uiText("Recut All Roads", "Вырезать на всех дорогах"));
	recut->setToolTip(loc_.tip("Remove instances from enabled MeshClusters along all loaded, enabled roads with MeshCluster checked. "
		"Uses current curves and settings. No road meshes, decals, LMaps or MeshClutters are updated. One Undo step.",
		"Повторить вырезание во включённых MeshCluster по текущим кривым и настройкам всех загруженных включённых дорог с галочкой MeshCluster. "
		"Меши, декали, LMap и MeshClutter не меняются. Отмена одним действием."));
	auto *restore = new QPushButton(uiText("Restore All…", "Вернуть всё…"));
	restore->setToolTip(loc_.tip(
		"Restore archived trees in all loaded MeshClusters, including trees under existing roads. One Undo step. "
		"Right-click to restore only vegetation left by missing roads.",
		"Вернуть из архива деревья во всех загруженных MeshCluster, в том числе под существующими дорогами. "
		"Отмена одним действием. ПКМ — восстановить только растительность удалённых дорог."));
	auto *cut_row = new QHBoxLayout;
	cut_row->addWidget(recut);
	cut_row->addWidget(restore);
	cut_row->addWidget(cut_clusters_);
	cut_row->addWidget(cut_clutter_);
	cut_row->addStretch();
	cut_layout_->addLayout(cut_row, 0, 0, 1, 6);
	connect(recut, &QPushButton::clicked, this, [this]() {
		RoadCutout cut;
		int roads = 0;
		QApplication::setOverrideCursor(Qt::WaitCursor);
		const bool ok = cut.prepareRecut(roads) && cut.commit();
		QApplication::restoreOverrideCursor();
		const auto title = uiText("Recut All Roads", "Вырезать на всех дорогах");
		if (!ok)
		{
			QMessageBox::warning(this, title, cut.error);
			return;
		}
		QString result = roads
			? uiText("Roads checked: %1. Instances removed: %2.", "Проверено дорог: %1. Убрано экземпляров: %2.")
				.arg(roads).arg(cut.removed)
			: uiText("No loaded roads with an active MeshCluster cutout.", "Нет загруженных дорог с активным вырезанием MeshCluster.");
		if (cut.duplicates)
			result += uiText(" Duplicates: %1.", " Из них дублей: %1.").arg(cut.duplicates);
		if (!cut.warnings.isEmpty()) result += "\n" + cut.warnings.join("\n");
		QMessageBox::information(this, title, result);
	});
	const auto restore_vegetation = [this](bool all) {
		const auto title = uiText("Restore vegetation", "Восстановить растительность");
		const auto prompt = all
			? uiText("Restore trees under all roads in loaded MeshClusters, including disabled clusters? "
				"Road settings and MeshClutter stay unchanged. Generate or Recut All Roads will cut the trees again.",
				"Вернуть деревья под всеми дорогами в загруженных MeshCluster, включая отключённые кластеры? "
				"Настройки дорог и MeshClutter сохранятся. Generate или Recut All Roads снова вырежут деревья.")
			: uiText("Load all road layers first. Roads in unloaded layers will be treated as deleted. "
				"Restore vegetation for missing roads in loaded clusters and clutters?",
				"Сначала загрузите все слои с дорогами. Дороги в выгруженных слоях будут считаться удалёнными. "
				"Вернуть растительность отсутствующих дорог в загруженных кластерах и клаттерах?");
		if (QMessageBox::question(this, title, prompt, QMessageBox::Yes | QMessageBox::No, QMessageBox::No)
			!= QMessageBox::Yes) return;
		RoadCutout cut;
		QApplication::setOverrideCursor(Qt::WaitCursor);
		const bool ok = (all ? cut.prepareRestoreAll() : cut.prepare(Unigine::NodePtr())) && cut.commit();
		QApplication::restoreOverrideCursor();
		if (!ok)
		{
			QMessageBox::warning(this, title, cut.error);
			return;
		}
		QString result = uiText("Instances restored: %1.", "Возвращено экземпляров: %1.").arg(cut.restored);
		if (cut.already_visible)
			result += uiText(" Already present: %1.", " Уже были на месте: %1.").arg(cut.already_visible);
		if (!all)
			result += uiText(" Clutter masks restored: %1.", " Восстановлено масок клаттера: %1.").arg(cut.clutters);
		if (!cut.warnings.isEmpty()) result += "\n" + cut.warnings.join("\n");
		QMessageBox::information(this, title, result);
	};
	connect(restore, &QPushButton::clicked, this, [restore_vegetation]() { restore_vegetation(true); });
	restore->setContextMenuPolicy(Qt::ActionsContextMenu);
	auto *orphans = restore->addAction(uiText("Restore Orphans…", "Вернуть только для удалённых дорог…"));
	connect(orphans, &QAction::triggered, this, [restore_vegetation]() { restore_vegetation(false); });
	for (auto *box : {cut_clusters_, cut_clutter_})
		connect(box, &QCheckBox::toggled, this, [this]() { apply_settings(); });
	for (auto *box : {cut_margin_, cut_height_})
		connect(box, &QDoubleSpinBox::valueChanged, this, [this]() { apply_settings(); });
	connect(cut_bit_, &QSpinBox::valueChanged, this, [this]() { apply_settings(); });
	group_layout->addWidget(cut);
	group_layout->addWidget(build_output_group());
	return group;
}

// How the road lies on the ground: Snap To Ground with its Recompute, Snap After
// Release, the offset and what the road is laid on. A frame of its own in the Road
// group, under Closed Loop.
QWidget *RoadBuilderPage::build_ground_block()
{
	const RoadSettings defaults;
	const QString reset_tooltip = loc_.tip("Reset to default", "Сбросить на значение по умолчанию");

	QGroupBox *block = new QGroupBox(uiText("Ground", "Земля"));
	QGridLayout *layout = new QGridLayout(block);
	layout->setColumnStretch(1, 1);
	int row = 0;

	const auto add_row = [&](const QString &label_text, QWidget *field, const QString &tooltip,
		const std::function<void()> &reset, QWidget **row_widgets = nullptr) {
		QLabel *label = new QLabel(label_text);
		label->setToolTip(tooltip);
		layout->addWidget(label, row, 0);
		layout->addWidget(field, row, 1);
		QToolButton *reset_button = makeResetButton(reset_tooltip, this, reset);
		layout->addWidget(reset_button, row, 2);
		if (row_widgets)
		{
			row_widgets[0] = label;
			row_widgets[1] = field;
			row_widgets[2] = reset_button;
		}
		++row;
	};

	snap_to_ground_ = new QCheckBox(uiText("Snap To Ground", "Прижать к земле"));
	snap_to_ground_->setToolTip(loc_.tip(
		"On: every vertex of the grid is put on the surface under it (searched 5 units "
		"above the curve and 100 below), so the road lies on the ground.\n"
		"Off: the road is level across and follows the height of the curve.",
		"Вкл: каждая вершина сетки ставится на поверхность под ней (ищется на 5 юнитов "
		"выше кривой и на 100 ниже) - дорога ложится на землю.\n"
		"Выкл: дорога ровная поперёк и идёт по высоте кривой."));
	QHBoxLayout *snap_row = new QHBoxLayout;
	snap_row->setSpacing(6);
	snap_row->addWidget(snap_to_ground_);
	// The heights of the ground are measured once and kept while the road is edited:
	// this measures them all anew.
	refresh_ground_ = new QPushButton(uiText("Recompute", "Пересчитать"));
	refresh_ground_->setIcon(QIcon(QString::fromUtf8(":/images/tools/icon_drop_to_ground.png")));
	refresh_ground_->setIconSize(BUTTON_ICON_SIZE);
	refresh_ground_->setFocusPolicy(Qt::NoFocus);
	refresh_ground_->setToolTip(loc_.tip(
		"Measure the ground under the whole road anew.\n"
		"The heights of the ground are measured once and remembered: when a point is "
		"moved, only the part of the road around it is measured, the rest is taken from "
		"what is remembered - that is what keeps the editing fast. If the ground itself "
		"has changed (the terrain was sculpted, objects were moved), press this.\n"
		"Generate always measures the whole road anew.",
		"Заново измерить землю под всей дорогой.\n"
		"Высоты земли измеряются один раз и запоминаются: при сдвиге точки измеряется "
		"только участок дороги вокруг неё, остальное берётся из памяти - поэтому "
		"редактирование быстрое. Если изменилась сама земля (подправили террейн, сдвинули "
		"объекты), нажмите эту кнопку.\n"
		"[[Generate|«Сгенерировать»]] всегда измеряет всю дорогу заново."));
	// A setting of the page, not of a road: how the editing feels. In the same row.
	snap_after_release_ = new QCheckBox(uiText("Snap After Release", "Прижимать после отпускания"));
	snap_after_release_->setToolTip(loc_.tip(
		"On: while a point is dragged (or anything is changed with the mouse button held), "
		"the road is drawn at the height of the curve and is put on the ground when the "
		"button is let go. The fastest way to edit a long road over a heavy scene.\n"
		"Off: the road lies on the ground all the time.",
		"Вкл: пока точку тащат (или что-то меняют с зажатой кнопкой мыши), дорога рисуется "
		"на высоте кривой и ложится на землю, когда кнопку отпускают. Самый быстрый способ "
		"править длинную дорогу в тяжёлой сцене.\n"
		"Выкл: дорога всё время лежит на земле."));
	snap_row->addSpacing(12);
	snap_row->addWidget(snap_after_release_);
	// At the right end of the row, next to the reset button.
	snap_row->addStretch(1);
	snap_row->addWidget(refresh_ground_);
	layout->addLayout(snap_row, row, 0, 1, 2);
	// Snap To Ground only: Snap After Release is how the user likes to edit, not a setting
	// of the road.
	QToolButton *snap_reset = makeResetButton(reset_tooltip, this, [this, defaults]() {
		snap_to_ground_->setChecked(defaults.snap_to_ground);
	});
	layout->addWidget(snap_reset, row, 2);
	grid_only_widgets_ << snap_to_ground_ << snap_after_release_ << refresh_ground_ << snap_reset;
	++row;
	connect(refresh_ground_, &QPushButton::clicked, this, [this]() {
		message_.clear();
		builder_->refreshGround();
	});
	connect(snap_after_release_, &QCheckBox::toggled, this, [this](bool checked) { builder_->setSnapAfterRelease(checked); });


	// The same filter as "Place on" of the Object Placer, but what it leaves out is
	// looked through: the road goes onto the terrain under the rocks, not over them.
	SurfaceFilterButton::Texts filter_texts;
	filter_texts.tooltip = loc_.tip(
		"What the road and its points are laid on. The unchecked kinds of objects are "
		"looked through: e.g. with only Terrain checked the road lies on the terrain and "
		"goes under the rocks and the buildings standing on it, and a click on a rock "
		"puts a point onto the terrain under it.\n"
		"Clutters and clusters (grass, trees) make laying the road on the ground very slow.",
		"На что ложится дорога и ставятся её точки. Неотмеченные типы объектов "
		"пропускаются насквозь: например, если отмечен только Terrain, дорога ложится на "
		"террейн и проходит под камнями и домами, стоящими на нём, а клик по камню ставит "
		"точку на террейн под ним.\n"
		"Клаттеры и кластеры (трава, деревья) сильно замедляют прилипание к земле.");
	filter_texts.only_immovable = uiText("Only On Immovable Nodes", "Только на ноды с флагом Immovable");
	filter_texts.only_immovable_tooltip = loc_.tip(
		"Lay the road only on nodes that have the Immovable flag enabled.",
		"Класть дорогу только на ноды с включённым флагом Immovable.");
	filter_texts.only_intersection = uiText("Only On Surfaces With Intersection", "Только на поверхности с Intersection");
	filter_texts.only_intersection_tooltip = loc_.tip(
		"Lay the road only on surfaces that have the Intersection flag and any bit of the "
		"Intersection Mask enabled.",
		"Класть дорогу только на поверхности с включённым флагом Intersection и хотя бы "
		"одним битом Intersection Mask.");
	filter_texts.reset_tooltip = reset_tooltip;
	ground_filter_ = new SurfaceFilterButton(filter_texts, block);
	QLabel *filter_label = new QLabel(uiText("Lay On", "Класть на"));
	filter_label->setToolTip(filter_texts.tooltip);
	layout->addWidget(filter_label, row, 0);
	layout->addWidget(ground_filter_, row, 1, 1, 2);
	++row;
	ground_filter_->on_changed = [this]() { apply_settings(); };

	connect(snap_to_ground_, &QCheckBox::toggled, this, [this](bool) { apply_settings(); });

	return block;
}

QWidget *RoadBuilderPage::build_texture_group()
{
	const RoadSettings defaults;
	const QString reset_tooltip = loc_.tip("Reset to default", "Сбросить на значение по умолчанию");

	// Match the two halves of Shape. The rotation dial spans the right half.
	auto *group = new QWidget;
	auto *section = new QVBoxLayout(group);
	section->setContentsMargins(0, 0, 0, 0);
	auto *body = new QWidget;
	texture_header_ = makeFramedSectionHeader(uiText("UV Mapping", "UV-развёртка"), body);
	section->setSpacing(0);
	section->addWidget(texture_header_);
	section->addWidget(body);
	auto *layout = new QGridLayout(body);
	layout->setContentsMargins(0, 0, 0, 0);
	texture_layout_ = layout;
	layout->setColumnStretch(1, 1);
	layout->setColumnStretch(4, 1);

	const QString length_tooltip = loc_.tip(
		"The length of the road one repeat of the texture takes, in units: the texture is "
		"not stretched however long the road is. Around a closed road it is adjusted a "
		"little, so that the texture meets itself where the road closes.",
		"Какую длину дороги занимает один повтор текстуры, в юнитах: текстура не "
		"растягивается, какой бы длинной ни была дорога. У замкнутой дороги длина чуть "
		"подгоняется, чтобы текстура сошлась в месте замыкания.");
	QWidget *length_label = shape_label(uiText("Texture Length", "Длина текстуры"), ShapeDiagram::TextureLength);
	length_label->setToolTip(length_tooltip);
	layout->addWidget(length_label, 0, 0);
	uv_length_ = make_spin_box(0.001, 100000.0, 0.1, 3, length_tooltip);
	layout->addWidget(uv_length_, 0, 1);
	layout->addWidget(makeResetButton(reset_tooltip, this, [this, defaults]() { uv_length_->setValue(defaults.uv_length); }), 0, 2);

	const QString width_tooltip = loc_.tip(
		"How many times the texture repeats across the road, from its left edge to the "
		"right one.",
		"Сколько раз текстура повторяется поперёк дороги, от левого края до правого.");
	QWidget *width_label = shape_label(uiText("Repeats Across", "Повторов поперёк"), ShapeDiagram::Repeats);
	width_label->setToolTip(width_tooltip);
	layout->addWidget(width_label, 1, 0);
	uv_width_ = make_spin_box(-1000.0, 1000.0, 0.1, 3, width_tooltip);
	layout->addWidget(uv_width_, 1, 1);
	layout->addWidget(makeResetButton(reset_tooltip, this, [this, defaults]() { uv_width_->setValue(defaults.uv_width); }), 1, 2);

	// A dial like the rotation ones of the Object Placer, with the angle under it.
	const QString rotation_tooltip = loc_.tip(
		"How the texture is turned on the road, in degrees. 0 - the road goes along V "
		"(up the texture); 90 - for a texture drawn with its road going across it, "
		"along U. Turn the dial - it sticks to 0, 45, 90, 135 and 180 degrees (the long "
		"marks) - or click it and use the arrow keys (1 degree) and Page Up / Page Down "
		"(15 degrees).",
		"Поворот текстуры на дороге, в градусах. 0 - дорога идёт вдоль V (вверх по "
		"текстуре); 90 - для текстуры, где дорога нарисована поперёк, вдоль U. Крутите "
		"диск - он залипает на 0, 45, 90, 135 и 180 градусах (длинные риски), - или "
		"кликните по нему и жмите стрелки (1 градус) и Page Up / Page Down (15 градусов).");
	auto *rotation_layout = makeUvRotation(uv_rotation_, this, int(defaults.uv_rotation), rotation_tooltip, reset_tooltip);
	rotation_layout->setContentsMargins(8, 0, 0, 0);
	rotation_layout->addStretch(1);
	layout->addLayout(rotation_layout, 0, 3, 2, 3);

	for (QDoubleSpinBox *box : {uv_length_, uv_width_})
		connect(box, &QDoubleSpinBox::valueChanged, this, [this](double) { apply_settings(); });
	connect(uv_rotation_, &QDial::valueChanged, this, [this]() { apply_settings(); });

	return group;
}

QWidget *RoadBuilderPage::build_color_group()
{
	const RoadSettings defaults;
	const QString reset_tooltip = loc_.tip("Reset to default", "Сбросить на значение по умолчанию");

	auto *group = new QWidget;
	auto *section = new QVBoxLayout(group);
	section->setContentsMargins(0, 0, 0, 0);
	auto *body = new QWidget;
	mask_header_ = makeFramedSectionHeader(uiText("Mask", "Маска"), body);
	section->setSpacing(0);
	section->addWidget(mask_header_);
	section->addWidget(body);
	auto *group_layout = new QVBoxLayout(body);
	group_layout->setContentsMargins(0, 0, 0, 0);

	vertex_colors_ = new QCheckBox;
	vertex_colors_->setToolTip(loc_.tip(
		"Write RGB masks to the road vertices. Surface Profile uses R for fade and G and B for blending even when this is off.",
		"Записать маски RGB в цвет вершин дороги. Профиль использует R для затухания, G и B для смешивания даже при выключенной записи."));
	group_layout->addWidget(vertex_colors_);

	// A row per channel: its letter in the color of its axis, as in the Object Placer,
	// then up to three fields (label, field, reset button), the fields sharing the
	// width there is.
	color_rows_ = new QWidget;
	QGridLayout *layout = new QGridLayout(color_rows_);
	layout->setContentsMargins(0, 0, 0, 0);
	for (int slot = 0; slot < 3; ++slot)
		layout->setColumnStretch(2 + slot * 3, 1);
	group_layout->addWidget(color_rows_);

	const auto add_channel = [&](int axis, const QString &letter) {
		QLabel *label = new QLabel(letter);
		label->setStyleSheet(QString::fromUtf8("QLabel { color: %1; font-weight: bold; }").arg(axisColor(axis)));
		layout->addWidget(label, axis, 0);
		return axis;
	};
	// A wider field can span more than one slot.
	const auto add_field = [&](int row, int slot, const QString &label_text, QDoubleSpinBox *field,
		const std::function<void()> &reset, int taken = 1) {
		QLabel *label = new QLabel(label_text);
		label->setToolTip(field->toolTip());
		if (slot > 0)
			label->setContentsMargins(8, 0, 0, 0);
		layout->addWidget(label, row, 1 + slot * 3);
		layout->addWidget(field, row, 2 + slot * 3, 1, taken * 3 - 2);
		layout->addWidget(makeResetButton(reset_tooltip, this, reset), row, (slot + taken) * 3);
	};

	const int red_row = add_channel(0, QString::fromUtf8("R"));
	color_edge_ = make_spin_box(0.0, 1000.0, 0.1, 2, loc_.tip(
		"Width of the R fade at both edges, in units. Fades the entire surface profile. Set to 0 to disable.",
		"Ширина затухания R у обоих краёв дороги в юнитах. Влияет на весь поперечный профиль. 0 — без затухания."));
	add_field(red_row, 0, uiText("Edge", "Край"), color_edge_, [this, defaults]() { color_edge_->setValue(defaults.color_edge); });
	color_start_fade_ = make_spin_box(0.0, 100000.0, 0.5, 2, loc_.tip(
		"Length of the R and surface profile fade-in, in units. 0 disables it. Ignored on closed roads.",
		"Длина плавного нарастания R и высоты профиля в начале дороги в юнитах. 0 — без перехода. Только для открытых дорог."));
	add_field(red_row, 1, uiText("Start", "Начало"), color_start_fade_,
		[this, defaults]() { color_start_fade_->setValue(defaults.color_start_fade); });
	color_end_fade_ = make_spin_box(0.0, 100000.0, 0.5, 2, loc_.tip(
		"Length of the R and surface profile fade-out, in units. 0 disables it. Ignored on closed roads.",
		"Длина затухания R и высоты профиля в конце дороги в юнитах. 0 — без перехода. Только для открытых дорог."));
	add_field(red_row, 2, uiText("End", "Конец"), color_end_fade_, [this, defaults]() { color_end_fade_->setValue(defaults.color_end_fade); });

	const int green_row = add_channel(1, QString::fromUtf8("G"));
	const QString green_tooltip = loc_.tip(
		"A smooth gradient between the points of the curve.\n"
		"Point To Point - 1 at the first point, 0 at the next one, 1 at the one after it...\n"
		"To Middle - 1 at every point, 0 halfway between two points.",
		"Плавный градиент между точками кривой.\n"
		"[[Point To Point|От точки к точке]] - 1 в первой точке, 0 в следующей, 1 в третьей...\n"
		"[[To Middle|К середине]] - 1 в каждой точке, 0 посередине между точками.");
	QLabel *green_label = new QLabel(uiText("Gradient", "Градиент"));
	green_label->setToolTip(green_tooltip);
	layout->addWidget(green_label, green_row, 1);
	QHBoxLayout *green_buttons = new QHBoxLayout;
	color_green_ = new QButtonGroup(this);
	const QString green_names[] = {uiText("Point To Point", "От точки к точке"), uiText("To Middle", "К середине")};
	for (int id = ROAD_GREEN_POINT_TO_POINT; id <= ROAD_GREEN_TO_MIDDLE; ++id)
	{
		QToolButton *button = new QToolButton;
		button->setText(green_names[id]);
		button->setCheckable(true);
		button->setFocusPolicy(Qt::NoFocus);
		button->setToolTip(green_tooltip);
		// As low as the number fields.
		button->setStyleSheet(QString::fromUtf8("QToolButton { padding: 1px 8px; }"));
		button->setFixedHeight(20);
		color_green_->addButton(button, id);
		green_buttons->addWidget(button);
	}
	green_buttons->addStretch(1);
	layout->addLayout(green_buttons, green_row, 2, 1, 8);

	const int blue_row = add_channel(2, QString::fromUtf8("B"));
	color_noise_size_ = make_spin_box(0.0, 10000.0, 0.5, 2, loc_.tip(
		"A random value at every vertex. Size - how big the spots of the noise are, in units: "
		"vertices closer than that get close values. 0 - every vertex its own.",
		"Случайное значение в каждой вершине. Размер - насколько крупные пятна шума, в юнитах: "
		"вершины ближе этого получают близкие значения. 0 - у каждой вершины своё."));
	add_field(blue_row, 0, uiText("Noise Size", "Размер шума"), color_noise_size_,
		[this, defaults]() { color_noise_size_->setValue(defaults.color_noise_size); }, 2);
	color_noise_clip_ = make_spin_box(0.0, 100.0, 1.0, 0, loc_.tip(
		"B values up to this threshold become black. The rest stretch to white. 0% keeps the original noise, 100% makes B black.",
		"Значения B до порога становятся чёрными. Остальные растягиваются до белого. При 0% шум исходный, при 100% весь B чёрный."));
	add_field(blue_row, 2, uiText("Noise Clip, %", "Порог шума, %"), color_noise_clip_,
		[this, defaults]() { color_noise_clip_->setValue(defaults.color_noise_clip); });

	connect(vertex_colors_, &QCheckBox::toggled, this, [this]() { apply_settings(); });
	for (QDoubleSpinBox *box : {color_edge_, color_start_fade_, color_end_fade_, color_noise_size_, color_noise_clip_})
		connect(box, &QDoubleSpinBox::valueChanged, this, [this](double) { apply_settings(); });
	connect(color_green_, &QButtonGroup::idClicked, this, [this](int) { apply_settings(); });
	color_rows_->setVisible(false);
	return group;
}

QWidget *RoadBuilderPage::build_bend_block()
{
	const RoadSettings defaults;
	const QString reset_tooltip = loc_.tip("Reset to default", "Сбросить на значение по умолчанию");

	QWidget *block = new QWidget;
	QVBoxLayout *block_layout = new QVBoxLayout(block);
	block_layout->setContentsMargins(0, 0, 0, 0);

	// The axes, as in the Path Placer.
	QGridLayout *axes = new QGridLayout;
	axes->setColumnStretch(1, 1);
	const QString forward_tooltip = loc_.tip(
		"Which axis of the meshes goes along the curve.",
		"Какая ось мешей идёт вдоль кривой.");
	const QString up_tooltip = loc_.tip(
		"Which axis of the meshes looks up. It can not be the same axis as the forward one: "
		"picking it switches the other.",
		"Какая ось мешей смотрит вверх. Не может совпадать с [[Forward axis|«Осью вперёд»]]: при "
		"таком выборе вторая ось переключится сама.");
	const auto add_axis_row = [&](int row, const QString &text, const QString &tooltip, QButtonGroup *&group,
		const std::function<void()> &reset) {
		QLabel *label = new QLabel(text);
		label->setToolTip(tooltip);
		axes->addWidget(label, row, 0);
		QHBoxLayout *buttons = new QHBoxLayout;
		buttons->setSpacing(3);
		group = makeAxisButtons(buttons, this, tooltip);
		buttons->addStretch(1);
		axes->addLayout(buttons, row, 1);
		axes->addWidget(makeResetButton(reset_tooltip, this, reset), row, 2);
	};
	add_axis_row(0, uiText("Forward axis", "Ось вперёд"), forward_tooltip, bend_forward_, [this, defaults]() {
		RoadSettings settings = builder_->getSettings();
		settings.bend_forward = defaults.bend_forward;
		if (int(settings.bend_up) / 2 == int(settings.bend_forward) / 2)
			settings.bend_up = defaults.bend_up;
		builder_->setSettings(settings);
	});
	add_axis_row(1, uiText("Up axis", "Ось вверх"), up_tooltip, bend_up_, [this, defaults]() {
		RoadSettings settings = builder_->getSettings();
		settings.bend_up = defaults.bend_up;
		if (int(settings.bend_up) / 2 == int(settings.bend_forward) / 2)
			settings.bend_forward = defaults.bend_forward;
		builder_->setSettings(settings);
	});
	block_layout->addLayout(axes);

	connect(bend_forward_, &QButtonGroup::idClicked, this, [this](int) { apply_bend_axes(true); });
	connect(bend_up_, &QButtonGroup::idClicked, this, [this](int) { apply_bend_axes(false); });

	// The list of the meshes, as the fill pattern of the Path Placer.
	QLabel *title = new QLabel(uiText("Meshes", "Меши"));
	block_layout->addWidget(title);
	bend_empty_label_ = new QLabel(uiText(
		"No meshes. Select meshes, nodes or models in the Asset Browser and press Add Selected Assets.",
		"Мешей нет. Выделите меши, ноды или модели в Asset Browser и нажмите «Добавить выбранные ассеты»."));
	bend_empty_label_->setWordWrap(true);
	bend_empty_label_->setEnabled(false);
	block_layout->addWidget(bend_empty_label_);
	QWidget *list_widget = new QWidget;
	bend_list_ = new QGridLayout(list_widget);
	bend_list_->setContentsMargins(0, 0, 0, 0);
	bend_list_->setHorizontalSpacing(3);
	bend_list_->setVerticalSpacing(2);
	bend_list_->setColumnStretch(1, 1);
	block_layout->addWidget(list_widget);

	QHBoxLayout *buttons = new QHBoxLayout;
	QPushButton *add_button = new QPushButton(uiText("Add Selected Assets", "Добавить выбранные ассеты"));
	add_button->setIcon(QIcon(QString::fromUtf8(":/images/mods/icon_object_mode.png")));
	add_button->setIconSize(BUTTON_ICON_SIZE);
	add_button->setMinimumHeight(BUTTON_HEIGHT);
	add_button->setToolTip(loc_.tip(
		"Add the assets selected in the Asset Browser to the end of the list: .mesh, .node or "
		"imported models (.fbx ...). All the objects of an asset are bent together, with their "
		"materials. The LODs stay LODs: every one is bent and keeps the visible and fade "
		"distances of the asset; LODs told only by their names (_lod1, _lod_1...) with no "
		"distances set up would all show at once, so only the first of them is taken. A new "
		"mesh is a part of the pattern; pick "
		"Start or End in its row to put it once at an end of the curve.",
		"Добавить ассеты, выделенные в Asset Browser, в конец списка: .mesh, .node или "
		"импортированные модели (.fbx ...). Все объекты ассета изгибаются вместе, со своими "
		"материалами. LOD-ы остаются LOD-ами: каждый изгибается и сохраняет дистанции "
		"видимости и затухания ассета; LOD-ы, заданные только именами (_lod1, _lod_1...) без "
		"настроенных дистанций, были бы видны все сразу, поэтому берётся только первый. Новый "
		"меш - часть паттерна; выберите в его "
		"строке «Начало» или «Конец», чтобы он ставился один раз на конце кривой."));
	buttons->addWidget(add_button, 1);
	bend_clear_button_ = new QPushButton(uiText("Clear", "Очистить"));
	bend_clear_button_->setIcon(QIcon(QString::fromUtf8(":/images/icon_delete_trash.png")));
	bend_clear_button_->setIconSize(BUTTON_ICON_SIZE);
	bend_clear_button_->setMinimumHeight(BUTTON_HEIGHT);
	bend_clear_button_->setToolTip(loc_.tip("Remove all the meshes from the list.", "Убрать все меши из списка."));
	buttons->addWidget(bend_clear_button_);
	block_layout->addLayout(buttons);
	connect(add_button, &QPushButton::clicked, this, [this]() {
		message_.clear();
		builder_->addSelectedBendParts();
	});
	connect(bend_clear_button_, &QPushButton::clicked, this, [this]() {
		message_.clear();
		builder_->clearBendParts();
	});
	return block;
}

void RoadBuilderPage::refresh_bend_list()
{
	const QVector<RoadBendPart> &parts = builder_->getSettings().bend_parts;
	bend_empty_label_->setVisible(parts.isEmpty());
	bend_clear_button_->setEnabled(!parts.isEmpty());

	// The rows are made anew only when the list of assets changes or another road becomes
	// the current one, so that typing a value does not lose the focus.
	QString signature = QString::number(builder_->getRoadId()) + QLatin1Char(':');
	for (const RoadBendPart &part : parts)
		signature += part.source + QLatin1Char('|') + QString::number(int(part.role)) + QLatin1Char('|');
	if (signature != bend_signature_)
	{
		bend_signature_ = signature;
		bend_part_rows_.clear();
		while (QLayoutItem *item = bend_list_->takeAt(0))
		{
			if (QWidget *widget = item->widget())
				widget->deleteLater();
			delete item;
		}

		const QString role_tooltip = loc_.tip(
			"What the mesh is.\n"
			"Pattern - repeated along the curve; several pattern meshes go one after another, "
			"in the order of the list.\n"
			"Start / End - put once at the start / at the end of the curve (a closed curve has "
			"no ends).",
			"Что это за меш.\n"
			"[[Pattern|Паттерн]] - повторяется вдоль кривой; несколько мешей паттерна идут друг "
			"за другом, в порядке списка.\n"
			"[[Start|Начало]] / [[End|Конец]] - ставится один раз в начале / в конце кривой (у "
			"замкнутой кривой концов нет).");
		const QString count_tooltip = loc_.tip(
			"How many times in a row this mesh is put before the next one of the pattern. The "
			"start and the end are put once.",
			"Сколько раз подряд ставится этот меш, прежде чем пойдёт следующий из паттерна. "
			"Начало и конец ставятся один раз.");
		const QString scale_tooltip = loc_.tip(
			"The scale of the mesh along its own X, Y and Z: the size of the bent mesh. The "
			"length follows it while it is measured.",
			"Масштаб меша по его собственным осям X, Y и Z - размер изогнутого меша. Длина "
			"следует за ним, пока измеряется сама.");
		const QString length_tooltip = loc_.tip(
			"The length of the curve from the start of this mesh to the start of the next one, "
			"in units, as in the Path Placer: it does not stretch the mesh. More than the mesh - "
			"a gap after it, less - the next one overlaps it; 0 - the next one starts at the "
			"same place.\n"
			"It is measured from the mesh along the forward axis (with its scale); the button "
			"next to it measures it again. To fill the curve exactly, all the meshes are then "
			"stretched or squeezed a little.",
			"Длина кривой от начала этого меша до начала следующего, в юнитах, как в «По "
			"кривой»: меш она не растягивает. Больше меша - после него промежуток, меньше - "
			"следующий заходит на него; 0 - следующий начинается там же.\n"
			"Измеряется по мешу вдоль оси вперёд (с масштабом); кнопка рядом измеряет заново. "
			"Чтобы ровно заполнить кривую, все меши потом чуть растягиваются или сжимаются.");

		// The captions of the columns.
		if (!parts.isEmpty())
		{
			const char *const axis_names[3] = {"X", "Y", "Z"};
			for (int axis = 0; axis < 3; ++axis)
			{
				QLabel *caption = new QLabel(QString::fromUtf8(axis_names[axis]));
				caption->setAlignment(Qt::AlignCenter);
				caption->setStyleSheet(QString::fromUtf8("QLabel { color: %1; font-weight: bold; }").arg(axisColor(axis)));
				caption->setToolTip(scale_tooltip);
				bend_list_->addWidget(caption, 0, 6 + axis);
			}
			QLabel *length_caption = new QLabel(uiText("Length", "Длина"));
			length_caption->setAlignment(Qt::AlignCenter);
			length_caption->setToolTip(length_tooltip);
			// Over the field only, not over its reset button.
			bend_list_->addWidget(length_caption, 0, 9);
		}

		QVector<QWidget *> narrow_fields;
		for (int i = 0; i < parts.size(); ++i)
		{
			const int r = i + 1;
			BendPartRow row;

			QLabel *number = new QLabel(QString::fromUtf8("%1.").arg(i + 1));
			number->setEnabled(false);
			bend_list_->addWidget(number, r, 0);

			// The asset field of the editor: another mesh is picked in the dialog or dropped
			// onto it.
			AssetField::Options name_options;
			name_options.tooltip = parts[i].source_name;
			name_options.dialog_title = uiText("Mesh to bend", "Меш для изгиба");
			name_options.icon = QString::fromUtf8(":/images/mods/icon_object_mode.png");
			name_options.show_tooltip = loc_.tip("Show this asset in the Asset Browser.", "Показать этот ассет в Asset Browser.");
			AssetField *name = new AssetField(name_options);
			name->setValue(parts[i].source_name, true);
			name->setIcon(kindIcon(PlaceableAsset::Kind(parts[i].source_kind)));
			name->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
			bend_list_->addWidget(name, r, 1, 1, 2);
			// Later: the row goes away with the list.
			name->on_picked = [this, i](const Unigine::Vector<Unigine::UGUID> &guids) {
				QTimer::singleShot(0, this, [this, i, guids]() {
					builder_->replaceBendPart(i, guids);
					refresh();
				});
			};
			name->on_show = [this, i]() {
				message_ = builder_->showBendPart(i) ? QString()
					: uiText("The asset is not found in the project.", "Ассет не найден в проекте.");
				refresh();
			};

			row.role = new ArtistStyle::Picker;
			row.role->addItem(uiText("Pattern", "Паттерн"), int(ROAD_BEND_PATTERN));
			row.role->addItem(uiText("Start", "Начало"), int(ROAD_BEND_START));
			row.role->addItem(uiText("End", "Конец"), int(ROAD_BEND_END));
			row.role->setToolTip(role_tooltip);
			row.role->setFocusPolicy(Qt::StrongFocus);
			row.role->installEventFilter(this);
			bend_list_->addWidget(row.role, r, 3);

			// The sign stands next to the field, as in the Path Placer.
			QLabel *times = new QLabel(QString::fromUtf8("×"));
			times->setEnabled(false);
			times->setToolTip(count_tooltip);
			bend_list_->addWidget(times, r, 4);
			row.count = new QSpinBox;
			row.count->setRange(1, 999);
			row.count->setToolTip(count_tooltip);
			row.count->setFocusPolicy(Qt::StrongFocus);
			row.count->installEventFilter(this);
			enableSpinBoxDrag(row.count);
			keepFieldWidth(row.count, 44);
			narrow_fields.append(row.count);
			// The start and the end are put once.
			row.count->setEnabled(parts[i].role == ROAD_BEND_PATTERN);
			bend_list_->addWidget(row.count, r, 5);
			connect(row.count, &QSpinBox::valueChanged, this, [this, i](int value) {
				if (updating_)
					return;
				RoadSettings settings = builder_->getSettings();
				if (i >= settings.bend_parts.size())
					return;
				settings.bend_parts[i].count = value;
				builder_->setSettings(settings);
			});
			connect(row.role, &QComboBox::currentIndexChanged, this, [this, i](int index) {
				if (updating_)
					return;
				RoadSettings settings = builder_->getSettings();
				if (i >= settings.bend_parts.size())
					return;
				const RoadBendRole role = RoadBendRole(bend_part_rows_[i].role->itemData(index).toInt());
				// One start and one end: the mesh that had the role becomes a part of the
				// pattern. The start goes to the top of the list, the end to the bottom.
				if (role != ROAD_BEND_PATTERN)
				{
					for (RoadBendPart &part : settings.bend_parts)
					{
						if (part.role == role)
							part.role = ROAD_BEND_PATTERN;
					}
				}
				settings.bend_parts[i].role = role;
				builder_->setSettings(settings);
			});

			for (int axis = 0; axis < 3; ++axis)
			{
				QDoubleSpinBox *box = make_spin_box(0.001, 1000.0, 0.05, 3, scale_tooltip);
				keepFieldWidth(box, 46);
				narrow_fields.append(box);
				row.scale[axis] = box;
				bend_list_->addWidget(box, r, 6 + axis);
				connect(box, &QDoubleSpinBox::valueChanged, this, [this, i, axis](double value) {
					if (updating_)
						return;
					RoadSettings settings = builder_->getSettings();
					if (i >= settings.bend_parts.size())
						return;
					settings.bend_parts[i].scale[axis] = float(value);
					builder_->setSettings(settings);
				});
			}

			row.length = make_spin_box(0.0, 100000.0, 0.1, 3, length_tooltip);
			keepFieldWidth(row.length, 58);
			narrow_fields.append(row.length);
			bend_list_->addWidget(row.length, r, 9);
			connect(row.length, &QDoubleSpinBox::valueChanged, this, [this, i](double value) {
				if (updating_)
					return;
				RoadSettings settings = builder_->getSettings();
				if (i >= settings.bend_parts.size())
					return;
				settings.bend_parts[i].length = float(value);
				settings.bend_parts[i].auto_length = false;
				builder_->setSettings(settings);
			});
			row.length_reset = makeResetButton(loc_.tip("Measure the length from the mesh again.", "Заново измерить длину по мешу."),
				this, [this, i]() {
					RoadSettings settings = builder_->getSettings();
					if (i >= settings.bend_parts.size())
						return;
					settings.bend_parts[i].auto_length = true;
					builder_->setSettings(settings);
				});
			bend_list_->addWidget(row.length_reset, r, 10);

			QToolButton *up = new QToolButton;
			up->setArrowType(Qt::UpArrow);
			up->setFixedSize(16, 20);
			up->setAutoRaise(true);
			up->setFocusPolicy(Qt::NoFocus);
			// Only within the pattern: the start stays first, the end last.
			up->setEnabled(i > 0 && parts[i].role == ROAD_BEND_PATTERN && parts[i - 1].role == ROAD_BEND_PATTERN);
			up->setToolTip(loc_.tip("Move this mesh up the list.", "Поднять этот меш выше в списке."));
			bend_list_->addWidget(up, r, 11);
			connect(up, &QToolButton::clicked, this, [this, i]() {
				bend_signature_.clear();
				builder_->moveBendPart(i, -1);
			});

			QToolButton *down = new QToolButton;
			down->setArrowType(Qt::DownArrow);
			down->setFixedSize(16, 20);
			down->setAutoRaise(true);
			down->setFocusPolicy(Qt::NoFocus);
			down->setEnabled(i + 1 < parts.size() && parts[i].role == ROAD_BEND_PATTERN && parts[i + 1].role == ROAD_BEND_PATTERN);
			down->setToolTip(loc_.tip("Move this mesh down the list.", "Опустить этот меш ниже в списке."));
			bend_list_->addWidget(down, r, 12);
			connect(down, &QToolButton::clicked, this, [this, i]() {
				bend_signature_.clear();
				builder_->moveBendPart(i, 1);
			});

			QToolButton *remove = new QToolButton;
			remove->setText(QString::fromUtf8("✕"));
			remove->setFixedSize(18, 20);
			remove->setAutoRaise(true);
			remove->setFocusPolicy(Qt::NoFocus);
			remove->setToolTip(loc_.tip("Remove this mesh from the list.", "Убрать этот меш из списка."));
			bend_list_->addWidget(remove, r, 13);
			connect(remove, &QToolButton::clicked, this, [this, i]() { builder_->removeBendPart(i); });

			bend_part_rows_.append(row);
		}
		for (QWidget *field : narrow_fields)
		{
			field->ensurePolished();
			keepFieldWidth(field);
		}
	}

	// The values of the rows.
	const bool was_updating = updating_;
	updating_ = true;
	for (int i = 0; i < parts.size() && i < bend_part_rows_.size(); ++i)
	{
		BendPartRow &row = bend_part_rows_[i];
		row.role->setCurrentIndex(row.role->findData(int(parts[i].role)));
		if (!row.count->hasFocus())
			row.count->setValue(parts[i].count);
		for (int axis = 0; axis < 3; ++axis)
		{
			if (!row.scale[axis]->hasFocus())
				row.scale[axis]->setValue(double(parts[i].scale[axis]));
		}
		if (!row.length->hasFocus())
			row.length->setValue(builder_->getBendPartLength(i));
		row.length_reset->setEnabled(!parts[i].auto_length);
	}
	updating_ = was_updating;
}

void RoadBuilderPage::arrange_shape(bool bent)
{
	if (shape_bent_ == int(bent))
		return;
	shape_bent_ = int(bent);
	distance_header_->setText(bent ? uiText("Distance", "Дистанция")
		: uiText("Distance and Projection", "Дистанция и проекция"));

	// A field with its label and reset button, into the main grid or into the one under
	// "More".
	int label_width[2] = {};
	int field_width[2] = {};
	const auto place = [&](QWidget *field, QGridLayout *layout, int row, int side) {
		const QVector<QWidget *> widgets = shape_fields_.value(field);
		if (widgets.size() != 3)
			return;
		for (QWidget *widget : widgets)
		{
			shape_layout_->removeWidget(widget);
			shape_more_layout_->removeWidget(widget);
		}
		widgets[0]->setContentsMargins(side == 1 ? 8 : 0, 0, 0, 0);
		if (field != bend_mesh_angle_ || bent)
		{
			label_width[side] = qMax(label_width[side], widgets[0]->sizeHint().width());
			field_width[side] = qMax(field_width[side], field->minimumSizeHint().width());
		}
		layout->addWidget(widgets[0], row, side * 3);
		layout->addWidget(widgets[1], row, side * 3 + 1);
		layout->addWidget(widgets[2], row, side * 3 + 2);
	};
	shape_layout_->removeWidget(bend_merge_);
	if (bent)
	{
		// What a bent mesh has of its own on top, the rest under "More".
		place(side_offset_, shape_layout_, 0, 0);
		place(bend_mesh_angle_, shape_layout_, 0, 1);
		shape_layout_->addWidget(bend_merge_, 1, 0, 1, 6);
		place(piece_length_, shape_more_layout_, 0, 0);
		place(road_roll_, shape_more_layout_, 0, 1);
	} else
	{
		place(width_, shape_layout_, 0, 0);
		place(side_offset_, shape_layout_, 0, 1);
		place(step_, shape_more_layout_, 0, 0);
		place(columns_, shape_more_layout_, 0, 1);
		place(max_angle_, shape_more_layout_, 1, 0);
		place(inner_round_, shape_more_layout_, 1, 1);
		place(piece_length_, shape_more_layout_, 2, 0);
		place(road_roll_, shape_more_layout_, 2, 1);
		// Hidden for a grid.
		place(bend_mesh_angle_, shape_layout_, 2, 1);
		shape_layout_->addWidget(bend_merge_, 3, 0, 1, 6);
	}

	// Include the nested frames in the shared label widths. Only single
	// cells count here, not the dial, checkboxes or full-width asset rows.
	const auto inset = [this](QGridLayout *grid) {
		auto margins = grid->parentWidget()->contentsMargins() + grid->contentsMargins();
		if (grid == texture_layout_ || grid == distance_layout_ || grid == terrain_fields_.layout)
			margins += result_layout_->parentWidget()->contentsMargins() + result_layout_->contentsMargins();
		return margins;
	};
	const int reset_width = texture_layout_->itemAtPosition(0, 2)->widget()->width();
	for (QGridLayout *grid : {texture_layout_, cut_layout_, terrain_fields_.layout, point_terrain_fields_.layout, distance_layout_, result_layout_})
	{
		if (bent && grid == texture_layout_) continue;
		const int left = inset(grid).left();
		for (int i = 0; i < grid->count(); ++i)
		{
			int row, column, rows, columns;
			grid->getItemPosition(i, &row, &column, &rows, &columns);
			auto *widget = grid->itemAt(i)->widget();
			if (!widget || columns != 1) continue;
			if (column % 3 == 2)
			{
				// The frame still occupies a pixel at the right edge.
				if (column == 5) widget->setFixedWidth(reset_width - inset(grid).right());
				continue;
			}
			const int side = column / 3;
			if (column % 3 == 0)
				label_width[side] = qMax(label_width[side], widget->sizeHint().width() + (side == 0 ? left : 0));
			else
			{
				// Spin boxes with a unit suffix can reserve more than minimumSizeHint().
				const int minimum = qMax(widget->minimumSizeHint().width(), grid->itemAt(i)->minimumSize().width());
				field_width[side] = qMax(field_width[side], minimum);
			}
		}
	}
	const int gap = shape_layout_->horizontalSpacing();
	for (QGridLayout *grid : {shape_layout_, shape_more_layout_, texture_layout_, cut_layout_, terrain_fields_.layout, point_terrain_fields_.layout, distance_layout_, result_layout_})
	{
		const int left = grid == shape_layout_ || grid == shape_more_layout_ ? 0 : inset(grid).left();
		grid->setHorizontalSpacing(gap);
		grid->setColumnMinimumWidth(0, qMax(0, label_width[0] - left));
		grid->setColumnMinimumWidth(1, field_width[0]);
		grid->setColumnMinimumWidth(3, qMax(0, label_width[1] - (grid == texture_layout_ ? inset(grid).right() : 0)));
		grid->setColumnMinimumWidth(4, field_width[1]);
	}
	// The spanning dial replaces three cells, including their two gaps.
	texture_layout_->setColumnMinimumWidth(5, reset_width + 2 * gap);
}

void RoadBuilderPage::apply_bend_axes(bool forward_picked)
{
	if (updating_)
		return;
	RoadSettings settings = builder_->getSettings();
	const AxisDirection old_forward = settings.bend_forward;
	const AxisDirection old_up = settings.bend_up;
	settings.bend_forward = AxisDirection(qMax(0, bend_forward_->checkedId()));
	settings.bend_up = AxisDirection(qMax(0, bend_up_->checkedId()));
	if (int(settings.bend_forward) / 2 == int(settings.bend_up) / 2)
	{
		if (forward_picked)
			settings.bend_up = old_forward;
		else
			settings.bend_forward = old_up;
	}
	builder_->setSettings(settings);
}

QToolButton *RoadBuilderPage::add_number_field(QGridLayout *grid, int row, int side, QWidget *label,
	QWidget *field, const std::function<void()> &reset, QVector<QWidget *> *group)
{
	label->setToolTip(field->toolTip());
	if (side == 1)
	{
		if (auto *text = qobject_cast<QLabel *>(label))
		{
			text->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
			const int gap = text->fontMetrics().horizontalAdvance(QStringLiteral("xxx"));
			text->setContentsMargins(0, 0, qMax(0, gap - shape_layout_->horizontalSpacing()), 0);
		} else
			label->setContentsMargins(8, 0, 0, 0);
	}
	auto *button = makeResetButton(loc_.tip("Reset to default", "Сбросить на значение по умолчанию"), this, reset);
	grid->addWidget(label, row, side * 3);
	grid->addWidget(field, row, side * 3 + 1);
	grid->addWidget(button, row, side * 3 + 2);
	if (group)
		*group << label << field << button;
	return button;
}

QWidget *RoadBuilderPage::build_terrain_group(bool points)
{
	auto &f = points ? point_terrain_fields_ : terrain_fields_;
	auto *box = points ? new QGroupBox(uiText("Point Smoothing", "Сглаживание в точках")) : new QWidget;
	f.group = box;
	auto *grid = new QGridLayout(box);
	f.layout = grid;
	align_number_grid(grid);
	if (points)
	{
		terrain_override_ = new QCheckBox(uiText("Override", "Переопределить"));
		terrain_override_->setToolTip(loc_.tip("Use local values at the selected points. Uncheck to inherit the road values.",
			"Свои значения для выделенных точек. Снимите галочку для наследования настроек дороги."));
		grid->addWidget(terrain_override_, 0, 0, 1, 3);
		connect(terrain_override_, &QCheckBox::clicked, this, [this](bool on) {
			if (!updating_) builder_->setSmoothingOverride(on);
		});
	} else
	{
		grid->setContentsMargins(0, 0, 0, 0);
		terrain_mode_ = new ArtistStyle::Picker;
		terrain_mode_->addItems({uiText("Off", "Выкл."), "Auto", "Full"});
		terrain_mode_->setCurrentIndex(int(TerrainMode::Auto));
		terrain_mode_->setFocusPolicy(Qt::StrongFocus);
		terrain_mode_->installEventFilter(this);
		terrain_mode_->setToolTip(loc_.tip("Auto smooths changes in grade. Full smooths the entire road. Off keeps the underlying terrain. Surface Profile still applies relief and masks.",
			"Auto сглаживает переломы уклона, Full — всю дорогу. При выключенном сглаживании поперечный профиль наносит рельеф и маски на исходную поверхность."));
		add_number_field(grid, 0, 0, new QLabel(uiText("Mode", "Режим")), terrain_mode_,
			[this]() { terrain_mode_->setCurrentIndex(int(TerrainMode::Auto)); });
		connect(terrain_mode_, &QComboBox::currentIndexChanged, this, [this]() { apply_settings(); });
		terrain_refresh_ = new QPushButton(uiText("Recompute", "Пересчитать"));
		terrain_refresh_->setToolTip(loc_.tip("Read current Landscape Terrain heights again after painting.",
			"Заново измерить рельеф после работы кистью."));
		connect(terrain_refresh_, &QPushButton::clicked, this, [this]() {
			view_->setCurrentIndex(view_->findData(int(ROAD_VIEW_TERRAIN)));
			builder_->refreshTerrain();
		});
		auto *summary = new QHBoxLayout;
		summary->addWidget(terrain_refresh_);
		summary->setSpacing(8);
		terrain_stats_ = new QLabel;
		terrain_stats_->setWordWrap(true);
		summary->addWidget(terrain_stats_, 1);
		grid->addLayout(summary, 4, 0, 1, 6);
		terrain_legend_ = new QLabel(QStringLiteral(
			"<span style='color:#ffffff'>- - -</span> %1 &nbsp;&nbsp; <span style='color:#38d4ff'>——</span> %2 &nbsp;&nbsp; "
			"<span style='color:#ff9238'>///</span> %3 &nbsp;&nbsp; <span style='color:#55ef80'>///</span> %4<br>"
			"<span style='color:#10ffb8'>——</span> %5 &nbsp;&nbsp; <span style='color:#c96bff'>——</span> %6")
			.arg(uiText("Terrain", "Рельеф"), uiText("Profile", "Профиль"),
				uiText("Cut", "Срез"), uiText("Fill", "Насыпь"),
				uiText("Offset · 100% opacity", "Отступ · 100% влияния"),
				uiText("Falloff · 0% opacity", "Конец перехода · 0% влияния")));
		terrain_legend_->setWordWrap(true);
		grid->addWidget(terrain_legend_, 5, 0, 1, 6);
	}

	const auto field = [&](double RoadSmoothing::*member,
		int row, int side, const QString &name, ShapeDiagram diagram, const QString &tip) {
		const bool offset = member == &RoadSmoothing::offset;
		const bool lateral = offset || member == &RoadSmoothing::falloff || member == &RoadSmoothing::base_falloff;
		const bool metres = lateral || member == &RoadSmoothing::distance;
		const double minimum = offset ? -100.0 : member == &RoadSmoothing::distance ? 2.0 : 0.0;
		auto *spin = make_spin_box(minimum, 100, lateral ? 0.1 : 1, lateral ? 2 : metres ? 1 : 0, tip);
		spin->setValue(RoadSmoothing{}.*member);
		connect(spin, &QDoubleSpinBox::valueChanged, this, [this, points, member](double value) {
			if (!updating_) builder_->setSmoothing(member, value, points);
		});
		auto *label = new QLabel(name);
		if (member == &RoadSmoothing::falloff) f.falloff_label = label;
		auto *caption = shape_label(label, diagram);
		auto *reset = add_number_field(grid, row, side, caption, spin, [this, points, member, spin]() {
			if (points) builder_->setSmoothing(member, builder_->getSettings().smoothing.*member, true);
			else spin->setValue(RoadSmoothing{}.*member);
		});
		f.fields.append({member, caption, spin, reset});
	};
	field(&RoadSmoothing::strength, 1, 1, uiText("Strength, %", "Сила, %"), ShapeDiagram::Strength,
		loc_.tip("Blend from measured ground to the proposed profile. Zero preserves the terrain.",
			"Смешивание рельефа и сглаженного профиля. При нуле рельеф не меняется."));
	field(&RoadSmoothing::distance, 1, 0, uiText("Distance", "Длина"), ShapeDiagram::Distance,
		loc_.tip("Full smoothing window along the road, in metres. Independent of Step Along.",
			"Полная длина участка сглаживания вдоль дороги в метрах. Не зависит от шага сетки."));
	field(&RoadSmoothing::sensitivity, 2, 1, uiText("Sensitivity, %", "Чувствительность, %"), ShapeDiagram::Sensitivity,
		loc_.tip("Higher values detect smaller changes of slope. Only used in Auto.",
			"Чем выше чувствительность, тем меньший перелом уклона учитывает Auto."));
	field(&RoadSmoothing::offset, 2, 0, uiText("Offset", "Отступ"), ShapeDiagram::TerrainOffset,
		loc_.tip("Distance from each road edge to the start of the fade. Negative values move it inside, up to the centreline.",
			"От края дороги до начала перехода с каждой стороны. Отрицательные значения сдвигают границу внутрь, вплоть до оси."));
	field(&RoadSmoothing::base_falloff, 3, 0, uiText("Base Falloff", "Баз. переход"), ShapeDiagram::BaseFalloff,
		loc_.tip("Transition width on gentle sections in Auto. Set equal to Max Falloff for a fixed width.",
			"Ширина перехода на ровных участках в Auto. Для постоянной ширины задайте значение максимума."));
	field(&RoadSmoothing::falloff, 3, 1, uiText("Max Falloff", "Макс. переход"), ShapeDiagram::Falloff,
		loc_.tip("Auto widens the transition up to this width as smoothing increases. Full always uses this width.",
			"В Auto переход расширяется до этого значения по мере усиления сглаживания. В Full ширина постоянна."));
	box->hide();
	return box;
}

void RoadBuilderPage::refresh_resolution(bool force)
{
	const auto &settings = builder_->getSettings();
	const bool creating = settings.usesTerrainLayer() && settings.terrain_layer.isEmpty();
	const int road = builder_->getRoadId();
	if ((resolution_road_ && road != resolution_road_) || !settings.terrain_layer.isEmpty())
		resolution_->setCurrentIndex(0);
	resolution_road_ = road;
	const bool opening = resolution_row_->isHidden();
	resolution_title_->setVisible(creating);
	resolution_row_->setVisible(creating);
	if (!creating) return;
	const auto anchor = builder_->terrainAnchor();
	if (!force && !opening && anchor == map_anchor_ && resolution_->count()) return;
	map_anchor_ = anchor;
	const auto size = anchor ? RoadLayer::estimate(*anchor) : RoadLayer::NewMapSize{};
	const int choice = resolution_->currentData().toInt();
	const QSignalBlocker block(resolution_);
	resolution_->clear();
	for (int edge : {0, 1024, 2048, 4096, 8192, 16384, 32768, 65536})
	{
		const auto pixels = size.resolution(edge);
		QString text = edge ? QString("%1K").arg(edge / 1024) : QStringLiteral("Auto");
		QString info;
		if (pixels.isEmpty())
			info = builder_->getNumPoints() < 2 ? uiText("Add two road points", "Добавьте две точки дороги")
				: uiText("No base terrain found", "Базовый рельеф не найден");
		else
		{
			const auto w = size.metres.width(), h = size.metres.height();
			text += QString(" · %1 × %2").arg(pixels.width()).arg(pixels.height());
			info = uiText("%1 × %2 m · %3", "%1 × %2 м · %3")
				.arg(QString::number(w,'g',6), QString::number(h,'g',6), RoadLayer::texelSizeText(w/pixels.width(),h/pixels.height()));
		}
		resolution_->addItem(text, edge);
		resolution_->setItemData(resolution_->count()-1, info, Qt::ToolTipRole);
	}
	resolution_->setCurrentIndex(resolution_->findData(choice));
	map_size_->setText(resolution_->currentData(Qt::ToolTipRole).toString());
}

void RoadBuilderPage::refresh_terrain()
{
	const auto &settings = builder_->getSettings();
	const bool baking = settings.output == ROAD_OUTPUT_TERRAIN;
	const bool use_layer = settings.usesTerrainLayer();
	layer_title_->setVisible(use_layer);
	layer_row_->setVisible(use_layer);
	refresh_resolution();
	terrain_header_->setVisible(baking);
	terrain_fields_.group->setVisible(baking && terrain_header_->isChecked());
	const bool enabled = settings.terrain_mode != TerrainMode::Off;
	surface_header_->setVisible(baking);
	surface_editor_->setVisible(baking && surface_header_->isChecked());
	if (baking) surface_editor_->refresh();
	point_terrain_fields_.group->setVisible(baking && enabled && builder_->getSelectedPointsState() != POINTS_NONE);

	const QScopedValueRollback<bool> guard(updating_, true);
	terrain_mode_->setCurrentIndex(int(settings.terrain_mode));
	if (!baking) return;
	if (use_layer && (terrain_layer_->currentIndex() < 0 || terrain_layer_->currentData().toString() != settings.terrain_layer))
		RoadLayer::fillPicker(terrain_layer_, settings.terrain_layer);
	const bool adaptive = settings.terrain_mode == TerrainMode::Auto;
	const auto show = [&](SmoothingFields &f, const RoadSmoothing &p, bool active) {
		for (const auto &field : f.fields)
		{
			const bool auto_only = field.member == &RoadSmoothing::sensitivity || field.member == &RoadSmoothing::base_falloff;
			const bool visible = active && (adaptive || !auto_only);
			if (field.member == &RoadSmoothing::falloff && f.adaptive != adaptive)
			{
				f.adaptive = adaptive;
				f.falloff_label->setText(adaptive ? uiText("Max Falloff", "Макс. переход") : uiText("Falloff", "Переход"));
				const int row = adaptive ? 3 : 2;
				f.layout->addWidget(field.label, row, 3);
				f.layout->addWidget(field.spin, row, 4);
				f.layout->addWidget(field.reset, row, 5);
			}
			field.label->setVisible(visible);
			field.spin->setVisible(visible);
			field.reset->setVisible(visible);
			if (!visible) continue;
			if (field.member == &RoadSmoothing::base_falloff) field.spin->setMaximum(p.falloff);
			const double value = p.*field.member;
			if (field.spin->value() != value) field.spin->setValue(value);
		}
	};
	show(terrain_fields_, settings.smoothing, enabled);
	if (!point_terrain_fields_.group->isHidden())
	{
		RoadSmoothing point;
		const auto state = builder_->selectedSmoothing(point);
		terrain_override_->setTristate(state == Qt::PartiallyChecked);
		terrain_override_->setCheckState(state);
		show(point_terrain_fields_, point, state == Qt::Checked);
	}
	terrain_refresh_->setVisible(enabled);
	terrain_stats_->setVisible(enabled);
	terrain_legend_->setVisible(enabled);
	if (enabled)
	{
		terrain_refresh_->setEnabled(builder_->hasRoad());
		terrain_stats_->setText(builder_->terrainSummary());
	}
}

QWidget *RoadBuilderPage::build_output_group()
{
	const RoadSettings defaults;
	const QString reset_tooltip = loc_.tip("Reset to default", "Сбросить на значение по умолчанию");

	QGroupBox *group = new QGroupBox(uiText("Result", "Результат"), shape_layout_->parentWidget());
	// Six columns, as in Shape: the decal settings go two in a row.
	QGridLayout *layout = new QGridLayout(group);
	result_layout_ = layout;
	const int right_inset = align_number_grid(layout);
	int row = 0;
	const auto add_wide_row = [&](QWidget *widget, int column) {
		auto *line = new QHBoxLayout;
		line->setContentsMargins(0, 0, right_inset, 0);
		line->addWidget(widget);
		layout->addLayout(line, row, column, 1, 6 - column);
	};

	const QString output_tooltip = loc_.tip(
		"What the road is made into.\n"
		"Mesh - an ordinary static mesh: real geometry, for roads with their own shape, "
		"bridges, anything that is not just drawn on the ground. Takes a mesh material "
		"(mesh_base and its children).\n"
		"Decal - a mesh decal: the road is projected onto the ground under it, so there "
		"is no gap and no flicker between them. For paths, tracks, asphalt on terrain. "
		"Takes a decal material (decal_base and its children).\n"
		"Bent Mesh - a ready mesh of the project (a kerb, a fence, a guard rail, a pipe) "
		"laid along the curve again and again, every copy bent to follow it; it keeps "
		"its materials.",
		"Во что превращается дорога.\n"
		"[[Mesh|Меш]] - обычный статичный меш: настоящая геометрия, для дорог со своей формой, "
		"мостов, всего, что не просто нарисовано на земле. Нужен материал меша (mesh_base "
		"и его наследники).\n"
		"[[Decal|Декаль]] - декаль-меш: дорога проецируется на землю под собой, поэтому между "
		"ними нет щели и мерцания. Для тропинок, колей, асфальта на террейне. Нужен материал "
		"декали (decal_base и его наследники).\n"
		"[[Bent Mesh|Изогнутый меш]] - готовый меш проекта (бордюр, забор, отбойник, труба) "
		"раскладывается вдоль кривой раз за разом, каждая копия изгибается по ней; "
		"материалы у него свои.");
	QLabel *output_label = new QLabel(uiText("Make Into", "Создать как"));
	output_label->setToolTip(output_tooltip);
	layout->addWidget(output_label, row, 0);
	QHBoxLayout *output_layout = new QHBoxLayout;
	output_layout->setSpacing(3);
	output_ = new QButtonGroup(this);
	const QString output_names[] = {uiText("Mesh", "Меш"), uiText("Decal", "Декаль"), uiText("Bent Mesh", "Изогнутый меш"), uiText("Decal + Terrain", "Декаль + рельеф")};
	const char *const output_icons[] = {":/sandworm/images/icon_extent.png", ":/images/icon_leaks.png",
		":/images/icon_stroke_default.png", ":/images/icon_leaks.png"};
	for (int id = ROAD_OUTPUT_MESH; id <= ROAD_OUTPUT_TERRAIN; ++id)
	{
		QToolButton *button = new QToolButton;
		button->setText(output_names[id]);
		button->setIcon(QIcon(QString::fromUtf8(output_icons[id])));
		button->setIconSize(BUTTON_ICON_SIZE);
		button->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
		button->setCheckable(true);
		button->setFocusPolicy(Qt::NoFocus);
		button->setToolTip(id == ROAD_OUTPUT_TERRAIN ? loc_.tip(
			"Generate a decal and update only the affected heights and opacity in the selected Landscape Layer Map.",
			"Создать декаль и обновить высоты и прозрачность в пределах следа дороги на выбранной LMap.") : output_tooltip);
		button->setStyleSheet(QStringLiteral("QToolButton { min-width: 64px; }"));
		output_->addButton(button, id);
		output_layout->addWidget(button);
	}
	output_layout->addStretch(1);
	layout->addLayout(output_layout, row, 1, 1, 4);
	layout->addWidget(makeResetButton(reset_tooltip, this, [this, defaults]() {
		if (QAbstractButton *button = output_->button(defaults.output))
			button->setChecked(true);
		apply_settings();
	}), row, 5);
	++row;

	auto *distances = new QWidget;
	distance_header_ = makeFramedSectionHeader(QString(), distances);
	distance_layout_ = new QGridLayout(distances);
	distance_layout_->setContentsMargins(0, 0, 0, 0);
	distance_layout_->setColumnStretch(1, 1);
	distance_layout_->setColumnStretch(4, 1);
	layout->addLayout(framedSectionLayout(distance_header_, distances), row++, 0, 1, 6);

	// The distances, for every kind of the road.
	const QString visible_tooltip = loc_.tip(
		"From what distance to the camera the road starts to fade out, in units (Max Visible "
		"Distance). 0 means unlimited visibility. A bent mesh keeps the LOD distances of its asset within it. "
		"The pieces get it at once.",
		"С какого расстояния до камеры дорога начинает исчезать, в юнитах (Max Visible Distance). "
		"При 0 видна всегда. Изогнутый меш сохраняет внутри неё дистанции LOD своего ассета. Куски "
		"получают значение сразу.");
	decal_visible_distance_ = make_spin_box(0.0, 1000000.0, 10.0, 1, visible_tooltip);
	add_number_field(distance_layout_, 0, 0, new QLabel(uiText("Visible Distance", "Видна до")), decal_visible_distance_,
		[this, defaults]() { decal_visible_distance_->setValue(defaults.decal_visible_distance); });

	const QString fade_tooltip = loc_.tip(
		"Over what distance after Visible Distance the road fades out smoothly, in units (Max Fade "
		"Distance). 0 - it disappears at once. The pieces get it at once.",
		"На каком расстоянии после [[Visible Distance|«Видна до»]] дорога плавно исчезает, в юнитах "
		"(Max Fade Distance). 0 - пропадает сразу. Куски получают значение сразу.");
	decal_fade_distance_ = make_spin_box(0.0, 1000000.0, 5.0, 1, fade_tooltip);
	add_number_field(distance_layout_, 0, 1, new QLabel(uiText("Fade Distance", "Затухание")), decal_fade_distance_,
		[this, defaults]() { decal_fade_distance_->setValue(defaults.decal_fade_distance); });

	// A mesh on the ground and a decal: each has a lift of its own, in the same field.
	const QString lift_tooltip = loc_.tip(
		"How high above the ground the road is put, in units.\n"
		"Mesh - a little lift keeps the ground from showing through it; also off the ground, at "
		"the height of the curve (its points lie on the ground).\n"
		"Decal - the ground that bulges above the decal mesh between its vertices still gets the "
		"road. Too high - it falls on kerbs and stones too.",
		"На сколько дорога приподнята над землёй, в юнитах.\n"
		"[[Mesh|Меш]] - небольшой подъём не даёт земле просвечивать сквозь неё; и без прижатия "
		"к земле, на высоте кривой (её точки лежат на земле).\n"
		"[[Decal|Декаль]] - земля, выпирающая над мешем декали между вершинами, всё равно "
		"получает дорогу. Слишком высоко - дорога ляжет и на бордюры и камни.");
	decal_lift_ = make_spin_box(-100.0, 100.0, 0.01, 2, lift_tooltip);
	add_number_field(distance_layout_, 1, 0, new QLabel(uiText("Lift Above Ground", "Подъём над землёй")), decal_lift_,
		[this, defaults]() {
			decal_lift_->setValue(isDecalOutput(builder_->getSettings().output) ? defaults.decal_lift : defaults.ground_offset);
		}, &lift_row_);

	const QString depth_tooltip = loc_.tip(
		"How deep the decal is projected down from its mesh, in units. Too deep - the road also "
		"falls on what is under the ground. The decals get it at once.",
		"На какую глубину декаль проецируется вниз от своего меша, в юнитах. Слишком глубоко - "
		"дорога ляжет и на то, что под землёй. Декали получают значение сразу.");
	decal_depth_ = make_spin_box(0.01, 1000.0, 0.1, 2, depth_tooltip);
	add_number_field(distance_layout_, 1, 1, new QLabel(uiText("Projection Depth", "Глубина проекции")), decal_depth_,
		[this, defaults]() { decal_depth_->setValue(defaults.decal_depth); }, &decal_rows_);

	// The meshes of a bent road, in a block of their own.
	QWidget *bend_block = build_bend_block();
	add_wide_row(bend_block, 0);
	bend_rows_ << bend_block;
	++row;

	const QString material_tooltip = loc_.tip(
		"The material of the road: pick it with the folder button or drag it here from the Asset "
		"Browser. The pieces get it at once. A decal needs a decal material, a mesh - a mesh one.",
		"Материал дороги: выберите кнопкой с папкой или перетащите сюда из Asset Browser. Куски "
		"получают его сразу. Декали нужен материал декали, мешу - материал меша.");
	QLabel *material_title = new QLabel(uiText("Material", "Материал"));
	material_rows_ << material_title;
	material_title->setToolTip(material_tooltip);
	layout->addWidget(material_title, row, 0);
	AssetField::Options material_options;
	material_options.tooltip = material_tooltip;
	material_options.dialog_title = uiText("Material of the road", "Материал дороги");
	material_options.filter = QString::fromUtf8(".mat");
	material_options.icon = QString::fromUtf8(":/images/assets/file_material.png");
	material_options.reset_tooltip = loc_.tip(
		"Back to the default material: road_mesh for a mesh, road_decal for decals (mesh_base or "
		"decal_base if they are gone from the project).",
		"Вернуть материал по умолчанию: road_mesh для меша, road_decal для декалей (mesh_base или "
		"decal_base, если их нет в проекте).");
	material_options.show_tooltip = loc_.tip("Show the material in the Asset Browser.", "Показать материал в Asset Browser.");
	material_options.take_text = uiText("Use Selected", "Взять выделенный");
	material_options.take_tooltip = loc_.tip("Take the material selected in the Asset Browser.",
		"Взять материал, выделенный в Asset Browser.");
	material_field_ = new AssetField(material_options);
	material_rows_ << material_field_;
	add_wide_row(material_field_, 1);
	material_field_->on_picked = [this](const Unigine::Vector<Unigine::UGUID> &guids) {
		message_.clear();
		builder_->takeMaterial(guids);
	};
	material_field_->on_show = [this]() { builder_->showMaterial(); };
	material_field_->on_reset = [this]() {
		message_.clear();
		builder_->clearMaterial();
	};
	++row;

	auto *texture = build_texture_group();
	material_rows_ << texture;
	layout->addWidget(texture, row++, 0, 1, 6);
	auto *mask = build_color_group();
	grid_only_widgets_ << mask;
	layout->addWidget(mask, row++, 0, 1, 6);

	const QString folder_tooltip = loc_.tip(
		"The folder of the project the meshes of the road are saved to, \"roads\" next to the world "
		"by default. The files are named after the road: <road>_00.mesh...",
		"Папка проекта, куда сохраняются меши дороги, по умолчанию «roads» рядом с миром. Файлы "
		"называются по имени дороги: <дорога>_00.mesh...");
	QLabel *folder_title = new QLabel(uiText("Folder", "Папка"));
	folder_title->setToolTip(folder_tooltip);
	layout->addWidget(folder_title, row, 0);
	AssetField::Options folder_options;
	folder_options.tooltip = folder_tooltip;
	folder_options.dialog_title = uiText("Folder for the meshes of the road", "Папка для мешей дороги");
	folder_options.icon = QString::fromUtf8(":/images/assets/folder.png");
	folder_options.reset_tooltip = loc_.tip("Back to the default folder.", "Вернуть папку по умолчанию.");
	folder_options.show_tooltip = loc_.tip("Show the generated meshes of the road in the Asset Browser.",
		"Показать сгенерированные меши дороги в Asset Browser.");
	folder_field_ = new AssetField(folder_options);
	add_wide_row(folder_field_, 1);
	folder_field_->on_browse = [this]() { browse_folder(); };
	folder_field_->on_show = [this]() {
		message_ = builder_->showGeneratedFiles() ? QString()
			: uiText("The generated meshes are not found in the project.", "Сгенерированные меши не найдены в проекте.");
		refresh();
	};
	folder_field_->on_reset = [this]() {
		RoadSettings settings = builder_->getSettings();
		settings.folder.clear();
		builder_->setSettings(settings);
	};
	++row;

	layer_row_ = new QWidget;
	auto *layer_line = new QHBoxLayout(layer_row_);
	layer_line->setContentsMargins(0, 0, 0, 0);
	layer_title_ = new QLabel("LMap");
	layout->addWidget(layer_title_, row, 0);
	terrain_layer_ = new ArtistStyle::Picker;
	terrain_layer_->setObjectName("roadLayer");
	terrain_layer_->setMinimumHeight(24);
	terrain_layer_->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
	terrain_layer_->setFocusPolicy(Qt::StrongFocus);
	terrain_layer_->installEventFilter(this);
	terrain_layer_->setToolTip(loc_.tip("Selecting an existing LMap sets it for this road and as the world default for new roads. Creating a map makes it the default. Generate replaces road heights and masks. Manual edits there will be lost.",
		"Выбранная или созданная LMap станет основной для новых дорог этого мира. Другие дороги сохранят свои карты. Generate заменит высоты и маски дороги. Ручные правки в этой полосе будут потеряны."));
	layer_line->addWidget(terrain_layer_, 1);
	auto *refresh = new QPushButton(uiText("Refresh", "Обновить"));
	layer_line->addWidget(refresh);
	connect(refresh, &QPushButton::clicked, this, [this]() {
		auto settings = builder_->getSettings();
		settings.resolveTerrainLayer();
		if (settings.terrain_layer != builder_->getSettings().terrain_layer)
			builder_->setSettings(settings, false);
		RoadLayer::fillPicker(terrain_layer_, settings.terrain_layer);
		refresh_resolution(true);
	});
	connect(terrain_layer_, &QComboBox::activated, this, [this](int) {
		RoadSettings settings = builder_->getSettings();
		settings.terrain_layer = terrain_layer_->currentData().toString();
		settings.new_terrain_layer = settings.terrain_layer.isEmpty();
		auto adopt = std::make_unique<SetNodeDataAction>();
		if (!RoadLayer::prepareSelection(terrain_layer_, settings.terrain_layer, *adopt))
		{
			RoadLayer::fillPicker(terrain_layer_, builder_->getSettings().terrain_layer);
			return;
		}
		auto *step = settings.terrain_layer.isEmpty() ? nullptr
			: worldDataChange(RoadLayer::worldKey, settings.terrain_layer.toUtf8());
		const bool group = step || !adopt->isEmpty();
		if (group) ::UnigineEditor::Undo::begin();
		if (!adopt->isEmpty()) ::UnigineEditor::Undo::apply(adopt.release());
		if (step) ::UnigineEditor::Undo::apply(step);
		builder_->setSettings(settings, false);
		if (group) ::UnigineEditor::Undo::commit();
	});
	add_wide_row(layer_row_, 1);
	++row;
	resolution_row_ = new QWidget;
	auto *resolution_line = new QHBoxLayout(resolution_row_);
	resolution_line->setContentsMargins(0, 0, 0, 0);
	resolution_title_ = new QLabel(uiText("Resolution", "Разрешение"));
	layout->addWidget(resolution_title_, row, 0);
	resolution_ = new ArtistStyle::Picker;
	resolution_->setFocusPolicy(Qt::StrongFocus);
	resolution_->installEventFilter(this);
	resolution_->setToolTip(loc_.tip("Auto matches the base terrain pixel density. Manual sizes set the longer side. New LMaps use lossless compression.",
		"Auto берёт плотность пикселей базового рельефа. Вручную задаётся длинная сторона. Новые LMap сжимаются без потерь."));
	resolution_line->addWidget(resolution_);
	map_size_ = new QLabel;
	map_size_->setWordWrap(true);
	resolution_line->addWidget(map_size_, 1);
	connect(resolution_, &QComboBox::currentIndexChanged, this, [this]() {
		map_size_->setText(resolution_->currentData(Qt::ToolTipRole).toString());
	});
	add_wide_row(resolution_row_, 1);
	++row;
	auto *terrain = build_terrain_group(false);
	terrain_header_ = makeFramedSectionHeader(uiText("Terrain Smoothing", "Сглаживание рельефа"), terrain);
	layout->addLayout(framedSectionLayout(terrain_header_, terrain), row++, 0, 1, 6);
	surface_editor_ = new RoadSurfaceEditor(builder_);
	surface_header_ = makeFramedSectionHeader(uiText("Surface Profile", "Поперечный профиль"), surface_editor_);
	connect(surface_header_,&QToolButton::toggled,this,[this](bool open){
		if (!open) builder_->setProfileCapture(-1);
	});
	layout->addLayout(framedSectionLayout(surface_header_, surface_editor_), row++, 0, 1, 6);
	connect(output_, &QButtonGroup::idClicked, this, [this]() { apply_settings(); });
	for (QDoubleSpinBox *box : {decal_depth_, decal_lift_, decal_visible_distance_, decal_fade_distance_, piece_length_})
		connect(box, &QDoubleSpinBox::valueChanged, this, [this](double) { apply_settings(); });

	return group;
}

QToolButton *RoadBuilderPage::makePointReset(QDoubleSpinBox *field)
{
	const QString tip = field == roll_ ? loc_.tip("No roll", "Без крена")
		: loc_.tip("The width of the road (1)", "Ширина дороги (1)");
	return makeResetButton(tip, this, [this, field]() {
		if (!field->isEnabled()) return;
		if (field == roll_) builder_->setSelectedPointsRoll(0.0);
		else builder_->setSelectedPointsWidth(1.0);
	});
}

QDoubleSpinBox *RoadBuilderPage::make_spin_box(double minimum, double maximum, double step, int decimals,
	const QString &tooltip)
{
	QDoubleSpinBox *box = new QDoubleSpinBox;
	box->setRange(minimum, maximum);
	box->setSingleStep(step);
	box->setDecimals(decimals);
	box->setToolTip(tooltip);
	box->setFocusPolicy(Qt::StrongFocus);
	box->installEventFilter(this);
	enableSpinBoxDrag(box);
	return box;
}

void RoadBuilderPage::load_settings()
{
	QSettings settings(SETTINGS_ORGANIZATION, SETTINGS_APPLICATION);
	settings.beginGroup(SETTINGS_GROUP);

	// The settings of a road are kept in the road itself, in its world: nothing of them
	// is carried over from one project to another. Earlier builds kept the ones used
	// last here; they are dropped.
	const QStringList conveniences = {"viewport_overlay", "profile_height_scale", "snap_after_release",
		"view", "hide_outdated"};
	// "Show Grid" of the builds before 1.3 is "In the viewport" now.
	if (settings.contains("show_grid") && !settings.contains("view"))
		settings.setValue("view", settings.value("show_grid").toBool() ? int(ROAD_VIEW_GRID) : int(ROAD_VIEW_CURVE));
	for (const QString &key : settings.childKeys())
	{
		if (!conveniences.contains(key) && !sections_.contains(key))
			settings.remove(key);
	}

	overlay_enabled_->setChecked(settings.value("viewport_overlay", false).toBool());
	for (auto it = sections_.cbegin(); it != sections_.cend(); ++it)
		it.value()->setChecked(settings.value(it.key(), false).toBool());
	snap_after_release_->setChecked(settings.value("snap_after_release", false).toBool());
	// A vertex color view is kept until a road with the colors shows it.
	wanted_view_ = settings.value("view", int(ROAD_VIEW_GRID)).toInt();
	const int view = view_->findData(wanted_view_);
	{
		const int wanted = wanted_view_;
		view_->setCurrentIndex(view >= 0 ? view : 0);
		wanted_view_ = wanted;
	}
	hide_outdated_->setChecked(settings.value("hide_outdated", true).toBool());
	builder_->setHideOutdated(hide_outdated_->isChecked());
}

void RoadBuilderPage::resetSettings()
{
	QSettings settings(SETTINGS_ORGANIZATION, SETTINGS_APPLICATION);
	settings.remove(QString::fromUtf8(SETTINGS_GROUP));

	load_settings();
	previous_view_ = -1;
	surface_editor_->resetView();
}

void RoadBuilderPage::save_settings() const
{
	QSettings settings(SETTINGS_ORGANIZATION, SETTINGS_APPLICATION);
	settings.beginGroup(SETTINGS_GROUP);
	for (auto it = sections_.cbegin(); it != sections_.cend(); ++it)
		settings.setValue(it.key(), it.value()->isChecked());
	settings.setValue("snap_after_release", snap_after_release_->isChecked());
	settings.setValue("view", wanted_view_);
	settings.setValue("hide_outdated", hide_outdated_->isChecked());
}

RoadSettings RoadBuilderPage::read_settings() const
{
	const RoadSettings &current = builder_->getSettings();
	const auto field_value = [](const QDoubleSpinBox *field, float kept) {
		// The field shows the kept value rounded: it is the kept one that is meant.
		const double precision = 0.6 * std::pow(10.0, -field->decimals());
		return qAbs(field->value() - double(kept)) < precision ? kept : float(field->value());
	};

	RoadSettings settings = current;
	settings.width = field_value(width_, current.width);
	settings.columns = columns_->value();
	settings.step = field_value(step_, current.step);
	settings.max_angle = field_value(max_angle_, current.max_angle);
	settings.inner_round = field_value(inner_round_, current.inner_round);
	settings.roll = field_value(road_roll_, current.roll);
	settings.side_offset = field_value(side_offset_, current.side_offset);
	settings.ground = ground_filter_->getFilter();
	settings.closed = closed_->isChecked();
	settings.terrain_mode = TerrainMode(terrain_mode_->currentIndex());
	settings.cut_clusters = cut_clusters_->isChecked();
	settings.cut_clutter = cut_clutter_->isChecked();
	settings.cut_bit = cut_bit_->value();
	settings.cut_margin = field_value(cut_margin_, current.cut_margin);
	settings.cut_height = field_value(cut_height_, current.cut_height);
	settings.snap_to_ground = snap_to_ground_->isChecked();
	settings.uv_length = field_value(uv_length_, current.uv_length);
	settings.uv_width = field_value(uv_width_, current.uv_width);
	settings.uv_rotation = float(uv_rotation_->value());
	settings.vertex_colors = vertex_colors_->isChecked();
	settings.color_edge = field_value(color_edge_, current.color_edge);
	settings.color_start_fade = field_value(color_start_fade_, current.color_start_fade);
	settings.color_end_fade = field_value(color_end_fade_, current.color_end_fade);
	settings.color_green = RoadGreenMode(qBound(int(ROAD_GREEN_POINT_TO_POINT), color_green_->checkedId(), int(ROAD_GREEN_TO_MIDDLE)));
	settings.color_noise_size = field_value(color_noise_size_, current.color_noise_size);
	settings.color_noise_clip = field_value(color_noise_clip_, current.color_noise_clip);
	settings.output = RoadOutput(qBound(int(ROAD_OUTPUT_MESH), output_->checkedId(), int(ROAD_OUTPUT_TERRAIN)));
	settings.decal_depth = field_value(decal_depth_, current.decal_depth);
	// The field shows the lift of the output the road has had so far (it may be switched
	// right now).
	if (isDecalOutput(current.output))
		settings.decal_lift = field_value(decal_lift_, current.decal_lift);
	else
		settings.ground_offset = field_value(decal_lift_, current.ground_offset);
	settings.decal_visible_distance = field_value(decal_visible_distance_, current.decal_visible_distance);
	settings.decal_fade_distance = field_value(decal_fade_distance_, current.decal_fade_distance);
	settings.piece_length = field_value(piece_length_, current.piece_length);
	return settings;
}

void RoadBuilderPage::apply_settings()
{
	if (!updating_)
		builder_->setSettings(read_settings());
}

void RoadBuilderPage::refresh()
{
	const bool has_road = builder_->hasRoad();
	const RoadSettings &settings = builder_->getSettings();
	const bool decal = isDecalOutput(settings.output);

	updating_ = true;
	// A field being typed in is left alone, unless the settings come from elsewhere: an
	// undo, another road. Then it would write the old value back with the next change.
	const bool from_elsewhere = builder_->getSettingsRevision() != shown_revision_;
	shown_revision_ = builder_->getSettingsRevision();
	const auto show_value = [from_elsewhere](QDoubleSpinBox *box, float value) {
		if (!box->hasFocus() || from_elsewhere)
			box->setValue(value);
	};
	show_value(width_, settings.width);
	if (!columns_->hasFocus() || from_elsewhere)
		columns_->setValue(settings.columns);
	show_value(step_, settings.step);
	show_value(max_angle_, settings.max_angle);
	show_value(inner_round_, settings.inner_round);
	show_value(road_roll_, settings.roll);
	show_value(side_offset_, settings.side_offset);
	ground_filter_->setFilter(settings.ground);
	closed_->setChecked(settings.closed);
	cut_clusters_->setChecked(settings.cut_clusters);
	cut_clutter_->setChecked(settings.cut_clutter);
	cut_bit_->setValue(settings.cut_bit);
	show_value(cut_margin_, settings.cut_margin);
	show_value(cut_height_, settings.cut_height);
	const bool cutting = settings.cut_clusters || settings.cut_clutter;
	for (auto *widget : cut_shared_fields_) widget->setVisible(cutting);
	for (auto *widget : cut_clutter_fields_) widget->setVisible(settings.cut_clutter);
	snap_to_ground_->setChecked(settings.snap_to_ground);
	refresh_ground_->setEnabled(settings.snap_to_ground);
	show_value(uv_length_, settings.uv_length);
	show_value(uv_width_, settings.uv_width);
	if (!uv_rotation_->isSliderDown())
		uv_rotation_->setValue(qRound(settings.uv_rotation));
	vertex_colors_->setText(decal
		? uiText("Write Vertex Colors for Decal", "Записывать цвет вершин декали")
		: uiText("Write Vertex Colors", "Записывать цвет вершин"));
	vertex_colors_->setChecked(settings.vertex_colors);
	color_rows_->setVisible(settings.usesColorMasks());
	show_value(color_edge_, settings.color_edge);
	show_value(color_start_fade_, settings.color_start_fade);
	show_value(color_end_fade_, settings.color_end_fade);
	if (QAbstractButton *button = color_green_->button(settings.color_green))
		button->setChecked(true);
	show_value(color_noise_size_, settings.color_noise_size);
	show_value(color_noise_clip_, settings.color_noise_clip);
	if (QAbstractButton *button = output_->button(settings.output))
		button->setChecked(true);
	show_value(decal_depth_, settings.decal_depth);
	// A mesh may be sunk into the ground, a decal is only lifted (see limited()). Before the
	// value: a limit left from a decal would cut the negative lift of a mesh in the field,
	// and the next change of any setting would write that into the road.
	decal_lift_->setMinimum(decal ? 0.0 : -100.0);
	// The field is of the output shown: switched to another one, it gets that one's lift
	// even while it is being typed in (else it would be written into the other output).
	const float lift = isDecalOutput(settings.output) ? settings.decal_lift : settings.ground_offset;
	if (int(settings.output) != lift_output_)
	{
		lift_output_ = int(settings.output);
		decal_lift_->setValue(lift);
	} else
		show_value(decal_lift_, lift);
	show_value(decal_visible_distance_, settings.decal_visible_distance);
	show_value(decal_fade_distance_, settings.decal_fade_distance);
	show_value(piece_length_, settings.piece_length);
	if (QAbstractButton *button = bend_forward_->button(settings.bend_forward))
		button->setChecked(true);
	if (QAbstractButton *button = bend_up_->button(settings.bend_up))
		button->setChecked(true);
	bend_merge_->setChecked(settings.bend_merge_materials);
	show_value(bend_mesh_angle_, settings.bend_mesh_angle);
	refresh_bend_list();
	add_points_button_->setChecked(builder_->isAddingPoints());
	updating_ = false;

	// A bent mesh follows the curve: no grid, no ground, the materials of its asset.
	const bool bent = settings.output == ROAD_OUTPUT_BENT;
	arrange_shape(bent);
	refresh_view_items(settings.usesColorMasks());
	for (QWidget *widget : grid_only_widgets_)
		widget->setVisible(!bent);
	for (QWidget *widget : lift_row_)
		widget->setVisible(!bent);
	for (QWidget *widget : decal_rows_)
		widget->setVisible(decal);
	for (QWidget *widget : material_rows_)
		widget->setVisible(!bent);
	for (QWidget *widget : bend_rows_)
		widget->setVisible(bent);
	bool has_pattern = false;
	for (const RoadBendPart &part : settings.bend_parts)
		has_pattern = has_pattern || part.role == ROAD_BEND_PATTERN;

	const QString material = builder_->getMaterialName();
	const QString default_material = builder_->getDefaultMaterialName();
	material_field_->setValue(material.isEmpty() ? default_material : material, !material.isEmpty());
	// The default one is shown in the Asset Browser too, if it is a file of the project.
	material_field_->setShowEnabled(!settings.material.isEmpty()
		|| (default_material != QLatin1String("mesh_base") && default_material != QLatin1String("decal_base")));

	folder_field_->setValue(builder_->getFolder(), !settings.folder.isEmpty());
	folder_field_->setShowEnabled(builder_->hasGeneratedFiles());

	if (has_road)
	{
		road_label_->setText(uiText("%1  -  %2 points, %3 units long", "%1  -  точек: %2, длина: %3")
			.arg(builder_->getRoadName()).arg(builder_->getNumPoints()).arg(builder_->getLength(), 0, 'f', 2));
	} else
	{
		road_label_->setText(uiText(
			"No road. Press New Road, or select any node of an existing road.",
			"Дороги нет. Нажмите «Новая дорога» или выделите любую ноду существующей дороги."));
	}
	add_points_button_->setText(builder_->isAddingPoints() ? uiText("Stop Adding Points (Esc)", "Закончить добавление (Esc)")
		: uiText("Add Points", "Добавить точки"));
	add_points_button_->setEnabled(has_road);
	reset_settings_button_->setEnabled(has_road);
	clone_road_button_->setEnabled(has_road);
	remove_curve_button_->setEnabled(has_road);
	remove_road_button_->setEnabled(has_road);

	refresh_terrain();
	const CurvePointsState points = builder_->getSelectedPointsState();
	smooth_button_->setEnabled(points != POINTS_NONE);
	corner_button_->setEnabled(points != POINTS_NONE);
	smooth_button_->setChecked(points == POINTS_SMOOTH);
	corner_button_->setChecked(points == POINTS_CORNER);
	subdivide_button_->setEnabled(builder_->canSubdivide());

	const RoadBuilder::GroundState ground = builder_->getSelectedPointsGround();
	on_ground_button_->setEnabled(ground != RoadBuilder::GROUND_NONE && settings.snap_to_ground && !bent);
	off_ground_button_->setEnabled(ground != RoadBuilder::GROUND_NONE && settings.snap_to_ground && !bent);
	on_ground_button_->setChecked(ground == RoadBuilder::GROUND_ON);

	double roll = 0.0;
	const bool has_roll = builder_->getSelectedPointsRoll(roll);
	roll_->setEnabled(has_roll);
	if (!roll_->hasFocus())
	{
		const bool was_updating = updating_;
		updating_ = true;
		roll_->setValue(has_roll ? roll : 0.0);
		updating_ = was_updating;
	}
	off_ground_button_->setChecked(ground == RoadBuilder::GROUND_OFF);

	double width = 1.0;
	const bool has_width = builder_->getSelectedPointsWidth(width);
	{
		const bool was_updating = updating_;
		updating_ = true;
		point_width_->setEnabled(has_width);
		if (!point_width_->hasFocus())
			point_width_->setValue(width);
		updating_ = was_updating;
	}

	const RoadGrid &grid = builder_->getGrid();
	const RoadBend &bend = builder_->getBend();
	if (!bend.isEmpty())
	{
		stats_label_->setText(uiText("Pattern: %1 meshes, stretched to %2%; %3 triangles, %4 pieces.",
			"Паттерн: мешей - %1, растянуты до %2%; треугольников - %3, кусков - %4.")
			.arg(bend.pattern_copies).arg(bend.pattern_fit * 100.0, 0, 'f', 1).arg(bend.triangles).arg(bend.piece_starts.size()));
	} else if (!grid.isEmpty())
	{
		stats_label_->setText(uiText("Grid: %1 rows along, %2 strips across, %3 triangles, %4 pieces.",
			"Сетка: рядов вдоль - %1, полос поперёк - %2, треугольников - %3, кусков - %4.")
			// The strips set in the field: the columns added for the vertex colors are not counted.
			.arg(grid.stations - 1).arg(settings.columns).arg(grid.numTriangles()).arg(grid.piece_starts.size()));
		if (settings.snap_to_ground)
		{
			stats_label_->setText(stats_label_->text() + QString::fromUtf8("\n") + (builder_->isGroundFromTerrain()
				? uiText("Ground: read from the Landscape Terrain (fast).", "Земля: берётся прямо из Landscape Terrain (быстро).")
				: uiText("Ground: rays onto the surfaces (slower; check only Terrain in Lay On for speed).",
					"Земля: лучи по поверхностям (медленнее; для скорости оставьте в «Класть на» только Terrain).")));
		}
	} else
		stats_label_->setText(QString());
	stats_label_->setVisible(!grid.isEmpty() || !bend.isEmpty());

	generate_button_->setText(uiText("Generate", "Сгенерировать"));
	generate_button_->setEnabled(has_road && (builder_->canGenerate() || bent));

	presets_->refresh();
	refresh_roads();

	QString status;
	if (has_road && builder_->getNumPoints() < 2)
		status = uiText("The road needs at least two points.", "Дороге нужно минимум две точки.");
	else if (has_road && bent && !builder_->getBendError().isEmpty())
		status = builder_->getBendError();
	else if (has_road && bent && !has_pattern)
	{
		status = uiText("Add the meshes to bend: select them in the Asset Browser and press Add Selected Assets; at least one of them must be a Pattern.",
			"Добавьте меши для изгиба: выделите их в Asset Browser и нажмите «Добавить выбранные ассеты»; хотя бы один должен быть «Паттерном».");
	}
	else if (builder_->isOutdated())
	{
		status = uiText("The mesh of the road was made for other points or settings: press Generate to update it.",
			"Меш дороги сделан для других точек или настроек: нажмите «Сгенерировать», чтобы обновить его.");
	}
	if (!message_.isEmpty())
		status += (status.isEmpty() ? QString() : QString::fromUtf8("\n")) + message_;
	status_label_->setText(status);
}

void RoadBuilderPage::refresh_view_items(bool colors)
{
	const bool has_colors = view_->findData(int(ROAD_VIEW_COLOR_R)) >= 0;
	if (has_colors == colors)
		return;

	view_items_changing_ = true;
	if (colors)
	{
		view_->addItem(uiText("Mask R", "Маска R"), int(ROAD_VIEW_COLOR_R));
		view_->addItem(uiText("Mask G", "Маска G"), int(ROAD_VIEW_COLOR_G));
		view_->addItem(uiText("Mask B", "Маска B"), int(ROAD_VIEW_COLOR_B));
		view_->addItem(uiText("Mask RGB", "Маска RGB"), int(ROAD_VIEW_COLOR_RGB));
		// The colors were shown before they went away: they come back.
		const int wanted = view_->findData(wanted_view_);
		if (wanted >= 0)
			view_->setCurrentIndex(wanted);
	} else
	{
		// The road has no colors to show: the grid instead, until it has them again.
		const int current = view_->currentData().toInt();
		if (current >= ROAD_VIEW_COLOR_R && current <= ROAD_VIEW_COLOR_RGB)
			view_->setCurrentIndex(view_->findData(int(ROAD_VIEW_GRID)));
		for (int view = ROAD_VIEW_COLOR_R; view <= ROAD_VIEW_COLOR_RGB; ++view)
			view_->removeItem(view_->findData(view));
	}
	view_items_changing_ = false;
}

int RoadBuilderPage::current_road_row() const
{
	const int id = builder_->getRoadId();
	for (int i = 0; i < roads_.size(); ++i)
		if (roads_[i].id == id) return i;
	return -1;
}

void RoadBuilderPage::rescan_roads()
{
	roads_ = builder_->findRoads();

	const QSignalBlocker blocker(roads_list_);
	roads_list_->clear();
	for (const RoadInfo &road : roads_)
	{
		QListWidgetItem *item = new QListWidgetItem(road_item_text(road));
		item->setData(Qt::UserRole, road.id);
		roads_list_->addItem(item);
	}
	if (roads_.isEmpty())
	{
		QListWidgetItem *item = new QListWidgetItem(uiText("No roads in the world.", "В мире нет дорог."));
		item->setFlags(Qt::NoItemFlags);
		roads_list_->addItem(item);
	}

	missing_road_id_ = builder_->getRoadId();
	for (const RoadInfo &road : roads_)
	{
		if (road.id == missing_road_id_)
			missing_road_id_ = 0;
	}

	const int rows = qBound(1, int(roads_.size()), MAX_VISIBLE_ROADS);
	const int row_height = qMax(roads_list_->sizeHintForRow(0), roads_list_->fontMetrics().height() + 2);
	const int list_height = rows * row_height + 2 * roads_list_->frameWidth();
	roads_list_->setFixedHeight(list_height);
	const int side = qMax(BUTTON_HEIGHT, (list_height - ROAD_ARROW_GAP) / 2);
	for (auto *button : {previous_road_, next_road_})
		button->setFixedSize(side, side);

	refresh_roads(false);
}

void RoadBuilderPage::refresh_roads(bool rescan_if_missing)
{
	const int current_id = builder_->getRoadId();

	const bool road_changed = shown_road_id_ != current_id;
	const bool road_gone = shown_road_id_ != 0 && current_id == 0;
	shown_road_id_ = current_id;
	if (road_gone && rescan_if_missing)
	{
		rescan_roads();
		return;
	}

	const int row = current_road_row();
	if (current_id != 0 && row < 0 && rescan_if_missing && current_id != missing_road_id_)
	{
		rescan_roads();
		return;
	}

	const bool can_switch = roads_.size() > 1 || (row < 0 && !roads_.isEmpty());
	previous_road_->setEnabled(can_switch);
	next_road_->setEnabled(can_switch);
	const QSignalBlocker blocker(roads_list_);
	roads_list_->setCurrentRow(row);
	if (row >= 0)
	{
		roads_[row].name = builder_->getRoadName();
		roads_[row].points = builder_->getNumPoints();
		roads_[row].pieces = builder_->getNumPieces();
		roads_list_->item(row)->setText(road_item_text(roads_[row]));
		if (road_changed || !rescan_if_missing)
			roads_list_->scrollToItem(roads_list_->item(row));
	}
}

void RoadBuilderPage::browse_folder()
{
	message_.clear();
	QString start = QDir::fromNativeSeparators(QString::fromUtf8(Unigine::Engine::get()->getDataPath()));
	const QString current = start + QLatin1Char('/') + builder_->getFolder();
	if (QDir(current).exists())
		start = current;

	const QString folder = QFileDialog::getExistingDirectory(this,
		uiText("Folder for the meshes of the road", "Папка для мешей дороги"), start);
	if (!folder.isEmpty())
		builder_->setFolderFromDisk(folder);
}

void RoadBuilderPage::generate()
{
	message_.clear();

	const int triangles = qMax(builder_->getGrid().numTriangles(), builder_->getBend().triangles);
	if (triangles > TRIANGLES_WARNING_COUNT)
	{
		const QMessageBox::StandardButton answer = QMessageBox::question(this,
			uiText("Generate", "Сгенерировать"),
			uiText("The road will have %1 triangles. Make the Step or the number of strips larger to have fewer. Continue?",
				"У дороги будет треугольников: %1. Чтобы их было меньше, увеличьте «Шаг вдоль» или уменьшите число полос. Продолжить?")
				.arg(triangles),
			QMessageBox::Yes | QMessageBox::No, QMessageBox::No);
		if (answer != QMessageBox::Yes)
			return;
	}

	QApplication::setOverrideCursor(Qt::WaitCursor);
	builder_->generate(resolution_->currentData().toInt());
	QApplication::restoreOverrideCursor();
}

} // namespace ArtistTool

#include "CollisionsPage.h"
#include "AssetField.h"
#include "ShapeDiagram.h"
#include "UiHelpers.h"

#include <editor/UnigineSelection.h>
#include <editor/UnigineSelector.h>
#include <editor/UnigineShortcutManager.h>
#include <editor/UnigineUndo.h>

#include <UnigineFileSystem.h>
#include <UnigineLog.h>
#include <UnigineObjects.h>
#include <UniginePhysics.h>
#include <UnigineWorld.h>

#include <QAbstractButton>
#include <QButtonGroup>
#include <QEvent>
#include <QFileInfo>
#include <QGridLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QIcon>
#include <QLabel>
#include <QPushButton>
#include <QSettings>
#include <QSlider>
#include <QSpinBox>
#include <QToolButton>
#include <QVBoxLayout>

#include <functional>

using namespace Unigine;
using ::UnigineEditor::Selection;
using ::UnigineEditor::SelectorNodes;
using ::UnigineEditor::Shortcut;
using ::UnigineEditor::ShortcutContext;
using ::UnigineEditor::ShortcutContextPtr;
using ::UnigineEditor::ShortcutManager;
using ::UnigineEditor::ShortcutPtr;
using ::UnigineEditor::Undo;

namespace ArtistTool
{

namespace
{

const char SETTINGS_ORGANIZATION[] = "zloy_pingvin";
const char SETTINGS_APPLICATION[] = "artist_tool";
const char SETTINGS_GROUP[] = "collisions";
const char SETTINGS_ASSET_GROUP[] = "collisions_asset";

const char SHORTCUT_CONTEXT[] = "artist_tool_collisions";
const char SHORTCUT_CREATE[] = "artist_tool_collisions_create";
const char SHORTCUT_REMOVE[] = "artist_tool_collisions_remove";

const int DEFAULT_BLOCKS_STEPS = 13;
const int DEFAULT_SPLIT_STEP = 50;

QPushButton *make_button(const QString &text, const char *icon, const QString &tooltip, bool main)
{
	QPushButton *button = new QPushButton(text);
	button->setIcon(QIcon(QString::fromUtf8(icon)));
	button->setIconSize(QSize(16, 16));
	button->setMinimumHeight(30);
	button->setFocusPolicy(Qt::NoFocus);
	button->setToolTip(tooltip);
	if (main)
		button->setProperty("artistAction", "primary");
	return button;
}

QLabel *make_wrapped_label()
{
	QLabel *label = new QLabel;
	label->setWordWrap(true);
	return label;
}

// The first selected node: the tools here work on one node.
NodePtr selected_node()
{
	const SelectorNodes *selector = Selection::getSelectorNodes();
	if (!selector || selector->empty())
		return NodePtr();
	return selector->getNodes()[0];
}

QString name_of(const NodePtr &node)
{
	const QString name = QString::fromUtf8(node->getName());
	const SelectorNodes *selector = Selection::getSelectorNodes();
	const int count = selector ? selector->getNodes().size() : 0;
	return count > 1 ? uiText("'%1' (the first of %2 selected)", "'%1' (первая из выделенных: %2)").arg(name).arg(count)
		: QString::fromUtf8("'%1'").arg(name);
}

} // namespace

CollisionsPage::CollisionsPage(QWidget *parent)
	: QWidget(parent)
{
	build_ui();
	load_settings();
	create_shortcuts();

	connect(Selection::instance(), &Selection::changed, this, [this]() { refresh(); });
	// What the page shows may be undone, or removed by hand.
	connect(Undo::instance(), &Undo::activity, this, [this]() { refresh(); });
	World::getEventPostWorldLoad().connect(connections_, [this](const char *) { refresh(); });
	World::getEventPostWorldClear().connect(connections_, [this](const char *) { refresh(); });
}

CollisionsPage::~CollisionsPage()
{
	save_settings();
	connections_.disconnectAll();
	if (ShortcutManager::hasContext(SHORTCUT_CONTEXT))
		ShortcutManager::removeContext(SHORTCUT_CONTEXT);
}

void CollisionsPage::build_ui()
{
	QVBoxLayout *layout = makeScrollablePage(this);

	// The modes above the description: its length differs per mode, the buttons would jump.
	layout->addWidget(build_mode_row());

	description_ = make_wrapped_label();
	layout->addWidget(description_);

	mode_groups_ = {build_copies_group(), build_normalize_group(), build_blocks_group(), build_split_group()};
	for (QWidget *group : mode_groups_)
		layout->addWidget(group);

	status_label_ = make_wrapped_label();
	layout->addWidget(status_label_);

	hotkeys_ = new QLabel(loc_.hotkeys(
		"Shift + S - Create\n"
		"Shift + D - Remove",
		"Shift + S - «[[Create|Создать]]»\n"
		"Shift + D - «[[Remove|Убрать]]»"));
	hotkeys_->setWordWrap(true);
	hotkeys_->setToolTip(loc_.tip(
		"They work while this tab is open: Shift + D is the Repeat Clone of the editor otherwise.\n"
		"The keys can be changed in Windows - Settings - Hotkeys.",
		"Работают, пока открыта эта вкладка: иначе Shift + D - это повтор клонирования в редакторе.\n"
		"Клавиши можно поменять в Windows - Settings - Hotkeys."));
	hotkeys_header_ = makeFramedSectionHeader(loc_.hotkeys("Hotkeys", "Горячие клавиши"), hotkeys_);
	layout->addLayout(framedSectionLayout(hotkeys_header_, hotkeys_));

	layout->addStretch(1);
}

QWidget *CollisionsPage::build_mode_row()
{
	QWidget *row = new QWidget;
	QHBoxLayout *layout = new QHBoxLayout(row);
	layout->setContentsMargins(0, 0, 0, 0);
	layout->setSpacing(3);

	struct ModeName
	{
		int id;
		QString name;
		const char *icon;
		QString tooltip;
	};
	const ModeName modes[] = {
		{MODE_COPIES, uiText("Clusters", "Кластеры"), ":/images/mods/icon_cluster_mode.png",
			loc_.tip("Shapes for every copy of a Mesh Cluster or a Mesh Clutter.", "Шейпы для каждой копии Mesh Cluster или Mesh Clutter.")},
		{MODE_NORMALIZE, uiText("Normalize", "Нормализация"), ":/images/tools/icon_scale.png",
			loc_.tip("A copy of a node with its scale put into the sizes of the shapes.", "Копия ноды, у которой масштаб переведён в размер шейпов.")},
		{MODE_BLOCKS, uiText("Blocks", "Блоки"), ":/images/icon_rectangle.png",
			loc_.tip("Shapes for a level built of blocks, by the names of the surfaces.", "Шейпы для уровня из блоков, по именам поверхностей.")},
		{MODE_SPLIT, uiText("Split / Unite", "Деление"), ":/images/icon_stack.png",
			loc_.tip("The shapes of all the clusters of the world, by the cells of a grid.", "Шейпы всех кластеров мира, по ячейкам сетки.")},
	};
	mode_ = new QButtonGroup(this);
	mode_->setExclusive(true);
	for (const ModeName &mode : modes)
	{
		QToolButton *button = new QToolButton;
		button->setText(mode.name);
		button->setIcon(QIcon(QString::fromUtf8(mode.icon)));
		button->setIconSize(QSize(16, 16));
		button->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
		button->setCheckable(true);
		button->setFocusPolicy(Qt::NoFocus);
		button->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
		button->setToolTip(mode.tooltip);
		button->setMinimumHeight(28);
		mode_->addButton(button, mode.id);
		layout->addWidget(button);
	}
	connect(mode_, &QButtonGroup::idClicked, this, [this](int) {
		status_label_->clear();
		apply_mode();
	});
	return row;
}

QWidget *CollisionsPage::build_copies_group()
{
	QGroupBox *group = new QGroupBox(uiText("Shapes for a Cluster or a Clutter", "Шейпы для кластера или клаттера"));
	QVBoxLayout *layout = new QVBoxLayout(group);

	copies_label_ = make_wrapped_label();
	layout->addWidget(copies_label_);

	const QString field_tooltip = loc_.tip(
		"The .node file whose objects have the shapes. Every copy gets all of them.",
		"Файл .node, у объектов которого есть шейпы. Каждая копия получает их все.");
	AssetField::Options options;
	options.tooltip = field_tooltip;
	options.dialog_title = uiText("Node file with the shapes", "Файл ноды с шейпами");
	options.filter = QString::fromUtf8(".node");
	options.icon = QString::fromUtf8(":/images/mods/icon_object_mode.png");
	options.show_tooltip = loc_.tip("Show the file in the Asset Browser.", "Показать файл в Asset Browser.");
	options.take_text = uiText("Use Selected", "Взять выделенный");
	options.take_tooltip = loc_.tip("Take the .node file selected in the Asset Browser.", "Взять файл .node, выделенный в Asset Browser.");
	shapes_field_ = new AssetField(options);
	shapes_field_->setIcon(kindIcon(PlaceableAsset::KIND_NODE_REFERENCE));
	shapes_field_->on_picked = [this](const Vector<UGUID> &guids) { take_shapes_asset(guids); };
	shapes_field_->on_show = [this]() {
		if (shapes_asset_.isValid() && !showInAssetBrowser(shapes_asset_))
		{
			CollisionReport report;
			report.level = CollisionReport::MSG_WARNING;
			report.text = uiText("The file is not found in the project.", "Файл не найден в проекте.");
			show_report(report);
		}
	};

	QHBoxLayout *field_row = new QHBoxLayout;
	QLabel *field_title = new QLabel(uiText("Shapes From", "Шейпы из"));
	field_title->setToolTip(field_tooltip);
	field_row->addWidget(field_title);
	field_row->addWidget(shapes_field_, 1);
	layout->addLayout(field_row);

	copies_create_ = make_button(uiText("Create Shapes", "Создать шейпы"), ":/images/icon_add.png",
		loc_.tip("Give every copy the shapes of the file. Can be undone with Ctrl+Z.",
			"Дать каждой копии шейпы из файла. Отменяется через Ctrl+Z."), true);
	copies_remove_ = make_button(uiText("Remove Shapes", "Убрать шейпы"), ":/images/icon_delete_trash.png",
		loc_.tip("Take away the body with all its shapes. Can be undone with Ctrl+Z.",
			"Убрать тело со всеми шейпами. Отменяется через Ctrl+Z."), false);
	QHBoxLayout *buttons = new QHBoxLayout;
	buttons->setSpacing(4);
	buttons->addWidget(copies_create_, 1);
	buttons->addWidget(copies_remove_);
	layout->addLayout(buttons);

	connect(copies_create_, &QPushButton::clicked, this, [this]() {
		show_report(CollisionShapes::createCopyShapes(selected_node(), shapes_asset_.path.get()));
	});
	connect(copies_remove_, &QPushButton::clicked, this, [this]() {
		show_report(CollisionShapes::removeCopyShapes(selected_node()));
	});
	return group;
}

QWidget *CollisionsPage::build_normalize_group()
{
	QGroupBox *group = new QGroupBox(uiText("Normalized Copy of a Node", "Нормализованная копия ноды"));
	QVBoxLayout *layout = new QVBoxLayout(group);

	normalize_label_ = make_wrapped_label();
	layout->addWidget(normalize_label_);

	normalize_create_ = make_button(uiText("Create Copy", "Создать копию"), ":/images/icon_add.png",
		loc_.tip("Make the copy and turn the node off. Can be undone with Ctrl+Z.",
			"Сделать копию и выключить ноду. Отменяется через Ctrl+Z."), true);
	normalize_refresh_ = make_button(uiText("Refresh", "Обновить"), ":/images/icon_revert.png",
		loc_.tip("Make the copy anew from the node as it is now.", "Сделать копию заново из ноды в её нынешнем виде."), false);
	normalize_remove_ = make_button(uiText("Remove Copy", "Убрать копию"), ":/images/icon_delete_trash.png",
		loc_.tip("Remove the copy and turn the node back on. Can be undone with Ctrl+Z.",
			"Убрать копию и снова включить ноду. Отменяется через Ctrl+Z."), false);
	QHBoxLayout *buttons = new QHBoxLayout;
	buttons->setSpacing(4);
	buttons->addWidget(normalize_create_, 1);
	buttons->addWidget(normalize_refresh_);
	buttons->addWidget(normalize_remove_);
	layout->addLayout(buttons);

	const auto create = [this]() {
		show_report(CollisionShapes::createNormalizedCopy(selected_node()));
	};
	connect(normalize_create_, &QPushButton::clicked, this, create);
	connect(normalize_refresh_, &QPushButton::clicked, this, create);
	connect(normalize_remove_, &QPushButton::clicked, this, [this]() {
		show_report(CollisionShapes::removeNormalizedCopy(selected_node()));
	});
	return group;
}

QWidget *CollisionsPage::build_blocks_group()
{
	QGroupBox *group = new QGroupBox(uiText("Level Built of Blocks", "Уровень из блоков"));
	QVBoxLayout *layout = new QVBoxLayout(group);

	blocks_label_ = make_wrapped_label();
	layout->addWidget(blocks_label_);

	const QString steps_tooltip = loc_.tip(
		"The shapes are grouped by the cells of a grid of this many steps along X and along Y.",
		"Шейпы группируются по ячейкам сетки: столько шагов по X и столько же по Y.");
	QSlider *slider = make_slider(blocks_steps_, 1, 100, steps_tooltip);
	QLabel *steps_title = new QLabel(uiText("Grid Steps", "Шагов сетки"));
	steps_title->setToolTip(steps_tooltip);
	QHBoxLayout *steps_row = new QHBoxLayout;
	steps_row->addWidget(shape_label(steps_title, ShapeDiagram::GridSteps));
	steps_row->addWidget(slider, 1);
	steps_row->addWidget(blocks_steps_);
	layout->addLayout(steps_row);

	blocks_create_ = make_button(uiText("Create Shapes", "Создать шейпы"), ":/images/icon_add.png",
		loc_.tip("Make the shapes in the child \"collisions\". Can be undone with Ctrl+Z.",
			"Сделать шейпы в дочерней ноде \"collisions\". Отменяется через Ctrl+Z."), true);
	blocks_remove_ = make_button(uiText("Remove Shapes", "Убрать шейпы"), ":/images/icon_delete_trash.png",
		loc_.tip("Remove the child \"collisions\". Can be undone with Ctrl+Z.",
			"Убрать дочернюю ноду \"collisions\". Отменяется через Ctrl+Z."), false);
	QHBoxLayout *buttons = new QHBoxLayout;
	buttons->setSpacing(4);
	buttons->addWidget(blocks_create_, 1);
	buttons->addWidget(blocks_remove_);
	layout->addLayout(buttons);

	connect(blocks_create_, &QPushButton::clicked, this, [this]() {
		show_report(CollisionShapes::createBlockShapes(CollisionShapes::blocksRoot(), blocks_steps_->value()));
	});
	connect(blocks_remove_, &QPushButton::clicked, this, [this]() {
		show_report(CollisionShapes::removeBlockShapes(CollisionShapes::blocksRoot()));
	});
	return group;
}

QWidget *CollisionsPage::build_split_group()
{
	QGroupBox *group = new QGroupBox(uiText("All Clusters of the World", "Все кластеры мира"));
	QVBoxLayout *layout = new QVBoxLayout(group);

	const QString step_tooltip = loc_.tip(
		"The size of a cell of the grid, in units.",
		"Размер ячейки сетки, в юнитах.");
	QSlider *slider = make_slider(split_step_, 10, 200, step_tooltip);
	QLabel *step_title = new QLabel(uiText("Split Step", "Шаг деления"));
	step_title->setToolTip(step_tooltip);
	QHBoxLayout *step_row = new QHBoxLayout;
	step_row->addWidget(shape_label(step_title, ShapeDiagram::SplitStep));
	step_row->addWidget(slider, 1);
	step_row->addWidget(split_step_);
	layout->addLayout(step_row);

	split_button_ = make_button(uiText("Split All", "Разделить все"), ":/images/icon_stack.png",
		loc_.tip("The shapes of every cluster go to its dummy children, a child per cell.\n"
			"The selection is cleared. Can be undone with Ctrl+Z.",
			"Шейпы каждого кластера переходят в его дочерние dummy-объекты, по одному на ячейку.\n"
			"Выделение снимается. Отменяется через Ctrl+Z."), true);
	unite_button_ = make_button(uiText("Unite All", "Объединить все"), ":/images/icon_add.png",
		loc_.tip("The shapes of those children go back to the body of the cluster.\n"
			"The selection is cleared. Can be undone with Ctrl+Z.",
			"Шейпы этих дочерних объектов возвращаются в тело кластера.\n"
			"Выделение снимается. Отменяется через Ctrl+Z."), false);
	QHBoxLayout *buttons = new QHBoxLayout;
	buttons->setSpacing(4);
	buttons->addWidget(split_button_, 1);
	buttons->addWidget(unite_button_, 1);
	layout->addLayout(buttons);

	connect(split_button_, &QPushButton::clicked, this, [this]() {
		show_report(CollisionShapes::splitClusters(float(split_step_->value())));
	});
	connect(unite_button_, &QPushButton::clicked, this, [this]() {
		show_report(CollisionShapes::uniteClusters());
	});
	return group;
}

QSlider *CollisionsPage::make_slider(QSpinBox *&box, int minimum, int maximum, const QString &tooltip)
{
	box = new QSpinBox;
	box->setRange(minimum, maximum);
	box->setToolTip(tooltip);
	box->setFocusPolicy(Qt::StrongFocus);
	box->installEventFilter(this);
	enableSpinBoxDrag(box);

	QSlider *slider = new QSlider(Qt::Horizontal);
	slider->setRange(minimum, maximum);
	slider->setFocusPolicy(Qt::NoFocus);
	slider->setToolTip(tooltip);
	slider->installEventFilter(this);
	connect(slider, &QSlider::valueChanged, box, &QSpinBox::setValue);
	connect(box, &QSpinBox::valueChanged, slider, &QSlider::setValue);
	return slider;
}

bool CollisionsPage::eventFilter(QObject *watched, QEvent *event)
{
	// The wheel scrolls the page, it does not change the field that happens to be under the mouse.
	if (event->type() == QEvent::Wheel)
	{
		const QWidget *widget = qobject_cast<QWidget *>(watched);
		if (widget && !widget->hasFocus())
		{
			event->ignore();
			return true;
		}
	}
	return QWidget::eventFilter(watched, event);
}

void CollisionsPage::showEvent(QShowEvent *event)
{
	QWidget::showEvent(event);
	update_shortcuts_active();
	refresh();
}

void CollisionsPage::hideEvent(QHideEvent *event)
{
	QWidget::hideEvent(event);
	update_shortcuts_active();
	save_settings();
}

void CollisionsPage::load_settings()
{
	QSettings settings(QString::fromUtf8(SETTINGS_ORGANIZATION), QString::fromUtf8(SETTINGS_APPLICATION));
	settings.beginGroup(QString::fromUtf8(SETTINGS_GROUP));
	QAbstractButton *mode_button = mode_->button(settings.value("mode", int(MODE_COPIES)).toInt());
	if (!mode_button)
		mode_button = mode_->button(MODE_COPIES);
	mode_button->setChecked(true);
	blocks_steps_->setValue(settings.value("blocks_steps", DEFAULT_BLOCKS_STEPS).toInt());
	split_step_->setValue(settings.value("split_step", DEFAULT_SPLIT_STEP).toInt());
	hotkeys_header_->setChecked(settings.value("hotkeys_expanded", true).toBool());
	settings.endGroup();

	// The file is of this project.
	shapes_asset_ = PlaceableAsset();
	QSettings project_settings(QString::fromUtf8(SETTINGS_ORGANIZATION), QString::fromUtf8(SETTINGS_APPLICATION));
	beginProjectGroup(project_settings, SETTINGS_ASSET_GROUP, {});
	const QString file = project_settings.value("shapes_file").toString();
	if (!file.isEmpty())
	{
		Vector<UGUID> guids;
		guids.append(FileSystem::getGUID(file.toUtf8().constData()));
		PlaceableAsset asset;
		if (guids[0].isValid() && resolveSelection(guids, asset)
			&& (asset.kind == PlaceableAsset::KIND_NODE_REFERENCE || asset.kind == PlaceableAsset::KIND_MODEL))
			shapes_asset_ = asset;
	}
	show_shapes_asset();
	apply_mode();
}

void CollisionsPage::save_settings() const
{
	QSettings settings(QString::fromUtf8(SETTINGS_ORGANIZATION), QString::fromUtf8(SETTINGS_APPLICATION));
	settings.beginGroup(QString::fromUtf8(SETTINGS_GROUP));
	settings.setValue("mode", mode_->checkedId());
	settings.setValue("blocks_steps", blocks_steps_->value());
	settings.setValue("split_step", split_step_->value());
	settings.setValue("hotkeys_expanded", hotkeys_header_->isChecked());
	settings.endGroup();

	QSettings project_settings(QString::fromUtf8(SETTINGS_ORGANIZATION), QString::fromUtf8(SETTINGS_APPLICATION));
	beginProjectGroup(project_settings, SETTINGS_ASSET_GROUP, {});
	project_settings.setValue("shapes_file", QString::fromUtf8(shapes_asset_.path.get()));
}

void CollisionsPage::resetSettings()
{
	QSettings settings(QString::fromUtf8(SETTINGS_ORGANIZATION), QString::fromUtf8(SETTINGS_APPLICATION));
	settings.remove(QString::fromUtf8(SETTINGS_GROUP));
	removeProjectSettings(settings, SETTINGS_ASSET_GROUP, {});
	status_label_->clear();

	// With nothing remembered every value is loaded as its default.
	load_settings();
}

void CollisionsPage::create_shortcuts()
{
	// The editor has Shift + D for itself, and at the same priority both would do their work at
	// once. So a priority above its nodes and hierarchy (0 and 1), and active only while the tab is
	// open. The editor keeps the keys the user gives it, so the defaults are set only while there
	// are none.
	ShortcutContextPtr context = ShortcutManager::hasContext(SHORTCUT_CONTEXT)
		? ShortcutManager::getContext(SHORTCUT_CONTEXT)
		: ShortcutManager::createContext(SHORTCUT_CONTEXT, "Artist Tools: Collisions", ShortcutContext::TYPE_SHARED, 2);
	if (!context)
		return;

	const auto add_shortcut = [&](const char *id, const QString &title, Input::KEY key, const std::function<void()> &pressed) {
		ShortcutPtr shortcut = context->hasShortcut(id) ? context->getShortcut(id) : context->createShortcut(id);
		if (!shortcut)
			return;
		shortcut->setTitle(title.toUtf8().constData());
		if (shortcut->getKey() == Input::KEY_UNKNOWN && shortcut->getModifierMask() == 0)
		{
			shortcut->setKey(key);
			shortcut->setModifierMask(Shortcut::MODIFIER_MASK_SHIFT);
		}
		shortcut->setEnabled(true);
		shortcut->getEventPressed().connect(connections_, [pressed]() { pressed(); });
	};
	add_shortcut(SHORTCUT_CREATE, uiText("Collisions: Create", "Коллизии: создать"), Input::KEY_S, [this]() { press_create(); });
	add_shortcut(SHORTCUT_REMOVE, uiText("Collisions: Remove", "Коллизии: убрать"), Input::KEY_D, [this]() { press_remove(); });
	context->setEnabled(true);
	update_shortcuts_active();
}

void CollisionsPage::update_shortcuts_active()
{
	if (!ShortcutManager::hasContext(SHORTCUT_CONTEXT))
		return;
	ShortcutManager::getContext(SHORTCUT_CONTEXT)->setActive(isVisible() && mode_->checkedId() != MODE_SPLIT);
}

void CollisionsPage::press_create()
{
	switch (mode_->checkedId())
	{
		case MODE_COPIES: copies_create_->click(); break;
		case MODE_NORMALIZE: normalize_create_->click(); break;
		case MODE_BLOCKS: blocks_create_->click(); break;
		default: break;
	}
}

void CollisionsPage::press_remove()
{
	switch (mode_->checkedId())
	{
		case MODE_COPIES: copies_remove_->click(); break;
		case MODE_NORMALIZE: normalize_remove_->click(); break;
		case MODE_BLOCKS: blocks_remove_->click(); break;
		default: break;
	}
}

void CollisionsPage::apply_mode()
{
	const int mode = mode_->checkedId();
	for (int i = 0; i < mode_groups_.size(); ++i)
		mode_groups_[i]->setVisible(i == mode);

	const bool has_hotkeys = mode != MODE_SPLIT;
	hotkeys_header_->setVisible(has_hotkeys);
	hotkeys_->setVisible(has_hotkeys && hotkeys_header_->isChecked());

	switch (mode)
	{
		case MODE_COPIES:
			description_->setText(uiText(
				"Gives every copy of the selected Mesh Cluster or Mesh Clutter the shapes of a .node file. "
				"The scale of a copy goes into the sizes of its shapes.",
				"Даёт каждой копии выделенного Mesh Cluster или Mesh Clutter шейпы из файла .node. "
				"Масштаб копии переходит в размер её шейпов."));
			break;
		case MODE_NORMALIZE:
			description_->setText(uiText(
				"A body knows no scale. Next to the selected node a copy appears with the scale put into the "
				"sizes of the shapes, and the node itself is turned off. Only the parts that have shapes are copied.",
				"Тело не знает масштаба. Рядом с выделенной нодой появляется копия, у которой масштаб переведён в "
				"размер шейпов, а сама нода выключается. Копируются только части, у которых есть шейпы."));
			break;
		case MODE_BLOCKS:
			description_->setText(uiText(
				"For a level built of blocks: the objects under the node \"build\" get shapes by the names of "
				"their surfaces - box, capsule, cylinder. The pivot of an object must be in the middle of its mesh.",
				"Для уровня из блоков: объекты под нодой \"build\" получают шейпы по именам своих поверхностей - "
				"box, capsule, cylinder. Опорная точка объекта должна быть в середине его меша."));
			break;
		default:
			description_->setText(uiText(
				"Goes through all the Mesh Clusters of the world: the shapes of a body are divided by the cells "
				"of a grid into dummy children of the cluster, and united back.",
				"Обходит все Mesh Cluster мира: шейпы тела делятся по ячейкам сетки на дочерние dummy-объекты "
				"кластера и объединяются обратно."));
			break;
	}

	update_shortcuts_active();
	refresh();
}

void CollisionsPage::refresh()
{
	if (!isVisible())
		return;

	const bool world = World::isLoaded();
	const NodePtr node = world ? selected_node() : NodePtr();
	const QString no_world = uiText("The world is not loaded.", "Мир не загружен.");

	switch (mode_->checkedId())
	{
		case MODE_COPIES:
		{
			const bool is_copies = CollisionShapes::isCopiesNode(node);
			const BodyPtr body = is_copies ? checked_ptr_cast<Object>(node)->getBody() : BodyPtr();
			QString text;
			if (!world)
				text = no_world;
			else if (!is_copies)
				text = uiText("Select a Mesh Cluster or a Mesh Clutter in the World Hierarchy.", "Выделите Mesh Cluster или Mesh Clutter в World Hierarchy.");
			else if (body)
				text = uiText("%1 has a body, shapes: %2.", "У %1 есть тело, шейпов: %2.").arg(name_of(node)).arg(body->getNumShapes());
			else if (node->getType() == Node::OBJECT_MESH_CLUSTER)
				text = uiText("%1 has no shapes yet. Meshes: %2.", "У %1 пока нет шейпов. Мешей: %2.")
					.arg(name_of(node)).arg(checked_ptr_cast<ObjectMeshCluster>(node)->getNumMeshes());
			else
				text = uiText("%1 has no shapes yet.", "У %1 пока нет шейпов.").arg(name_of(node));
			if (is_copies && !body && !shapes_asset_.isValid())
				text += QLatin1Char(' ') + uiText("Pick the .node file with the shapes.", "Выберите файл .node с шейпами.");
			copies_label_->setText(text);
			copies_create_->setEnabled(is_copies && !body && shapes_asset_.isValid());
			copies_remove_->setEnabled(is_copies && body);
			break;
		}
		case MODE_NORMALIZE:
		{
			const NodePtr copy = CollisionShapes::normalizedCopy(node);
			QString text;
			if (!world)
				text = no_world;
			else if (!node)
				text = uiText("Select a node in the World Hierarchy.", "Выделите ноду в World Hierarchy.");
			else if (copy)
				text = uiText("%1 has a normalized copy: '%2'.", "У %1 есть нормализованная копия: '%2'.")
					.arg(name_of(node), QString::fromUtf8(copy->getName()));
			else
				text = uiText("%1 has no normalized copy yet.", "У %1 пока нет нормализованной копии.").arg(name_of(node));
			normalize_label_->setText(text);
			normalize_create_->setEnabled(node && !copy);
			normalize_refresh_->setEnabled(bool(copy));
			normalize_remove_->setEnabled(bool(copy));
			break;
		}
		case MODE_BLOCKS:
		{
			const NodePtr root = world ? CollisionShapes::blocksRoot() : NodePtr();
			const NodePtr collisions = CollisionShapes::blocksCollisions(root);
			QString text;
			if (!world)
				text = no_world;
			else if (!root)
				text = uiText("There is no node \"build\" in the world.", "В мире нет ноды \"build\".");
			else if (collisions)
				text = uiText("The shapes are made: node \"collisions\" under \"build\".", "Шейпы сделаны: нода \"collisions\" под \"build\".");
			else
				text = uiText("Node \"build\" has no shapes yet.", "У ноды \"build\" пока нет шейпов.");
			blocks_label_->setText(text);
			blocks_create_->setEnabled(root && !collisions);
			blocks_remove_->setEnabled(root && collisions);
			break;
		}
		default:
			split_button_->setEnabled(world);
			unite_button_->setEnabled(world);
			break;
	}
}

void CollisionsPage::show_report(const CollisionReport &report)
{
	refresh();
	const char *color = "";
	switch (report.level)
	{
		case CollisionReport::MSG_SUCCESS: color = "color: #6cc070;"; break;
		case CollisionReport::MSG_WARNING: color = "color: #e0a030;"; break;
		case CollisionReport::MSG_ERROR: color = "color: #e05555;"; break;
		default: break;
	}
	status_label_->setStyleSheet(QString::fromUtf8(color));
	status_label_->setText(report.text);

	const QByteArray text = report.text.toUtf8();
	switch (report.level)
	{
		case CollisionReport::MSG_WARNING: Log::warning("Artist Tools, Collisions: %s\n", text.constData()); break;
		case CollisionReport::MSG_ERROR: Log::error("Artist Tools, Collisions: %s\n", text.constData()); break;
		default: Log::message("Artist Tools, Collisions: %s\n", text.constData()); break;
	}
}

void CollisionsPage::take_shapes_asset(const Vector<UGUID> &guids)
{
	PlaceableAsset asset;
	if (!resolveSelection(guids, asset)
		|| (asset.kind != PlaceableAsset::KIND_NODE_REFERENCE && asset.kind != PlaceableAsset::KIND_MODEL))
	{
		CollisionReport report;
		report.level = CollisionReport::MSG_WARNING;
		report.text = guids.empty() ? uiText("Select a .node file in the Asset Browser first.", "Сначала выделите файл .node в Asset Browser.")
			: uiText("That is not a .node file.", "Это не файл .node.");
		show_report(report);
		return;
	}
	shapes_asset_ = asset;
	show_shapes_asset();
	save_settings();
	status_label_->clear();
	refresh();
}

void CollisionsPage::show_shapes_asset()
{
	const bool is_set = shapes_asset_.isValid();
	shapes_field_->setValue(is_set ? QFileInfo(shapes_asset_.name).completeBaseName() : uiText("Not chosen", "Не выбран"), is_set);
	shapes_field_->setShowEnabled(is_set);
}

} // namespace ArtistTool

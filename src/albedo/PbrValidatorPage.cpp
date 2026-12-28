#include "PbrValidatorPage.h"

#include "AlbedoOptions.h"
#include "AlbedoScan.h"
#include "Localization.h"
#include "UiHelpers.h"
#include "ViewportPicking.h"

#include <editor/UnigineActions.h>
#include <editor/UnigineSelector.h>

#include <UnigineNode.h>
#include <UnigineWorld.h>

#include <QAction>
#include <QApplication>
#include <QBrush>
#include <QCheckBox>
#include <QGridLayout>
#include <QGroupBox>
#include <QToolButton>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QIcon>
#include <QLabel>
#include <QMenu>
#include <QPixmap>
#include <QPushButton>
#include <QTimer>
#include <QTreeWidget>
#include <QVBoxLayout>

#include <algorithm>
#include <cmath>
#include <utility>
#include <vector>

using namespace Unigine;

namespace ArtistTool
{

namespace
{

const QColor COLOR_BAD(230, 110, 110);
const QColor COLOR_WARN(220, 180, 90);
const QColor COLOR_SKIPPED(150, 150, 150);
const QColor COLOR_OK(140, 210, 140);

const int ROLE_NODES = Qt::UserRole;
// The object of the row the camera flies to next.
const int ROLE_NEXT = Qt::UserRole + 1;

QIcon swatch_icon(const QColor &color)
{
	QPixmap pixmap(14, 14);
	pixmap.fill(color);
	return QIcon(pixmap);
}

QColor status_color(Albedo::Status status)
{
	switch (status)
	{
		case Albedo::STATUS_BAD: return COLOR_BAD;
		case Albedo::STATUS_WARN: return COLOR_WARN;
		case Albedo::STATUS_SKIPPED: return COLOR_SKIPPED;
		default: return COLOR_OK;
	}
}

// Focus of the editor (Edit > Focus, F): the camera flies to the selection.
void focus_editor_camera()
{
	for (QWidget *widget : QApplication::topLevelWidgets())
	{
		for (QAction *action : widget->findChildren<QAction *>(QString::fromUtf8("focusSelected")))
		{
			action->trigger();
			return;
		}
	}
}

} // namespace

PbrValidatorPage::PbrValidatorPage(const std::shared_ptr<AlbedoOptions> &options, QWidget *parent)
	: QWidget(parent)
	, options_(options)
	, highlight_(std::make_unique<Albedo::Highlight>())
{
	const Localization loc;
	QVBoxLayout *layout = new QVBoxLayout(this);
	layout->setSpacing(6);

	QLabel *description = new QLabel(uiText(
		"Checks the albedo against the rules of the Substance PBR Guide: right in the viewport, "
		"and as a list of the materials on the screen.",
		"Проверяет альбедо по правилам Substance PBR Guide: прямо во вьюпорте и списком "
		"материалов на экране."));
	description->setWordWrap(true);
	layout->addWidget(description);

	// The check: the rules, what is skipped, the highlight and the list.
	QGroupBox *check_group = new QGroupBox(uiText("Check", "Проверка"));
	QGridLayout *grid = new QGridLayout(check_group);
	grid->setColumnStretch(1, 1);

	const QString rules_tooltip = loc.tip(
		"The brightness the albedo should have, by the Substance PBR Guide.\n"
		"Tolerant - non-metals 30-240, metals from 180.\n"
		"Strict - non-metals 50-240, metals from 180.\n"
		"The Color Measure tab uses the same rules.",
		"Какой яркости должно быть альбедо, по Substance PBR Guide.\n"
		"[[Tolerant 30-240|Мягко 30-240]] - неметаллы 30-240, металлы от 180.\n"
		"[[Strict 50-240|Строго 50-240]] - неметаллы 50-240, металлы от 180.\n"
		"Вкладка «[[Color Measure|Измерение цвета]]» берёт те же правила.");
	QLabel *rules_label = new QLabel(uiText("Rules", "Правила"));
	rules_label->setToolTip(rules_tooltip);
	grid->addWidget(rules_label, 1, 0);
	AlbedoRulesButtons *rules = new AlbedoRulesButtons(options_);
	for (QToolButton *button : rules->buttons())
		button->setToolTip(rules_tooltip);
	QHBoxLayout *rules_row = new QHBoxLayout;
	rules_row->addWidget(rules);
	rules_row->addStretch(1);
	grid->addLayout(rules_row, 1, 1);

	skip_wet_box_ = new QCheckBox(uiText("Skip Water And Wet", "Без воды и мокрого"));
	skip_wet_box_->setChecked(options_->skipWet());
	skip_wet_box_->setToolTip(loc.tip(
		"Water and wet surfaces are dark on purpose: a glossy non-metal (roughness under 0.2) "
		"is not checked by the highlight and the pipette.",
		"Вода и мокрое темнеют специально: гладкий неметалл (шероховатость меньше 0.2) "
		"подсветка и пипетка не проверяют."));
	connect(skip_wet_box_, &QCheckBox::toggled, this, [this](bool on) { options_->setSkipWet(on); });
	grid->addWidget(skip_wet_box_, 2, 0, 1, 2);

	highlight_box_ = new QCheckBox(uiText("Highlight In Viewport (red - too bright, blue - too dark)",
		"Подсветка во вьюпорте (красный - светло, синий - темно)"));
	highlight_box_->setToolTip(loc.tip(
		"Stripes over the wrong albedo in the viewport. Off while the world is saved.",
		"Полоски поверх неправильного альбедо во вьюпорте. При сохранении мира снимаются."));
	connect(highlight_box_, &QCheckBox::toggled, this, [this](bool on) {
		if (!highlight_->setEnabled(on))
		{
			summary_->setText(uiText("The highlight material is not found: ", "Не найден материал подсветки: ")
				+ QString::fromUtf8("data/plugins/zloy_pingvin/artist_tool/materials/albedo_check.basemat"));
			const QSignalBlocker block(highlight_box_);
			highlight_box_->setChecked(false);
		}
	});
	grid->addWidget(highlight_box_, 3, 0, 1, 2);

	QPushButton *check = new QPushButton(uiText("Check Visible", "Проверить видимое"));
	check->setMinimumHeight(30);
	check->setProperty("artistAction", "primary");
	check->setToolTip(loc.tip(
		"Lists the materials of the objects the viewport shows now, the worst first.",
		"Список материалов объектов, видимых сейчас во вьюпорте, худшие сверху."));
	connect(check, &QPushButton::clicked, this, [this]() { check_visible(); });
	grid->addWidget(check, 0, 0, 1, 2);
	layout->addWidget(check_group);

	QGroupBox *list_group = new QGroupBox(uiText("Materials", "Материалы"));
	QVBoxLayout *list_layout = new QVBoxLayout(list_group);
	summary_ = new QLabel(uiText("Not checked yet.", "Ещё не проверено."));
	summary_->setWordWrap(true);
	list_layout->addWidget(summary_);

	materials_ = new QTreeWidget;
	materials_->setRootIsDecorated(false);
	// Striped rows, like the other lists of the plugin.
	materials_->setAlternatingRowColors(true);
	materials_->setHeaderLabels({uiText("Material", "Материал"), uiText("Brightness", "Яркость"),
		uiText("Result", "Результат"), uiText("Objects", "Объекты")});
	for (int c = 0; c < 3; ++c)
		materials_->header()->setSectionResizeMode(c, QHeaderView::ResizeToContents);
	materials_->setToolTip(loc.tip(
		"Double-click - fly to an object of the material, the nearest first; again - the next one.\n"
		"Right click - select all its objects.",
		"Двойной клик - перелёт к объекту с этим материалом, сначала к ближайшему; ещё раз - к следующему.\n"
		"Правый клик - выделить все его объекты."));
	connect(materials_, &QTreeWidget::itemDoubleClicked, this,
		[this](QTreeWidgetItem *item, int) { fly_to_next(item); });
	materials_->setContextMenuPolicy(Qt::CustomContextMenu);
	connect(materials_, &QTreeWidget::customContextMenuRequested, this, [this](const QPoint &position) {
		QTreeWidgetItem *item = materials_->itemAt(position);
		if (!item)
			return;
		auto *menu = new QMenu(this);
		connect(menu, &QMenu::aboutToHide, menu, &QObject::deleteLater);
		const int count = item->data(0, ROLE_NODES).toList().size();
		QAction *select_all = menu->addAction(uiText("Select All Objects (%1)", "Выделить все объекты (%1)").arg(count));
		QAction *fly = menu->addAction(uiText("Fly to Next Object", "Перелёт к следующему объекту"));
		const auto generation = report_generation_;
		connect(menu, &QMenu::triggered, this, [this, item, generation, select_all, fly](QAction *chosen) {
			if (generation != report_generation_) return;
			if (chosen == select_all) select_objects(item);
			else if (chosen == fly) fly_to_next(item);
		});
		menu->popup(materials_->viewport()->mapToGlobal(position));
	});
	World::getEventPreWorldClear().connect(world_connections_, [this](const char *) { clear_report(); });
	list_layout->addWidget(materials_, 1);
	layout->addWidget(list_group, 1);

	highlight_->setSkipWet(options_->skipWet());
	highlight_->setLimits(options_->limits());
	listener_ = options_->listen([this]() {
		highlight_->setSkipWet(options_->skipWet());
		highlight_->setLimits(options_->limits());
		if (skip_wet_box_->isChecked() != options_->skipWet())
		{
			const QSignalBlocker block(skip_wet_box_);
			skip_wet_box_->setChecked(options_->skipWet());
		}
		if (checked_once_)
			check_visible();
	});
}

PbrValidatorPage::~PbrValidatorPage()
{
	options_->unlisten(listener_);
	stop();
}

void PbrValidatorPage::clear_report()
{
	++report_generation_;
	checked_once_ = false;
	materials_->clear();
	summary_->clear();
}

void PbrValidatorPage::check_visible()
{
	++report_generation_;
	materials_->clear();
	std::vector<Albedo::Report> reports;
	if (!Albedo::checkViewport(options_->limits(), reports))
	{
		summary_->setText(uiText("No viewport camera found.", "Камера вьюпорта не найдена."));
		return;
	}
	checked_once_ = true;

	int bad = 0;
	int warn = 0;
	for (const Albedo::Report &r : reports)
	{
		if (r.status == Albedo::STATUS_BAD)
			++bad;
		else if (r.status == Albedo::STATUS_WARN)
			++warn;

		QTreeWidgetItem *item = new QTreeWidgetItem(materials_);
		item->setText(0, r.name);
		if (r.average.isValid())
		{
			item->setText(1, QString::number(int(std::lround(r.brightness))));
			item->setIcon(1, swatch_icon(r.average));
		}
		item->setText(2, r.verdict);
		item->setForeground(2, QBrush(status_color(r.status)));

		const NodePtr first = r.node_ids.empty() ? NodePtr() : World::getNodeByID(r.node_ids.front());
		QString users = first ? QString::fromUtf8(first->getName()) : QString();
		if (r.node_ids.size() > 1)
			users += uiText("  +%1 more", "  +ещё %1").arg(int(r.node_ids.size()) - 1);
		item->setText(3, users);

		QVariantList ids;
		for (int id : r.node_ids)
			ids.append(id);
		item->setData(0, ROLE_NODES, ids);

		QString tip = uiText("Texture: %1", "Текстура: %1")
			.arg(r.texture.isEmpty() ? uiText("none, color only", "нет, только цвет") : r.texture);
		if (r.status != Albedo::STATUS_SKIPPED)
		{
			tip += uiText("\nMetal: %1%\nToo dark: %2%\nToo bright: %3%",
				"\nМеталл: %1%\nСлишком тёмного: %2%\nСлишком светлого: %3%")
				.arg(int(r.metal_share * 100.0f + 0.5f))
				.arg(int(r.dark_share * 100.0f + 0.5f))
				.arg(int(r.bright_share * 100.0f + 0.5f));
		}
		for (int c = 0; c < 4; ++c)
			item->setToolTip(c, tip);
	}

	if (reports.empty())
	{
		summary_->setText(uiText("No materials with albedo in the viewport.", "Во вьюпорте нет материалов с альбедо."));
		return;
	}
	summary_->setText(uiText("%1 material(s): %2 wrong, %3 worth a look.",
		"Материалов: %1, неправильных: %2, стоит посмотреть: %3.")
		.arg(int(reports.size())).arg(bad).arg(warn));
}

void PbrValidatorPage::fly_to_next(QTreeWidgetItem *item)
{
	if (!item)
		return;
	QVariantList ids = item->data(0, ROLE_NODES).toList();
	int next = item->data(0, ROLE_NEXT).toInt();
	// The first time: the objects in the order of their distance from the camera.
	if (next == 0)
	{
		const Math::Vec3 camera = viewportCameraPosition();
		std::vector<std::pair<double, int>> order;
		for (const QVariant &id : ids)
		{
			const NodePtr node = World::getNodeByID(id.toInt());
			if (node && isNodeAlive(node))
				order.emplace_back(double(Math::length(node->getWorldPosition() - camera)), id.toInt());
		}
		std::sort(order.begin(), order.end());
		ids.clear();
		for (const auto &entry : order)
			ids.append(entry.second);
		item->setData(0, ROLE_NODES, ids);
	}
	if (ids.isEmpty())
		return;
	// Nodes can disappear between two uses of Fly to Next. Skip stale
	// entries in the same invocation, without advancing past a live one.
	NodePtr node;
	for (int left = ids.size(); left > 0; --left)
	{
		next %= ids.size();
		node = World::getNodeByID(ids.at(next).toInt());
		if (isNodeAlive(node))
			break;
		++next;
	}
	if (!isNodeAlive(node)) return;
	item->setData(0, ROLE_NEXT, (next + 1) % ids.size());

	Vector<NodePtr> nodes;
	nodes.append(node);
	::UnigineEditor::SelectionAction::applySelection(::UnigineEditor::SelectorNodes::createObjectsSelector(nodes));
	// After the editor has taken the selection.
	QTimer::singleShot(0, this, [this, generation = report_generation_] {
		if (generation == report_generation_) focus_editor_camera();
	});
	summary_->setText(uiText("%1: object %2 of %3 - %4", "%1: объект %2 из %3 - %4").arg(item->text(0)).arg(next + 1)
		.arg(ids.size()).arg(QString::fromUtf8(node->getName())));
}

void PbrValidatorPage::select_objects(QTreeWidgetItem *item)
{
	if (!item)
		return;
	Vector<NodePtr> nodes;
	for (const QVariant &id : item->data(0, ROLE_NODES).toList())
	{
		const NodePtr node = World::getNodeByID(id.toInt());
		if (isNodeAlive(node))
			nodes.append(node);
	}
	if (nodes.empty())
		return;
	::UnigineEditor::SelectionAction::applySelection(::UnigineEditor::SelectorNodes::createObjectsSelector(nodes));
}

void PbrValidatorPage::windowClosed()
{
	highlight_box_->setChecked(false);
}

void PbrValidatorPage::stop()
{
	world_connections_.disconnectAll();
	if (highlight_)
		highlight_->setEnabled(false);
}

} // namespace ArtistTool

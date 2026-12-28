#include "ColorMeasurePage.h"

#include "AlbedoData.h"
#include "AlbedoOptions.h"
#include "Localization.h"
#include "UiHelpers.h"

#include <UnigineLog.h>

#include <QBrush>
#include <QButtonGroup>
#include <QFont>
#include <QFrame>
#include <QGridLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QIcon>
#include <QLabel>
#include <QLineEdit>
#include <QPainter>
#include <QPixmap>
#include <QPushButton>
#include <QSet>
#include <QSettings>
#include <QToolButton>
#include <QTreeWidget>
#include <QTreeWidgetItemIterator>
#include <QVBoxLayout>

#include <cmath>

using namespace Unigine;

namespace ArtistTool
{

namespace
{

// 2 pixels around the clicked one: 5 x 5.
const int AVERAGE_RADIUS = 2;

// The same as on the Object Measure page.
const int BUTTON_HEIGHT = 30;
const QSize BUTTON_ICON_SIZE(16, 16);

const QColor COLOR_BAD(230, 110, 110);
const QColor COLOR_WARN(220, 180, 90);
const QColor COLOR_SKIPPED(150, 150, 150);
const QColor COLOR_OK(140, 210, 140);
// The reference closest to the picked albedo, and the others close to it.
const QColor COLOR_CLOSEST(60, 100, 60);
const QColor COLOR_CLOSE(48, 68, 48);
// The name of the pinned material in the list.
const QColor COLOR_PINNED(110, 170, 255);
// Close: this much brightness apart, a metal - this far by its color.
const float CLOSE_BRIGHTNESS = 10.0f;
const float CLOSE_METAL_COLOR = 20.0f;

const int ROLE_REFERENCE = Qt::UserRole + 1;
// A branch: the key its open state is kept by, and its name without the marks of the close rows.
const int ROLE_KEY = Qt::UserRole + 2;
const int ROLE_BASE = Qt::UserRole + 3;

enum Column
{
	COLUMN_NAME,
	COLUMN_BRIGHTNESS,
	COLUMN_DIFFERENCE,
	COLUMN_RGB,
	COLUMN_COUNT,
};

QSettings settings()
{
	return QSettings(QString::fromUtf8("zloy_pingvin"), QString::fromUtf8("artist_tool"));
}

QIcon swatch_icon(const QColor &color)
{
	QPixmap pixmap(12, 12);
	pixmap.fill(color);
	return QIcon(pixmap);
}

void set_swatch(QLabel *label, const QColor &color = {})
{
	label->setStyleSheet(QStringLiteral("background-color: %1; border: 1px solid #555b63; border-radius: 3px;")
		.arg(color.isValid() ? color.name() : QStringLiteral("#1a1d20")));
}

// The icons of the sample: one pixel, or a square of them.
QIcon make_sample_icon(int cells)
{
	QPixmap pixmap(32, 32);
	pixmap.fill(Qt::transparent);
	QPainter painter(&pixmap);
	painter.setRenderHint(QPainter::Antialiasing);
	painter.setPen(Qt::NoPen);
	painter.setBrush(iconColor());
	const qreal cell = 26.0 / cells;
	for (int y = 0; y < cells; ++y)
	{
		for (int x = 0; x < cells; ++x)
		{
			const QRectF rect(3 + x * cell + 1.5, 3 + y * cell + 1.5, cell - 3, cell - 3);
			painter.drawRect(cells == 1 ? QRectF(10, 10, 12, 12) : rect);
		}
	}
	return QIcon(pixmap);
}

QString signed_number(float value)
{
	const int n = int(std::lround(value));
	if (n > 0)
		return QString::fromUtf8("+%1").arg(n);
	if (n < 0)
		return QString::fromUtf8("−%1").arg(-n);
	return QString::fromUtf8("0");
}

// How far the albedo is out of the range of the material: 0 inside it.
float difference_from(const Albedo::Reference &ref, float value)
{
	return value > ref.high ? value - ref.high : value < ref.low ? value - ref.low : 0.0f;
}

QString difference_text(const Albedo::Reference &ref, float difference)
{
	const int rounded = int(std::lround(difference));
	if (rounded > 0)
		return signed_number(difference) + uiText(" lighter", " светлее");
	if (rounded < 0)
		return signed_number(difference) + uiText(" darker", " темнее");
	return ref.low == ref.high ? uiText("same", "совпадает") : uiText("in range", "в диапазоне");
}

QColor difference_color(float difference)
{
	return std::abs(difference) <= CLOSE_BRIGHTNESS ? COLOR_OK : std::abs(difference) <= 30.0f ? COLOR_WARN : COLOR_BAD;
}

QString rgb_difference(const Albedo::Reference &ref, const AlbedoPicker::Sample &s)
{
	return ref.has_color
		? QString::fromUtf8("%1 / %2 / %3").arg(signed_number(s.r - ref.r), signed_number(s.g - ref.g),
			signed_number(s.b - ref.b))
		: QString::fromUtf8("-");
}

QString brightness_text(const Albedo::Reference &ref)
{
	return ref.low == ref.high ? QString::number(ref.low) : QString::fromUtf8("%1-%2").arg(ref.low).arg(ref.high);
}

// A name without the "  - " of a species row.
QString plain_name(const char *name)
{
	QString text = QString::fromUtf8(name).trimmed();
	if (text.startsWith(QString::fromUtf8("- ")))
		text = text.mid(2);
	return text;
}

bool is_species(const Albedo::Reference &ref)
{
	return QString::fromUtf8(ref.name).startsWith(QString::fromUtf8("  - "));
}

// The close rows under a branch, and whether the closest is one of them.
void count_close(const QTreeWidgetItem *item, const QSet<const QTreeWidgetItem *> &close, const QTreeWidgetItem *closest,
	int &count, bool &has_closest)
{
	for (int i = 0; i < item->childCount(); ++i)
	{
		const QTreeWidgetItem *child = item->child(i);
		if (child->isHidden())
			continue;
		count += close.contains(child) ? 1 : 0;
		has_closest = has_closest || child == closest;
		count_close(child, close, closest, count, has_closest);
	}
}

// The name of the material in the language of the captions.
QString caption_name(const Albedo::Reference &ref)
{
	return Localization().isRussianLabels() ? plain_name(ref.name_ru) : plain_name(ref.name);
}

// The name first, then the brightness and the sources, in the language of the tooltips. A Russian
// tooltip under English captions gives the English name too, the one on the screen.
QString reference_tooltip(const Albedo::Reference &ref)
{
	const Localization loc;
	const bool ru = loc.isRussianTooltips();
	QString name = ru ? plain_name(ref.name_ru) : plain_name(ref.name);
	if (ru && !loc.isRussianLabels())
		name += QString::fromUtf8(" (%1)").arg(plain_name(ref.name));
	QString tip = name + QString::fromUtf8("\n")
		+ (ru ? QString::fromUtf8("Яркость %1, источники:\n") : QString::fromUtf8("Brightness %1, sources:\n"))
			.arg(brightness_text(ref))
		+ QString::fromUtf8(ru && ref.sources_ru ? ref.sources_ru : ref.sources);
	if (!ref.has_color)
		tip += ru ? QString::fromUtf8("\nИзвестна только яркость.") : QString::fromUtf8("\nOnly the brightness is known.");
	// Through tip() for its line breaks: the text is already in the language of the tooltips.
	const QByteArray bytes = tip.toUtf8();
	return loc.tip(bytes.constData(), bytes.constData());
}

} // namespace

ColorMeasurePage::ColorMeasurePage(const std::shared_ptr<AlbedoOptions> &options, QWidget *parent)
	: QWidget(parent)
	, options_(options)
{
	picker_ = new AlbedoPicker(this);
	picker_->onSample = [this](const AlbedoPicker::Sample &sample) {
		if (sample.ok)
			Log::message("artist_tool albedo at %d %d: rgb %.0f %.0f %.0f brightness %.1f darkest %.1f under30 %d/%d "
				"metalness %.2f roughness %.2f | %s | %s\n", sample.x, sample.y, double(sample.r), double(sample.g),
				double(sample.b), double(Albedo::brightness(sample.r, sample.g, sample.b)), double(sample.darkest),
				sample.under_30, sample.pixels, double(sample.metalness), double(sample.roughness),
				sample.object.toUtf8().constData(), sample.material.toUtf8().constData());
		else
			Log::message("artist_tool albedo at %d %d: %s\n", sample.x, sample.y, sample.error.toUtf8().constData());
		show_sample(sample);
	};
	picker_->onActiveChanged = [this](bool on) {
		const QSignalBlocker block(pipette_button_);
		pipette_button_->setChecked(on);
	};

	QVBoxLayout *layout = new QVBoxLayout(this);
	layout->setSpacing(6);

	QLabel *description = new QLabel(uiText(
		"Reads the albedo in the viewport - the color of a surface without light - and compares "
		"it with the measured albedo of real materials.",
		"Читает альбедо во вьюпорте - цвет поверхности без освещения - и сравнивает его с "
		"измеренным альбедо реальных материалов."));
	description->setWordWrap(true);
	layout->addWidget(description);

	layout->addWidget(build_pipette_group());
	layout->addWidget(build_result_group());
	layout->addWidget(build_reference_group(), 1);
	layout->addLayout(build_hotkeys());

	// The pinned material is kept by its English name: the table can change between versions.
	const QString pinned = settings().value("albedo/pinned").toString();
	const std::vector<Albedo::Reference> &table = Albedo::references();
	for (int i = 0; i < int(table.size()) && !pinned.isEmpty(); ++i)
	{
		if (QString::fromUtf8(table[i].name) == pinned)
		{
			pinned_ = i;
			break;
		}
	}

	listener_ = options_->listen([this]() { update_texts(); });
	update_texts();
}

ColorMeasurePage::~ColorMeasurePage()
{
	options_->unlisten(listener_);
}

QWidget *ColorMeasurePage::build_pipette_group()
{
	const Localization loc;
	QGroupBox *group = new QGroupBox(uiText("Pipette", "Пипетка"));
	QGridLayout *layout = new QGridLayout(group);
	layout->setColumnStretch(1, 1);

	QVector<QToolButton *> buttons;
	const auto make_button = [&buttons](const QString &text, const QIcon &icon, const QString &tooltip) {
		QToolButton *button = new QToolButton;
		button->setText(text);
		button->setIcon(icon);
		button->setIconSize(BUTTON_ICON_SIZE);
		button->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
		button->setCheckable(true);
		button->setFocusPolicy(Qt::NoFocus);
		button->setToolTip(tooltip);
		button->setProperty("artistChoice", true);
		buttons.append(button);
		return button;
	};
	const auto add_label = [layout](int row, const QString &caption, const QString &tooltip) {
		QLabel *label = new QLabel(caption);
		label->setToolTip(tooltip);
		layout->addWidget(label, row, 0);
	};

	const QString sample_tooltip = loc.tip(
		"What is read.\n"
		"Point - the clicked pixel alone.\n"
		"Average - the average of 5 x 5 pixels around the click: the noise of a texture "
		"does not swing the numbers.",
		"Что читать.\n"
		"[[Point|Точка]] - только пиксель под курсором.\n"
		"[[Average 5x5|Среднее 5x5]] - среднее 5 x 5 пикселей вокруг клика: шум текстуры не "
		"раскачивает цифры.");
	point_button_ = make_button(uiText("Point", "Точка"), make_sample_icon(1), sample_tooltip);
	average_button_ = make_button(uiText("Average 5x5", "Среднее 5x5"), make_sample_icon(3), sample_tooltip);
	QButtonGroup *sample_group = new QButtonGroup(this);
	sample_group->addButton(point_button_);
	sample_group->addButton(average_button_);
	const bool average = settings().value("albedo/average", true).toBool();
	(average ? average_button_ : point_button_)->setChecked(true);
	picker_->setRadius(average ? AVERAGE_RADIUS : 0);
	connect(average_button_, &QToolButton::toggled, this, [this](bool on) {
		picker_->setRadius(on ? AVERAGE_RADIUS : 0);
		QSettings s = settings();
		s.setValue("albedo/average", on);
	});
	add_label(1, uiText("Sample", "Замер"), sample_tooltip);
	QHBoxLayout *sample_row = new QHBoxLayout;
	sample_row->setSpacing(3);
	sample_row->addWidget(point_button_);
	sample_row->addWidget(average_button_);
	sample_row->addStretch(1);
	layout->addLayout(sample_row, 1, 1);

	QSize button_size(0, 28);
	for (QToolButton *button : buttons)
		button_size = button_size.expandedTo(button->sizeHint());
	for (QToolButton *button : buttons)
		button->setFixedSize(button_size);

	pipette_button_ = new QPushButton(uiText("Pipette", "Пипетка"));
	pipette_button_->setCheckable(true);
	pipette_button_->setMinimumHeight(BUTTON_HEIGHT);
	pipette_button_->setIcon(QIcon(QString::fromUtf8(":/images/icon_color_picker.png")));
	pipette_button_->setIconSize(BUTTON_ICON_SIZE);
	pipette_button_->setProperty("artistAction", "primary");
	pipette_button_->setToolTip(loc.tip(
		"While it is on, a click in the viewport reads the albedo there, and the pipette "
		"turns off. To read many points, hold C over the viewport and click.",
		"Пока включено, клик во вьюпорте читает альбедо в этой точке, и пипетка "
		"выключается. Чтобы мерить много точек, зажмите C над вьюпортом и кликайте."));
	connect(pipette_button_, &QPushButton::toggled, this, [this](bool on) { picker_->setActive(on); });
	// The main button first, the way it is set up under it.
	layout->addWidget(pipette_button_, 0, 0, 1, 2);
	return group;
}

QWidget *ColorMeasurePage::build_result_group()
{
	QGroupBox *group = new QGroupBox(uiText("Result", "Результат"));
	QHBoxLayout *layout = new QHBoxLayout(group);

	swatch_ = new QLabel;
	swatch_->setFixedSize(56, 56);
	layout->addWidget(swatch_, 0, Qt::AlignTop);

	QVBoxLayout *right = new QVBoxLayout;
	result_hint_ = new QLabel;
	result_hint_->setWordWrap(true);
	right->addWidget(result_hint_);

	QGridLayout *grid = new QGridLayout;
	grid->setColumnStretch(1, 1);
	grid->setHorizontalSpacing(12);
	grid->setVerticalSpacing(2);
	const QString names[ROW_COUNT] = {
		uiText("Color", "Цвет"),
		uiText("Brightness", "Яркость"),
		uiText("Kind", "Тип"),
		uiText("Rules", "Правила"),
		uiText("Under the mouse", "Под курсором"),
		uiText("Read", "Прочитано"),
	};
	for (int i = 0; i < ROW_COUNT; ++i)
	{
		result_names_[i] = new QLabel(names[i]);
		if (i == ROW_VERDICT)
			result_names_[i]->setToolTip(Localization().tip("The rules are chosen on the PBR Validator tab.",
				"Правила выбираются на вкладке «[[PBR Validator|PBR валидатор]]»."));
		result_values_[i] = new QLabel;
		// The numbers can be selected and copied by hand too.
		result_values_[i]->setTextInteractionFlags(Qt::TextSelectableByMouse);
		result_values_[i]->setWordWrap(true);
		QFont font = result_values_[i]->font();
		font.setBold(true);
		result_values_[i]->setFont(font);
		grid->addWidget(result_names_[i], i, 0, Qt::AlignTop);
		grid->addWidget(result_values_[i], i, 1);
	}
	right->addLayout(grid);
	layout->addLayout(right, 1);

	QFrame *line = new QFrame;
	line->setFrameShape(QFrame::VLine);
	line->setFrameShadow(QFrame::Sunken);
	layout->addWidget(line);
	layout->addWidget(build_pinned_panel(), 1);
	return group;
}

QWidget *ColorMeasurePage::build_pinned_panel()
{
	const Localization loc;
	QWidget *panel = new QWidget;
	QHBoxLayout *layout = new QHBoxLayout(panel);
	layout->setContentsMargins(0, 0, 0, 0);

	pinned_swatch_ = new QLabel;
	pinned_swatch_->setFixedSize(56, 56);
	layout->addWidget(pinned_swatch_, 0, Qt::AlignTop);

	QVBoxLayout *right = new QVBoxLayout;
	pinned_hint_ = new QLabel(uiText("Click a material in the list to pin it here.",
		"Кликните материал в списке, чтобы закрепить его здесь."));
	pinned_hint_->setWordWrap(true);
	right->addWidget(pinned_hint_);

	QGridLayout *grid = new QGridLayout;
	grid->setColumnStretch(1, 1);
	grid->setHorizontalSpacing(12);
	grid->setVerticalSpacing(2);
	const QString names[PIN_COUNT] = {
		uiText("Pinned", "Эталон"),
		uiText("Brightness", "Яркость"),
		uiText("Difference", "Разница"),
		QString::fromUtf8("R / G / B"),
	};
	for (int i = 0; i < PIN_COUNT; ++i)
	{
		pinned_names_[i] = new QLabel(names[i]);
		pinned_values_[i] = new QLabel;
		pinned_values_[i]->setTextInteractionFlags(Qt::TextSelectableByMouse);
		pinned_values_[i]->setWordWrap(true);
		QFont font = pinned_values_[i]->font();
		font.setBold(true);
		pinned_values_[i]->setFont(font);
		grid->addWidget(pinned_names_[i], i, 0, Qt::AlignTop);
		grid->addWidget(pinned_values_[i], i, 1);
	}
	pinned_names_[PIN_DIFFERENCE]->setToolTip(loc.tip(
		"How much the picked albedo is brighter (+) or darker than the pinned material.",
		"Насколько взятое пипеткой светлее (+) или темнее закреплённого материала."));
	pinned_names_[PIN_RGB]->setToolTip(loc.tip("The same per channel; a gray one has no color.",
		"То же по каналам; у серого цвета нет."));

	unpin_button_ = new QToolButton;
	// The multiplication sign.
	unpin_button_->setText(QString(QChar(0x00D7)));
	unpin_button_->setAutoRaise(true);
	unpin_button_->setFocusPolicy(Qt::NoFocus);
	unpin_button_->setToolTip(loc.tip("Unpin the material.", "Открепить материал."));
	connect(unpin_button_, &QToolButton::clicked, this, [this]() { pin(-1); });
	grid->addWidget(unpin_button_, PIN_NAME, 2, Qt::AlignTop);

	right->addLayout(grid);
	right->addStretch(1);
	layout->addLayout(right, 1);
	return panel;
}

QWidget *ColorMeasurePage::build_reference_group()
{
	const Localization loc;
	QGroupBox *group = new QGroupBox(uiText("Real Materials", "Реальные материалы"));
	group->setToolTip(loc.tip(
		"Measured albedo of real materials. The closest to the picked one is bright green, "
		"the close ones are pale green; a folded row says how many close ones it holds. "
		"A click pins a material beside the result, a second click unpins it. "
		"The arrow or a double click folds the species of a row, a click folds a group.",
		"Измеренное альбедо реальных материалов. Ближайший к взятому пипеткой - ярко-зелёный, "
		"близкие - бледно-зелёные; свёрнутая строка пишет, сколько близких внутри. "
		"Клик закрепляет материал рядом с результатом, повторный клик открепляет. "
		"Стрелка или двойной клик сворачивает виды строки, клик по группе сворачивает группу."));
	QVBoxLayout *layout = new QVBoxLayout(group);
	search_ = new QLineEdit;
	search_->setMinimumHeight(24);
	search_->setPlaceholderText(uiText("Search", "Поиск"));
	search_->setClearButtonEnabled(true);
	search_->setToolTip(loc.tip(
		"Shows only the materials whose name holds the text, in English or in Russian. "
		"A found general row brings its species under it, a found species - its general row.",
		"Показывает только материалы, в названии которых есть этот текст, по-английски или "
		"по-русски. Найденная общая строка показывает виды под ней, найденный вид - его общую строку."));
	connect(search_, &QLineEdit::textChanged, this, [this](const QString &) { filter_references(); });
	layout->addWidget(search_);
	references_ = make_reference_tree();
	layout->addWidget(references_, 1);
	return group;
}

QVBoxLayout *ColorMeasurePage::build_hotkeys()
{
	const Localization loc;
	QLabel *hotkeys = new QLabel(loc.hotkeys(
		"LMB - Read The Albedo (while Pipette is on; then it turns off)\n"
		"C (Hold) + LMB - Read The Albedo, As Many Points As Needed\n"
		"Esc - Turn The Pipette Off\n"
		"Alt + LMB - Editor Camera (not taken by the pipette)",
		"ЛКМ - прочитать альбедо (пока включена «[[Pipette|Пипетка]]»; затем она выключается)\n"
		"C (держать) + ЛКМ - читать альбедо, сколько угодно точек\n"
		"Esc - выключить пипетку\n"
		"Alt + ЛКМ - камера редактора (пипетка её не перехватывает)"));
	hotkeys->setWordWrap(true);
	QToolButton *header = makeFramedSectionHeader(loc.hotkeys("Hotkeys", "Горячие клавиши"), hotkeys);
	header->setToolTip(loc.tip("Keys and mouse actions of the pipette. They work while the mouse is over the viewport.",
		"Клавиши и действия мышью для пипетки. Работают, пока курсор над вьюпортом."));
	return framedSectionLayout(header, hotkeys);
}

QTreeWidget *ColorMeasurePage::make_reference_tree()
{
	const Localization loc;
	QTreeWidget *tree = new QTreeWidget;
	tree->setColumnCount(COLUMN_COUNT);
	tree->setHeaderLabels({uiText("Material", "Материал"), uiText("Br.", "Ярк."), uiText("Diff.", "Разн."),
		QString::fromUtf8("R / G / B")});
	tree->headerItem()->setToolTip(COLUMN_BRIGHTNESS, loc.tip("Brightness of the material, 0-255 sRGB.",
		"Яркость материала, 0-255 sRGB."));
	tree->headerItem()->setToolTip(COLUMN_DIFFERENCE, loc.tip(
		"How much the picked albedo is brighter (+) or darker than the material.",
		"Насколько взятое пипеткой светлее (+) или темнее материала."));
	tree->headerItem()->setToolTip(COLUMN_RGB, loc.tip("The same per channel; a gray one has no color.",
		"То же по каналам; у серого цвета нет."));
	// Groups fold, and a general row folds its species.
	tree->setRootIsDecorated(true);
	tree->setIndentation(14);
	tree->setExpandsOnDoubleClick(false);
	tree->setUniformRowHeights(true);
	tree->setSelectionMode(QAbstractItemView::NoSelection);
	tree->setFocusPolicy(Qt::NoFocus);
	tree->setIconSize(QSize(12, 12));
	// Striped rows, like the other lists of the plugin.
	tree->setAlternatingRowColors(true);
	tree->header()->setStretchLastSection(true);
	tree->header()->setMinimumSectionSize(24);
	for (int c = 0; c < COLUMN_RGB; ++c)
		tree->header()->setSectionResizeMode(c, QHeaderView::ResizeToContents);

	const std::vector<Albedo::Reference> &table = Albedo::references();
	int group = -1;
	QTreeWidgetItem *header = nullptr;
	QTreeWidgetItem *general = nullptr;
	QStringList group_keys;
	for (int i = 0; i < int(table.size()); ++i)
	{
		const Albedo::Reference &ref = table[i];
		if (int(ref.group) != group)
		{
			group = int(ref.group);
			header = new QTreeWidgetItem(tree);
			header->setData(COLUMN_NAME, ROLE_KEY, QString::fromUtf8("group:%1").arg(group));
			header->setData(COLUMN_NAME, ROLE_BASE, Albedo::groupName(ref.group));
			header->setFirstColumnSpanned(true);
			QFont font = header->font(COLUMN_NAME);
			font.setBold(true);
			header->setFont(COLUMN_NAME, font);
			header->setFlags(Qt::ItemIsEnabled);
			group_keys.append(header->data(COLUMN_NAME, ROLE_KEY).toString());
			general = nullptr;
		}
		// A species under its general row, the rest under the group.
		const bool species = is_species(ref) && general;
		QTreeWidgetItem *item = new QTreeWidgetItem(species ? general : header);
		if (!species)
			general = item;
		item->setData(COLUMN_NAME, ROLE_REFERENCE, i);
		item->setData(COLUMN_NAME, ROLE_KEY, plain_name(ref.name));
		item->setData(COLUMN_NAME, ROLE_BASE, caption_name(ref));
		item->setIcon(COLUMN_NAME, swatch_icon(QColor(ref.r, ref.g, ref.b)));
		item->setText(COLUMN_BRIGHTNESS, brightness_text(ref));
		const QString tip = reference_tooltip(ref);
		for (int c = 0; c < COLUMN_COUNT; ++c)
			item->setToolTip(c, tip);
	}
	// A general row gives the number of its species.
	for (QTreeWidgetItemIterator it(tree); *it; ++it)
	{
		QTreeWidgetItem *item = *it;
		QString base = item->data(COLUMN_NAME, ROLE_BASE).toString();
		if (item->childCount() > 0 && item->data(COLUMN_NAME, ROLE_REFERENCE).isValid())
		{
			base += QString::fromUtf8(" (%1)").arg(item->childCount());
			item->setData(COLUMN_NAME, ROLE_BASE, base);
		}
		item->setText(COLUMN_NAME, base);
	}

	// Open at first: the groups, the species folded.
	QSettings s = settings();
	expanded_ = s.contains("albedo/expanded") ? s.value("albedo/expanded").toStringList() : group_keys;
	references_ = tree;
	apply_expanded();

	// A click on a group folds or opens it. A click on a material pins it beside the result, a
	// click on the pinned one unpins it; the arrow folds a general row.
	connect(tree, &QTreeWidget::itemClicked, this, [this](QTreeWidgetItem *item, int) {
		const QVariant index = item->data(COLUMN_NAME, ROLE_REFERENCE);
		if (!index.isValid())
		{
			item->setExpanded(!item->isExpanded());
			return;
		}
		pinned_before_click_ = pinned_;
		pin(index.toInt() == pinned_ ? -1 : index.toInt());
	});
	connect(tree, &QTreeWidget::itemDoubleClicked, this, [this](QTreeWidgetItem *item, int) {
		if (item->childCount() == 0 || !item->data(COLUMN_NAME, ROLE_REFERENCE).isValid())
			return;
		pin(pinned_before_click_);
		item->setExpanded(!item->isExpanded());
	});
	const auto folded = [this](QTreeWidgetItem *) {
		if (!quiet_expansion_ && search_->text().trimmed().isEmpty())
			save_expanded();
		// A folded branch marks the close rows inside it.
		update_references();
	};
	connect(tree, &QTreeWidget::itemExpanded, this, folded);
	connect(tree, &QTreeWidget::itemCollapsed, this, folded);
	return tree;
}

void ColorMeasurePage::apply_expanded()
{
	quiet_expansion_ = true;
	for (QTreeWidgetItemIterator it(references_); *it; ++it)
	{
		if ((*it)->childCount() > 0)
			(*it)->setExpanded(expanded_.contains((*it)->data(COLUMN_NAME, ROLE_KEY).toString()));
	}
	quiet_expansion_ = false;
}

void ColorMeasurePage::save_expanded()
{
	expanded_.clear();
	for (QTreeWidgetItemIterator it(references_); *it; ++it)
	{
		if ((*it)->childCount() > 0 && (*it)->isExpanded())
			expanded_.append((*it)->data(COLUMN_NAME, ROLE_KEY).toString());
	}
	QSettings s = settings();
	s.setValue("albedo/expanded", expanded_);
}

void ColorMeasurePage::filter_references()
{
	// Lower case, and "ё" as "е": a search for "клен" finds "Клён".
	const auto fold = [](const QString &text) {
		return text.toLower().replace(QChar(0x0451), QChar(0x0435));
	};
	const QString text = fold(search_->text().trimmed());
	const bool searching = !text.isEmpty();
	const auto found = [&](const QTreeWidgetItem *item) {
		const Albedo::Reference &ref = Albedo::references()[item->data(COLUMN_NAME, ROLE_REFERENCE).toInt()];
		return !searching || fold(plain_name(ref.name)).contains(text) || fold(plain_name(ref.name_ru)).contains(text);
	};

	// A group is shown and open while any row of it is found. A general row found shows its
	// species folded; a species found shows its general row, open.
	quiet_expansion_ = true;
	for (int g = 0; g < references_->topLevelItemCount(); ++g)
	{
		QTreeWidgetItem *group = references_->topLevelItem(g);
		bool group_found = false;
		for (int i = 0; i < group->childCount(); ++i)
		{
			QTreeWidgetItem *row = group->child(i);
			const bool hit = found(row);
			bool species_found = false;
			for (int j = 0; j < row->childCount(); ++j)
			{
				QTreeWidgetItem *species = row->child(j);
				const bool species_hit = found(species);
				species->setHidden(!species_hit && !hit);
				species_found = species_found || species_hit;
			}
			row->setHidden(!hit && !species_found);
			if (searching && row->childCount() > 0)
				row->setExpanded(species_found);
			group_found = group_found || hit || species_found;
		}
		group->setHidden(!group_found);
		if (searching)
			group->setExpanded(group_found);
	}
	quiet_expansion_ = false;
	// The search cleared: the branches as the user left them.
	if (!searching)
		apply_expanded();
	update_references();
}

void ColorMeasurePage::pin(int index)
{
	pinned_ = index;
	QSettings s = settings();
	s.setValue("albedo/pinned", index < 0 ? QString() : QString::fromUtf8(Albedo::references()[index].name));
	update_texts();
}

void ColorMeasurePage::update_pinned()
{
	const bool pinned = pinned_ >= 0 && pinned_ < int(Albedo::references().size());
	pinned_hint_->setVisible(!pinned);
	unpin_button_->setVisible(pinned);
	for (int i = 0; i < PIN_COUNT; ++i)
	{
		pinned_names_[i]->setVisible(pinned);
		pinned_values_[i]->setVisible(pinned);
	}
	if (!pinned)
	{
		set_swatch(pinned_swatch_);
		pinned_swatch_->setToolTip(QString());
		return;
	}

	const Albedo::Reference &ref = Albedo::references()[pinned_];
	set_swatch(pinned_swatch_, QColor(ref.r, ref.g, ref.b));
	const QString tip = reference_tooltip(ref);
	pinned_swatch_->setToolTip(tip);
	pinned_values_[PIN_NAME]->setText(caption_name(ref));
	pinned_values_[PIN_NAME]->setToolTip(tip);
	pinned_values_[PIN_BRIGHTNESS]->setText(brightness_text(ref));

	const AlbedoPicker::Sample &s = sample_;
	if (!s.ok)
	{
		pinned_values_[PIN_DIFFERENCE]->setText(QString::fromUtf8("-"));
		pinned_values_[PIN_DIFFERENCE]->setStyleSheet(QString());
		pinned_values_[PIN_RGB]->setText(QString::fromUtf8("-"));
		return;
	}
	const float difference = difference_from(ref, Albedo::brightness(s.r, s.g, s.b));
	pinned_values_[PIN_DIFFERENCE]->setText(difference_text(ref, difference));
	pinned_values_[PIN_DIFFERENCE]->setStyleSheet(QString::fromUtf8("color: %1;").arg(difference_color(difference).name()));
	pinned_values_[PIN_RGB]->setText(rgb_difference(ref, s));
}

void ColorMeasurePage::pickAt(double x, double y, int radius)
{
	picker_->pickAt(x, y, radius);
}

void ColorMeasurePage::show_sample(const AlbedoPicker::Sample &sample)
{
	sample_ = sample;
	update_texts();
}

void ColorMeasurePage::update_references()
{
	const AlbedoPicker::Sample &s = sample_;
	const bool metal = s.metalness >= 0.5f;
	const float value = Albedo::brightness(s.r, s.g, s.b);

	QTreeWidgetItem *closest = nullptr;
	float closest_distance = 0.0f;
	QSet<const QTreeWidgetItem *> close;
	for (QTreeWidgetItemIterator it(references_); *it; ++it)
	{
		QTreeWidgetItem *item = *it;
		const QVariant index = item->data(COLUMN_NAME, ROLE_REFERENCE);
		item->setBackground(COLUMN_NAME, QBrush());
		item->setText(COLUMN_NAME, item->data(COLUMN_NAME, ROLE_BASE).toString());
		if (!index.isValid())
			continue;
		const Albedo::Reference &ref = Albedo::references()[index.toInt()];
		for (int c = 0; c < COLUMN_COUNT; ++c)
		{
			item->setBackground(c, QBrush());
			QFont font = item->font(c);
			font.setBold(false);
			item->setFont(c, font);
		}
		// The pinned one stands out in the list too.
		item->setForeground(COLUMN_NAME, index.toInt() == pinned_ ? QBrush(COLOR_PINNED) : QBrush());
		if (!s.ok)
		{
			item->setText(COLUMN_DIFFERENCE, QString());
			item->setText(COLUMN_RGB, QString());
			continue;
		}

		const float difference = difference_from(ref, value);
		item->setText(COLUMN_DIFFERENCE, difference_text(ref, difference));
		item->setForeground(COLUMN_DIFFERENCE, QBrush(difference_color(difference)));
		item->setText(COLUMN_RGB, rgb_difference(ref, s));

		// Of the same kind: a metal by its color, the rest by brightness.
		if (ref.metal != metal)
			continue;
		const float distance = metal
			? std::sqrt((s.r - ref.r) * (s.r - ref.r) + (s.g - ref.g) * (s.g - ref.g) + (s.b - ref.b) * (s.b - ref.b))
			: std::abs(difference);
		if (distance <= (metal ? CLOSE_METAL_COLOR : CLOSE_BRIGHTNESS))
		{
			close.insert(item);
			for (int c = 0; c < COLUMN_COUNT; ++c)
				item->setBackground(c, QBrush(COLOR_CLOSE));
		}
		// Of the ones it falls in the range of, the one whose range it is nearest the middle of.
		const float rank = distance * 1000.0f + std::abs(value - 0.5f * float(ref.low + ref.high));
		if (!closest || rank < closest_distance)
		{
			closest = item;
			closest_distance = rank;
		}
	}
	if (closest)
	{
		for (int c = 0; c < COLUMN_COUNT; ++c)
		{
			closest->setBackground(c, QBrush(COLOR_CLOSEST));
			QFont font = closest->font(c);
			font.setBold(true);
			closest->setFont(c, font);
		}
	}
	if (!s.ok)
		return;

	// A folded branch is not opened by a pick: it is colored and names what is close inside.
	for (QTreeWidgetItemIterator it(references_); *it; ++it)
	{
		QTreeWidgetItem *item = *it;
		if (item->childCount() == 0 || item->isExpanded())
			continue;
		int count = 0;
		bool has_closest = false;
		count_close(item, close, closest, count, has_closest);
		if (!count && !has_closest)
			continue;
		QString mark;
		if (has_closest && count)
			mark = uiText("  · the closest, %1 close", "  · ближайший, близких: %1").arg(count);
		else if (has_closest)
			mark = uiText("  · the closest", "  · ближайший");
		else
			mark = uiText("  · %1 close", "  · близких: %1").arg(count);
		item->setText(COLUMN_NAME, item->data(COLUMN_NAME, ROLE_BASE).toString() + mark);
		if (item == closest)
			continue;
		const QColor color = has_closest ? COLOR_CLOSEST : COLOR_CLOSE;
		for (int c = 0; c < COLUMN_COUNT; ++c)
			item->setBackground(c, QBrush(color));
	}
}

void ColorMeasurePage::update_texts()
{
	update_references();
	update_pinned();

	const AlbedoPicker::Sample &s = sample_;
	const bool shown = s.ok;
	for (int i = 0; i < ROW_COUNT; ++i)
	{
		result_names_[i]->setVisible(shown);
		result_values_[i]->setVisible(shown);
	}

	if (!s.ok)
	{
		set_swatch(swatch_);
		if (s.error.isEmpty())
			result_hint_->setText(uiText(
				"Turn the Pipette on and click in the viewport, or hold C over the viewport and click.",
				"Включите «Пипетку» и кликните во вьюпорте, или зажмите C над вьюпортом и кликните."));
		else
			result_hint_->setText(QString::fromUtf8("<span style=\"color:%1;\">%2</span>")
				.arg(COLOR_BAD.name(), s.error.toHtmlEscaped()));
		result_hint_->setVisible(true);
		return;
	}
	result_hint_->setVisible(false);

	const bool metal = s.metalness >= 0.5f;
	const float value = Albedo::brightness(s.r, s.g, s.b);
	const QColor color(int(std::lround(s.r)), int(std::lround(s.g)), int(std::lround(s.b)));
	set_swatch(swatch_, color);

	result_values_[ROW_COLOR]->setText(QString::fromUtf8("R %1   G %2   B %3")
		.arg(int(std::lround(s.r))).arg(int(std::lround(s.g))).arg(int(std::lround(s.b))));
	result_values_[ROW_BRIGHTNESS]->setText(QString::number(int(std::lround(value))));
	result_values_[ROW_KIND]->setText(uiText("%1 (metalness %2, roughness %3)", "%1 (металличность %2, шероховатость %3)")
		.arg(metal ? uiText("metal", "металл") : uiText("non-metal", "неметалл"))
		.arg(s.metalness, 0, 'f', 2)
		.arg(s.roughness, 0, 'f', 2));

	const Albedo::Limits limits = options_->limits();
	const Albedo::Verdict verdict = Albedo::check(value, metal, limits);
	QString verdict_text;
	QColor verdict_color = COLOR_OK;
	if (options_->skipWet() && !metal && s.roughness < Albedo::WET_ROUGHNESS)
	{
		verdict_color = COLOR_SKIPPED;
		verdict_text = uiText("Water or wet (roughness under %1): not checked",
			"Вода или мокрое (шероховатость меньше %1): не проверяется").arg(double(Albedo::WET_ROUGHNESS));
	}
	else if (verdict == Albedo::VERDICT_OK)
		verdict_text = metal ? uiText("OK: a metal, %1 and up", "Норма: металл, от %1").arg(int(limits.metal_min))
			: uiText("OK: within %1-%2", "Норма: в пределах %1-%2").arg(int(limits.plain_min)).arg(int(limits.plain_max));
	else
	{
		verdict_color = COLOR_BAD;
		if (verdict == Albedo::VERDICT_TOO_BRIGHT)
			verdict_text = uiText("Too bright: over %1 by %2", "Слишком светлый: выше %1 на %2")
				.arg(int(limits.plain_max)).arg(int(std::lround(value - limits.plain_max)));
		else
		{
			const float minimum = metal ? limits.metal_min : limits.plain_min;
			verdict_text = (metal ? uiText("Too dark for a metal: under %1 by %2", "Тёмный для металла: ниже %1 на %2")
				: uiText("Too dark: under %1 by %2", "Слишком тёмный: ниже %1 на %2"))
				.arg(int(minimum)).arg(int(std::lround(minimum - value)));
		}
	}
	// The rules are chosen on the PBR Validator tab.
	result_values_[ROW_VERDICT]->setText(verdict_text + (options_->strict() ? uiText("  (strict)", "  (строго)")
		: uiText("  (tolerant)", "  (мягко)")));
	result_values_[ROW_VERDICT]->setStyleSheet(QString::fromUtf8("color: %1;").arg(verdict_color.name()));

	QString under = s.object;
	if (under.isEmpty())
		under = uiText("nothing (sky?)", "ничего (небо?)");
	else if (!s.material.isEmpty())
		under += QString::fromUtf8("  ·  ") + s.material;
	result_values_[ROW_UNDER]->setText(under);
	result_values_[ROW_SAMPLE]->setText(s.pixels > 1 ? uiText("average of %1 px", "среднее по %1 пикс.").arg(s.pixels)
		: uiText("one pixel", "один пиксель"));
}

void ColorMeasurePage::resetSettings()
{
	average_button_->setChecked(true);
	pin(-1);
}

void ColorMeasurePage::showEvent(QShowEvent *event)
{
	QWidget::showEvent(event);
	// C over a viewport turns the pipette on while the page is open.
	picker_->setListening(true);
}

void ColorMeasurePage::hideEvent(QHideEvent *event)
{
	QWidget::hideEvent(event);
	// The pipette takes the clicks and C of the viewports: not while its page is not seen.
	picker_->setListening(false);
}

void ColorMeasurePage::stop()
{
	if (picker_)
		picker_->stop();
}

} // namespace ArtistTool

#include "ArtistStyle.h"

#include <QChildEvent>
#include <QGroupBox>
#include <QPushButton>
#include <QScrollArea>

namespace ArtistTool::ArtistStyle
{
QString menus()
{
	return QStringLiteral(R"qss(
		QMenu, QComboBox QAbstractItemView {
			background: #24272b; color: #f1f3f5; border: 1px solid #53575c; padding: 4px;
			selection-background-color: #285b91; selection-color: white;
		}
		QMenu QCheckBox { background: transparent; color: #f1f3f5; border-radius: 3px; }
		QMenu QCheckBox:hover, QMenu QCheckBox:focus { background: #285b91; }
		QMenu::item { padding: 6px 12px; border-radius: 3px; }
		QComboBox QAbstractItemView::item { padding: 3px 6px; border-radius: 3px; }
		QMenu::item:selected, QComboBox QAbstractItemView::item:selected { background: #285b91; color: white; }
		QMenu::item:disabled { color: #8e959c; }
		QMenu::separator { height: 1px; background: #464d56; margin: 3px 6px; }
	)qss");
}

static QString dropdowns()
{
	return QStringLiteral(R"qss(
		QComboBox, QPushButton#surfaceFilter {
			background: #191c20; color: #f1f3f5; border: 1px solid #464d56;
			border-radius: 4px; padding: 2px 6px;
		}
		QComboBox#artistPicker:enabled:!hover { background-color: #343940; }
		QComboBox#artistPicker::drop-down, QComboBox#roadLayer::drop-down { border: none; width: 24px; }
		QComboBox:hover, QPushButton#surfaceFilter:hover { background: #30363d; border-color: #78838f; }
		QComboBox:focus, QComboBox:on, QPushButton#surfaceFilter:pressed { border-color: #6292c6; }
		QComboBox:disabled { background: #272a2e; color: #a4a8ae; border-color: #383e45; }
		QComboBox { selection-background-color: #285b91; selection-color: white; }
		QPushButton#surfaceFilter { text-align: left; padding-right: 22px; }
		QPushButton#surfaceFilter::menu-indicator {
			subcontrol-origin: padding; subcontrol-position: right center; right: 7px;
		}
	)qss");
}

QString buttons()
{
	return QStringLiteral(R"qss(
		QPushButton, QToolButton[autoRaise="false"] {
			background-color: #393d42; color: #f1f3f5;
			border: 1px solid #555b63; border-radius: 4px; padding: 3px 6px;
		}
		QToolButton[artistChoice=true] { min-width: 64px; font-weight: bold; }
		QPushButton:hover, QToolButton[autoRaise="false"]:hover {
			background-color: #505861; border-color: #78838f;
		}
		QPushButton:checked, QToolButton[autoRaise="false"]:checked {
			background-color: #285b91; border-color: #6292c6; color: white;
		}
		QPushButton:pressed, QToolButton[autoRaise="false"]:pressed { background-color: #234974; }
		QPushButton:disabled, QToolButton[autoRaise="false"]:disabled {
			background-color: #33363a; color: #8e959c; border-color: #45494e;
		}
		QPushButton[artistAction] { font-weight: bold; }
		QPushButton[artistAction="primary"]:enabled, QPushButton#roadNew,
		QPushButton#roadGenerate:enabled, QToolButton#roadGenerate:enabled {
			background-color: #317b4b; border-color: #438f5c; color: white; font-weight: bold;
		}
		QPushButton[artistAction="primary"]:enabled:hover, QPushButton#roadNew:hover,
		QPushButton#roadGenerate:hover:enabled, QToolButton#roadGenerate:hover:enabled { background-color: #389357; }
		QPushButton[artistAction="accent"]:enabled {
			background-color: #285b91; border-color: #6292c6; color: white; font-weight: bold;
		}
		QPushButton[artistAction="accent"]:enabled:hover { background-color: #346fae; }
		QPushButton[artistAction="manual"]:enabled, QPushButton[artistAction]:enabled:checked {
			background-color: #a96020; border-color: #d78a42; color: white; font-weight: bold;
		}
		QPushButton[artistAction="manual"]:enabled:hover, QPushButton[artistAction]:enabled:checked:hover {
			background-color: #bd722b;
		}
	)qss");
}

namespace
{

// Keep the editor's checked indicator and spin-box handles.
QString panels()
{
	return QStringLiteral(R"qss(
		QWidget[artistPage=true] { background-color: #1c1f23; }
		QGroupBox {
			background-color: #24272b;
			border: 1px solid #41464e;
			border-radius: 4px;
			margin-top: 0.65em;
			color: #fafafa;
			font-weight: bold;
		}
		QGroupBox QGroupBox { background-color: #30343a; border-color: #494f58; }
		QGroupBox::title {
			subcontrol-origin: margin;
			subcontrol-position: top left;
			left: 7px;
			padding: 0 5px;
			background-color: #24272b;
			border-radius: 3px;
		}
		QGroupBox QGroupBox::title { background-color: #30343a; }
		QGroupBox #artist_tool_clear, QGroupBox QLabel, QGroupBox QCheckBox, QGroupBox QRadioButton,
		QGroupBox QDial { background-color: transparent; }
		QLabel:enabled, QCheckBox:enabled, QRadioButton:enabled { color: #e8eaed; }
		QCheckBox::indicator:unchecked {
			width: 12px; height: 12px;
			background-color: #202124;
			border: 1px solid #969da8;
			border-radius: 3px;
		}
		QCheckBox::indicator:unchecked:hover, QCheckBox::indicator:unchecked:focus { border-color: #c8dfff; }
		QCheckBox::indicator:unchecked:disabled { border-color: #646970; background-color: #303236; }
		QAbstractSpinBox, QLineEdit { background-color: #191c20; color: #f0f1f3; }
		QAbstractSpinBox:disabled, QLineEdit:disabled { background-color: #272a2e; color: #a4a8ae; }
		QAbstractSpinBox QLineEdit { background-color: transparent; }

		QToolButton#artistSectionHeader {
			background-color: #343940; color: #f2f2f2;
			border: 1px solid #494f58;
			border-radius: 3px; padding: 3px 6px 3px 8px; text-align: left;
		}
		QToolButton#artistSectionHeader:hover { background-color: #424b55; border-color: #a8a8a8; }
		QToolButton#artistSectionHeader:checked { background-color: #202328; border-left: 3px solid #ffac42; padding-left: 6px; }
		QToolButton#artistSectionHeader:checked:hover { background-color: #424b55; }
		QToolButton#artistSectionHeader:pressed, QToolButton#artistSectionHeader:checked:pressed { background-color: #202020; }
		#artistSectionBody {
			background-color: #292e33; border: 1px solid #4d555e; border-top: none;
			border-bottom-left-radius: 3px; border-bottom-right-radius: 3px;
		}

		QListWidget, QTreeWidget, QTableWidget, QPlainTextEdit {
			background-color: #191c20; alternate-background-color: #22262b; color: #e8eaed;
			selection-background-color: #285b91; selection-color: white;
		}
		QListWidget::item { padding: 1px 4px; }
		QListWidget::item:selected, QTreeWidget::item:selected, QTableWidget::item:selected {
			background-color: #285b91; color: white;
		}
		QHeaderView::section {
			background-color: #343940; color: #f1f3f5; padding: 3px 5px;
			border: none; border-right: 1px solid #494f58; border-bottom: 1px solid #494f58;
		}
		QTabWidget::pane { border: none; background-color: #1c1f23; }
		QTabBar::tab {
			background-color: #343940; color: #e8eaed; border: 1px solid #494f58;
			border-top-left-radius: 4px; border-top-right-radius: 4px;
			margin-right: 2px; padding: 4px 8px;
		}
		QTabBar::tab:hover { background-color: #424b55; }
		QTabBar::tab:selected { background-color: #285b91; border-color: #6292c6; color: white; }
	)qss");
}

const char CLEAR_CONTAINER_NAME[] = "artist_tool_clear";

// A widget that only holds others (a row, a cell): a QWidget or a QFrame itself, not the
// viewport of a list or a text field (they keep their background).
bool is_plain_container(const QWidget *widget)
{
	const QMetaObject *type = widget->metaObject();
	return (type == &QWidget::staticMetaObject || type == &QFrame::staticMetaObject)
		&& !qobject_cast<const QAbstractScrollArea *>(widget->parentWidget());
}

// Names the plain containers inside a group, also the ones added to it later (the
// rows of a list made anew): the page style sheet makes them see-through.
class ContainerNamer final : public QObject
{
public:
	using QObject::QObject;

	void watch(QWidget *widget)
	{
		widget->installEventFilter(this);
		if (widget->objectName().isEmpty() && is_plain_container(widget))
			widget->setObjectName(QString::fromUtf8(CLEAR_CONTAINER_NAME));
	}

protected:
	bool eventFilter(QObject *watched, QEvent *event) override
	{
		// After it is made and polished: its class is known then. Polished with the old
		// name, it is polished again.
		// The widgets inside it were polished before it, unwatched: they are named too.
		if (event->type() == QEvent::ChildPolished)
		{
			if (QWidget *child = qobject_cast<QWidget *>(static_cast<QChildEvent *>(event)->child()))
			{
				adopt(child);
				for (QWidget *inner : child->findChildren<QWidget *>())
					adopt(inner);
			}
		}
		return QObject::eventFilter(watched, event);
	}

private:
	void adopt(QWidget *widget)
	{
		const bool rename = widget->objectName().isEmpty() && is_plain_container(widget);
		watch(widget);
		if (rename)
		{
			widget->style()->unpolish(widget);
			widget->style()->polish(widget);
			widget->update();
		}
	}
};

} // namespace

// Keep the button width stable as the current action switches during refresh.
void setAction(QPushButton *button, const QString &role)
{
	if (button->property("artistAction").toString() == role)
		return;
	button->setProperty("artistAction", role);
	button->style()->unpolish(button);
	button->style()->polish(button);
	button->update();
}

void applyToPage(QWidget *page)
{
	// Style the page and its scroll contents, never the window's colored tab buttons.
	const auto mark_background = [](QWidget *widget) {
		widget->setAttribute(Qt::WA_StyledBackground);
		widget->setProperty("artistPage", true);
	};
	mark_background(page);
	for (auto *scroll : page->findChildren<QScrollArea *>())
		if (scroll->widget())
			mark_background(scroll->widget());

	for (auto *box : page->findChildren<QGroupBox *>())
	{
		bool nested = false;
		for (auto *parent = box->parentWidget(); parent && parent != page; parent = parent->parentWidget())
			nested = nested || qobject_cast<QGroupBox *>(parent);
		if (nested)
			continue;

		auto *namer = new ContainerNamer(box);
		namer->watch(box);
		for (auto *widget : box->findChildren<QWidget *>())
			namer->watch(widget);
	}
	page->setStyleSheet(panels() + buttons() + dropdowns() + menus());
}
}

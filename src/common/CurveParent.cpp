#include "CurveParent.h"
#include "Localization.h"
#include "UiHelpers.h"
#include "UndoActions.h"
#include "ViewportPicking.h"

#include <editor/UnigineSelection.h>
#include <editor/UnigineSelector.h>
#include <editor/UnigineUndo.h>
#include <UnigineWorld.h>

#include <QHBoxLayout>
#include <QLabel>
#include <QTimer>
#include <QToolButton>

using namespace Unigine;

namespace ArtistTool
{
NodePtr CurveParent::resolve(int id) const
{
	if (!id) return {};
	const auto parent = World::getNodeByID(id);
	return isNodeAlive(parent) && !isEditorInternal(parent) && !find_root(parent) ? parent : NodePtr();
}

NodePtr CurveParent::node(const NodePtr &fallback) const
{
	if (World::isLoaded())
		if (const auto parent = resolve(QByteArray(World::getData(key)).toInt()))
			return parent;
	return fallback;
}

void CurveParent::save(const NodePtr &parent) const
{
	if (auto *step = worldDataChange(key, parent ? QByteArray::number(parent->getID()) : QByteArray()))
		::UnigineEditor::Undo::apply(step);
}

QHBoxLayout *CurveParent::makeRow(const Localization &loc, std::function<void(const QString &)> message) const
{
	auto *row = new QHBoxLayout;
	row->setSpacing(3);
	auto *title = new QLabel(uiText("Parent", "Родитель"));
	auto *label = new QLabel;
	label->setTextFormat(Qt::PlainText);
	label->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
	const auto tip = loc.tip(
		"Shared by everyone using this tool in this world. Save the world to share the parent for new curves and clones. Existing curves stay in place.",
		"Общий родитель новых кривых и копий для этого инструмента. Сохраните мир, чтобы передать настройку команде. Существующие кривые останутся на месте.");
	title->setToolTip(tip);
	label->setToolTip(tip);
	row->addWidget(title);
	row->addSpacing(6);
	row->addWidget(label,1);
	const auto button = [row](const QString &text, const char *icon, const QString &tooltip) {
		auto *b = new QToolButton;
		b->setText(text);
		b->setIcon(QIcon(QString::fromUtf8(icon)));
		b->setIconSize(QSize(16,16));
		b->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
		b->setFocusPolicy(Qt::NoFocus);
		b->setToolTip(tooltip);
		b->setProperty("artistChoice", true);
		row->addWidget(b);
		return b;
	};
	auto *select = button(uiText("Use selected", "Взять выделенную"), ":/images/icon_stack.png",
		loc.tip("Use the selected node as this tool's shared parent in the current world.",
			"Назначить выделенную ноду общим родителем для этого инструмента в текущем мире."));
	auto *clear = button(uiText("Clear", "Сбросить"), ":/images/icon_delete_trash.png",
		loc.tip("Clear this tool's shared parent. New curves go to the world root and clones stay beside their originals.",
			"Сбросить общего родителя этого инструмента. Новые кривые попадут в корень мира, а копии останутся рядом с оригиналами."));

	const auto refresh = [this,label,select,clear]() {
		const bool loaded = World::isLoaded();
		const QByteArray value = loaded ? QByteArray(World::getData(key)) : QByteArray();
		const NodePtr parent = resolve(value.toInt());
		QString name = uiText("World root", "Корень мира");
		if (parent)
		{
			name = QString::fromUtf8(parent->getName());
			if (name.isEmpty()) name = QStringLiteral("#%1").arg(parent->getID());
		}
		else if (!value.isEmpty())
			name = uiText("Unavailable #%1 (world root)", "Недоступен №%1 (корень мира)").arg(value.toInt());
		label->setText(name);
		select->setEnabled(loaded);
		clear->setEnabled(!value.isEmpty());
	};
	QObject::connect(select, &QToolButton::clicked, row, [this,message,refresh]() {
		if (!World::isLoaded()) return;
		const auto *selection = ::UnigineEditor::Selection::getSelectorNodes();
		if (!selection || selection->empty())
		{
			message(uiText("Select a parent node in the World Hierarchy.", "Выделите родительскую ноду в World Hierarchy."));
			return;
		}
		const NodePtr parent = selection->getNodes()[0];
		if (!isNodeAlive(parent) || !resolve(parent->getID()))
		{
			message(uiText("Select a scene node outside this tool's curves.", "Выберите ноду сцены вне кривых этого инструмента."));
			return;
		}
		save(parent);
		refresh();
		message({});
	});
	QObject::connect(clear, &QToolButton::clicked, row, [this,message,refresh]() {
		if (!World::isLoaded()) return;
		save({});
		refresh();
		message({});
	});

	// Also follow world switches and layer reloads with no active curve.
	auto *timer = new QTimer(label);
	QObject::connect(timer, &QTimer::timeout, label, [label,refresh]() {
		if (label->isVisible()) refresh();
	});
	timer->start(300);
	refresh();
	return row;
}
}

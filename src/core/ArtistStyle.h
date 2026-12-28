#pragma once

#include <QComboBox>
#include <QStyleOption>
#include <QStylePainter>

class QPushButton;

namespace ArtistTool::ArtistStyle
{
inline const QColor dialTick(178, 200, 220);
inline const QColor disabledDialTick(120, 131, 143);

class Picker : public QComboBox
{
public:
	explicit Picker(QWidget *parent = nullptr) : QComboBox(parent) { setObjectName("artistPicker"); }

protected:
	void paintEvent(QPaintEvent *event) override
	{
		QComboBox::paintEvent(event);
		// Use the same menu indicator as Lay On, without the native combo button frame.
		QStyleOption arrow;
		arrow.initFrom(this);
		const int side = style()->pixelMetric(QStyle::PM_MenuButtonIndicator, &arrow, this);
		arrow.rect = QStyle::alignedRect(layoutDirection(), Qt::AlignRight | Qt::AlignVCenter,
			QSize(side, side), rect().adjusted(7, 0, -7, 0));
		QStylePainter painter(this);
		painter.drawPrimitive(QStyle::PE_IndicatorArrowDown, arrow);
	}
};

QString menus();
QString buttons();
void applyToPage(QWidget *page);
void setAction(QPushButton *button, const QString &role);
}

#include "UiHelpers.h"
#ifdef ARTIST_TOOL_DEV_PAGES
#include "Regression.h"
#endif
#include "ArtistStyle.h"
#include "Localization.h"

#include <UnigineEngine.h>
#include <UnigineFileSystem.h>
#include <UnigineImage.h>

#include <QAbstractSpinBox>
#include <QFrame>
#include <QScrollArea>
#include <QVBoxLayout>
#include <QApplication>
#include <QDialog>
#include <QLineEdit>
#include <QLabel>
#include <QTimer>
#include <QPlainTextEdit>
#include <QTextEdit>
#include <QButtonGroup>
#include <QCryptographicHash>
#include <QDial>
#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QFileInfo>
#include <QFont>
#include <QHash>
#include <QImage>
#include <QHBoxLayout>
#include <QKeyEvent>
#include <QMouseEvent>
#include <QWheelEvent>
#include <QPainter>
#include <QPixmap>
#include <QSettings>
#include <QStringList>
#include <UnigineVisualizer.h>

#include <QToolButton>
#include <QWidget>

#include <cmath>

namespace ArtistTool
{

namespace
{

// The arrows of a number field take about this much of its right edge.
const int SPIN_HANDLE_WIDTH = 18;
// The mouse goes this far for one step of the field.
const double SPIN_PIXELS_PER_STEP = 4.0;
// A press that moves less than this is a click.
const double SPIN_DRAG_START = 3.0;

// Turns a press on the arrows of a number field into a drag that changes its value.
class SpinBoxDrag : public QObject
{
public:
	explicit SpinBoxDrag(QAbstractSpinBox *box)
		: QObject(box)
		, box_(box)
	{
	}

protected:
	bool eventFilter(QObject *watched, QEvent *event) override
	{
		if (watched != box_ || !box_->isEnabled())
			return false;

		switch (event->type())
		{
			case QEvent::MouseButtonPress:
			case QEvent::MouseButtonDblClick:
			{
				const QMouseEvent *mouse = static_cast<QMouseEvent *>(event);
				if (mouse->button() != Qt::LeftButton
					|| mouse->position().x() < box_->width() - SPIN_HANDLE_WIDTH)
					return false;

				pressed_ = true;
				dragged_ = false;
				steps_done_ = 0;
				press_position_ = mouse->globalPosition();
				// The upper arrow or the lower one, as the box itself tells them apart.
				press_down_ = mouse->position().y() >= box_->height() / 2.0;
				box_->setFocus(Qt::MouseFocusReason);
				return true;
			}

			case QEvent::MouseMove:
			{
				if (!pressed_)
					return false;

				// Up and right add, down and left take away.
				const QPointF delta = static_cast<QMouseEvent *>(event)->globalPosition() - press_position_;
				const double pixels = delta.x() - delta.y();
				if (!dragged_ && qAbs(pixels) < SPIN_DRAG_START)
					return true;
				dragged_ = true;

				const int steps = int(pixels / SPIN_PIXELS_PER_STEP);
				if (steps != steps_done_)
				{
					box_->stepBy(steps - steps_done_);
					steps_done_ = steps;
				}
				return true;
			}

			case QEvent::MouseButtonRelease:
			{
				if (!pressed_ || static_cast<QMouseEvent *>(event)->button() != Qt::LeftButton)
					return false;

				pressed_ = false;
				// A click without a drag does what the arrow does: a step up or down.
				if (!dragged_)
					box_->stepBy(press_down_ ? -1 : 1);
				return true;
			}

			default:
				break;
		}
		return false;
	}

private:
	QAbstractSpinBox *box_{nullptr};
	bool pressed_{false};
	bool dragged_{false};
	bool press_down_{false};
	int steps_done_{0};
	QPointF press_position_;
};

} // namespace

namespace
{

// Draw both sets of marks after the native disk. The editor can override QDial's palette.
class AngleDial final : public QDial
{
public:
	explicit AngleDial(int major_step)
		: major_step_(major_step)
	{
	}

	// Wheel hardware may report fractions of a step. Keep the remainder
	// on this dial, including when a turn changes direction.
	void turn(int delta)
	{
		wheel_delta_ += delta;
		const int steps = wheel_delta_ / 120;
		wheel_delta_ %= 120;
		if (!steps) return;
		int value = this->value() + steps * singleStep();
		const int range = maximum() - minimum();
		if (wrapping() && range > 0)
		{
			while (value > maximum()) value -= range;
			while (value < minimum()) value += range;
		}
		setValue(qBound(minimum(), value, maximum()));
	}

protected:
	void paintEvent(QPaintEvent *event) override
	{
		QDial::paintEvent(event);
		const int range = maximum() - minimum();
		if (range <= 0)
			return;

		QPainter painter(this);
		painter.setRenderHint(QPainter::Antialiasing);
		painter.translate(width() / 2.0, height() / 2.0);
		const qreal radius = qMin(width(), height()) / 2.0;
		const qreal sweep = wrapping() ? 360.0 : 300.0;
		const QPen minor(isEnabled() ? ArtistStyle::dialTick : ArtistStyle::disabledDialTick, 1.2);
		const QPen major(isEnabled() ? iconColor() : ArtistStyle::disabledDialTick, 1.4);
		// Start at the lower end of the scale. On a wrapping dial the two ends coincide.
		painter.rotate(-sweep / 2);
		const int step = qMax(1, pageStep());
		for (int offset = 0; offset < range || (!wrapping() && offset == range); offset += step)
		{
			const bool main = major_step_ > 0 && (minimum() + offset) % major_step_ == 0;
			painter.setOpacity(main ? 1.0 : 0.5);
			painter.setPen(main ? major : minor);
			painter.drawLine(QPointF(0, -radius + 1), QPointF(0, -radius * (main ? 0.74 : 0.83)));
			painter.rotate(sweep * step / range);
		}
	}

	// One degree per step of the wheel (QDial takes several), round the circle when
	// the dial wraps.
	void wheelEvent(QWheelEvent *event) override
	{
		turn(event->angleDelta().y());
		event->accept();
	}

private:
	int major_step_{45};
	int wheel_delta_{0};
};

} // namespace

QDial *makeAngleDial(int minimum, int maximum, int major_step, int snap)
{
	QDial *dial = new AngleDial(major_step);
	dial->setRange(minimum, maximum);
	dial->setSingleStep(1);
	dial->setPageStep(15);
	if (major_step <= 0 || snap <= 0)
		return dial;

	// Turned with the mouse, it sticks to the main angles.
	QObject::connect(dial, &QDial::valueChanged, dial, [dial, major_step, snap](int value) {
		if (!dial->isSliderDown())
			return;
		const int nearest = int(std::lround(double(value) / major_step)) * major_step;
		if (nearest != value && std::abs(nearest - value) <= snap && nearest >= dial->minimum() && nearest <= dial->maximum())
			dial->setValue(nearest);
	});
	return dial;
}

#ifdef ARTIST_TOOL_DEV_PAGES
void Regression::dialTest()
{
	check("APP-09","Дробные шаги 4 × 30 и −240 дали −1° на обоих типах шкал. Проверены границы и отрисовка. Доставка событий фокуса не проверялась.",[]{
		QImage plain;
		for(int major:{0,45}){
			QScopedPointer<AngleDial> dial(static_cast<AngleDial *>(makeAngleDial(-180,180,major)));
			dial->setFixedSize(56,56);dial->setWrapping(true);dial->setValue(0);
			for(int i=1;i<=4;++i){dial->turn(30);AT_REQUIRE(dial->value()==i/4);}
			dial->turn(-240);AT_REQUIRE(dial->value()==-1);
			dial->setValue(180);dial->turn(120);AT_REQUIRE(dial->value()==-179);
			dial->turn(-240);AT_REQUIRE(dial->value()==179);
			QImage image(dial->size(),QImage::Format_ARGB32_Premultiplied);
			image.fill(Qt::transparent);dial->render(&image);
			if(!major)plain=image;else AT_REQUIRE(plain!=image);
		}
	},false);
}
#endif

void enableSpinBoxDrag(QAbstractSpinBox *box)
{
	box->installEventFilter(new SpinBoxDrag(box));
}

void keepFieldWidth(QWidget *field, int width)
{
	constexpr char key[] = "artist_tool_fixed_width";
	if (width > 0) field->setProperty(key, width);
	else width = field->property(key).toInt();
	if (width > 0 && (field->minimumWidth() != width || field->maximumWidth() != width))
		field->setFixedWidth(width);
}

bool filterFieldEvent(QObject *watched, QEvent *event)
{
	switch (event->type())
	{
		case QEvent::Wheel:
			if (auto *field = qobject_cast<QWidget *>(watched); field && !field->hasFocus())
			{
				event->ignore();
				return true;
			}
			break;
		case QEvent::StyleChange:
		case QEvent::Polish:
			if (auto *field = qobject_cast<QWidget *>(watched)) keepFieldWidth(field);
			break;
		case QEvent::FocusIn:
			if (auto *box = qobject_cast<QAbstractSpinBox *>(watched))
				QTimer::singleShot(0, box, &QAbstractSpinBox::selectAll);
			break;
		default: break;
	}
	return false;
}

QHBoxLayout *makeUvRotation(QDial *&dial, QObject *page, int default_angle,
	const QString &tooltip, const QString &reset_tooltip)
{
	dial = makeAngleDial(-180, 180);
	dial->setWrapping(true);
	dial->setFixedSize(56, 56);
	dial->setToolTip(tooltip);
	dial->setFocusPolicy(Qt::StrongFocus);
	dial->installEventFilter(page);
	auto *title = new QLabel(uiText("UV Rotation", "Поворот UV"));
	auto *value = new QLabel;
	title->setToolTip(tooltip);
	value->setToolTip(tooltip);
	// A snapped angle can emit valueChanged twice. Read the resulting value.
	const auto refresh = [dial, value]() {
		value->setText(QString::fromUtf8("%1°").arg(dial->value()));
	};
	refresh();
	QObject::connect(dial, &QDial::valueChanged, value, refresh);
	auto *info = new QVBoxLayout;
	info->setSpacing(1);
	info->addStretch(1);
	info->addWidget(title);
	info->addWidget(value);
	info->addStretch(1);
	auto *row = new QHBoxLayout;
	row->setSpacing(6);
	row->addWidget(dial, 0, Qt::AlignVCenter);
	row->addLayout(info);
	row->addWidget(makeResetButton(reset_tooltip, dial, [dial, default_angle]() {
		dial->setValue(default_angle);
	}), 0, Qt::AlignVCenter);
	return row;
}

QVBoxLayout *makeScrollablePage(QWidget *page)
{
	auto *outer = new QVBoxLayout(page);
	outer->setContentsMargins(0, 0, 0, 0);
	auto *scroll = new QScrollArea;
	scroll->setFrameShape(QFrame::NoFrame);
	scroll->setWidgetResizable(true);
	outer->addWidget(scroll);
	auto *content = new QWidget;
	auto *layout = new QVBoxLayout(content);
	scroll->setWidget(content);
	return layout;
}

QString pluginIconsDir()
{
	const QDir app_dir(QString::fromUtf8(Unigine::Engine::get()->getAppPath()));
	return QDir::cleanPath(app_dir.filePath(QString::fromUtf8("plugins/zloy_pingvin/artist_tool/icons")));
}

QIcon findEditorIcon(const QString &file_name)
{
	// Most icons of the editor are in ":/images".
	const QString usual = QString::fromUtf8(":/images/") + file_name;
	if (QFile::exists(usual))
		return QIcon(usual);

	QDirIterator it(QString::fromUtf8(":/"), {file_name}, QDir::Files, QDirIterator::Subdirectories);
	return it.hasNext() ? QIcon(it.next()) : QIcon();
}

QIcon nodeTypeIcon(const char *type_name)
{
	static QHash<QString, QIcon> icons;
	const QString name = QString::fromUtf8(type_name);
	const auto found = icons.constFind(name);
	if (found != icons.constEnd())
		return found.value();

	// The icons are in core.ung, which Qt can not open: they are read by the engine, the
	// way the editor does it.
	QIcon icon;
	const QByteArray path = QString::fromUtf8("core/gui/node_icons/%1_x16.png").arg(name).toUtf8();
	Unigine::ImagePtr image = Unigine::Image::create();
	if (Unigine::FileSystem::isFileExist(path.constData()) && image->load(path.constData())
		&& (!image->isCompressedFormat() && image->getFormat() <= Unigine::Image::FORMAT_RGBA8
			|| image->convertToFormat(Unigine::Image::FORMAT_RGBA8)))
	{
		const int width = image->getWidth();
		const int height = image->getHeight();
		const int channels = image->getNumChannels();
		const unsigned char *pixels = image->getPixels2D();
		if (width > 0 && height > 0 && pixels)
		{
			QImage picture(width, height, QImage::Format_RGBA8888);
			for (int y = 0; y < height; ++y)
			{
				unsigned char *line = picture.scanLine(y);
				for (int x = 0; x < width; ++x)
				{
					const unsigned char *p = pixels + (y * width + x) * channels;
					// Gray, gray with alpha, RGB, RGBA.
					line[x * 4 + 0] = p[0];
					line[x * 4 + 1] = channels >= 3 ? p[1] : p[0];
					line[x * 4 + 2] = channels >= 3 ? p[2] : p[0];
					line[x * 4 + 3] = channels == 4 ? p[3] : channels == 2 ? p[1] : 255;
				}
			}
			icon = QIcon(QPixmap::fromImage(picture));
		}
	}
	icons.insert(name, icon);
	return icon;
}

bool isEscapeFree(QObject *watched)
{
	if (QApplication::activeModalWidget() || QApplication::activePopupWidget())
		return false;
	for (QObject *object : {watched, static_cast<QObject *>(QApplication::focusWidget())})
	{
		if (qobject_cast<QLineEdit *>(object) || qobject_cast<QTextEdit *>(object)
			|| qobject_cast<QPlainTextEdit *>(object) || qobject_cast<QAbstractSpinBox *>(object))
			return false;
		if (const QWidget *widget = qobject_cast<QWidget *>(object))
		{
			if (qobject_cast<const QDialog *>(widget->window()))
				return false;
		}
	}
	return true;
}

int latinKey(const QKeyEvent *key)
{
#ifdef _WIN32
	// The virtual key of a letter is the code of its capital, the same as Qt::Key_A to Qt::Key_Z.
	const quint32 virtual_key = key->nativeVirtualKey();
	if (virtual_key >= 0x41 && virtual_key <= 0x5A)
		return int(virtual_key);
#endif
	return key->key();
}

bool isTypingInField(QObject *watched)
{
	if (QApplication::activeModalWidget() || QApplication::activePopupWidget())
		return true;
	for (QObject *object : {watched, static_cast<QObject *>(QApplication::focusWidget())})
	{
		if (const QLineEdit *line = qobject_cast<const QLineEdit *>(object))
		{
			if (!line->isReadOnly())
				return true;
		}
		if (const QTextEdit *text = qobject_cast<const QTextEdit *>(object))
		{
			if (!text->isReadOnly())
				return true;
		}
		if (const QPlainTextEdit *text = qobject_cast<const QPlainTextEdit *>(object))
		{
			if (!text->isReadOnly())
				return true;
		}
		if (qobject_cast<QAbstractSpinBox *>(object))
			return true;
	}
	return false;
}

QString axisColor(int axis)
{
	const char *const colors[3] = {"#e05a5a", "#6cc06c", "#5a8ce0"};
	return QString::fromUtf8(colors[axis < 0 || axis > 2 ? 0 : axis]);
}

QColor iconColor()
{
	return QColor(228, 228, 228);
}

QIcon makeFilterIcon()
{
	QPixmap pixmap(32, 32);
	pixmap.fill(Qt::transparent);

	QPainter painter(&pixmap);
	painter.setRenderHint(QPainter::Antialiasing);
	painter.setPen(Qt::NoPen);
	painter.setBrush(iconColor());

	// A funnel.
	const QPointF points[] = {QPointF(3, 5), QPointF(29, 5), QPointF(19, 17), QPointF(19, 28),
		QPointF(13, 24), QPointF(13, 17)};
	painter.drawPolygon(points, 6);
	return QIcon(pixmap);
}

QIcon makeRulerIcon()
{
	QPixmap pixmap(32, 32);
	pixmap.fill(Qt::transparent);

	QPainter painter(&pixmap);
	painter.setRenderHint(QPainter::Antialiasing);

	// A ruler lying from the bottom left to the top right, with ticks along its upper
	// edge, every other one longer.
	painter.translate(16, 16);
	painter.rotate(-45);
	painter.setPen(QPen(iconColor(), 2.4));
	painter.setBrush(Qt::NoBrush);
	painter.drawRoundedRect(QRectF(-15, -5.5, 30, 11), 1.5, 1.5);
	painter.setPen(QPen(iconColor(), 2.0, Qt::SolidLine, Qt::FlatCap));
	for (int i = 0; i < 5; ++i)
	{
		const qreal x = -10 + i * 5;
		painter.drawLine(QPointF(x, -5.5), QPointF(x, i % 2 ? -1.5 : 0.5));
	}
	return QIcon(pixmap);
}

QIcon makeAngleIcon()
{
	QPixmap pixmap(32, 32);
	pixmap.fill(Qt::transparent);

	QPainter painter(&pixmap);
	painter.setRenderHint(QPainter::Antialiasing);

	// Two sides from the corner at the bottom left: one along the bottom, one up to
	// the right, and an arc between them.
	painter.setPen(QPen(iconColor(), 2.6, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
	painter.setBrush(Qt::NoBrush);
	const QPointF lines[] = {QPointF(29, 27), QPointF(4, 27), QPointF(22, 5)};
	painter.drawPolyline(lines, 3);
	painter.setPen(QPen(iconColor(), 2.0, Qt::SolidLine, Qt::FlatCap));
	painter.drawArc(QRectF(4 - 13, 27 - 13, 26, 26), 0, 51 * 16);
	return QIcon(pixmap);
}

QIcon makeFigureIcon()
{
	QPixmap pixmap(32, 32);
	pixmap.fill(Qt::transparent);

	QPainter painter(&pixmap);
	painter.setRenderHint(QPainter::Antialiasing);
	painter.setPen(Qt::NoPen);
	painter.setBrush(iconColor());

	// A head, and the body with the arms and the legs as one shape.
	painter.drawEllipse(QRectF(12.5, 1, 7, 7));
	const QPointF body[] = {
		QPointF(10, 9.5), QPointF(22, 9.5), QPointF(24.5, 12), QPointF(25, 20), QPointF(22.5, 20),
		QPointF(22, 14), QPointF(21, 14), QPointF(20.5, 31), QPointF(17, 31), QPointF(16, 21),
		QPointF(15, 31), QPointF(11.5, 31), QPointF(11, 14), QPointF(10, 14), QPointF(9.5, 20),
		QPointF(7, 20), QPointF(7.5, 12),
	};
	painter.drawPolygon(body, int(sizeof(body) / sizeof(body[0])));
	return QIcon(pixmap);
}

QIcon makeResetIcon()
{
	QPixmap pixmap(32, 32);
	pixmap.fill(Qt::transparent);

	QPainter painter(&pixmap);
	painter.setRenderHint(QPainter::Antialiasing);

	// A clockwise circular arrow: a ring open at the top right, with the arrow head
	// at its top end pointing to the right.
	painter.setPen(QPen(iconColor(), 3.6, Qt::SolidLine, Qt::FlatCap));
	painter.setBrush(Qt::NoBrush);
	painter.drawArc(QRectF(5, 7, 20, 20), 80 * 16, 290 * 16);

	painter.setPen(Qt::NoPen);
	painter.setBrush(iconColor());
	const QPointF head[] = {QPointF(16, 0.5), QPointF(16, 13.5), QPointF(25.5, 7)};
	painter.drawPolygon(head, 3);
	return QIcon(pixmap);
}

QIcon makeToggleIcon(const QString &path)
{
	const QPixmap light(path);
	if (light.isNull())
		return QIcon();

	QPixmap dark = light;
	{
		QPainter painter(&dark);
		painter.setCompositionMode(QPainter::CompositionMode_SourceIn);
		painter.fillRect(dark.rect(), QColor(28, 28, 28));
	}

	QIcon icon;
	icon.addPixmap(light, QIcon::Normal, QIcon::Off);
	icon.addPixmap(dark, QIcon::Normal, QIcon::On);
	return icon;
}

void addCurvePointButtons(QHBoxLayout *row, const QString &tooltip,
	QToolButton *&smooth, QToolButton *&corner, QToolButton *&subdivide)
{
	auto make = [&](const QString &text, const char *icon, bool checkable) {
		auto *button = new QToolButton;
		button->setText(text);
		button->setIcon(QIcon(QString::fromUtf8(icon)));
		button->setIconSize(QSize(16, 16));
		button->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
		button->setFocusPolicy(Qt::NoFocus);
		button->setCheckable(checkable);
		if (checkable) button->setToolTip(tooltip);
		row->addWidget(button);
		return button;
	};
	smooth = make(uiText("Smooth", "Плавная"), ":/images/icon_stroke_default.png", true);
	corner = make(uiText("Corner", "Угол"), ":/images/icon_curvature.png", true);
	subdivide = make(uiText("Subdivide", "Разделить"), ":/sandworm/images/icon_point.png", false);
	row->addStretch(1);
}

QToolButton *makeResetButton(const QString &tooltip, QObject *context, const std::function<void()> &reset)
{
	QToolButton *button = new QToolButton;
	button->setAutoRaise(true);
	button->setIcon(makeResetIcon());
	button->setIconSize(QSize(16, 16));
	button->setFixedSize(22, 22);
	button->setFocusPolicy(Qt::NoFocus);
	button->setToolTip(tooltip);
	QObject::connect(button, &QToolButton::clicked, context, [reset]() { reset(); });
	return button;
}

QString toggleButtonStyle(const QString &color, const QString &off_text_color, int min_width)
{
	return QString::fromUtf8(
		"QToolButton { color: %2; font-weight: bold; background-color: #393d42;"
		" border: 1px solid #555b63; border-radius: 4px; padding: 3px 0px; min-width: %3px; }"
		"QToolButton:hover { background-color: #505861; }"
		"QToolButton:checked { color: #1c1c1c; background-color: %1; border-color: %1; }"
		"QToolButton:disabled { color: #8e959c; }")
		.arg(color, off_text_color).arg(min_width);
}

QString choiceButtonStyle()
{
	return QString::fromUtf8(
		"QToolButton { color: #e4e4e4; font-weight: bold; background-color: #3b3e43;"
		" border: 1px solid #5a5d63; border-radius: 3px; padding: 3px 6px; min-width: 64px; }"
		"QToolButton:hover { background-color: #4b4e54; }"
		"QToolButton:pressed { background-color: #2f3236; }"
		"QToolButton:checked { color: white; background-color: #2f6fd6; border-color: #2f6fd6; }"
		"QToolButton:disabled { color: #7a7a7a; }");
}

namespace
{
int visualizer_requests = 0;
bool visualizer_turned_on = false;
} // namespace

void requestVisualizer()
{
	if (visualizer_requests++ > 0)
		return;
	visualizer_turned_on = Unigine::Visualizer::getMode() == Unigine::Visualizer::MODE_DISABLED;
	if (visualizer_turned_on)
		Unigine::Visualizer::setMode(Unigine::Visualizer::MODE_ENABLED_DEPTH_TEST_ENABLED);
}

void releaseVisualizer()
{
	if (visualizer_requests <= 0 || --visualizer_requests > 0)
		return;
	if (visualizer_turned_on && Unigine::Visualizer::getMode() == Unigine::Visualizer::MODE_ENABLED_DEPTH_TEST_ENABLED)
		Unigine::Visualizer::setMode(Unigine::Visualizer::MODE_DISABLED);
	visualizer_turned_on = false;
}

QButtonGroup *makeAxisButtons(QHBoxLayout *layout, QObject *parent, const QString &tooltip)
{
	QButtonGroup *group = new QButtonGroup(parent);
	group->setExclusive(true);

	const char *const names[6] = {"X+", "X-", "Y+", "Y-", "Z+", "Z-"};
	for (int id = 0; id < 6; ++id)
	{
		const QString color = axisColor(id / 2);

		QToolButton *button = new QToolButton;
		button->setText(QString::fromUtf8(names[id]));
		button->setCheckable(true);
		button->setFocusPolicy(Qt::NoFocus);
		button->setToolTip(tooltip);
		button->setStyleSheet(toggleButtonStyle(color, color, 34));
		group->addButton(button, id);
		layout->addWidget(button);
	}
	return group;
}

QVBoxLayout *framedSectionLayout(QToolButton *header, QWidget *body)
{
	auto *layout = new QVBoxLayout;
	layout->setSpacing(0);
	layout->addWidget(header);
	layout->addWidget(body);
	return layout;
}

QToolButton *makeFramedSectionHeader(const QString &title, QWidget *body)
{
	body->setAttribute(Qt::WA_StyledBackground);
	body->setObjectName("artistSectionBody");
	body->setContentsMargins(5, 4, 5, 4);

	QToolButton *header = new QToolButton;
	header->setObjectName("artistSectionHeader");
	header->setText(title);
	header->setCheckable(true);
	header->setChecked(true);
	header->setArrowType(Qt::DownArrow);
	header->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
	header->setFocusPolicy(Qt::NoFocus);
	header->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
	QFont font = header->font();
	font.setBold(true);
	header->setFont(font);

	QObject::connect(header, &QToolButton::toggled, body, [header, body](bool expanded) {
		header->setArrowType(expanded ? Qt::DownArrow : Qt::RightArrow);
		body->setVisible(expanded);
	});
	return header;
}

namespace
{

// "projects/<name>_<hash>": the name of the project folder for reading, and a hash of
// the whole path, so that two projects of the same name do not share it.
QString project_group()
{
	const QString data = QDir::cleanPath(QDir::fromNativeSeparators(QString::fromUtf8(Unigine::Engine::get()->getDataPath()))).toLower();
	QString name = QDir(data).dirName() == QLatin1String("data") ? QFileInfo(data).dir().dirName() : QDir(data).dirName();
	for (QChar &c : name)
	{
		if (!c.isLetterOrNumber() || c.unicode() >= 128)
			c = QLatin1Char('_');
	}
	const QString hash = QString::fromLatin1(QCryptographicHash::hash(data.toUtf8(), QCryptographicHash::Md5).toHex().left(8));
	return QString::fromUtf8("projects/") + name + QLatin1Char('_') + hash;
}

} // namespace

void removeProjectSettings(QSettings &settings, const char *tool_group, const QStringList &global_keys)
{
	settings.beginGroup(QString::fromUtf8(tool_group));
	for (const QString &key : global_keys)
		settings.remove(key);
	settings.remove(project_group());
	settings.endGroup();
}

void beginProjectGroup(QSettings &settings, const char *tool_group, const QStringList &global_keys)
{
	const QString group = project_group();

	settings.beginGroup(QString::fromUtf8(tool_group));
	for (const QString &key : settings.childKeys())
	{
		if (global_keys.contains(key))
			continue;
		const QString moved = group + QLatin1Char('/') + key;
		if (!settings.contains(moved))
			settings.setValue(moved, settings.value(key));
		settings.remove(key);
	}
	settings.beginGroup(group);
}

} // namespace ArtistTool

#include "ClusterPaintPresets.h"
#include "ClusterPaintBrush.h"
#include "ClusterPaintView.h"
#include "Localization.h"
#include "UiHelpers.h"
#include "UndoActions.h"

#include <UnigineEngine.h>
#include <UnigineFileSystem.h>
#include <UnigineWorld.h>
#include <editor/UnigineUndo.h>
#include <QApplication>
#include <QAbstractItemModel>
#include <QComboBox>
#include <QDoubleSpinBox>
#include <QDir>
#include <QEvent>
#include <QFile>
#include <QInputDialog>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLabel>
#include <QMenu>
#include <QMessageBox>
#include <QMouseEvent>
#include <QCheckBox>
#include <QSaveFile>
#include <QSettings>
#include <QSet>
#include <QTimer>
#include <QToolButton>
#include <QUuid>
#include <QVBoxLayout>
#include <algorithm>
#include <functional>
#ifdef ARTIST_TOOL_DEV_PAGES
#include "Regression.h"
#include "ViewportPicking.h"
#include <QTemporaryDir>
#include <UnigineXml.h>
#include <UnigineObjects.h>
#endif

namespace ArtistTool
{
namespace
{
// No preset selected is a placeholder. The empty paint set is an explicit choice.
constexpr char EMPTY_PRESET[] = ":empty:";

QString worldPath()
{
	if (!Unigine::World::isLoaded()) return {};
	return QDir::fromNativeSeparators(QString::fromUtf8(Unigine::FileSystem::getVirtualPath(Unigine::World::getPath()).get()));
}

QDir presetDir()
{
	QDir root(QString::fromUtf8(Unigine::Engine::get()->getDataPath()));
	return QDir(root.absoluteFilePath("../tools/artist_tool/cluster_paint/presets"));
}

QJsonObject readPreset(const QString &file, const QDir &dir=presetDir())
{
	QFile input(dir.filePath(file));
	if (!input.open(QIODevice::ReadOnly)) return {};
	return QJsonDocument::fromJson(input.readAll()).object();
}

bool belongsTo(const QJsonObject &preset, const QString &world)
{
	return !world.isEmpty() && preset.value("version") == QJsonValue(1)
		&& preset.value("world").toString() == world && !preset.value("name").toString().trimmed().isEmpty()
		&& preset.value("clusters").isArray() && !preset.value("clusters").toArray().isEmpty();
}

QString title() { return uiText("Cluster Paint Presets", "Пресеты Cluster Paint"); }

class SelectPresetAction final : public TrackedEditorAction
{
public:
	SelectPresetAction(const QString &before, const QString &after, std::function<void(const QString &)> select)
		: before_(before), after_(after), select_(std::move(select)) {}
	void apply() override { select_(after_); }
	void undo() override { select_(before_); }
	void redo() override { select_(after_); }
private:
	QString before_, after_;
	std::function<void(const QString &)> select_;
};

struct BrushSettings
{
	QWidget *radius{};
	QWidget *density{};
	QWidget *filter{};
	// The native Cluster Paint filter has two modifiers followed by eight object types.
	static constexpr int filter_count = 10;

	bool open(QWidget *view)
	{
		if (!view) return false;
		for (auto *widget : view->findChildren<QWidget *>())
		{
			if (widget->inherits("FilterListWidget")) filter = widget;
			if (!qobject_cast<QDoubleSpinBox *>(widget) && !isClusterPaintSlider(widget)) continue;
			if (widget->toolTip() == "Global multiplier for density") density = widget;
			if (widget->toolTip().contains("Size of the brush", Qt::CaseInsensitive)) radius = widget;
		}
		return density && filter && filter->metaObject()->indexOfSignal("onStateChanged(State)") >= 0;
	}

	bool accepts(const QJsonObject &settings) const
	{
		const auto multiplier = settings.value("density_multiplier");
		const auto mask = settings.value("surface_mask");
		const auto *spin = qobject_cast<QDoubleSpinBox *>(density);
		return multiplier.isDouble() && multiplier.toDouble() >= (spin ? spin->minimum() : 0.0)
			&& multiplier.toDouble() <= (spin ? spin->maximum() : Unigine::Math::Consts::INF)
			&& mask.isDouble() && mask.toInt(-1) >= 0 && mask.toInt(-1) < (1 << filter_count);
	}

	void apply(const QJsonObject &settings) const
	{
		const int mask = settings.value("surface_mask").toInt();
		QMetaObject::invokeMethod(filter, "onStateChanged", Qt::DirectConnection, QGenericArgument("State", &mask));
		const double value = settings.value("density_multiplier").toDouble();
		if (auto *spin = qobject_cast<QDoubleSpinBox *>(density))
			spin->setValue(value);
		else
			QMetaObject::invokeMethod(density, "valueChanged", Qt::DirectConnection, Q_ARG(double, value));
	}

	bool capture(QJsonObject &settings) const
	{
		double multiplier;
		if (!readClusterPaintValue(density, multiplier)) return false;
		// The native filter constructs its checkboxes from its current bit mask
		// when opened. Read them in native order, independent of editor language.
		int mask = -1;
		QObject timer_context;
		QTimer::singleShot(0, &timer_context, [&] {
			for (auto *popup : filter->findChildren<QWidget *>(QString(), Qt::FindDirectChildrenOnly))
			{
				if (popup->windowType() != Qt::Popup || !popup->isVisible()) continue;
				const auto options = popup->findChildren<QCheckBox *>(QString(), Qt::FindDirectChildrenOnly);
				if (options.size() == filter_count)
				{
					mask = 0;
					for (int i = 0; i < options.size(); ++i)
						if (options[i]->isChecked()) mask |= 1 << i;
				}
				popup->close();
				break;
			}
		});
		const QPoint point = filter->rect().center();
		QMouseEvent press(QEvent::MouseButtonPress, QPointF(point), QPointF(filter->mapToGlobal(point)),
			Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
		QApplication::sendEvent(filter, &press);
		if (mask < 0) return false;
		settings = {{"density_multiplier", multiplier}, {"surface_mask", mask}};
		return true;
	}
};
}

ClusterPaintPresets::ClusterPaintPresets(QObject *parent) : QObject(parent)
{
	QSettings settings("zloy_pingvin", "artist_tool");
	beginProjectGroup(settings, "cluster_paint", {});
	enabled_ = settings.value("enabled", true).toBool();
	reset_on_close_ = settings.value("reset_on_close", true).toBool();
	if (enabled_) watch();
}

ClusterPaintPresets::~ClusterPaintPresets()
{
	detach();
}

void ClusterPaintPresets::detach()
{
	qApp->removeEventFilter(this);
	disconnect(removal_connection_);
	disconnect(close_connection_);
	closing_ids_.clear();
	closing_world_.clear();
	delete row_.data();
	view_.clear();
}

void ClusterPaintPresets::setEnabled(bool enabled)
{
	if (enabled_ == enabled) return;
	enabled_ = enabled;
	QSettings settings("zloy_pingvin", "artist_tool");
	beginProjectGroup(settings, "cluster_paint", {});
	settings.setValue("enabled", enabled);
	if (enabled) watch();
	else detach();
}

void ClusterPaintPresets::setResetOnClose(bool enabled)
{
	reset_on_close_ = enabled;
	QSettings settings("zloy_pingvin", "artist_tool");
	beginProjectGroup(settings, "cluster_paint", {});
	settings.setValue("reset_on_close", enabled);
}

void ClusterPaintPresets::watch()
{
	qApp->installEventFilter(this);
	for (auto *widget : QApplication::allWidgets())
		if (widget->isVisible() && widget->inherits("tools::ClusterEditorWidget")) { attach(widget); break; }
}

bool ClusterPaintPresets::eventFilter(QObject *object, QEvent *event)
{
	if (event->type() == QEvent::Show && object->inherits("tools::ClusterEditorWidget"))
	{
		QPointer<QWidget> widget = qobject_cast<QWidget *>(object);
		QTimer::singleShot(0, this, [this, widget] { if (enabled_ && widget && widget->isVisible()) attach(widget); });
	}
	return false;
}

void ClusterPaintPresets::attach(QWidget *widget)
{
	if (view_ == widget && row_) { refresh(selected_file_); return; }
	auto *layout = qobject_cast<QVBoxLayout *>(widget->layout());
	if (!layout) return;
	delete row_.data();
	view_ = widget;
	disconnect(removal_connection_);
	disconnect(close_connection_);
	closing_ids_.clear();
	if (auto *source = clusterPaintSource(widget))
	{
		// The mode saves its settings and empties the model inside its own
		// onDisabled handler. Keep the active IDs before those rows disappear.
		removal_connection_ = connect(source, &QAbstractItemModel::rowsAboutToBeRemoved, this,
			[this, source](const QModelIndex &parent, int first, int last) {
				if (!reset_on_close_ || parent.isValid() || first != 0 || last + 1 != source->rowCount()) return;
				closing_world_ = worldPath();
				closing_ids_ = activeClusterPaintIds(source);
				// Removing the last cluster by hand emits the same model signal,
				// but only a mode exit emits onDisabled in this call stack.
				QTimer::singleShot(0, this, [this] { closing_ids_.clear(); closing_world_.clear(); });
			});
		close_connection_ = connect(source->parent(), SIGNAL(onDisabled()), this, SLOT(paintModeClosed()));
	}
	row_ = new QWidget(widget);
	row_->setObjectName(QString::fromUtf8("ArtistToolClusterPresets"));
	auto *line = new QHBoxLayout(row_);
	line->setContentsMargins(2, 0, 2, 6);
	line->addWidget(new QLabel(uiText("Preset", "Пресет"), row_));
	combo_ = new QComboBox(row_);
	combo_->setPlaceholderText(uiText("Select preset…", "Выбрать пресет…"));
	combo_->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
	combo_->setMinimumContentsLength(8);
	line->addWidget(combo_, 1);
	auto *button = new QToolButton(row_);
	button->setToolButtonStyle(Qt::ToolButtonTextOnly);
	button->setText(uiText("Save preset", "Сохранить пресет"));
	button->setToolTip(uiText("Save a new preset or update the selected preset.",
		"Сохранить новый пресет или обновить выбранный."));
	button->setPopupMode(QToolButton::InstantPopup);
	auto *menu = new QMenu(button);
	button->setMenu(menu);
	line->addWidget(button);
	auto *select_active = new QToolButton(row_);
	select_active->setObjectName("ArtistToolSelectActiveClusters");
	select_active->setText(uiText("Select all active", "Выделить все активные"));
	select_active->setStyleSheet(choiceButtonStyle());
	select_active->setToolTip(uiText("Select all clusters with Spawn When Drawing enabled.",
		"Выделить все кластеры с включённым Spawn When Drawing."));
	connect(select_active, &QToolButton::clicked, row_, [widget] { selectActiveClusterPaintRows(widget); });
	line->addWidget(select_active);
	auto *rounding = new QCheckBox(uiText("Stochastic rounding", "Вероятностное округление"), row_);
	rounding->setObjectName("ArtistToolStochasticRounding");
	rounding->setToolTip(uiText("Draw uses each cluster's fractional density as a probability per stamp.",
		"При рисовании дробная часть плотности задаёт вероятность дополнительного экземпляра для каждого отпечатка."));
	line->addWidget(rounding);
	auto *single = new QCheckBox(uiText("Random cluster", "Случайный кластер"), row_);
	single->setObjectName("ArtistToolRandomSingle");
	single->setToolTip(uiText("Single Object places one instance per click. Each active cluster has the same chance.",
		"Single Object ставит один экземпляр за клик. У каждого активного кластера одинаковый шанс."));
	line->addWidget(single);
	single->hide();
	BrushSettings brush;
	if (brush.open(widget) && brush.radius)
	{
		auto *draw = new ClusterPaintBrush(widget, brush.radius, brush.density, row_);
		addClusterSpacingField(widget, row_);
		const auto update_mode = [draw, rounding, single] {
			const bool is_single = draw->isSingleMode();
			single->setVisible(is_single);
			rounding->setVisible(!is_single);
		};
		connect(draw, &ClusterPaintBrush::modeChanged, row_, update_mode);
		update_mode();
		connect(brush.filter, SIGNAL(onStateChanged(State)), draw, SLOT(setMask(State)));
		QPointer<QAbstractItemModel> source = clusterPaintSource(widget);
		auto *spacing_refresh = new QTimer(draw);
		spacing_refresh->setSingleShot(true);
		const auto sync_options = [draw, source, brush, rounding, single] {
			const bool spacing = !clusterSpacingRadii(source, true).isEmpty();
			if ((spacing || rounding->isChecked() || single->isChecked()) && !draw->hasMask())
			{
				QJsonObject settings;
				if (!brush.capture(settings)) return false;
				draw->setMask(settings["surface_mask"].toInt());
			}
			return draw->setOptions(rounding->isChecked(), single->isChecked(), spacing);
		};
		connect(spacing_refresh, &QTimer::timeout, draw, sync_options);
		const auto schedule = [spacing_refresh] { spacing_refresh->start(0); };
		if (source)
		{
			connect(source, &QAbstractItemModel::dataChanged, draw, schedule);
			connect(source, &QAbstractItemModel::modelReset, draw, schedule);
			connect(source, &QAbstractItemModel::rowsInserted, draw, schedule);
			connect(source, &QAbstractItemModel::rowsRemoved, draw, schedule);
		}
		connect(UnigineEditor::Undo::instance(), &UnigineEditor::Undo::activity, draw, schedule);
		schedule();
		for (auto *option : {rounding, single})
			connect(option, &QCheckBox::toggled, draw, [sync_options, option](bool on) {
				if (!sync_options() && on)
				{
					option->setChecked(false);
					QMessageBox::warning(option, title(), uiText("Could not connect to Cluster Paint.",
						"Не удалось подключиться к Cluster Paint."));
				}
			});
	}
	else rounding->setEnabled(false);
	layout->insertWidget(1, row_);
	auto action = [&](const QString &name, Edit operation) {
		return menu->addAction(name, this, [this, operation] { edit(operation); });
	};
	action(uiText("Save as new…", "Сохранить как новый…"), Edit::Create);
	auto *update = action(uiText("Update current", "Обновить текущий"), Edit::Update);
	auto *rename = action(uiText("Rename…", "Переименовать…"), Edit::Rename);
	auto *remove = action(uiText("Delete…", "Удалить…"), Edit::Remove);
	connect(menu, &QMenu::aboutToShow, this, [this, update, rename, remove] {
		refresh(selected_file_);
		for (auto *item : {update, rename, remove}) item->setEnabled(combo_->currentIndex() > 0);
	});
	connect(combo_, &QComboBox::activated, this, [this](int) { apply(); });
	// A world can be opened without recreating the tool window.
	auto *timer = new QTimer(row_);
	connect(timer, &QTimer::timeout, this, [this] {
		if (row_->isVisible() && world_ != worldPath()) refresh();
	});
	timer->start(500);
	refresh(selected_file_);
}

void ClusterPaintPresets::paintModeClosed()
{
	if (!reset_on_close_) return;
	if (!closing_world_.isEmpty() && closing_world_ == worldPath())
		clearSavedClusterDrawFlags(closing_ids_);
	closing_ids_.clear();
	closing_world_.clear();
	selected_file_ = QString::fromLatin1(EMPTY_PRESET);
	if (combo_) combo_->setCurrentIndex(combo_->findData(selected_file_));
}

void ClusterPaintPresets::refresh(const QString &file)
{
	const QString wanted = file;
	world_ = worldPath();
	combo_->clear();
	combo_->addItem(uiText("Empty (all off)", "Пустой (все выключены)"), QString::fromLatin1(EMPTY_PRESET));
	QList<QPair<QString, QString>> entries;
	for (const QString &name : presetDir().entryList({"*.json"}, QDir::Files))
	{
		const auto preset = readPreset(name);
		if (belongsTo(preset, world_)) entries.append({preset["name"].toString(), name});
	}
	std::sort(entries.begin(), entries.end(), [](const auto &a, const auto &b) {
		const int order = a.first.compare(b.first, Qt::CaseInsensitive);
		return order == 0 ? a.second < b.second : order < 0;
	});
	for (const auto &entry : entries) combo_->addItem(entry.first, entry.second);
	combo_->setCurrentIndex(combo_->findData(wanted));
	selected_file_ = combo_->currentData().toString();
	row_->setEnabled(!world_.isEmpty());
}

void ClusterPaintPresets::apply()
{
	const QString file = combo_->currentData().toString();
	if (file.isEmpty()) return;
	const bool empty = file == QLatin1String(EMPTY_PRESET);
	const auto preset = empty ? QJsonObject{} : readPreset(file);
	QString error;
	int missing = 0;
	BrushSettings brush;
	const auto saved_brush = preset.value("brush");
	if (world_.isEmpty() || world_ != worldPath() || (!empty && !belongsTo(preset, world_)))
		error = uiText("This preset is unavailable for the current world.", "Пресет недоступен для текущего мира.");
	else if (!saved_brush.isUndefined() && !brush.open(view_))
		error = uiText("Could not access the Cluster Paint brush controls.", "Не удалось подключиться к полям кисти Cluster Paint.");
	else if (!saved_brush.isUndefined() && !brush.accepts(saved_brush.toObject()))
		error = uiText("Could not read the preset brush settings.", "Не удалось прочитать настройки кисти пресета.");
	else
	{
		using UnigineEditor::Undo;
		Undo::begin();
		if (applyClusterPaint(view_, preset["clusters"].toArray(), missing, error))
		{
			if (!saved_brush.isUndefined()) brush.apply(saved_brush.toObject());
			selectFile(file);
			Undo::commit();
			if (missing) QMessageBox::information(view_, title(), uiText("Applied. Missing clusters: %1.", "Пресет применён. Отсутствующих кластеров: %1.").arg(missing));
			return;
		}
		Undo::rollback();
	}
	refresh(selected_file_);
	QMessageBox::warning(view_, title(), error);
}

void ClusterPaintPresets::selectFile(const QString &file)
{
	if (selected_file_ == file) return;
	auto select = [owner = QPointer<ClusterPaintPresets>(this), world = world_](const QString &name) {
		if (!owner || worldPath() != world) return;
		owner->selected_file_ = name;
		if (owner->combo_) owner->combo_->setCurrentIndex(owner->combo_->findData(name));
	};
	UnigineEditor::Undo::apply(new SelectPresetAction(selected_file_, file, std::move(select)));
}

void ClusterPaintPresets::edit(Edit operation)
{
	const QString world = worldPath();
	if (!view_ || world.isEmpty() || world != world_) { refresh(); return; }
	const bool create = operation == Edit::Create;
	const QString file = create ? QUuid::createUuid().toString(QUuid::WithoutBraces) + ".json" : selected_file_;
	auto preset = create ? QJsonObject{} : readPreset(file);
	if (!create && !belongsTo(preset, world)) { refresh(); return; }
	const auto original = preset;
	auto current = [&] { return enabled_ && row_ && worldPath() == world && (create || readPreset(file) == original); };
	QString name = preset["name"].toString();
	if (operation == Edit::Remove)
	{
		if (QMessageBox::question(view_, title(), uiText("Delete preset “%1”?", "Удалить пресет «%1»?").arg(name),
			QMessageBox::Yes | QMessageBox::No, QMessageBox::No) != QMessageBox::Yes || !current()) return;
	}
	if (create || operation == Edit::Rename)
	{
		bool ok;
		name = QInputDialog::getText(view_, title(), uiText("Preset name", "Название пресета"), QLineEdit::Normal, name, &ok).trimmed();
		if (!ok || name.isEmpty() || !current()) return;
	}
	if (create || operation == Edit::Update)
	{
		QString error;
		QJsonArray clusters;
		BrushSettings brush;
		QJsonObject settings;
		if (!brush.open(view_) || !brush.capture(settings))
		{
			QMessageBox::warning(view_, title(), uiText("Could not read the brush settings.", "Не удалось прочитать настройки кисти."));
			return;
		}
		if (!captureClusterPaint(view_, clusters, error)) { QMessageBox::warning(view_, title(), error); return; }
		preset["brush"] = settings;
		preset["clusters"] = clusters;
	}
	if (!enabled_ || !row_ || worldPath() != world) return;
	const QString error = commitEdit(presetDir(),operation,file,world,name,original,preset);
	if (!error.isEmpty()) { QMessageBox::warning(view_,title(),error); return; }
	refresh(operation == Edit::Remove ? QString() : file);
}

QString ClusterPaintPresets::commitEdit(const QDir &dir, Edit operation, const QString &file, const QString &world,
	const QString &name, const QJsonObject &original, QJsonObject preset)
{
	// A modal prompt or native filter can outlive the snapshot used to build the menu.
	if (operation == Edit::Create ? dir.exists(file) : (!belongsTo(original,world) || readPreset(file,dir)!=original))
		return uiText("The preset has changed. Select it again.", "Пресет изменился. Выберите его заново.");
	if (operation == Edit::Remove)
		return QFile::remove(dir.filePath(file)) ? QString() : uiText("Could not delete the preset.", "Не удалось удалить пресет.");
	if (operation == Edit::Create || operation == Edit::Rename)
	{
		for (const auto &entry : dir.entryList({"*.json"}, QDir::Files))
		{
			if (entry == file) continue;
			const auto other = readPreset(entry,dir);
			if (belongsTo(other,world) && other["name"].toString().compare(name,Qt::CaseInsensitive)==0)
				return uiText("This name is already in use.", "Такое имя уже используется.");
		}
	}
	if (operation == Edit::Update)
	{
		auto clusters = preset["clusters"].toArray();
		QSet<int> loaded;
		for (const auto &entry : clusters) loaded.insert(entry.toObject()["id"].toInt());
		for (const auto &entry : original["clusters"].toArray())
			if (!loaded.contains(entry.toObject()["id"].toInt())) clusters.append(entry);
		preset["clusters"] = clusters;
	}
	preset["version"] = 1;
	preset["world"] = world;
	preset["name"] = name;
	QSaveFile output(dir.filePath(file));
	const QByteArray bytes = QJsonDocument(preset).toJson();
	if (!dir.mkpath(".") || !output.open(QIODevice::WriteOnly) || output.write(bytes) != bytes.size() || !output.commit())
		return uiText("Could not save %1.", "Не удалось сохранить %1.").arg(output.fileName());
	return {};
}
#ifdef ARTIST_TOOL_DEV_PAGES
#include "PaintPresetTests.inl"
#endif
}

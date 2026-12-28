#include "RoadPresets.h"
#include "RoadBuilder.h"
#include "Localization.h"
#include "UiHelpers.h"

#include "ArtistStyle.h"
#include <QDialogButtonBox>
#include <QFormLayout>
#include <QFile>
#include <QHBoxLayout>
#include <QInputDialog>
#include <QJsonDocument>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QMessageBox>
#include <QSaveFile>
#include <QStyleOptionComboBox>
#include <QToolButton>
#include <QToolTip>
#include <QUuid>

#include <algorithm>

namespace ArtistTool
{
namespace
{
constexpr int DocumentRole = Qt::UserRole + 1;
constexpr int SettingsRole = DocumentRole + 1;
constexpr int PresetVersion = 8;
constexpr int FirstProjectPreset = 1; // Row zero is always the built-in default.

QString title() { return uiText("Road Presets", "Пресеты дорог"); }
QString defaultName() { return uiText("Default", "По умолчанию"); }

class PresetCombo final : public ArtistStyle::Picker
{
protected:
	void initStyleOption(QStyleOptionComboBox *option) const override
	{
		QComboBox::initStyleOption(option);
		if (currentIndex() == 0)
		{
			option->currentText = defaultName();
			option->currentIcon = {};
		}
	}
};

QJsonObject read_record(const QString &path)
{
	QFile file(path);
	if (!file.open(QIODevice::ReadOnly)) return {};
	const auto record = QJsonDocument::fromJson(file.readAll()).object();
	const int version = record.value("version").toInt();
	const auto settings = record.value("settings").toObject();
	if ((version < 1 || version > PresetVersion) || record.value("name").toString().trimmed().isEmpty()
		|| settings.isEmpty() || (version >= 2 && !settings.value("folder").isString())) return {};
	return record;
}

QJsonObject record_settings(const QJsonObject &record)
{
	const int version = record.value("version").toInt();
	auto settings = record.value("settings").toObject();
	// The first format never stored Folder. Keep the receiving road's folder
	// until the artist explicitly updates that preset.
	if (version == 1)
		settings.remove("folder");
	settings.remove("new_terrain_layer");
	settings.remove("terrain_layer"); // Ignore destinations in older project presets.
	// No terrain options in the first two formats. Preserve the old behaviour
	// when applying or comparing them, without rewriting the files on disk.
	if (version < 3)
	{
		settings.insert("terrain_mode", int(TerrainMode::Off));
		settings.insert("smoothing", RoadSmoothing{}.json());
	}
	// Add only the fields missing in older formats. Keep their saved
	// falloff as the upper limit and retain strict validation of other fields.
	else if (version < 5 && settings.value("smoothing").isObject())
	{
		auto smoothing = settings.value("smoothing").toObject();
		if (version == 3)
		{
			const RoadSmoothing defaults;
			smoothing.insert("offset", defaults.offset);
			smoothing.insert("falloff", defaults.falloff);
		}
		smoothing.insert("base_falloff", RoadSmoothing::read(smoothing).base_falloff);
		settings.insert("smoothing", smoothing);
	}
	return settings;
}

QJsonObject settingsForRoad(const QComboBox *picker, int index, const RoadSettings &current)
{
	auto settings = picker->itemData(index, SettingsRole).toJsonObject();
	if (!settings.contains("folder")) settings.insert("folder", current.folder);
	return settings;
}
}

RoadPresetBar::RoadPresetBar(RoadBuilder *builder, const QDir &directory, QWidget *parent)
	: QWidget(parent), builder_(builder), directory_(directory)
{
	const Localization loc;
	auto *row = new QHBoxLayout(this);
	row->setContentsMargins(0, 0, 0, 0);
	row->setSpacing(4);
	row->addWidget(new QLabel(uiText("Preset", "Пресет")));
	combo_ = new PresetCombo;
	combo_->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
	combo_->setMinimumContentsLength(8);
	combo_->setPlaceholderText(uiText("Custom", "Свои настройки"));
	combo_->setToolTip(loc.tip("Apply road settings, smoothing, material and folder to this road or the next new road. The curve stays unchanged.",
		"Применить настройки дороги, сглаживание, материал и папку к текущей или следующей новой дороге. Кривая не изменится."));
	combo_->setFocusPolicy(Qt::StrongFocus);
	combo_->installEventFilter(parent);
	row->addWidget(combo_, 1);
	connect(combo_, &QComboBox::activated, this, [this](int index) {
		const auto record = combo_->itemData(index, DocumentRole).toJsonObject();
		if (index >= FirstProjectPreset && read_record(directory_.filePath(combo_->itemData(index).toString())) != record)
		{
			reload();
			QMessageBox::warning(this, title(), uiText("This preset changed on disk. Select it again.",
				"Пресет на диске изменился. Выберите его заново."));
			return;
		}
		apply(settingsForRoad(combo_, index, builder_->getSettings()));
	});

	const auto button = [&](const QString &text, const QString &tip) {
		auto *b = new QToolButton;
		b->setText(text);
		b->setToolTip(tip);
		b->setFocusPolicy(Qt::NoFocus);
		b->setFixedHeight(26);
		b->setStyleSheet(QStringLiteral("QToolButton { padding: 2px 8px; }"));
		row->addWidget(b);
		return b;
	};
	auto *save = button(uiText("Save As ▾", "Сохранить как ▾"),
		loc.tip("Save and manage road presets", "Сохранение и управление пресетами дорог"));
	connect(save, &QToolButton::clicked, this, [this, save]() {
		QMenu menu(this);
		menu.addAction(uiText("Save as New…", "Сохранить как новый…"), this, [this]() { edit(Edit::Create); });
		menu.addSeparator();
		const auto action = [&](const QString &text, Edit operation) {
			auto *item = menu.addAction(text, this, [this, operation]() { edit(operation); });
			item->setEnabled(combo_->count() > FirstProjectPreset);
		};
		action(uiText("Update from Current Settings…", "Обновить из текущих настроек…"), Edit::Update);
		action(uiText("Rename…", "Переименовать…"), Edit::Rename);
		action(uiText("Delete…", "Удалить…"), Edit::Remove);
		menu.addSeparator();
		menu.addAction(uiText("Refresh List", "Обновить список"), this, [this]() { reload(); });
		menu.exec(save->mapToGlobal(QPoint(0, save->height())));
	});
	auto *copy = button(uiText("Copy", "Копировать"),
		loc.tip("Copy road settings, smoothing, material and folder without the points.", "Скопировать настройки дороги, сглаживание, материал и папку без точек."));
	auto *paste = button(uiText("Paste", "Вставить"),
		loc.tip("Paste settings including smoothing. Generate writes the terrain.",
			"Вставить настройки, включая сглаживание. Рельеф запишется при генерации."));
	paste->setEnabled(false);
	connect(copy, &QToolButton::clicked, this, [this, copy, paste]() {
		clipboard_ = builder_->presetSettings();
		paste->setEnabled(true);
		QToolTip::showText(copy->mapToGlobal(QPoint(0, copy->height())),
			uiText("Road settings copied", "Настройки дороги скопированы"), copy);
	});
	connect(paste, &QToolButton::clicked, this, [this]() { apply(clipboard_); });
}

void RoadPresetBar::apply(const QJsonObject &settings)
{
	const QString error = builder_->applyPreset(settings);
	if (!error.isEmpty())
	{
		refresh();
		QMessageBox::warning(this, title(), error);
	}
}

QString RoadPresetBar::displayName() const
{
	if (combo_->currentIndex() < 0) return combo_->placeholderText();
	return combo_->currentIndex() == 0 ? defaultName() : combo_->currentText();
}

void RoadPresetBar::reload(const QString &preferred)
{
	const QString current = preferred.isEmpty() ? combo_->currentData().toString() : preferred;
	struct Entry { QString file; QJsonObject record; };
	QVector<Entry> entries;
	QHash<QString, int> nameCount;
	for (const auto &file : directory_.entryList({"*.json"}, QDir::Files | QDir::NoSymLinks))
	{
		const auto record = read_record(directory_.filePath(file));
		if (record.isEmpty()) continue;
		++nameCount[record.value("name").toString().toCaseFolded()];
		entries.append({file, record});
	}
	std::stable_sort(entries.begin(), entries.end(), [](const Entry &a, const Entry &b) {
		return a.record.value("name").toString().localeAwareCompare(b.record.value("name").toString()) < 0;
	});
	combo_->clear();
	combo_->addItem(makeResetIcon(), uiText("Restore Defaults", "Вернуть настройки по умолчанию"));
	combo_->setItemData(0, RoadSettings{}.presetJson(), SettingsRole);
	combo_->setItemData(0, uiText("Reset all preset settings, including output, material, folder and Surface Profile. Keep the curve and Closed Loop.",
		"Сбросить все параметры пресета, включая тип результата, материал, папку и поперечный профиль. Точки и замкнутость кривой сохранятся."), Qt::ToolTipRole);
	for (const auto &entry : entries)
	{
		const auto name = entry.record.value("name").toString();
		const bool duplicate = nameCount.value(name.toCaseFolded()) > 1;
		combo_->addItem(duplicate ? name + " · " + entry.file : name, entry.file);
		combo_->setItemData(combo_->count() - 1, record_settings(entry.record), SettingsRole);
		combo_->setItemData(combo_->count() - 1, entry.record, DocumentRole);
	}
	combo_->setCurrentIndex(combo_->findData(current));
	refresh();
}

void RoadPresetBar::refresh()
{
	// An edit, a road switch and Undo can all change the matching preset.
	// Only activated() applies one; updating the selection never edits a road.
	if (!combo_->count()) return;
	const auto settings = builder_->presetSettings();
	const auto matches = [&](int i) {
		return settingsForRoad(combo_, i, builder_->getSettings()) == settings;
	};
	if (combo_->currentIndex() >= 0 && matches(combo_->currentIndex())) return;
	int i = 0;
	while (i < combo_->count() && !matches(i)) ++i;
	combo_->setCurrentIndex(i < combo_->count() ? i : -1);
}

void RoadPresetBar::edit(Edit operation)
{
	const bool create = operation == Edit::Create;
	const bool update = operation == Edit::Update;
	const bool remove = operation == Edit::Remove;
	const auto snapshot = (create || update) ? builder_->presetSettings() : QJsonObject();
	QStringList names;
	for (int i = FirstProjectPreset; i < combo_->count(); ++i) names.append(combo_->itemData(i, DocumentRole).toJsonObject().value("name").toString());
	bool ok = false;
	QString name, file;
	QJsonObject original;
	if (!create)
	{
		const auto prompt = remove ? uiText("Preset to delete", "Какой пресет удалить")
			: update ? uiText("Preset to replace", "Какой пресет заменить")
			: uiText("Preset to rename", "Какой пресет переименовать");
		// Artists may have added identically named presets in separate branches.
		// Bind the selection to its file and original document, never to its label.
		QDialog dialog(this);
		dialog.setWindowTitle(title());
		QFormLayout form(&dialog);
		QComboBox list;
		for (int i = FirstProjectPreset; i < combo_->count(); ++i)
		{
			list.addItem(combo_->itemText(i), combo_->itemData(i));
			list.setItemData(list.count() - 1, combo_->itemData(i, DocumentRole), DocumentRole);
		}
		if (!list.count()) return;
		list.setCurrentIndex(qMax(0, combo_->currentIndex() - FirstProjectPreset));
		form.addRow(prompt, &list);
		QDialogButtonBox buttons(QDialogButtonBox::Ok | QDialogButtonBox::Cancel);
		connect(&buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
		connect(&buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
		form.addRow(&buttons);
		if (dialog.exec() != QDialog::Accepted || list.currentIndex() < 0) return;
		file = list.currentData().toString();
		original = list.currentData(DocumentRole).toJsonObject();
		name = names.takeAt(list.currentIndex());
	} else
		file = QUuid::createUuid().toString(QUuid::WithoutBraces) + ".json";

	if (remove || update)
	{
		const QString question = remove ? uiText("Delete preset “%1”?", "Удалить пресет «%1»?")
			: uiText("Replace preset “%1” with the current settings?", "Заменить пресет «%1» текущими настройками?");
		if (QMessageBox::question(this, title(), question.arg(names.contains(name, Qt::CaseInsensitive) ? name + " · " + file : name), QMessageBox::Yes | QMessageBox::No,
			QMessageBox::No) != QMessageBox::Yes) return;
	} else
	{
		name = QInputDialog::getText(this, title(), uiText("Preset name", "Название пресета"),
			QLineEdit::Normal, name, &ok).trimmed();
		if (!ok || name.isEmpty()) return;
	}
	const auto error = commitEdit(operation, file, name, original, snapshot);
	if (!error.isEmpty()) QMessageBox::warning(this, title(), error);
}

QString RoadPresetBar::commitEdit(Edit operation, const QString &file, const QString &name,
	const QJsonObject &original, const QJsonObject &snapshot)
{
	const bool create = operation == Edit::Create;
	const bool update = operation == Edit::Update;
	const bool remove = operation == Edit::Remove;
	const QString path = directory_.filePath(file);
	if (create ? QFile::exists(path) : original.isEmpty() || read_record(path) != original)
	{
		reload();
		return uiText("Preset changed on disk. No changes were made.",
			"Пресет на диске изменился. Изменения не записаны.");
	}
	if (create || operation == Edit::Rename)
	{
		const auto taken = uiText("This name is already in use.", "Такое имя уже занято.");
		if (!name.compare(combo_->itemText(0), Qt::CaseInsensitive) || !name.compare(defaultName(), Qt::CaseInsensitive))
			return taken;
		for (int i = FirstProjectPreset; i < combo_->count(); ++i)
			if (combo_->itemData(i).toString() != file &&
				!combo_->itemData(i, DocumentRole).toJsonObject().value("name").toString().compare(name, Qt::CaseInsensitive))
				return taken;
	}
	if (remove)
	{
		if (!QFile::remove(path))
			return uiText("Could not delete the preset.", "Не удалось удалить пресет.");
	} else
	{
		QJsonObject record = original;
		record.insert("name", name);
		if (create || update)
		{
			record.insert("version", PresetVersion);
			record.insert("settings", snapshot);
		}
		QSaveFile output(path);
		const auto bytes = QJsonDocument(record).toJson();
		if (!directory_.mkpath(".") || !output.open(QIODevice::WriteOnly)
			|| output.write(bytes) != bytes.size() || !output.commit())
		{
			return uiText("Could not save %1.", "Не удалось сохранить %1.").arg(path);
		}
	}
	reload(remove ? QString() : file);
	return {};
}
}

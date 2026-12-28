#include "ClusterPaintView.h"
#ifdef ARTIST_TOOL_DEV_PAGES
#include "Regression.h"
#include <QJsonDocument>
#include <QStandardItemModel>
#endif
#include "Localization.h"
#include "UndoActions.h"
#include "UiHelpers.h"

#include <UnigineWorld.h>
#include <UnigineXml.h>
#include <editor/UnigineActions.h>
#include <editor/UnigineSelection.h>
#include <editor/UnigineSelector.h>
#include <editor/UnigineUndo.h>
#include <QAbstractProxyModel>
#include <QCheckBox>
#include <QHash>
#include <QJsonObject>
#include <QLayout>
#include <QLabel>
#include <QHBoxLayout>
#include <QFrame>
#include <QToolButton>
#include <QPointer>
#include <QVBoxLayout>
#include <QListView>
#include <QLineEdit>
#include <QMetaMethod>
#include <QSet>
#include <QSignalBlocker>
#include <QSpinBox>
#include <QSplitter>
#include <QXmlStreamReader>
#include <algorithm>
#include <cmath>
#include <limits>

namespace ArtistTool
{
// Recent 2.22 builds use SliderField instead of a spin box and a separate slider.
// Its binding listens to valueChanged(double), including for integer densities.
bool isClusterPaintSlider(QWidget *widget)
{
	return widget->inherits("SliderField") && widget->metaObject()->indexOfSignal("valueChanged(double)") >= 0;
}

bool readClusterPaintValue(QWidget *field, double &value)
{
	if (!field) return false;
	if (auto *spin = qobject_cast<QDoubleSpinBox *>(field))
		value = spin->value();
	else
	{
		// SliderField has no Qt value property. Read its numeric edit without changing focus.
		auto *edit = field->findChild<QLineEdit *>(QString(), Qt::FindDirectChildrenOnly);
		if (!edit || edit->isModified()) return false;
		bool ok;
		value = edit->text().replace(',', '.').toDouble(&ok);
		if (!ok) return false;
	}
	return std::isfinite(value) && value >= 0 && value <= Unigine::Math::Consts::INF;
}

namespace
{
enum { NodeIdRole = Qt::UserRole + 1, DrawRole };
constexpr char spacing_key[] = "artist_tool_cluster_spacing_radius";
constexpr char spacing_row[] = "ArtistToolClusterSpacingRow";
constexpr double max_spacing = 1000000.0;

// The native form computes the column width when the panel is resized.
class SpacingLayout final : public QHBoxLayout
{
public:
	SpacingLayout(QWidget *row, QWidget *field_anchor) : QHBoxLayout(row), anchor_(field_anchor) {}
	void setGeometry(const QRect &rect) override
	{
		QHBoxLayout::setGeometry(rect);
		if (!anchor_ || rect.isEmpty() || count() != 2) return;
		const auto *row = parentWidget();
		const int column = row->mapFromGlobal(anchor_->mapToGlobal(QPoint())).x();
		const int left = std::clamp(column, rect.left(), rect.right());
		itemAt(0)->setGeometry(QRect(rect.left(), rect.y(), std::max(0, left - rect.left() - spacing()), rect.height()));
		itemAt(1)->setGeometry(QRect(left, rect.y(), rect.right() - left + 1, rect.height()));
	}
private:
	QPointer<QWidget> anchor_;
};
double spacingRadius(int id)
{
	const auto node = Unigine::World::getNodeByID(id);
	if (!node || !node->hasData(spacing_key)) return 0;
	const double r = QByteArray(node->getData(spacing_key)).toDouble();
	return std::isfinite(r) && r >= 0 && r <= max_spacing ? r : 0;
}
const char *const vectors[] = {"local_offset_min", "local_offset_max", "world_offset_min",
	"world_offset_max", "local_rotate_min", "local_rotate_max", "world_rotate_min",
	"world_rotate_max", "scale_min", "scale_max", "scale"};

bool whole(const QJsonValue &v)
{
	return v.isDouble() && v.toInteger(std::numeric_limits<qint64>::min()) == v.toDouble()
		&& v.toDouble() >= std::numeric_limits<int>::min() && v.toDouble() <= std::numeric_limits<int>::max();
}

bool sameComponent(double a, double b)
{
	// Ignore sub-millionth differences in the units of each placement field.
	constexpr double component_resolution = 1e-6;
#ifdef UNIGINE_DOUBLE
	constexpr double epsilon = std::numeric_limits<double>::epsilon();
#else
	constexpr double epsilon = std::numeric_limits<float>::epsilon();
#endif
	const double storage_tolerance = 8 * epsilon * std::max({1.0, std::abs(a), std::abs(b)});
	const double difference = std::abs(a - b);
	return difference < component_resolution || difference <= storage_tolerance;
}

bool valid(const QJsonObject &v)
{
	for (auto key : {"seed", "density", "scale_type"})
		if (!whole(v.value(key))) return false;
	if (v.value("scale_type").toInt() < 0 || v.value("scale_type").toInt() > 1
		|| !v.value("is_draw").isBool() || !v.value("is_normal_orientation").isBool()) return false;
	for (auto key : vectors)
	{
		const auto values = v.value(key).toArray();
		if (values.size() != (qstrcmp(key, "scale") == 0 ? 2 : 3)) return false;
		for (const auto &value : values)
			if (!value.isDouble() || !std::isfinite(value.toDouble())) return false;
	}
	return true;
}

// The editor serializes scalar and vector values as text children of cluster_editor.
QJsonObject readSettings(const char *xml)
{
	QXmlStreamReader reader(QString::fromUtf8(xml));
	if (!reader.readNextStartElement()) return {};
	if (reader.name() == u"body")
	{
		while (reader.readNextStartElement() && reader.name() != u"cluster_editor")
			reader.skipCurrentElement();
	}
	if (!reader.isStartElement() || reader.name() != u"cluster_editor") return {};
	QJsonObject result;
	while (reader.readNextStartElement())
	{
		const QString key = reader.name().toString();
		const QString value = reader.readElementText().simplified();
		if (key == "is_draw" || key == "is_normal_orientation")
		{
			if (value != "0" && value != "1" && value != "true" && value != "false") return {};
			result[key] = value == "1" || value == "true";
		}
		else if (key == "density" || key == "seed" || key == "scale_type")
		{
			bool ok;
			result[key] = value.toInt(&ok);
			if (!ok) return {};
		}
		else
		{
			QJsonArray array;
			for (const auto &part : value.split(' '))
			{
				bool ok;
				array.append(part.toDouble(&ok));
				if (!ok) return {};
			}
			result[key] = array;
		}
	}
	return !reader.hasError() && valid(result) ? result : QJsonObject{};
}

// The native binding saves the *current* selection on a delayed timer. XML
// alone is therefore not a source of live values, even after deselection.
// Share only snapshots already read from the native serializer in this panel.
struct PaintSnapshots : QObject
{
	struct Entry { QByteArray xml; QJsonObject settings; };
	QPointer<QAbstractItemModel> source;
	QHash<int, Entry> entries;

	PaintSnapshots(QWidget *lifetime, QWidget *view, QAbstractItemModel *model, QItemSelectionModel *selection)
		: QObject(lifetime), source(model)
	{
		const auto clear = [this] { entries.clear(); };
		connect(model, &QAbstractItemModel::modelReset, this, clear);
		connect(model, &QAbstractItemModel::rowsRemoved, this, clear);
		connect(selection, &QItemSelectionModel::selectionChanged, this,
			[this](const QItemSelection &selected, const QItemSelection &deselected) {
				for (const auto &index : selected.indexes()) entries.remove(index.data(NodeIdRole).toInt());
				for (const auto &index : deselected.indexes()) entries.remove(index.data(NodeIdRole).toInt());
			});
		connect(UnigineEditor::Undo::instance(), &UnigineEditor::Undo::activity, this, [this, panel = QPointer<QWidget>(view)] {
			// Native Undo/Redo can change any row without writing XML. Our own
			// instance-only brush commit changes no settings.
			if (!panel || !panel->property("artist_tool_cluster_recording").toBool()) entries.clear();
		});
	}
};
QPointer<PaintSnapshots> paint_snapshots;

struct PaintModel
{
	QAbstractItemModel *source{};
	QListView *list{};
	QObject *editor{};

	bool open(QWidget *view)
	{
		if (!view) return false;
		for (auto *candidate : view->findChildren<QListView *>())
		{
			auto *proxy = qobject_cast<QAbstractProxyModel *>(candidate->model());
			if (!proxy || !proxy->inherits("tools::ClusterFilterModel")) continue;
			list = candidate;
			source = proxy->sourceModel();
			if (!source || !source->parent()) return false;
			for (auto *child : source->parent()->children())
				if (child->inherits("tools::ClusterEditor")) editor = child;
			return editor && editor->metaObject()->indexOfSignal("onDrawChanged(int,bool)") >= 0;
		}
		return false;
	}

	bool flush(int id, bool draw) const
	{
		// The native handler serializes this cluster's live values immediately. Keeping
		// its existing draw flag avoids editing the paint set or waiting for its timer.
		return QMetaObject::invokeMethod(editor, "onDrawChanged", Qt::DirectConnection,
			Q_ARG(int, id), Q_ARG(bool, draw));
	}

	QJsonObject snapshot(const QModelIndex &index, bool selected) const
	{
		bool ok;
		const int id = index.data(NodeIdRole).toInt(&ok);
		const auto node = Unigine::World::getNodeByID(id);
		if (!ok || !node || !index.data(DrawRole).isValid()) return {};
		// Saving a preset must not materialize defaults on every untouched node.
		// Restore the exact editor metadata after reading the native serializer.
		const char *key = "unigine_editor";
		const bool existed = node->hasData(key);
		const QByteArray previous = node->getData(key);
		const bool draw = index.data(DrawRole).toBool();
		const auto cache = paint_snapshots;
		if (!selected && cache && cache->source == source)
		{
			const auto it = cache->entries.constFind(id);
			if (it != cache->entries.cend() && it->xml == previous && it->settings["is_draw"].toBool() == draw)
				return it->settings;
		}
		if (!flush(id, draw)) return {};
		const QByteArray serialized = node->getData(key);
		if (!existed) node->removeData(key);
		else if (serialized != previous) node->setData(key, previous.constData());
		const auto settings = readSettings(serialized.constData());
		if (cache && cache->source == source && !settings.isEmpty())
			cache->entries.insert(id, PaintSnapshots::Entry{previous, settings});
		return settings;
	}
};

struct Fields
{
	QList<QWidget *> integers;
	QList<QDoubleSpinBox *> decimals;
	QList<QCheckBox *> checks;
	QWidget *scale_type{};

	// Walk the parameter form in layout order, including the hidden scale variant.
	// Brush Settings is outside the right-hand pane of the Objects splitter.
	void collect(QLayout *layout)
	{
		if (!layout || layout->objectName() == spacing_row) return;
		for (int i = 0; i < layout->count(); ++i)
		{
			auto *item = layout->itemAt(i);
			if (!item) continue;
			auto *widget = item->widget();
			if (!widget) collect(item->layout());
			else if (qobject_cast<QSpinBox *>(widget) || isClusterPaintSlider(widget)) integers.append(widget);
			else if (auto *decimal = qobject_cast<QDoubleSpinBox *>(widget)) decimals.append(decimal);
			else if (auto *check = qobject_cast<QCheckBox *>(widget)) checks.append(check);
			else if (widget->inherits("RadioButtonMenu")) scale_type = widget;
			else collect(widget->layout());
		}
	}

	bool open(QListView *list)
	{
		auto *splitter = qobject_cast<QSplitter *>(list->parentWidget());
		if (!splitter || splitter->count() != 2 || splitter->widget(0) != list) return false;
		collect(splitter->widget(1)->layout());
		return integers.size() == 2 && qobject_cast<QSpinBox *>(integers[0])
			&& decimals.size() == 32 && checks.size() == 2 && scale_type
			&& scale_type->metaObject()->indexOfSignal("onCurrentChecked(int)") >= 0;
	}

	void apply(const QJsonObject &old, const QJsonObject &value)
	{
		// The native bindings receive these signals for the current selection. Sending
		// the value directly also works when the last selected row displayed that value.
		for (int i = 0; i < 2; ++i)
		{
			const char *key = i ? "density" : "seed";
			if (old[key] == value[key]) continue;
			if (auto *spin = qobject_cast<QSpinBox *>(integers[i]))
				spin->valueChanged(value[key].toInt());
			else
				QMetaObject::invokeMethod(integers[i], "valueChanged", Qt::DirectConnection, Q_ARG(double, value[key].toDouble()));
		}
		int index = 0;
		for (auto key : vectors)
		{
			const auto before = old[key].toArray();
			const auto after = value[key].toArray();
			for (int i = 0; i < after.size(); ++i, ++index)
				if (!sameComponent(before[i].toDouble(), after[i].toDouble()))
					decimals[index]->valueChanged(after[i].toDouble());
		}
		if (old["scale_type"] != value["scale_type"])
			QMetaObject::invokeMethod(scale_type, "onCurrentChecked", Qt::DirectConnection,
				Q_ARG(int, value["scale_type"].toInt()));
		if (old["is_normal_orientation"] != value["is_normal_orientation"])
		{
			{
				QSignalBlocker blocker(checks[1]);
				checks[1]->setChecked(value["is_normal_orientation"].toBool());
			}
			checks[1]->stateChanged(checks[1]->checkState());
		}
	}
};

QString incompatible()
{
	return uiText("Could not access this version of Cluster Paint.", "Не удалось подключиться к этой версии Cluster Paint.");
}

QString differingSetting(const QJsonObject &expected, const QJsonObject &actual)
{
	for (auto it = expected.begin(); it != expected.end(); ++it)
	{
		const auto value = actual.value(it.key());
		if (value == it.value()) continue;
		if (!it.value().isArray() || !value.isArray())
			return QString("%1 (%2 → %3)").arg(it.key(), it.value().toVariant().toString(), value.toVariant().toString());
		const auto wanted = it.value().toArray();
		const auto received = value.toArray();
		if (wanted.size() != received.size()) return it.key();
		for (int i = 0; i < wanted.size(); ++i)
		{
			const double a = wanted[i].toDouble(), b = received[i].toDouble();
			if (!sameComponent(a, b))
				return QString("%1[%2] (%3 → %4)").arg(it.key()).arg(i).arg(a, 0, 'g', 17).arg(b, 0, 'g', 17);
		}
	}
	return {};
}

QMetaMethod selectSignal(QWidget *view)
{
	const auto *meta = view->metaObject();
	for (int i = meta->methodOffset(); i < meta->methodCount(); ++i)
		if (meta->method(i).name() == "onSelectItemChanged" && meta->method(i).parameterCount() == 1)
			return meta->method(i);
	return {};
}
}

QAbstractItemModel *clusterPaintSource(QWidget *view)
{
	PaintModel model;
	return model.open(view) ? model.source : nullptr;
}

QList<int> activeClusterPaintIds(QAbstractItemModel *source)
{
	QList<int> ids;
	for (int i = 0; i < source->rowCount(); ++i)
	{
		const auto index = source->index(i, 0);
		if (index.data(DrawRole).toBool()) ids.append(index.data(NodeIdRole).toInt());
	}
	return ids;
}

void selectActiveClusterPaintRows(QWidget *view)
{
	PaintModel model;
	if (!model.open(view)) return;
	auto *proxy = qobject_cast<QAbstractProxyModel *>(model.list->model());
	QModelIndexList active;
	bool hidden = false;
	for (int row = 0; row < model.source->rowCount(); ++row)
	{
		const auto index = model.source->index(row, 0);
		if (!index.data(DrawRole).toBool()) continue;
		active.append(index);
		if (!proxy->mapFromSource(index).isValid()) hidden = true;
	}
	if (active.isEmpty())
	{
		model.list->selectionModel()->clear();
		return;
	}
	if (hidden)
	{
		for (auto *search : view->findChildren<QLineEdit *>())
			if (search->inherits("core::LineEditSearch") || search->placeholderText() == "Filter")
			{
				search->clear();
				break;
			}
	}
	QItemSelection selection;
	for (const auto &index : active)
	{
		const auto visible = proxy->mapFromSource(index);
		if (!visible.isValid()) return;
		selection.select(visible, visible);
	}
	auto *selection_model = model.list->selectionModel();
	QModelIndex current = model.list->currentIndex();
	if (!selection.contains(current)) current = selection.first().topLeft();
	selection_model->setCurrentIndex(current, QItemSelectionModel::NoUpdate);
	selection_model->select(selection, QItemSelectionModel::ClearAndSelect | QItemSelectionModel::Rows);
	model.list->scrollTo(current);
}

void clearSavedClusterDrawFlags(const QList<int> &ids)
{
	const char *key = "unigine_editor";
	for (int id : ids)
	{
		const auto node = Unigine::World::getNodeByID(id);
		if (!node || !node->hasData(key)) continue;
		const auto root = Unigine::Xml::create();
		if (!root->parse(node->getData(key))) continue;
		const auto settings = qstrcmp(root->getName(), "cluster_editor") == 0 ? root : root->getChild("cluster_editor");
		if (!settings) continue;
		const auto draw = settings->getChild("is_draw");
		if (!draw || !draw->getBoolData()) continue;
		draw->setBoolData(false);
		node->setData(key, root->getFormattedSubTree().get());
	}
}

QHash<int, double> clusterSpacingRadii(QAbstractItemModel *source, bool active_only)
{
	QHash<int, double> result;
	for (int row = 0; source && row < source->rowCount(); ++row)
	{
		const auto idx = source->index(row, 0);
		if (active_only && !idx.data(DrawRole).toBool()) continue;
		const int id = idx.data(NodeIdRole).toInt();
		const double radius = spacingRadius(id);
		if (radius > 0) result.insert(id, radius);
	}
	return result;
}

void addClusterSpacingField(QWidget *view, QWidget *lifetime)
{
	PaintModel model;
	if (!model.open(view)) return;
	paint_snapshots = new PaintSnapshots(lifetime, view, model.source, model.list->selectionModel());
	auto *split = qobject_cast<QSplitter *>(model.list->parentWidget());
	if (!split || split->count() != 2) return;
	Fields native_fields;
	if (!native_fields.open(model.list)) return;
	QLayout *offset = nullptr;
	QVBoxLayout *sections = nullptr;
	int section_index = -1;
	for (auto *group : split->widget(1)->findChildren<QLayout *>())
	{
		for (int i = 0; i + 1 < group->count(); ++i)
		{
			auto *title = qobject_cast<QLabel *>(group->itemAt(i)->widget());
			if (!title || title->text() != "Local Offset") continue;
			offset = group->itemAt(i + 1)->layout();
			if (!offset || offset->count() < 4) return;
			sections = qobject_cast<QVBoxLayout *>(group->parent());
			if (sections) section_index = sections->indexOf(group);
			else if (group->inherits("LabelFieldLayout") && i > 0)
			{
				// In the single-form UI, share the separator row below Normal Orientation.
				auto *divider = qobject_cast<QFrame *>(group->itemAt(i - 1)->widget());
				if (!divider || divider->frameShape() != QFrame::HLine) return;
				auto *holder = new QWidget(group->parentWidget());
				auto *item = group->replaceWidget(divider, holder, Qt::FindDirectChildrenOnly);
				if (!item) { delete holder; return; }
				delete item;
				sections = new QVBoxLayout(holder);
				sections->setContentsMargins(0, 0, 0, 0);
				sections->addWidget(divider);
				section_index = 0;
				QObject::connect(lifetime, &QObject::destroyed, holder, [form = QPointer<QLayout>(group), holder, divider] {
					if (!form) return;
					divider->setParent(form->parentWidget());
					delete form->replaceWidget(holder, divider, Qt::FindDirectChildrenOnly);
					divider->show();
					delete holder;
				});
			}
			break;
		}
		if (offset) break;
	}
	if (section_index < 0) return;
	auto *row = new QWidget(offset->parentWidget());
	row->setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Fixed);
	auto *line = new SpacingLayout(row, native_fields.checks[1]);
	line->setObjectName(spacing_row);
	line->setContentsMargins(0, 0, 0, 0);
	auto *field = new QDoubleSpinBox(row);
	auto *label = new QLabel(uiText("Spacing radius", "Радиус свободного места"), row);
	label->setBuddy(field);
	field->setObjectName("ArtistToolClusterSpacing");
	field->setDecimals(3);
	field->setRange(0, max_spacing);
	field->setSingleStep(0.25);
	field->setKeyboardTracking(false);
	field->setToolTip(uiText("At mesh scale 1. Zero ignores spacing. Two configured trees keep the sum of their radii.",
		"При масштабе меша 1. Ноль отключает проверку. Два дерева с заданными радиусами сохраняют дистанцию, равную сумме радиусов."));
	auto *controls = new QHBoxLayout;
	controls->setContentsMargins(0, 0, 0, 0);
	auto *reset = makeResetButton(uiText("Reset spacing radius to 0 m", "Сбросить радиус до 0 м"),
		field, [field] { field->setValue(0); });
	reset->setObjectName("ArtistToolResetClusterSpacing");
	// Match the reset at the end of the native Local Offset / Max row.
	auto *max_fields = offset->itemAt(3);
	auto *max_line = max_fields ? max_fields->layout() : nullptr;
	if (max_line && max_line->count())
		if (auto *native = qobject_cast<QToolButton *>(max_line->itemAt(max_line->count()-1)->widget()))
		{
			reset->setIcon(native->icon());
			reset->setIconSize(native->iconSize());
			reset->setAutoRaise(native->autoRaise());
			reset->setFixedSize(native->size());
			controls->setSpacing(max_line->spacing());
		}
	controls->addWidget(field, 1);
	controls->addWidget(reset);
	line->addWidget(label);
	line->addLayout(controls);
	sections->insertWidget(section_index, row);
	label->setToolTip(field->toolTip());
	QObject::connect(lifetime, &QObject::destroyed, row, [row] { delete row; });
	auto *selection = model.list->selectionModel();
	const auto refresh = [=] {
		const auto rows = selection->selectedRows();
		QSignalBlocker block(field);
		row->setVisible(!rows.isEmpty());
		if (rows.isEmpty()) return;
		const double first = spacingRadius(rows.front().data(NodeIdRole).toInt());
		const bool mixed = std::any_of(rows.cbegin() + 1, rows.cend(), [first](const QModelIndex &index) {
			return spacingRadius(index.data(NodeIdRole).toInt()) != first;
		});
		// Keep the mixed marker distinct from zero so entering zero or clicking Reset
		// also works when one of the selected clusters already has zero spacing.
		field->setMinimum(mixed ? -field->singleStep() : 0.0);
		field->setSpecialValueText(mixed ? QStringLiteral("—") : QString());
		field->setValue(mixed ? field->minimum() : first);
	};
	QObject::connect(selection, &QItemSelectionModel::selectionChanged, field, refresh);
	QObject::connect(UnigineEditor::Undo::instance(), &UnigineEditor::Undo::activity, field, refresh, Qt::QueuedConnection);
	QObject::connect(field, &QDoubleSpinBox::valueChanged, field, [=](double radius) {
		if (radius < 0) { refresh(); return; }
		auto *change = new SetNodeDataAction();
		const auto value = QByteArray::number(radius, 'g', 17);
		for (const auto &index : selection->selectedRows())
		{
			const int id = index.data(NodeIdRole).toInt();
			if (spacingRadius(id) != radius)
				change->set(Unigine::World::getNodeByID(id), spacing_key, value);
		}
		SetNodeDataAction::push(change, false);
		refresh();
	});
	refresh();
}

bool captureClusterPaint(QWidget *view, QJsonArray &clusters, QString &error, bool active_only)
{
	PaintModel model;
	if (!model.open(view)) { error = incompatible(); return false; }
	QSet<int> selected;
	for (const auto &index : model.list->selectionModel()->selectedIndexes())
		selected.insert(index.data(NodeIdRole).toInt());
	QJsonArray snapshot;
	for (int row = 0; row < model.source->rowCount(); ++row)
	{
		const QModelIndex index = model.source->index(row, 0);
		if (active_only && !index.data(DrawRole).toBool()) continue;
		const int id = index.data(NodeIdRole).toInt();
		const auto settings = model.snapshot(index, selected.contains(id));
		if (settings.isEmpty())
		{
			error = uiText("Could not read the live settings of %1.", "Не удалось прочитать текущие настройки %1.").arg(index.data().toString());
			return false;
		}
		QJsonObject entry{{"id", id}, {"name", index.data().toString()}, {"settings", settings}};
		const double radius = spacingRadius(id);
		if (radius > 0) entry["spacing_radius"] = radius;
		snapshot.append(entry);
	}
	if (!active_only && snapshot.isEmpty()) { error = uiText("No paint clusters in this world.", "В этом мире нет кластеров для рисования."); return false; }
	clusters = snapshot;
	return true;
}

bool applyClusterPaint(QWidget *view, const QJsonArray &clusters, int &missing, QString &error)
{
	QHash<int, QJsonObject> desired;
	QHash<int, double> desired_radius;
	auto spacing = std::make_unique<SetNodeDataAction>();
	for (const auto &entry : clusters)
	{
		const auto obj = entry.toObject();
		const int id = obj["id"].toInt();
		const auto settings = obj["settings"].toObject();
		const auto r = obj["spacing_radius"];
		if (!r.isUndefined() && (!r.isDouble() || !std::isfinite(r.toDouble()) || r.toDouble() < 0 || r.toDouble() > max_spacing))
		{ error = uiText("Invalid spacing radius.", "Некорректный радиус свободного места."); return false; }
		if (!whole(obj["id"]) || desired.contains(id) || !valid(settings))
		{ error = uiText("Invalid cluster settings in this preset.", "Некорректные параметры кластера в пресете."); return false; }
		desired.insert(id, settings);
		desired_radius.insert(id, r.toDouble());
	}
	PaintModel model;
	Fields fields;
	missing = 0;
	if (!model.open(view)) { error = incompatible(); return false; }
	if (desired.isEmpty() && model.source->rowCount() == 0) return true;
	const auto signal = selectSignal(view);
	if (!fields.open(model.list) || !signal.isValid())
	{ error = incompatible(); return false; }
	QJsonArray live;
	if (!captureClusterPaint(view, live, error)) return false;
	struct Change { QModelIndex index; QJsonObject before, after; };
	QList<Change> changes;
	int found = 0;
	for (int row = 0; row < live.size(); ++row)
	{
		const auto entry = live[row].toObject();
		const int id = entry["id"].toInt();
		const auto before = entry["settings"].toObject();
		auto after = desired.value(id, before);
		if (desired.contains(id))
		{
			++found;
			const double r = desired_radius.value(id);
			if (entry["spacing_radius"].toDouble() != r)
				spacing->set(Unigine::World::getNodeByID(id), spacing_key, QByteArray::number(r,'g',17));
		}
		else after["is_draw"] = false; // A cluster added after saving is outside this paint set.
		if (!differingSetting(after, before).isEmpty()) changes.append({model.source->index(row, 0), before, after});
	}
	missing = desired.size() - found;
	if (!desired.isEmpty() && !found) { error = uiText("None of the saved clusters exist in this world.", "Ни один из сохранённых кластеров не найден в мире."); return false; }
	if (changes.isEmpty()) { SetNodeDataAction::push(spacing.release(), false); return true; }

	const auto type = signal.parameterTypes().first();
	auto select = [&](const QModelIndexList &indexes) {
		return signal.invoke(view, Qt::DirectConnection, QGenericArgument(type.constData(), &indexes));
	};
	using namespace UnigineEditor;
	auto *previous = Selection::copySelector();
	const auto selected_rows = model.list->selectionModel()->selectedIndexes();
	auto metadata = std::make_unique<SetNodeDataAction>();
	Undo::begin();
	bool success = true;
	int attempted = 0;
	for (const auto &change : changes)
	{
		++attempted;
		if (!select({change.index})) { success = false; break; }
		const int id = change.index.data(NodeIdRole).toInt();
		const auto node = Unigine::World::getNodeByID(id);
		if (!node || !model.flush(id, change.before["is_draw"].toBool())) { success = false; break; }
		// Record the actual pre-edit values, including pending native field edits.
		// Undo then also restores metadata for clusters no longer selected or visible.
		const char *key = "unigine_editor";
		metadata->set(node, key, node->getData(key));
		// The native list action keeps the pencil icon, brush exclusions and undo in sync.
		if (change.before["is_draw"] != change.after["is_draw"])
			model.source->setData(change.index, change.after["is_draw"].toBool(), DrawRole);
		fields.apply(change.before, change.after);
		success = model.flush(id, change.index.data(DrawRole).toBool());
		error = differingSetting(change.after, readSettings(node->getData(key)));
		if (!success || !error.isEmpty())
		{ success = false; break; }
		metadata->set(node, key, node->getData(key));
	}
	select(selected_rows);
	SelectionAction::applySelection(previous);
	if (success)
	{
		SetNodeDataAction::push(metadata.release(), false);
		SetNodeDataAction::push(spacing.release(), false);
		Undo::commit();
	}
	else
	{
		Undo::rollback();
		for (int i = 0; i < attempted; ++i)
			model.flush(changes[i].index.data(NodeIdRole).toInt(), changes[i].before["is_draw"].toBool());
		const auto index = changes[attempted - 1].index;
		QString detail = QString("%1 (#%2)").arg(index.data().toString()).arg(index.data(NodeIdRole).toInt());
		if (!error.isEmpty()) detail += " — " + error;
		error = uiText("Could not apply the preset to %1. Changes were rolled back.",
			"Не удалось применить пресет к %1. Изменения отменены.").arg(detail);
	}
	return success;
}
#ifdef ARTIST_TOOL_DEV_PAGES
#include "PaintSettingsTests.inl"
#endif
}

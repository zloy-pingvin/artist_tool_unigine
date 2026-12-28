#include "CollisionShapes.h"
#include "Localization.h"
#include "ShapeScale.h"
#include "UndoActions.h"
#include "ViewportPicking.h"

#include <editor/UnigineActions.h>
#include <editor/UnigineSelection.h>
#include <editor/UnigineSelector.h>
#include <editor/UnigineUndo.h>

#include <UnigineNodes.h>
#include <UnigineObjects.h>
#include <UniginePhysics.h>
#include <UnigineWorld.h>

#include <QMap>
#include <QVector>

#include <cmath>
#include <cstring>
#include <tuple>

using namespace Unigine;
using namespace Unigine::Math;
using ::UnigineEditor::CreateNodesAction;
using ::UnigineEditor::EnableNodeAction;
using ::UnigineEditor::RemoveNodesAction;
using ::UnigineEditor::Selection;
using ::UnigineEditor::SelectionAction;
using ::UnigineEditor::SelectorNodes;
using ::UnigineEditor::Undo;

namespace ArtistTool
{

namespace
{

// The engine counts the shapes of a body in a short (Body.h): more of them would break it.
const int MAX_SHAPES_IN_BODY = 32766;

const char NORMALIZED_SUFFIX[] = "_norm_shapes";
const char NORMALIZED_HOLDER_NAME[] = "shapes_container";
const char BLOCKS_ROOT_NAME[] = "build";
const char BLOCKS_COLLISIONS_NAME[] = "collisions";
const char CLUSTER_GROUP_PREFIX[] = "collision_dummy_";
constexpr char NORMALIZED_OWNER[] = "artist_tool_normalized_owner";
constexpr char SOURCE_ENABLED[] = "artist_tool_normalized_source_enabled";
constexpr char BLOCKS_OWNER[] = "artist_tool_blocks_owner";
constexpr char SPLIT_OWNER[] = "artist_tool_split_owner";

// The generated ID prevents a user duplicate (which inherits node data) from
// becoming another managed copy. Names are only presentation.
String ownership(const NodePtr &node, const NodePtr &source)
{
	return String::itoa(source->getID()) + ":" + String::itoa(node->getID());
}

bool owned_by(const NodePtr &node, const char *key, const NodePtr &source)
{
	return node->hasData(key) && ownership(node, source) == node->getData(key);
}

bool can_split_body(const BodyPtr &body)
{
	return body && body->getType() == Body::BODY_DUMMY && !body->getParent()
		&& !body->getNumChildren() && !body->getNumJoints();
}

auto body_settings(const BodyPtr &body)
{
	return std::make_tuple(String(body->getName()), body->isEnabledSelf(), body->isFrozen(),
		body->isImmovable(), body->isGravity(), body->getPhysicalMask());
}

void copy_body_settings(const BodyPtr &from, const BodyPtr &to)
{
	const auto [name, enabled, frozen, immovable, gravity, mask] = body_settings(from);
	to->setName(name.get());
	to->setEnabled(enabled);
	to->setFrozen(frozen);
	to->setImmovable(immovable);
	to->setGravity(gravity);
	to->setPhysicalMask(mask);
}

QString incompatible_warning(int count)
{
	return count ? uiText(" Skipped clusters with incompatible bodies or unmanaged groups: %1.",
		" Пропущено кластеров с несовместимыми телами или группами без метки инструмента: %1.").arg(count) : QString();
}

CollisionReport report(CollisionReport::Level level, const QString &text)
{
	CollisionReport result;
	result.level = level;
	result.text = text;
	return result;
}

QString name_of(const NodePtr &node)
{
	return QString::fromUtf8(node->getName());
}

QString convex_warning(int count)
{
	return uiText("%1 Convex shapes kept their size: flat or too small, they have no volume for the engine.",
		"Convex-шейпы (%1) остались прежнего размера: плоские или слишком маленькие, для движка у них нет объёма.").arg(count);
}

// Shapes and where they stand in a body.
struct ShapeList
{
	Vector<ShapePtr> shapes;
	Vector<mat4> transforms;

	int size() const { return shapes.size(); }
	void add(const ShapePtr &shape, const mat4 &transform)
	{
		shapes.append(shape);
		transforms.append(transform);
	}
};

Mat4 without_scale(const Mat4 &transform)
{
	Mat4 result;
	orthonormalize(result, transform);
	return result;
}

// The shapes of a node and everything under it, as they stand relative to the root of a file.
void collect_shapes(const NodePtr &node, const Mat4 &root_inverse, ShapeList &list)
{
	if (!node || !node->isEnabled())
		return;

	if (node->getType() == Node::NODE_REFERENCE && !World::isUnpackNodeReferences())
		collect_shapes(checked_ptr_cast<NodeReference>(node)->getReference(), root_inverse, list);

	for (int i = 0; i < node->getNumChildren(); ++i)
		collect_shapes(node->getChild(i), root_inverse, list);

	const ObjectPtr object = checked_ptr_cast<Object>(node);
	const BodyPtr body = object ? object->getBody() : BodyPtr();
	if (!body)
		return;
	const mat4 place = mat4(root_inverse * without_scale(node->getWorldTransform()));
	for (int i = 0; i < body->getNumShapes(); ++i)
		list.add(body->getShape(i), place * body->getShapeTransform(i));
}

ObjectDummyPtr make_holder(const NodePtr &parent, const char *name)
{
	ObjectDummyPtr holder = ObjectDummy::create();
	BodyDummy::create(holder);
	holder->setName(name);
	parent->addChild(holder);
	return holder;
}

// The list goes into the bodies of as many dummy objects as it takes, 'name' tells the name of
// the next one.
template<typename NameFunc>
void fill_holders(const NodePtr &parent, const ShapeList &list, const NameFunc &name, Vector<NodePtr> *made = nullptr)
{
	for (int first = 0; first < list.size(); first += MAX_SHAPES_IN_BODY)
	{
		const int count = min(list.size() - first, MAX_SHAPES_IN_BODY);
		Vector<ShapePtr> shapes;
		Vector<mat4> transforms;
		shapes.reserve(count);
		transforms.reserve(count);
		for (int i = first; i < first + count; ++i)
		{
			shapes.append(list.shapes[i]);
			transforms.append(list.transforms[i]);
		}
		const String holder_name = name();
		const ObjectDummyPtr holder = make_holder(parent, holder_name.get());
		holder->getBody()->addShapes(shapes, transforms);
		if (made)
			made->append(holder);
	}
}

// All the selected nodes again, no shapes among them: a selected shape of a body that is
// about to be replaced would stay in the selection, the editor keeps them by number.
void drop_selected_shapes()
{
	const SelectorNodes *selector = Selection::getSelectorNodes();
	if (selector)
		SelectionAction::applySelection(SelectorNodes::createObjectsSelector(selector->getNodes()));
}

// What a normalized copy is made of: an object with shapes, and what is cloned for it.
struct NormalizedPart
{
	// Null: the object is inside the clone of an object above it.
	NodePtr clone_from;
	Mat4 world;
	ShapeList shapes;
};

void find_normalized_parts(const NodePtr &node, const NodePtr &skip, bool inside_clone, QVector<NormalizedPart> &parts)
{
	bool has_shapes = false;
	if (node->getType() == Node::NODE_REFERENCE)
	{
		if (const NodePtr content = checked_ptr_cast<NodeReference>(node)->getReference())
			find_normalized_parts(content, skip, false, parts);
	}
	else if (const ObjectPtr object = checked_ptr_cast<Object>(node))
	{
		const BodyPtr body = object->getBody();
		if (body && body->getNumShapes() > 0)
		{
			NormalizedPart part;
			if (!inside_clone)
				part.clone_from = node;
			part.world = node->getWorldTransform();
			for (int i = 0; i < body->getNumShapes(); ++i)
				part.shapes.add(body->getShape(i), body->getShapeTransform(i));
			parts.append(part);
			has_shapes = true;
		}
	}

	for (int i = 0; i < node->getNumChildren(); ++i)
	{
		const NodePtr child = node->getChild(i);
		if (child->isEnabled() && child != skip)
			find_normalized_parts(child, skip, inside_clone || has_shapes, parts);
	}
}

void remove_bodies(const NodePtr &node)
{
	if (const ObjectPtr object = checked_ptr_cast<Object>(node))
	{
		if (object->getBody())
			object->setBody(BodyPtr());
	}
	for (int i = 0; i < node->getNumChildren(); ++i)
		remove_bodies(node->getChild(i));
}

} // namespace

namespace CollisionShapes
{

// Every Mesh Cluster of the world that the user can see.
Vector<ObjectMeshClusterPtr> worldClusters()
{
	Vector<NodePtr> nodes;
	World::getNodes(nodes);
	Vector<ObjectMeshClusterPtr> clusters;
	for (const NodePtr &node : nodes)
	{
		if (node->isShowInEditorEnabled() && node->isSaveToWorldEnabled()
			&& node->getType() == Node::OBJECT_MESH_CLUSTER)
			clusters.append(checked_ptr_cast<ObjectMeshCluster>(node));
	}
	return clusters;
}

bool isCopiesNode(const NodePtr &node)
{
	return node && (node->getType() == Node::OBJECT_MESH_CLUSTER || node->getType() == Node::OBJECT_MESH_CLUTTER);
}

CollisionReport createCopyShapes(const NodePtr &node, const char *shapes_file)
{
	if (!isCopiesNode(node))
		return report(CollisionReport::MSG_WARNING, uiText("Select a Mesh Cluster or a Mesh Clutter.", "Выделите Mesh Cluster или Mesh Clutter."));
	const ObjectPtr object = checked_ptr_cast<Object>(node);
	if (object->getBody())
		return report(CollisionReport::MSG_WARNING, uiText("'%1' already has a body.", "У '%1' уже есть тело.").arg(name_of(node)));

	Vector<mat4> copies;
	if (node->getType() == Node::OBJECT_MESH_CLUSTER)
	{
		const ObjectMeshClusterPtr cluster = checked_ptr_cast<ObjectMeshCluster>(node);
		copies.reserve(cluster->getNumMeshes());
		for (int i = 0; i < cluster->getNumMeshes(); ++i)
			copies.append(cluster->getMeshTransform(i));
	}
	else
		checked_ptr_cast<ObjectMeshClutter>(node)->getClutterLocalTransforms(BoundBox(-vec3_inf, vec3_inf), copies);
	if (copies.empty())
		return report(CollisionReport::MSG_ERROR, uiText("'%1' has no copies to give shapes to.", "В '%1' нет копий, которым можно дать шейпы.").arg(name_of(node)));

	NodeReferencePtr reference = NodeReference::create(shapes_file);
	const NodePtr root = reference ? reference->getReference() : NodePtr();
	if (!root)
	{
		if (reference)
			reference.deleteLater();
		return report(CollisionReport::MSG_ERROR, uiText("The file with the shapes could not be loaded.", "Не удалось загрузить файл с шейпами."));
	}

	ShapeList source;
	collect_shapes(root, inverse(without_scale(root->getWorldTransform())), source);
	if (source.size() == 0)
	{
		reference.deleteLater();
		return report(CollisionReport::MSG_ERROR, uiText("The file has no shapes.", "В файле нет шейпов."));
	}

	const qint64 total = qint64(copies.size()) * source.size();
	if (total > MAX_SHAPES_IN_BODY)
	{
		reference.deleteLater();
		return report(CollisionReport::MSG_ERROR, uiText(
			"%1 shapes are needed, one body holds %2 at most. Split the cluster into smaller ones.",
			"Нужно шейпов: %1, а в одном теле помещается не больше %2. Разделите кластер на меньшие.")
			.arg(total).arg(MAX_SHAPES_IN_BODY));
	}

	ShapeList result;
	result.shapes.reserve(int(total));
	result.transforms.reserve(int(total));
	ScaleBaker baker;
	for (const mat4 &copy : copies)
	{
		for (int i = 0; i < source.size(); ++i)
		{
			mat4 transform;
			const ShapePtr clone = baker.bake(source.shapes[i], copy * source.transforms[i], transform);
			result.add(clone, transform);
		}
	}
	reference.deleteLater();

	const BodyPtr body = BodyDummy::create();
	body->addShapes(result.shapes, result.transforms);

	SetBodiesAction *action = new SetBodiesAction;
	action->set(object, body);
	Undo::begin();
	drop_selected_shapes();
	Undo::apply(action);
	Undo::commit();

	const QString done = uiText("'%1': %2 shapes on %3 copies.", "'%1': шейпов %2 на %3 копиях.")
		.arg(name_of(node)).arg(result.size()).arg(copies.size());
	if (baker.unscaled() > 0)
		return report(CollisionReport::MSG_WARNING, done + QLatin1Char(' ') + convex_warning(baker.unscaled()));
	return report(CollisionReport::MSG_SUCCESS, done);
}

CollisionReport removeCopyShapes(const NodePtr &node)
{
	const ObjectPtr object = isCopiesNode(node) ? checked_ptr_cast<Object>(node) : ObjectPtr();
	if (!object || !object->getBody())
		return report(CollisionReport::MSG_WARNING, uiText("There are no shapes to remove.", "Нет шейпов, которые можно убрать."));

	SetBodiesAction *action = new SetBodiesAction;
	action->set(object, BodyPtr());
	Undo::begin();
	drop_selected_shapes();
	Undo::apply(action);
	Undo::commit();
	return report(CollisionReport::MSG_SUCCESS, uiText("'%1': shapes removed.", "'%1': шейпы убраны.").arg(name_of(node)));
}

NodePtr normalizedCopy(const NodePtr &node)
{
	if (!node)
		return NodePtr();
	const auto parent = node->getParent();
	Vector<NodePtr> roots;
	if (!parent) World::getRootNodes(roots);
	const int count = parent ? parent->getNumChildren() : roots.size();
	for (int i = 0; i < count; ++i)
	{
		const NodePtr copy = parent ? parent->getChild(i) : roots[i];
		if (copy->getType() == Node::NODE_DUMMY && owned_by(copy, NORMALIZED_OWNER, node) && isNodeAlive(copy))
			return copy;
	}
	return NodePtr();
}

CollisionReport createNormalizedCopy(const NodePtr &node)
{
	if (!node)
		return report(CollisionReport::MSG_WARNING, uiText("Select a node first.", "Сначала выделите ноду."));

	// What is disabled is not looked at, so the node is on for the time it is read.
	const NodePtr old_copy = normalizedCopy(node);
	const String copy_name = String(node->getName()) + NORMALIZED_SUFFIX;
	const auto parent = node->getParent();
	if (!old_copy && (parent ? parent->findChild(copy_name.get()) >= 0 : bool(World::getNodeByName(copy_name.get()))))
		return report(CollisionReport::MSG_WARNING, uiText(
			"An unmanaged node already uses this name. Rename it before creating a copy.",
			"Нода с таким именем создана вне инструмента или старой версией. Перед созданием копии переименуйте её."));
	const bool was_enabled = node->isEnabledSelf();
	node->setEnabled(true);

	QVector<NormalizedPart> parts;
	find_normalized_parts(node, old_copy, false, parts);
	if (parts.isEmpty())
	{
		node->setEnabled(was_enabled);
		return report(CollisionReport::MSG_WARNING, uiText("'%1' has no shapes to normalize.", "В '%1' нет шейпов для нормализации.").arg(name_of(node)));
	}

	const NodeDummyPtr copy = NodeDummy::create();
	if (parent) parent->addChild(copy);
	copy->setData(NORMALIZED_OWNER, ownership(copy, node).get());
	copy->setData(SOURCE_ENABLED, old_copy ? old_copy->getData(SOURCE_ENABLED) : (was_enabled ? "1" : "0"));
	copy->setName(copy_name.get());
	copy->setTransform(node->getTransform());
	copy->setScale(vec3_one);
	const Mat4 copy_inverse = inverse(copy->getWorldTransform());

	ShapeList shapes;
	ScaleBaker baker;
	for (const NormalizedPart &part : parts)
	{
		if (part.clone_from)
		{
			const NodePtr clone = part.clone_from->clone();
			copy->addChild(clone);
			clone->setWorldTransform(part.world);
			remove_bodies(clone);
		}
		const mat4 place = mat4(copy_inverse * part.world);
		for (int i = 0; i < part.shapes.size(); ++i)
		{
			mat4 transform;
			const ShapePtr clone = baker.bake(part.shapes.shapes[i], place * part.shapes.transforms[i], transform);
			shapes.add(clone, transform);
		}
	}
	fill_holders(copy, shapes, []() { return String(NORMALIZED_HOLDER_NAME); });

	node->setEnabled(was_enabled);
	copy->setShowInEditorEnabledRecursive(true);
	copy->setSaveToWorldEnabledRecursive(true);

	Undo::begin();
	if (old_copy)
		Undo::apply(new RemoveNodesAction(old_copy));
	Undo::apply(new CreateNodesAction(copy));
	if (was_enabled)
		Undo::apply(new EnableNodeAction(node, false));
	Undo::commit();

	const QString done = uiText("'%1': %2 shapes in a normalized copy, the node is off.", "'%1': шейпов в нормализованной копии: %2, нода выключена.")
		.arg(name_of(node)).arg(shapes.size());
	if (baker.unscaled() > 0)
		return report(CollisionReport::MSG_WARNING, done + QLatin1Char(' ') + convex_warning(baker.unscaled()));
	return report(CollisionReport::MSG_SUCCESS, done);
}

CollisionReport removeNormalizedCopy(const NodePtr &node)
{
	const NodePtr copy = normalizedCopy(node);
	if (!copy)
		return report(CollisionReport::MSG_WARNING, uiText("There is no normalized copy.", "Нормализованной копии нет."));

	Undo::begin();
	const bool enabled = String(copy->getData(SOURCE_ENABLED)) == "1";
	if (node->isEnabledSelf() != enabled)
		Undo::apply(new EnableNodeAction(node, enabled));
	Undo::apply(new RemoveNodesAction(copy));
	Undo::commit();
	return report(CollisionReport::MSG_SUCCESS, uiText("'%1': normalized copy removed, source state restored.", "'%1': копия убрана, исходное состояние ноды восстановлено.").arg(name_of(node)));
}

NodePtr blocksRoot()
{
	const NodePtr root = World::getNodeByName(BLOCKS_ROOT_NAME);
	return root && root->isShowInEditorEnabled() && root->isSaveToWorldEnabled() ? root : NodePtr();
}

NodePtr blocksCollisions(const NodePtr &root)
{
	return root ? root->findNode(BLOCKS_COLLISIONS_NAME) : NodePtr();
}

namespace
{

struct Block
{
	ShapePtr shape;
	Vec3 center;
	mat4 place;
};

int blocks_cell(Scalar position, Scalar minimum, Scalar step, int steps)
{
	// The bounds go through the objects themselves: what stands on the far edge belongs to the
	// last cell, and with everything in one line a step is zero.
	return step > Scalar(0) ? clamp(int(Math::floor((position - minimum) / step)), 0, steps - 1) : 0;
}

void collect_blocks(const NodePtr &node, const Mat4 &root_inverse, QVector<Block> &blocks)
{
	if (const ObjectPtr object = checked_ptr_cast<Object>(node))
	{
		const Mat4 world = object->getWorldTransform();
		const vec3 scale = object->getWorldScale();
		const Mat4 rotation(rotate(object->getWorldRotation()));

		for (int i = 0; i < object->getNumSurfaces(); ++i)
		{
			const auto bounds = object->getBoundBox(i);
			vec3 size = bounds.getSize();
			size.x *= std::abs(scale.x);
			size.y *= std::abs(scale.y);
			size.z *= std::abs(scale.z);

			ShapePtr shape;
			const char *name = object->getSurfaceName(i);
			if (!strcmp(name, "box"))
				shape = ShapeBox::create(size);
			else if (!strcmp(name, "capsule"))
			{
				const float diameter = max(size.x, size.y);
				shape = ShapeCapsule::create(diameter * 0.5f, max(size.z - diameter, 0.0f));
			}
			else if (!strcmp(name, "cylinder"))
				shape = ShapeCylinder::create(max(size.x, size.y) * 0.5f, size.z);

			if (shape)
			{
				const Vec3 center = world * Vec3(bounds.getCenter());
				blocks.append(Block{shape, center, mat4(root_inverse * translate(center) * rotation)});
			}
		}
	}

	for (int i = 0; i < node->getNumChildren(); ++i)
		collect_blocks(node->getChild(i), root_inverse, blocks);
}

} // namespace

CollisionReport createBlockShapes(const NodePtr &root, int steps)
{
	if (!root)
		return report(CollisionReport::MSG_WARNING, uiText("Node \"build\" is not found.", "Нода \"build\" не найдена."));
	if (blocksCollisions(root))
		return report(CollisionReport::MSG_WARNING, uiText("Node \"collisions\" is already there.", "Нода \"collisions\" уже есть."));

	QVector<Block> blocks;
	collect_blocks(root, inverse(without_scale(root->getWorldTransform())), blocks);
	const int total = int(blocks.size());
	if (!total)
		return report(CollisionReport::MSG_WARNING, uiText(
			"No surface under \"build\" is named box, capsule or cylinder.",
			"Под \"build\" нет поверхностей с именами box, capsule или cylinder."));

	Vec3 minimum = blocks.front().center;
	Vec3 maximum = minimum;
	for (const auto &block : blocks)
	{
		minimum = min(minimum, block.center);
		maximum = max(maximum, block.center);
	}
	steps = clamp(steps, 1, 100);
	const Vec3 step = (maximum - minimum) / Scalar(steps);
	QVector<ShapeList> cells(steps * steps);
	for (const auto &block : blocks)
	{
		const int x = blocks_cell(block.center.x, minimum.x, step.x, steps);
		const int y = blocks_cell(block.center.y, minimum.y, step.y, steps);
		cells[x * steps + y].add(block.shape, block.place);
	}

	const ObjectDummyPtr collisions = ObjectDummy::create();
	collisions->setName(BLOCKS_COLLISIONS_NAME);
	root->addChild(collisions);
	collisions->setData(BLOCKS_OWNER, ownership(collisions, root).get());
	int number = 0;
	for (const ShapeList &cell : cells)
		fill_holders(collisions, cell, [&number]() { return String("Object_") + String::itoa(number++); });
	collisions->setShowInEditorEnabledRecursive(true);
	collisions->setSaveToWorldEnabledRecursive(true);

	Undo::apply(new CreateNodesAction(NodePtr(collisions)));
	return report(CollisionReport::MSG_SUCCESS, uiText("%1 shapes in %2 groups.", "Шейпов: %1, групп: %2.").arg(total).arg(number));
}

CollisionReport removeBlockShapes(const NodePtr &root)
{
	const NodePtr collisions = blocksCollisions(root);
	if (!collisions)
		return report(CollisionReport::MSG_WARNING, uiText("There are no shapes to remove.", "Нет шейпов, которые можно убрать."));

	if (collisions->getParent() != root || !owned_by(collisions, BLOCKS_OWNER, root))
		return report(CollisionReport::MSG_WARNING, uiText(
			"The collisions node has no matching tool tag. Check it in the hierarchy.",
			"У ноды collisions нет подходящей метки инструмента. Проверьте её в иерархии."));
	Undo::apply(new RemoveNodesAction(collisions));
	return report(CollisionReport::MSG_SUCCESS, uiText("Block shapes removed.", "Шейпы блоков убраны."));
}

CollisionReport splitClusters(float step, const Vector<ObjectMeshClusterPtr> &clusters)
{
	step = max(step, 0.001f);
	Vector<NodePtr> made;
	SetBodiesAction *bodies = new SetBodiesAction;
	int split = 0;
	int incompatible = 0;

	for (const ObjectMeshClusterPtr &cluster : clusters)
	{
		const BodyPtr body = cluster->getBody();
		if (!body || body->getNumShapes() == 0)
			continue;

		const BoundBox bounds = cluster->getBoundBox();
		const vec3 size = bounds.getSize();
		if (size.x <= step && size.y <= step)
			continue;
		if (!can_split_body(body))
		{
			++incompatible;
			continue;
		}

		// Keep row-major group names without allocating empty cells across the whole world.
		const auto last_x = max(Math::ceil(size.x / step) - 1.0f, 0.0f);
		const auto last_y = max(Math::ceil(size.y / step) - 1.0f, 0.0f);
		QMap<QPair<float, float>, ShapeList> cells;
		for (int i = 0; i < body->getNumShapes(); ++i)
		{
			const mat4 transform = body->getShapeTransform(i);
			const vec3 position = transform.getTranslate();
			const float x = clamp(Math::floor((position.x - bounds.minimum.x) / step), 0.0f, last_x);
			const float y = clamp(Math::floor((position.y - bounds.minimum.y) / step), 0.0f, last_y);
			cells[{y, x}].add(body->getShape(i)->clone(), transform);
		}

		const int first = made.size();
		int number = 0;
		for (const ShapeList &cell : cells)
		{
			fill_holders(cluster, cell, [&number]() {
				return String(CLUSTER_GROUP_PREFIX) + String::itoa(number++);
			}, &made);
		}
		for (int i = first; i < made.size(); ++i)
		{
			const auto holder = checked_ptr_cast<Object>(made[i]);
			holder->setData(SPLIT_OWNER, ownership(holder, cluster).get());
			copy_body_settings(body, holder->getBody());
		}
		bodies->set(cluster, BodyPtr());
		++split;
	}

	if (split == 0)
	{
		delete bodies;
		return report(incompatible ? CollisionReport::MSG_WARNING : CollisionReport::MSG_INFO,
			uiText("No matching clusters to split.", "Нет подходящих кластеров для разделения.") + incompatible_warning(incompatible));
	}

	for (const NodePtr &node : made)
	{
		node->setShowInEditorEnabled(true);
		node->setSaveToWorldEnabled(true);
	}

	// Selected shapes of the bodies that go away must not stay selected.
	Undo::begin();
	SelectionAction::applySelection(nullptr);
	Undo::apply(new CreateNodesAction(made));
	Undo::apply(bodies);
	Undo::commit();
	return report(incompatible ? CollisionReport::MSG_WARNING : CollisionReport::MSG_SUCCESS,
		uiText("Clusters split: %1, groups made: %2.", "Кластеров разделено: %1, групп создано: %2.")
		.arg(split).arg(made.size()) + incompatible_warning(incompatible));
}

CollisionReport uniteClusters(const Vector<ObjectMeshClusterPtr> &clusters)
{
	Vector<NodePtr> removed;
	SetBodiesAction *bodies = new SetBodiesAction;
	int united = 0;
	int too_big = 0;
	int incompatible = 0;

	for (const ObjectMeshClusterPtr &cluster : clusters)
	{
		if (cluster->getBody())
			continue;

		// Only what a split has made: a dummy object of the user with a body of its own stays.
		const Mat4 cluster_inverse = inverse(without_scale(cluster->getWorldTransform()));
		ShapeList shapes;
		Vector<NodePtr> groups;
		BodyPtr settings;
		bool conflict = false;
		for (int c = 0; c < cluster->getNumChildren(); ++c)
		{
			const NodePtr child = cluster->getChild(c);
			if (child->getType() != Node::OBJECT_DUMMY) continue;
			if (!owned_by(child, SPLIT_OWNER, cluster))
			{
				if (!strncmp(child->getName(), CLUSTER_GROUP_PREFIX, strlen(CLUSTER_GROUP_PREFIX)))
					conflict = true;
				continue;
			}
			const BodyPtr body = checked_ptr_cast<Object>(child)->getBody();
			if (!can_split_body(body) || !body->getNumShapes() || !child->isEnabledSelf()
			    || child->getNumChildren() || child->getNumProperties()
			    || (settings && body_settings(settings) != body_settings(body)))
			{
				conflict = true;
				break;
			}
			settings = body;
			const mat4 place = mat4(cluster_inverse * without_scale(child->getWorldTransform()));
			for (int s = 0; s < body->getNumShapes(); ++s)
				shapes.add(body->getShape(s), place * body->getShapeTransform(s));
			groups.append(child);
		}
		if (conflict)
		{
			++incompatible;
			continue;
		}
		if (groups.empty())
			continue;
		if (shapes.size() > MAX_SHAPES_IN_BODY)
		{
			++too_big;
			continue;
		}

		for (ShapePtr &shape : shapes.shapes)
			shape = shape->clone();
		const BodyPtr body = BodyDummy::create();
		body->addShapes(shapes.shapes, shapes.transforms);
		copy_body_settings(settings, body);
		bodies->set(cluster, body);
		removed.append(groups);
		++united;
	}

	QString skipped = too_big > 0 ? QLatin1Char(' ') + uiText(
		"Clusters left split, too many shapes for one body: %1.",
		"Остались разделёнными кластеры, в которых шейпов больше, чем помещается в одно тело: %1.").arg(too_big) : QString();
	skipped += incompatible_warning(incompatible);
	if (united == 0)
	{
		delete bodies;
		return report(skipped.isEmpty() ? CollisionReport::MSG_INFO : CollisionReport::MSG_WARNING,
			uiText("Nothing to unite.", "Нечего объединять.") + skipped);
	}

	Undo::begin();
	SelectionAction::applySelection(nullptr);
	Undo::apply(new RemoveNodesAction(removed));
	Undo::apply(bodies);
	Undo::commit();
	return report(skipped.isEmpty() ? CollisionReport::MSG_SUCCESS : CollisionReport::MSG_WARNING,
		uiText("Clusters united: %1.", "Кластеров объединено: %1.").arg(united) + skipped);
}

} // namespace CollisionShapes

} // namespace ArtistTool

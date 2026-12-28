#include "ClusterInstances.h"
#include "Localization.h"
#include "ViewportPicking.h"
#include <QSet>
#include <QToolTip>
#include <algorithm>
#include <cmath>
#include <cstring>
#include <tuple>

namespace ArtistTool::Clusters
{
using namespace Unigine;
using namespace Unigine::Math;

bool operator==(const Override &a, const Override &b)
{
	return a.surface == b.surface && a.parameter == b.parameter && a.type == b.type
	    && (a.value == b.value || (std::isnan(a.value) && std::isnan(b.value)));
}
bool Instance::sameOverrides(const Instance &other) const
{
	// Archives keep parameter GUIDs. Their order can differ from today's layout.
	return std::is_permutation(overrides.cbegin(), overrides.cend(), other.overrides.cbegin(), other.overrides.cend());
}

Instance readInstance(const ObjectMeshClusterPtr &node, int index)
{
	Instance result{node->getMeshTransform(index), {}};
	for (int s = 0; s < node->getNumSurfaces(); ++s)
	{
		if (!node->hasInstanceCustomParameters(index, s))
			continue;
		const auto layout = Render::getSurfaceParameters();
		for (int p = 0; layout && p < layout->getNumParameters(); ++p)
		{
			if (!node->isInstanceCustomParameterOverridden(index, s, p))
				continue;
			const auto type = layout->getParameterType(p);
			double v;
			switch (type)
			{
			case CustomParameterLayout::TYPE_INT:
				v = node->getInstanceCustomParameterInt(index, s, p);
				break;
			case CustomParameterLayout::TYPE_UINT:
				v = node->getInstanceCustomParameterUInt(index, s, p);
				break;
			default:
				v = node->getInstanceCustomParameterFloat(index, s, p);
				break;
			}
			result.overrides.append({s, layout->getParameterGUID(p), type, v});
		}
	}
	return result;
}
// Resolve the full set before changing any slot, including when restoring from
// an archive created with a different mesh or custom parameter layout.
static int parameterIndex(const ObjectPtr &object, const Override &item)
{
	if (item.surface < 0 || item.surface >= object->getNumSurfaces())
		return -1;
	const auto layout = Render::getSurfaceParameters();
	const int p = layout ? layout->findParameterByGUID(item.parameter) : -1;
	return p >= 0 && layout->getParameterType(p) == item.type ? p : -1;
}

static void setSurfaceValue(const ObjectPtr &object, int surface, int p, CustomParameterLayout::TYPE type, double value)
{
	switch (type)
	{
	case CustomParameterLayout::TYPE_INT: object->setSurfaceRenderCustomParameterInt(surface, p, int(value)); break;
	case CustomParameterLayout::TYPE_UINT: object->setSurfaceRenderCustomParameterUInt(surface, p, unsigned(value)); break;
	case CustomParameterLayout::TYPE_FLOAT: object->setSurfaceRenderCustomParameterFloat(surface, p, float(value)); break;
	}
}

bool applyOverrides(const ObjectPtr &object, const Instance &instance)
{
	for (const auto &item : instance.overrides)
	{
		const int p = parameterIndex(object, item);
		if (p < 0) return false;
		setSurfaceValue(object, item.surface, p, item.type, item.value);
	}
	return true;
}

bool canClusterMesh(const ObjectMeshStaticPtr &mesh)
{
	if (mesh->getBody() || !mesh->getNumSurfaces()) return false;
	const auto layout = Render::getSurfaceParameters();
	for (int s = 0; s < mesh->getNumSurfaces(); ++s)
	{
		if (mesh->getSurfaceProperty(s) || mesh->getLostSurfacePropertyGUID(s).isValid()
		    || mesh->isMaterialInherited(s) || mesh->getLostMaterialGUID(s).isValid())
			return false;
		for (int p = 0; layout && p < layout->getNumParameters(); ++p)
			if (mesh->isSurfaceRenderCustomParameterOverridden(s, p)) return false;
	}
	return true;
}

// The same exact values decide which meshes can be merged and configure the result.
static auto surfaceState(const ObjectPtr &object, int s)
{
	return std::make_tuple(object->getMaterial(s), object->isEnabled(s), object->getViewportMask(s),
		object->getShadowMask(s), object->getCastShadow(s), object->getCastWorldShadow(s), object->getShadowMode(s),
		object->getIntersection(s), object->getIntersectionMask(s), object->getCollision(s), object->getCollisionMask(s),
		object->getPhysicsIntersection(s), object->getPhysicsIntersectionMask(s), object->getMinVisibleDistance(s),
		object->getMaxVisibleDistance(s), object->getMinFadeDistance(s), object->getMaxFadeDistance(s));
}

bool sameSurfaces(const ObjectPtr &a, const ObjectPtr &b)
{
	if (a->getNumSurfaces() != b->getNumSurfaces()) return false;
	for (int s = 0; s < a->getNumSurfaces(); ++s)
		if (surfaceState(a, s) != surfaceState(b, s)) return false;
	return true;
}

bool copySurfaces(const ObjectPtr &from, const ObjectPtr &to)
{
	if (!to || !from->getNumSurfaces() || from->getNumSurfaces() != to->getNumSurfaces()) return false;
	const auto layout = Render::getSurfaceParameters();
	for (int s = 0; s < from->getNumSurfaces(); ++s)
	{
		if (std::strcmp(from->getSurfaceName(s), to->getSurfaceName(s))) return false;
		const auto [material, enabled, viewport, shadow, casts, casts_world, mode, intersection, intersection_mask,
			collision, collision_mask, physics, physics_mask, min_visible, max_visible, min_fade, max_fade] = surfaceState(from, s);
		to->setMaterial(material, s);
		if (const auto property = from->getSurfaceProperty(s))
			to->setSurfaceProperty(property, s);
		to->setEnabled(enabled, s);
		to->setViewportMask(viewport, s);
		to->setShadowMask(shadow, s);
		to->setCastShadow(casts, s);
		to->setCastWorldShadow(casts_world, s);
		to->setShadowMode(mode, s);
		to->setIntersection(intersection, s);
		to->setIntersectionMask(intersection_mask, s);
		to->setCollision(collision, s);
		to->setCollisionMask(collision_mask, s);
		to->setPhysicsIntersection(physics, s);
		to->setPhysicsIntersectionMask(physics_mask, s);
		to->setMinVisibleDistance(min_visible, s);
		to->setMaxVisibleDistance(max_visible, s);
		to->setMinFadeDistance(min_fade, s);
		to->setMaxFadeDistance(max_fade, s);
		for (int p = 0; layout && p < layout->getNumParameters(); ++p)
		{
			if (!from->isSurfaceRenderCustomParameterOverridden(s, p)) continue;
			const auto type = layout->getParameterType(p);
			double value;
			switch (type)
			{
			case CustomParameterLayout::TYPE_INT: value = from->getSurfaceRenderCustomParameterInt(s, p); break;
			case CustomParameterLayout::TYPE_UINT: value = from->getSurfaceRenderCustomParameterUInt(s, p); break;
			default: value = from->getSurfaceRenderCustomParameterFloat(s, p); break;
			}
			setSurfaceValue(to, s, p, type, value);
		}
	}
	return true;
}

static void writeInstance(const ObjectMeshClusterPtr &node, int index, const Instance &instance,
                          const QVector<int> &parameters, int &next)
{
	node->setMeshTransform(index, instance.transform);
	for (int s = 0; s < node->getNumSurfaces(); ++s)
		if (node->hasInstanceCustomParameters(index, s))
			node->resetInstanceCustomParameters(index, s);
	for (const auto &item : instance.overrides)
	{
		const int p = parameters[next++];
		switch (item.type)
		{
		case CustomParameterLayout::TYPE_INT:
			node->setInstanceCustomParameterInt(index, item.surface, p, int(item.value));
			break;
		case CustomParameterLayout::TYPE_UINT:
			node->setInstanceCustomParameterUInt(index, item.surface, p, unsigned(item.value));
			break;
		default:
			node->setInstanceCustomParameterFloat(index, item.surface, p, float(item.value));
			break;
		}
	}
}
bool findInstanceSlots(const ObjectMeshClusterPtr &node, const std::vector<Instance> &instances,
                       std::vector<int> &found, const WorldBoundSphere *sphere)
{
	if (instances.empty()) return true;
	QHash<TransformKey, QList<const Instance *>> wanted;
	for (const auto &instance : instances) wanted[{instance.transform}].append(&instance);
	const auto match = [&](int i) {
		auto it = wanted.find({node->getMeshTransform(i)});
		if (it == wanted.end()) return;
		const auto live = readInstance(node, i);
		auto &copies = it.value();
		const auto copy = std::find_if(copies.rbegin(), copies.rend(), [&](const Instance *candidate) {
			return candidate->sameOverrides(live);
		});
		if (copy == copies.rend()) return;
		*copy = copies.back();
		copies.removeLast();
		if (copies.isEmpty()) wanted.erase(it);
		found.push_back(i);
	};
	if (sphere)
	{
		Vector<int> nearby;
		node->getInstancesFromSphere(*sphere, nearby);
		for (int i : nearby) match(i);
	}
	// A scaled cluster or a mesh with an offset pivot may have its render bounds
	// outside the query. Resolve only the outstanding records, without reusing slots.
	if (!wanted.isEmpty())
	{
		QSet<int> used(found.begin(), found.end());
		for (int i = node->getNumMeshes() - 1; i >= 0 && !wanted.isEmpty(); --i)
			if (!used.contains(i)) match(i);
	}
	std::sort(found.begin(), found.end(), std::greater<int>());
	return wanted.isEmpty();
}

bool ClusterEditAction::replay(bool reverse, const std::function<bool()> &before_change)
{
	if (reverse != applied_) return false;
	const auto conflict = [] {
		QToolTip::showText(QCursor::pos(), uiText("Vegetation changed or is unavailable. Edit skipped.",
			"Растительность изменилась или недоступна. Правка пропущена."));
		return false;
	};
	if (metadata && !metadata->matches(reverse)) return conflict();
	struct Resolved
	{
		ObjectMeshClusterPtr node;
		std::vector<int> remove;
		const std::vector<Instance> &restore;
		QVector<int> parameters;
	};
	std::vector<Resolved> resolved;
	for (const auto &edit : edits)
	{
		const auto node = checked_ptr_cast<ObjectMeshCluster>(World::getNodeByID(edit.id));
		if (!isNodeAlive(node)) return conflict();
		auto &change = resolved.emplace_back(Resolved{node, {}, reverse ? edit.removed : edit.added, {}});
		for (const auto &instance : change.restore)
			for (const auto &item : instance.overrides)
			{
				const int p = parameterIndex(node, item);
				if (p < 0) return conflict();
				change.parameters.append(p);
			}
		if (!findInstanceSlots(node, reverse ? edit.added : edit.removed, change.remove))
			return conflict();
	}
	if (before_change && !before_change()) return false;
	for (const auto &change : resolved)
	{
		// Slots were resolved just now, in descending order, before any fast removal.
		for (int slot : change.remove) change.node->removeMeshTransformFast(slot);
		int next = 0;
		for (const auto &instance : change.restore)
			writeInstance(change.node, change.node->addMeshTransform(), instance, change.parameters, next);
		change.node->updateSpatialTree();
	}
	if (metadata)
	{
		if (reverse) metadata->undo();
		else metadata->redo();
	}
	applied_ = !reverse;
	return true;
}
} // namespace ArtistTool::Clusters

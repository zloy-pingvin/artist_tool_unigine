#pragma once

#include <UnigineDecals.h>
#include <UnigineObjects.h>

#include <QVector>

namespace ArtistTool
{

// For one draw only. Do not disable the actual node or write preview flags into
// its data: saving a layer bypasses both the world and single-node save events.
class PreviewVisibility
{
public:
	PreviewVisibility() = default;
	PreviewVisibility(const PreviewVisibility &) = delete;
	PreviewVisibility &operator=(const PreviewVisibility &) = delete;
	~PreviewVisibility() { restore(); }

	void hide(const Unigine::NodePtr &node)
	{
		using namespace Unigine;
		if (!node || node.isDeleted() || !node->isEnabled())
			return;
		if (node->isObject())
		{
			const auto object = checked_ptr_cast<Object>(node);
			for (int i = 0; i < object->getNumSurfaces(); ++i)
			{
				const int mask = object->getViewportMask(i);
				const int shadow = object->getShadowMask(i);
				if (!mask && !shadow) continue;
				hidden_.append(Entry{node, i, mask, shadow});
				if (mask) object->setViewportMask(0, i);
				if (shadow) object->setShadowMask(0, i);
			}
		} else if (node->isDecal())
		{
			const auto decal = checked_ptr_cast<Decal>(node);
			const int mask = decal->getViewportMask();
			if (!mask) return;
			hidden_.append(Entry{node, -1, mask, 0});
			decal->setViewportMask(0);
		}
	}

	void restore()
	{
		using namespace Unigine;
		for (const Entry &entry : hidden_)
		{
			if (!entry.node || entry.node.isDeleted()) continue;
			if (entry.surface < 0 && entry.node->isDecal())
			{
				const auto decal = checked_ptr_cast<Decal>(entry.node);
				if (!decal->getViewportMask()) decal->setViewportMask(entry.mask);
			} else if (entry.surface >= 0 && entry.node->isObject())
			{
				const auto object = checked_ptr_cast<Object>(entry.node);
				if (entry.surface >= object->getNumSurfaces()) continue;
				if (entry.mask && !object->getViewportMask(entry.surface))
					object->setViewportMask(entry.mask, entry.surface);
				if (entry.shadow && !object->getShadowMask(entry.surface))
					object->setShadowMask(entry.shadow, entry.surface);
			}
		}
		hidden_.clear();
	}

private:
	struct Entry
	{
		Unigine::NodePtr node;
		int surface;
		int mask;
		int shadow;
	};
	QVector<Entry> hidden_;
};

} // namespace ArtistTool

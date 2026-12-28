#pragma once

#include <UnigineNode.h>
#include <QString>
#include <functional>

class QHBoxLayout;

namespace ArtistTool
{
class Localization;

// The key and the tool's nesting rule are constant. The actual choice belongs
// to the loaded world and is resolved again for every create or clone.
struct CurveParent
{
	const char *key;
	Unigine::NodePtr (*find_root)(const Unigine::NodePtr &);

	Unigine::NodePtr node(const Unigine::NodePtr &fallback = {}) const;
	QHBoxLayout *makeRow(const Localization &loc, std::function<void(const QString &)> message) const;

private:
	Unigine::NodePtr resolve(int id) const;
	void save(const Unigine::NodePtr &parent) const;
};
}

#pragma once
#include <QDateTime>
#include <QScopedValueRollback>

namespace ArtistTool
{
// The linker writes the DLL in several steps. Count stable file checks
// separately from actual load attempts, which require an idle editor.
class ReloadPolicy
{
public:
	static constexpr char regressionBusy[] = "artist_tool_regression_busy";
	enum Result { Waiting, Loaded, Exhausted };
	template<class Ready, class Reload>
	Result check(const QDateTime &modified, Ready ready, Reload reload)
	{
		// Loading a plugin can itself process Qt events. Never enter a
		// second unload from a timer while the first one is on the stack.
		if (checking_ || !modified.isValid()) return Waiting;
		QScopedValueRollback<bool> guard(checking_,true);
		if (!loaded_.isValid() && !pending_.isValid()) loaded_ = modified;
		if (modified == loaded_)
		{
			pending_ = {};
			return Waiting;
		}
		if (modified != pending_)
		{
			pending_ = modified;
			stable_ = attempts_ = 0;
			return Waiting;
		}
		if (attempts_ >= 3) return Waiting;
		if (stable_ < 3 && ++stable_ < 3) return Waiting;
		if (!ready()) return Waiting;
		if (!reload())
		{
			// The old DLL may already be unloaded. Restoring it with its
			// original timestamp must still trigger a load.
			loaded_ = {};
			stable_ = 0;
			return ++attempts_ == 3 ? Exhausted : Waiting;
		}
		loaded_ = modified;
		pending_ = {};
		return Loaded;
	}

private:
	QDateTime loaded_, pending_;
	int stable_{}, attempts_{};
	bool checking_{};
};
}

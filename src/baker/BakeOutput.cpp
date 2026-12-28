#include "BakeOutput.h"
#include <UnigineLog.h>

namespace BakeCore
{
using namespace Unigine;
namespace fs = std::filesystem;

// All textures are already encoded. Keep a recoverable copy of each original
// until the entire set has been copied successfully.
bool replaceMaps(const std::vector<WrittenMap> &writtenMaps, String &recoveryPaths)
{
	std::vector<fs::path> oldCopies(writtenMaps.size());
	const auto removeOldCopies = [&oldCopies]() {
		std::error_code ec;
		for (const fs::path &copy : oldCopies)
			if (!copy.empty())
				fs::remove(copy, ec);
	};
	for (size_t i = 0; i < writtenMaps.size(); i++)
	{
		std::error_code ec;
		const bool exists = fs::exists(writtenMaps[i].target, ec);
		if (ec)
		{
			Log::error("Baker: cannot inspect \"%s\": %s\n", writtenMaps[i].target.u8string().c_str(), ec.message().c_str());
			removeOldCopies();
			return false;
		}
		if (!exists) continue;
		oldCopies[i] = writtenMaps[i].temp;
		oldCopies[i] += ".old";
		fs::copy_file(writtenMaps[i].target, oldCopies[i], fs::copy_options::overwrite_existing, ec);
		if (ec)
		{
			Log::error("Baker: failed to keep a copy of \"%s\": %s\n", writtenMaps[i].target.u8string().c_str(), ec.message().c_str());
			removeOldCopies();
			return false;
		}
	}
	for (size_t i = 0; i < writtenMaps.size(); i++)
	{
		std::error_code ec;
		fs::copy_file(writtenMaps[i].temp, writtenMaps[i].target, fs::copy_options::overwrite_existing, ec);
		if (!ec)
			continue;
		Log::error("Baker: failed to copy texture to \"%s\": %s\n", writtenMaps[i].target.u8string().c_str(), ec.message().c_str());
		for (size_t back = 0; back <= i; back++)
		{
			std::error_code backError;
			if (!oldCopies[back].empty())
				fs::copy_file(oldCopies[back], writtenMaps[back].target, fs::copy_options::overwrite_existing, backError);
			else
				fs::remove(writtenMaps[back].target, backError);
			if (!backError) continue;
			const std::string target = writtenMaps[back].target.u8string();
			Log::error("Baker: failed to put \"%s\" back: %s\n", target.c_str(), backError.message().c_str());
			recoveryPaths += String("\n") + target.c_str();
			if (!oldCopies[back].empty())
			{
				recoveryPaths += String(" - previous file: ") + oldCopies[back].u8string().c_str();
				oldCopies[back].clear(); // Do not delete the only remaining copy.
			}
		}
		removeOldCopies();
		return false;
	}
	removeOldCopies();
	for (const WrittenMap &map : writtenMaps)
	{
		*map.out = map.virtualPath;
		Log::message("Baker: saved \"%s\"\n", map.target.u8string().c_str());
	}
	return true;
}
} // namespace BakeCore

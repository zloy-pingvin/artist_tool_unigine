#pragma once

#include <UnigineString.h>
#include <filesystem>
#include <vector>

namespace BakeCore
{
struct WrittenMap
{
	std::filesystem::path temp, target;
	Unigine::String *out;
	Unigine::String virtualPath;
};

bool replaceMaps(const std::vector<WrittenMap> &writtenMaps, Unigine::String &recoveryPaths);
} // namespace BakeCore

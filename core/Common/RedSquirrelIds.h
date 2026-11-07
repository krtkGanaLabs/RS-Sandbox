#pragma once

#include <string>
#include <string_view>

namespace redsquirrel
{
	// One form for every stored path: forward slashes, no outer slashes, lower case (Windows ignores case).
	std::string NormalisePath(std::string_view path);

	// Ids come from content, so indexing the same repository again gives the same ids.
	std::string RepositoryId(std::string_view rootPath);
	std::string FileId(std::string_view repositoryId, std::string_view relPath);

	// UTC, ISO 8601 with microseconds, e.g. 2026-11-07T13:05:55.171129+00:00.
	std::string NowUtc();
}

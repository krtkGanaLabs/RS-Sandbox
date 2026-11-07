#pragma once

#include <filesystem>
#include <string>
#include <unordered_map>

#include "RedSquirrelFactStore.h"
#include "RedSquirrelFileStore.h"

namespace redsquirrel
{
	// The parser's findings for a whole repository, kept in the repository itself (".redsquirrel/"),
	// so a team shares one first index run. Paths are relative, so it works wherever a checkout lives.
	// Facts are split into one file per module and sorted by path, which keeps git diffs small. It
	// need not be current: a file whose content differs from the pack is simply parsed again.
	struct SharedFacts
	{
		std::string sha256;
		std::string parserVersion;
		ParseStatus status = ParseStatus::Ok;
		std::string facts;
	};

	struct SharedIndexExport
	{
		int files = 0;
		int shards = 0;
	};

	// relPath -> facts; empty when the folder does not exist or has another format.
	std::unordered_map<std::string, SharedFacts> LoadSharedIndex(const std::filesystem::path& folder);

	// Writes every code file's saved facts; removes shard files no module needs any more.
	SharedIndexExport ExportSharedIndex(const std::string& repositoryId, FileStore& files, FactStore& facts,
		const std::filesystem::path& folder);
}

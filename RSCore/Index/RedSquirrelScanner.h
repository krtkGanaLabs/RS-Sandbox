#pragma once

#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

#include "RedSquirrelFileRules.h"
#include "RedSquirrelPaths.h"

namespace redsquirrel
{
	struct ScannedFile
	{
		std::string id;
		std::string relPath;          // case kept, so the file opens again
		Language language = Language::Unknown;
		std::uintmax_t sizeBytes = 0;
		std::string sha256;           // decides whether the file is parsed again
		std::int64_t mtimeNs = 0;     // nanoseconds since 1970, UTC
	};

	struct ScanResult
	{
		std::vector<ScannedFile> files;
		int skippedTooLarge = 0;
		int skippedUnreadable = 0;
	};

	// Walks the repository once; the only part of indexing that touches the working tree.
	ScanResult ScanRepository(const std::string& repositoryId, const std::filesystem::path& root,
		const FileRules& rules, std::uintmax_t maxFileBytes);

	// Last change of a file as nanoseconds since 1970; 0 when it cannot be read.
	std::int64_t ModifiedNs(const std::filesystem::path& file);

	// Every file under root in a folder the rules keep, as a path relative to root with "/".
	template <typename Visit>
	void ForEachFile(const std::filesystem::path& root, const FileRules& rules, Visit&& visit)
	{
		std::error_code error;
		std::filesystem::recursive_directory_iterator walker(root,
			std::filesystem::directory_options::skip_permission_denied, error);
		for (const auto end = std::filesystem::recursive_directory_iterator(); !error && walker != end; walker.increment(error))
		{
			const std::filesystem::directory_entry& entry = *walker;
			std::error_code entryError;   // one unreadable entry (a broken link) skips that entry, not the rest of the walk
			if (entry.is_directory(entryError))
			{
				if (rules.SkipsFolder(ToUtf8(entry.path().filename())))
					walker.disable_recursion_pending();
				continue;
			}
			if (!entry.is_regular_file(entryError))
				continue;
			std::string relPath = ToUtf8(entry.path().lexically_relative(root));
			visit(entry, relPath);
		}
	}
}

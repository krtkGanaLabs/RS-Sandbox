#include "RedSquirrelScanner.h"

#include <chrono>

#include "RedSquirrelHash.h"
#include "RedSquirrelIds.h"
#include "RedSquirrelLog.h"

namespace redsquirrel
{
	std::int64_t ModifiedNs(const std::filesystem::path& file)
	{
		std::error_code error;
		const auto written = std::filesystem::last_write_time(file, error);
		if (error)
			return 0;
		const auto system = std::chrono::clock_cast<std::chrono::system_clock>(written);
		return std::chrono::duration_cast<std::chrono::nanoseconds>(system.time_since_epoch()).count();
	}

	ScanResult ScanRepository(const std::string& repositoryId, const std::filesystem::path& root,
		const FileRules& rules, std::uintmax_t maxFileBytes)
	{
		ScanResult result;
		ForEachFile(root, rules, [&](const std::filesystem::directory_entry& entry, const std::string& relPath)
		{
			if (!rules.Accepts(relPath))
				return;
			std::error_code error;
			const std::uintmax_t size = entry.file_size(error);
			if (!error && size > maxFileBytes)
			{
				++result.skippedTooLarge;
				return;
			}
			const std::string digest = error ? std::string() : Sha256OfFile(entry.path());
			if (digest.empty())
			{
				Log(LogLevel::Warning, "Cannot read " + relPath);
				++result.skippedUnreadable;
				return;
			}
			result.files.push_back({ FileId(repositoryId, relPath), relPath, LanguageFor(relPath), size, digest,
				ModifiedNs(entry.path()) });
		});
		return result;
	}
}

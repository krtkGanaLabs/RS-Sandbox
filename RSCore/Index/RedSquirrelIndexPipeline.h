#pragma once

#include <atomic>
#include <functional>
#include <string>
#include <unordered_map>
#include <vector>

#include "RedSquirrelFileStore.h"
#include "RedSquirrelIndexRunStore.h"
#include "RedSquirrelParsedFile.h"
#include "RedSquirrelRepositoryStore.h"
#include "RedSquirrelSettings.h"
#include "RedSquirrelSymbolStore.h"

namespace redsquirrel
{
	struct IndexOptions
	{
		bool full = false;   // parse every file again, not only changed ones
		int maxFiles = 0;    // 0: no limit
	};

	struct IndexProgress
	{
		std::string stage;   // scanning, parsing, saving, completed
		int done = 0;
		int total = 0;
	};

	using IndexProgressCallback = std::function<void(const IndexProgress&)>;

	// One index run: scan, compare hashes, parse what changed in parallel, save symbols.
	// The first run does the heavy work; later runs only touch files whose content changed.
	class IndexPipeline
	{
	public:
		IndexPipeline(FileStore& files, SymbolStore& symbols, IndexRunStore& runs, const IndexSettings& settings)
			: files(files), symbols(symbols), runs(runs), settings(settings) {}

		// Never throws; a failed or cancelled run says so in its status.
		IndexRun Run(const RepositoryRecord& repository, const IndexOptions& options, const IndexProgressCallback& progress,
			const std::atomic<bool>* cancel = nullptr);

	private:
		struct ParseOutcome
		{
			std::vector<ParsedFile> parsed;
			std::vector<FileStatusUpdate> statuses;
			int failed = 0;
		};

		ParseOutcome ParseAll(const std::filesystem::path& root, const std::vector<const ScannedFile*>& targets,
			const IndexProgressCallback& progress, const std::atomic<bool>* cancel) const;
		int SaveSymbols(const std::string& repositoryId, const std::vector<ParsedFile>& parsed,
			const std::unordered_map<std::string, std::string>& fileIdByPath);

		FileStore& files;
		SymbolStore& symbols;
		IndexRunStore& runs;
		const IndexSettings& settings;
	};
}

#pragma once

#include <atomic>
#include <functional>
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

#include "RedSquirrelDocumentStore.h"
#include "RedSquirrelFactStore.h"
#include "RedSquirrelFileStore.h"
#include "RedSquirrelGraphStore.h"
#include "RedSquirrelIndexRunStore.h"
#include "RedSquirrelParsedFile.h"
#include "RedSquirrelRepositoryStore.h"
#include "RedSquirrelSharedIndex.h"
#include "RedSquirrelSettings.h"
#include "RedSquirrelSymbolStore.h"
#include "RedSquirrelTaskHub.h"

namespace redsquirrel
{
	struct IndexOptions
	{
		bool full = false;   // parse every file again, not only changed ones
		int maxFiles = 0;    // 0: no limit
		// Facts to start from (an imported pack), by path: a file whose content matches is taken, not parsed.
		using SeedPointer = std::shared_ptr<const std::unordered_map<std::string, SharedFacts>>;
		SeedPointer seed;
	};

	struct IndexProgress
	{
		std::string stage;   // scanning, parsing, documents, resolving, graph, completed
		int done = 0;
		int total = 0;
	};

	using IndexProgressCallback = std::function<void(const IndexProgress&)>;

	// What a stage is called where people read it (the Activity drawer, the repository panel): "Saving the links".
	std::string IndexStageLabel(const std::string& stage);

	// What one finished run changed, for the Atlas and the file lists to refresh only what moved. A symbol counts as
	// changed when its signature or its length in lines differs; a symbol that only moved to another line did not change.
	enum class IndexSymbolChangeKind { Added, Removed, Changed };

	struct IndexSymbolChange
	{
		IndexSymbolChangeKind change = IndexSymbolChangeKind::Changed;
		std::string kind;            // "function", "class", ...
		std::string qualifiedName;
		std::string path;            // the file it is in
	};

	struct IndexChange
	{
		std::string repositoryId;
		std::vector<std::string> filesAdded;
		std::vector<std::string> filesChanged;   // code and documents whose content differs
		std::vector<std::string> filesRemoved;
		std::vector<IndexSymbolChange> symbols;       // at most kMaxSymbols; symbolsTotal says how many there were
		int symbolsTotal = 0;
		bool graphChanged = false;               // calls and references were linked again

		static constexpr int kMaxSymbols = 500;
		bool Empty() const { return (filesAdded.empty() && filesChanged.empty() && filesRemoved.empty() && symbolsTotal == 0); }
	};

	using IndexChangeHandler = std::function<void(const IndexChange&)>;

	struct IndexStores
	{
		FileStore& files;
		SymbolStore& symbols;
		FactStore& facts;
		DocumentStore& documents;
		GraphStore& graph;
		IndexRunStore& runs;
	};

	// One index run: scan, compare hashes, take what the repository's shared index already knows,
	// parse the remaining changed code files in parallel, split changed
	// documents, then resolve the whole repository from the saved facts and write only the edges
	// and references that differ. Parsing is the expensive part and only the first run parses
	// everything; resolving is in memory, so the graph is always exact for the whole repository.
	class IndexPipeline
	{
	public:
		IndexPipeline(const IndexStores& stores, const IndexSettings& settings) : stores(stores), settings(settings) {}

		// The pool the CPU stages (parsing, encoding and decoding facts) run on; the app's hub when never set. The caller of
		// Run always works too, so a pool that is busy or has no free worker only makes the run slower, never stuck.
		void SetHub(TaskHub& pool) { hub = &pool; }

		// Called once at the end of a completed run that changed something, on the thread that ran it.
		void SetChangeHandler(IndexChangeHandler handler) { onChange = std::move(handler); }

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

		std::vector<ParsedFile> TakeFromSharedIndex(const std::filesystem::path& root, std::vector<const ScannedFile*>& targets,
			const std::unordered_map<std::string, SharedFacts>* seed) const;
		ParseOutcome ParseAll(const std::filesystem::path& root, const std::vector<const ScannedFile*>& targets,
			const IndexProgressCallback& progress, const std::atomic<bool>* cancel) const;
		TaskHub& HubToUse() const;
		int WorkerCount() const;   // the parse slots: the pool's size, or parse_threads when set
		int SaveSymbols(const std::string& repositoryId, const std::vector<ParsedFile>& parsed,
			const std::unordered_map<std::string, std::string>& fileIdByPath, const std::atomic<bool>* cancel);
		void SaveFacts(const std::string& repositoryId, const std::vector<ParsedFile>& parsed,
			const std::unordered_map<std::string, std::string>& fileIdByPath, const std::atomic<bool>* cancel);
		int IndexDocuments(const std::string& repositoryId, const std::filesystem::path& root,
			const std::vector<const ScannedFile*>& documents);
		// saving: called between linking and writing the links, so the progress line says which of the two runs.
		// previousFacts (by file id): the facts of the files in `parsed` as the stored links were made from them; with them
		// only the files a change reaches are linked again, and the result is the same as linking everything.
		int ResolveRepository(const std::string& repositoryId, const std::vector<ParsedFile>& parsed,
			const std::vector<const ScannedFile*>& codeFiles, const std::unordered_map<std::string, std::string>& fileIdByPath,
			const std::function<void()>& saving = nullptr, const std::function<bool()>& cancelled = nullptr,
			const std::function<void(int done, int total)>& linking = nullptr, const std::function<void(int done, int total)>& writing = nullptr,
			const std::unordered_map<std::string, std::string>* previousFacts = nullptr, int* filesLinked = nullptr);

		IndexStores stores;
		const IndexSettings& settings;
		IndexChangeHandler onChange;
		TaskHub* hub = nullptr;
	};
}

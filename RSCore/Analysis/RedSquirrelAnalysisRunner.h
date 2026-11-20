#pragma once

#include <chrono>
#include <functional>
#include <map>
#include <memory>
#include <atomic>
#include <mutex>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "RedSquirrelAnalysisProviders.h"
#include "RedSquirrelDatabase.h"
#include "RedSquirrelStaticChecks.h"
#include "RedSquirrelTaskHub.h"

namespace redsquirrel
{
	// Findings of one provider for one file, by key (provider key | arguments | file content). Safe on any thread.
	class AnalysisCache
	{
	public:
		explicit AnalysisCache(Database& database);
		// Keeps its entries in memory only, for tests (a ":memory:" database is one database per connection).
		static std::unique_ptr<AnalysisCache> InMemory();

		std::optional<std::vector<SarifFinding>> Get(const std::string& key);
		void Put(const std::string& key, const std::vector<SarifFinding>& findings);
		void Clear();

	private:
		AnalysisCache() = default;
		void EnsureTable();   // idempotent: safe from several threads

		std::mutex mutex;     // guards only the in-memory map; no database call runs under it
		Database* database = nullptr;
		std::atomic<bool> tableReady{ false };
		std::map<std::string, std::string> memory;   // in-memory mode: key -> findings JSON
	};

	struct AnalysisRequest
	{
		std::string root;
		std::vector<std::string> files;   // relative, '/'
		AnalysisLevel level = AnalysisLevel::Recommended;
		const CompileDb* db = nullptr;
		std::string scratchFolder;
		int jobs = 0;   // 0: hardware_concurrency - 1, at least 1
		std::map<std::string, std::vector<std::pair<int, int>>> changedLines;   // path -> line ranges; empty: all lines
		std::chrono::seconds perFileTimeout{ 120 };
		std::function<bool()> cancelled;
		std::function<void(int done, int total)> progress;
	};

	struct AnalysisToolSummary
	{
		std::string id, name, version;
		int files = 0, cached = 0, findings = 0, failed = 0;
		std::vector<std::string> skipped;   // "src/x.h: why"
	};

	struct AnalysisOutcome
	{
		std::vector<StaticFinding> findings;
		std::map<std::string, std::string> ruleNames;   // check id -> name from the SARIF rules
		std::vector<AnalysisToolSummary> tools;
		bool cancelled = false;
		double seconds = 0.0;
	};

	using JobRunner = std::function<ProcessResult(const AnalysisJob&, std::chrono::seconds timeout)>;

	// Every provider on every file, on worker threads; unchanged files come from the cache.
	AnalysisOutcome RunAnalysis(const AnalysisRequest& request, const std::vector<const AnalysisProvider*>& providers, AnalysisCache* cache,
		JobRunner runner = {});

	// Appends the findings and names the tools' checks, so reports and FindStaticCheck know them.
	void MergeAnalysisIntoRun(StaticRun& run, const AnalysisOutcome& outcome, const std::vector<const AnalysisProvider*>& providers);

	// On the shared pool, like StartStaticChecksTask. The providers must outlive the task.
	TaskId StartAnalysisTask(TaskHub& hub, const std::string& title, AnalysisRequest request, std::vector<const AnalysisProvider*> providers,
		AnalysisCache* cache, std::function<void(AnalysisOutcome)> done);
}

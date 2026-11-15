// Speed and scale benchmark on a large repository. Skipped unless REDSQUIRREL_SCALE_REPO names a folder made by
// tests/scale/gen_scale_repo.py (or any other big C++ tree). It runs the real indexer and times the steps people wait for:
//
//   full_index        first index run (scan, parse, documents, link, save)
//   noop_reindex      the same run again with nothing changed
//   reindex_1pct      one percent of the files changed (appended functions), headers and sources
//   link_graph_build  the link stages (resolving + graph) of the full run; reindex_link: the same stages of the 1% run
//   atlas_build       BuildAtlas over the index
//   search_20_queries 20 symbol queries (exact name, prefix, natural-language) and the same 20 over the documents
//   analysis_dry_run  static-analysis job list for every code file: guessed compile commands, every provider's job built,
//                     a stub runner instead of the tools (no compiler needed)
//   repository_list   what opening the repository list reads (list, last run, file and symbol counts), per open
//
// Results go to <results>/<date>-<machine>.json and are compared with baseline.json: a step more than 20% (and 40 ms) slower
// than the baseline of the same platform fails. `RSScaleTests --update-baseline` (or REDSQUIRREL_SCALE_UPDATE_BASELINE=1)
// writes the numbers of this run as the new baseline of this platform.
//
// Environment:
//   REDSQUIRREL_SCALE_REPO        the repository folder (required, else the test is skipped). Its files are changed and put
//                                 back during the 1% step, so give it a folder that can be written.
//   REDSQUIRREL_SCALE_RESULTS     folder for the result files (default tests/scale/results of the source tree)
//   REDSQUIRREL_SCALE_BASELINE    baseline file (default tests/scale/baseline.json)
//   REDSQUIRREL_SCALE_TOLERANCE   allowed slowdown, default 0.20
//   REDSQUIRREL_SCALE_MACHINE     name for the result file (default: host name)
//   REDSQUIRREL_SCALE_WORK        folder for the index database (default: the temp folder); removed afterwards
#include <gtest/gtest.h>

#include <algorithm>
#include <atomic>
#include <cctype>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <map>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

#include <nlohmann/json.hpp>

#include "RSCore.h"
#include "RedSquirrelAnalysisProviders.h"
#include "RedSquirrelAnalysisRunner.h"
#include "RedSquirrelAnalysisSetup.h"
#include "RedSquirrelAtlas.h"
#include "RedSquirrelIndexPipeline.h"
#include "RedSquirrelPaths.h"
#include "RedSquirrelSearch.h"

#ifdef _WIN32
#include <process.h>
#else
#include <unistd.h>
#endif

using namespace redsquirrel;
using Json = nlohmann::json;

namespace
{
	bool updateBaseline = false;

	std::string Env(const char* name, const std::string& fallback = "")
	{
		const char* value = std::getenv(name);
		return ((value != nullptr && *value != '\0') ? std::string(value) : fallback);
	}

	using Clock = std::chrono::steady_clock;
	double MsSince(Clock::time_point start)
	{
		return std::chrono::duration<double, std::milli>(Clock::now() - start).count();
	}

	std::string MachineName()
	{
		std::string name = Env("REDSQUIRREL_SCALE_MACHINE");
#ifdef _WIN32
		if (name.empty())
			name = Env("COMPUTERNAME", "windows");
#else
		if (name.empty())
		{
			char host[256] = {};
			if (gethostname(host, sizeof(host) - 1) == 0)
				name = host;
		}
#endif
		if (name.empty())
			name = "machine";
		for (char& character : name)
			if (!std::isalnum(static_cast<unsigned char>(character)) && character != '-' && character != '_')
				character = '_';
		return name;
	}

	const char* PlatformName()
	{
#ifdef _WIN32
		return "windows";
#elif defined(__APPLE__)
		return "macos";
#else
		return "linux";
#endif
	}

	std::string TodayUtc()
	{
		const std::time_t now = std::time(nullptr);
		std::tm parts{};
#ifdef _WIN32
		gmtime_s(&parts, &now);
#else
		gmtime_r(&now, &parts);
#endif
		char text[16];
		std::strftime(text, sizeof(text), "%Y-%m-%d", &parts);
		return text;
	}

	// Peak resident memory of this process in MB (Linux; 0 elsewhere).
	double PeakRssMb()
	{
#ifdef __linux__
		std::ifstream status("/proc/self/status");
		std::string line;
		while (std::getline(status, line))
			if (line.rfind("VmHWM:", 0) == 0)
				return (std::atof(line.c_str() + 6) / 1024.0);
#endif
		return 0.0;
	}

	std::uintmax_t FolderBytes(const std::filesystem::path& folder)
	{
		std::uintmax_t total = 0;
		std::error_code error;
		for (std::filesystem::recursive_directory_iterator it(folder, error), end; !error && it != end; it.increment(error))
			if (it->is_regular_file(error))
				total += it->file_size(error);
		return total;
	}

	std::string ReadAll(const std::filesystem::path& file)
	{
		std::ifstream stream(file, std::ios::binary);
		std::ostringstream text;
		text << stream.rdbuf();
		return text.str();
	}

	// Time spent in each stage of one run: from the first progress report of a stage to the first of the next.
	struct StageClock
	{
		Clock::time_point start = Clock::now();
		std::string current;
		Clock::time_point currentStart = start;
		std::map<std::string, double> ms;

		void Report(const IndexProgress& progress)
		{
			if (progress.stage == current)
				return;
			Close();
			current = progress.stage;
			currentStart = Clock::now();
		}
		void Close()
		{
			if (!current.empty())
				ms[current] += MsSince(currentStart);
			current.clear();
		}
		double LinkMs() const
		{
			double total = 0.0;
			for (const char* stage : { "resolving", "graph" })
			{
				const auto found = ms.find(stage);
				if (found != ms.end())
					total += found->second;
			}
			return total;
		}
	};

	struct TimedRun
	{
		IndexRun run;
		double totalMs = 0.0;
		StageClock stages;
	};

	Json Round(double value)
	{
		return (std::round(value * 10.0) / 10.0);
	}

	Json StagesJson(const StageClock& stages)
	{
		Json json = Json::object();
		for (const auto& [name, ms] : stages.ms)
			json[name] = Round(ms);
		return json;
	}
}

TEST(ScaleTests, IndexAndQueryALargeRepository)
{
	const std::string repoPath = Env("REDSQUIRREL_SCALE_REPO");
	if (repoPath.empty())
		GTEST_SKIP() << "REDSQUIRREL_SCALE_REPO is not set (generate one with tests/scale/gen_scale_repo.py)";
	ASSERT_TRUE(std::filesystem::is_directory(repoPath)) << repoPath;

	const std::filesystem::path scaleDir = REDSQUIRREL_SCALE_DIR;
	const std::filesystem::path resultsDir = Env("REDSQUIRREL_SCALE_RESULTS", ToUtf8(scaleDir / "results"));
	const std::filesystem::path baselineFile = Env("REDSQUIRREL_SCALE_BASELINE", ToUtf8(scaleDir / "baseline.json"));
	const double tolerance = std::atof(Env("REDSQUIRREL_SCALE_TOLERANCE", "0.20").c_str());
	const std::filesystem::path work = Env("REDSQUIRREL_SCALE_WORK").empty()
		? std::filesystem::temp_directory_path() / ("redsquirrel_scale_" + std::to_string(getpid()))
		: std::filesystem::path(Env("REDSQUIRREL_SCALE_WORK"));
	std::filesystem::remove_all(work);
	std::filesystem::create_directories(work);

	CoreSettings settings;
	settings.storage.databaseFile = work / "redsquirrel.db";
	RSCore& core = RSCore::Instance();
	core.Start(settings);
	const RepositoryRecord repository = core.Repositories().Upsert("scale", repoPath);

	std::map<std::string, double> steps;   // the compared numbers, in ms
	Json report = Json::object();
	auto runIndex = [&](bool full) {
		TimedRun timed;
		IndexPipeline pipeline(core.IndexingStores(), core.Settings().index);
		const auto start = Clock::now();
		timed.stages.start = start;
		IndexOptions options;
		options.full = full;
		timed.run = pipeline.Run(repository, options, [&](const IndexProgress& progress) { timed.stages.Report(progress); });
		timed.stages.Close();
		timed.totalMs = MsSince(start);
		return timed;
	};
	auto runJson = [](const TimedRun& timed) {
		return Json{ { "ms", Round(timed.totalMs) }, { "status", IndexStatusName(timed.run.status) }, { "files", timed.run.filesTotal },
			{ "parsed", timed.run.filesParsed }, { "failed", timed.run.filesFailed }, { "reused", timed.run.filesReused },
			{ "symbols_written", timed.run.symbolsWritten }, { "edges_written", timed.run.edgesWritten },
			{ "stages_ms", StagesJson(timed.stages) } };
	};

	// 1. full index
	const TimedRun full = runIndex(false);
	ASSERT_EQ(full.run.status, IndexStatus::Completed) << full.run.error;
	steps["full_index"] = full.totalMs;
	steps["link_graph_build"] = full.stages.LinkMs();
	report["full_index"] = runJson(full);
	const int fileCount = full.run.filesTotal;
	const int symbolCount = core.Symbols().Count(repository.id);
	const int indexedFiles = core.Files().Count(repository.id);

	// 2. nothing changed
	TimedRun noop = runIndex(false);
	for (int again = 0; again < 2; ++again)   // cheap and noisy: the best of three
	{
		TimedRun next = runIndex(false);
		if (next.totalMs < noop.totalMs)
			noop = std::move(next);
	}
	ASSERT_EQ(noop.run.status, IndexStatus::Completed) << noop.run.error;
	EXPECT_EQ(noop.run.filesParsed, 0);
	steps["noop_reindex"] = noop.totalMs;
	report["noop_reindex"] = runJson(noop);

	// 3. one percent of the files changed: every n-th file, sources and headers alternating; put back afterwards
	std::vector<FileRecord> records = core.Files().List(repository.id, "", 1000000);
	std::sort(records.begin(), records.end(), [](const FileRecord& left, const FileRecord& right) { return (left.relPath < right.relPath); });
	std::vector<FileRecord> code;
	for (const FileRecord& record : records)
	{
		const std::string& path = record.relPath;
		const bool isCode = (path.size() > 4 && (path.compare(path.size() - 4, 4, ".cpp") == 0 || path.compare(path.size() - 2, 2, ".h") == 0));
		if (isCode && record.sizeBytes < 200000)
			code.push_back(record);
	}
	ASSERT_FALSE(code.empty());
	const std::size_t changeCount = std::max<std::size_t>(1, static_cast<std::size_t>(fileCount) / 100);
	const std::size_t stride = std::max<std::size_t>(1, code.size() / changeCount);
	std::map<std::filesystem::path, std::string> originals;
	for (std::size_t index = 0; index < code.size() && originals.size() < changeCount; index += stride)
	{
		const std::filesystem::path file = std::filesystem::path(repoPath) / code[index].relPath;
		const std::string before = ReadAll(file);
		const bool header = (file.extension() == ".h");
		std::ofstream(file, std::ios::binary | std::ios::app)
			<< (header ? "\ninline int ScaleBenchHeader" : "\nint ScaleBenchSource") << index << "(int a) { return (a + " << index << "); }\n";
		originals[file] = before;
	}
	const TimedRun partial = runIndex(false);
	for (const auto& [file, before] : originals)
		std::ofstream(file, std::ios::binary | std::ios::trunc) << before;
	ASSERT_EQ(partial.run.status, IndexStatus::Completed) << partial.run.error;
	EXPECT_EQ(static_cast<std::size_t>(partial.run.filesParsed), originals.size());
	steps["reindex_1pct"] = partial.totalMs;
	steps["reindex_link"] = partial.stages.LinkMs();
	report["reindex_1pct"] = runJson(partial);
	report["reindex_1pct"]["changed_files"] = originals.size();

	// 4. atlas
	Json atlasJson = Json::object();
	{
		double best = 1e18;
		Atlas atlas;
		for (int again = 0; again < 3; ++again)
		{
			const auto start = Clock::now();
			atlas = BuildAtlas(core.GetDatabase().ForThisThread(), repository.id);
			best = std::min(best, MsSince(start));
		}
		steps["atlas_build"] = best;
		atlasJson = { { "modules", atlas.modules.size() }, { "most_called", atlas.mostCalled.size() },
			{ "most_calling", atlas.mostCalling.size() }, { "hierarchies", atlas.hierarchies.size() } };
		EXPECT_GE(atlas.modules.size(), 10u);
	}
	report["atlas"] = atlasJson;

	// 5. search: 20 queries picked from the index itself, so they hit whatever repository is given
	{
		const std::vector<SymbolRecord> all = core.Symbols().ForRepository(repository.id);
		ASSERT_FALSE(all.empty());
		std::vector<std::string> queries;
		const std::size_t step = std::max<std::size_t>(1, all.size() / 21);
		for (std::size_t pick = 0; queries.size() < 20 && pick < all.size(); pick += step)
		{
			const std::string& name = all[pick].name;
			const std::size_t slot = queries.size();
			if (slot < 8)
				queries.push_back(name);                                                              // exact name
			else if (slot < 14)
				queries.push_back(name.substr(0, std::max<std::size_t>(4, name.size() * 6 / 10)));   // prefix
			else
				queries.push_back("how does " + name + " use " + all[(pick + step / 2) % all.size()].name);   // question
		}
		CodeSearch search(core.GetDatabase(), core.Files(), core.Symbols());
		double symbolsMs = 1e18, documentsMs = 0.0, slowest = 0.0;
		std::size_t hits = 0;
		for (int pass = 0; pass < 3; ++pass)   // the best of three passes
		{
		double passSymbols = 0.0, passDocuments = 0.0, passSlowest = 0.0;
		std::size_t passHits = 0;
		for (const std::string& query : queries)
		{
			auto start = Clock::now();
			passHits += search.Symbols(repository.id, query).size();
			const double one = MsSince(start);
			passSymbols += one;
			passSlowest = std::max(passSlowest, one);
			start = Clock::now();
			search.Documents(repository.id, query);
			passDocuments += MsSince(start);
		}
		if (passSymbols + passDocuments < symbolsMs + documentsMs || pass == 0)
		{
			symbolsMs = passSymbols;
			documentsMs = passDocuments;
			slowest = passSlowest;
			hits = passHits;
		}
		}
		steps["search_20_queries"] = symbolsMs + documentsMs;
		EXPECT_EQ(queries.size(), 20u);
		EXPECT_GT(hits, 0u);
		report["search"] = { { "queries", queries.size() }, { "symbol_ms", Round(symbolsMs) }, { "document_ms", Round(documentsMs) },
			{ "slowest_symbol_query_ms", Round(slowest) }, { "symbol_hits", hits } };

		// Not compared (it stops at a time limit): the whole-tree text search, for the report.
		GrepRequest grep;
		grep.pattern = "ValidateRange";
		grep.timeLimitSeconds = 60.0;
		grep.maxMatches = 50;
		const auto start = Clock::now();
		const GrepResult result = search.Grep(repository.id, repoPath, grep);
		report["grep"] = { { "ms", Round(MsSince(start)) }, { "files_searched", result.filesSearched }, { "matches", result.matches.size() },
			{ "truncated", result.truncated } };
	}

	// 6. static-analysis dry run: every code file, every provider, jobs built, a stub in place of the tools
	{
		std::vector<std::string> relative;
		for (const FileRecord& record : records)
			if (record.relPath.size() > 4 && record.relPath.compare(record.relPath.size() - 4, 4, ".cpp") == 0)
				relative.push_back(record.relPath);
		std::vector<ToolInfo> tools(2);
		tools[0].id = "clang-tidy";
		tools[0].found = true;
		tools[0].path = "clang-tidy";
		tools[0].version = "dry-run";
		tools[1].id = "cppcheck";
		tools[1].found = true;
		tools[1].path = "cppcheck";
		tools[1].version = "dry-run";
		const auto providers = MakeAnalysisProviders(tools, {});
		std::vector<const AnalysisProvider*> providerPointers;
		for (const auto& provider : providers)
			providerPointers.push_back(provider.get());
		std::atomic<int> jobsRun{ 0 };
		double bestMs = 1e18;
		int skipped = 0;
		std::size_t commands = 0;
		for (int attempt = 0; attempt < 2; ++attempt)   // the best of two
		{
			jobsRun = 0;
			const auto start = Clock::now();
			const CompileDb db = GuessCompileDb(repoPath, relative, false, "c++");
			AnalysisRequest request;
			request.root = repoPath;
			request.files = relative;
			request.level = AnalysisLevel::Recommended;
			request.db = &db;
			request.scratchFolder = ToUtf8(work / "analysis");
			std::filesystem::create_directories(request.scratchFolder);
			const AnalysisOutcome outcome = RunAnalysis(request, providerPointers, nullptr,
				[&](const AnalysisJob& job, std::chrono::seconds) {
					++jobsRun;
					const std::string emptyReport = "{\"version\":\"2.1.0\",\"runs\":[]}";
					if (!job.outputFile.empty())
						std::ofstream(job.outputFile) << emptyReport;
					ProcessResult result;
					result.exitCode = 0;
					result.output = emptyReport;
					return result;
				});
			bestMs = std::min(bestMs, MsSince(start));
			commands = db.commands.size();
			skipped = 0;
			for (const AnalysisToolSummary& tool : outcome.tools)
				skipped += static_cast<int>(tool.skipped.size());
		}
		steps["analysis_dry_run"] = bestMs;
		report["analysis_dry_run"] = { { "files", relative.size() }, { "commands_guessed", commands },
			{ "providers", providerPointers.size() }, { "jobs", jobsRun.load() }, { "skipped", skipped } };
		EXPECT_GT(jobsRun.load(), 0);
	}

	// 7. opening the repository list, per open (the average of 20)
	{
		const int opens = 20;
		const auto start = Clock::now();
		std::size_t seen = 0;
		for (int open = 0; open < opens; ++open)
			for (const RepositoryRecord& listed : core.Repositories().List())
			{
				const auto latest = core.IndexRuns().Latest(listed.id);
				seen += (latest.has_value() ? 1u : 0u) + static_cast<std::size_t>(core.Files().Count(listed.id) > 0)
					+ static_cast<std::size_t>(core.Symbols().Count(listed.id) > 0);
			}
		steps["repository_list"] = MsSince(start) / opens;
		EXPECT_EQ(seen, 3u * static_cast<std::size_t>(opens));
	}

	core.Stop();
	const std::uintmax_t dbBytes = FolderBytes(work);
	std::error_code removeError;
	std::filesystem::remove_all(work, removeError);

	// result file
	Json result = { { "date", TodayUtc() }, { "machine", MachineName() }, { "platform", PlatformName() }, { "files", fileCount },
		{ "indexed_files", indexedFiles }, { "symbols", symbolCount }, { "links", full.run.edgesWritten },
		{ "threads", std::thread::hardware_concurrency() }, { "database_mb", Round(dbBytes / 1e6) }, { "peak_rss_mb", Round(PeakRssMb()) },
		{ "tolerance", tolerance } };
	Json stepsJson = Json::object();
	for (const auto& [name, ms] : steps)
		stepsJson[name] = Round(ms);
	result["steps_ms"] = stepsJson;
	result["detail"] = report;

	// Things that look like a fault rather than a slow machine, for a person to read: not a failure.
	std::vector<std::string> suspicious;
	const double perFileMs = (fileCount > 0 ? steps["full_index"] / fileCount : 0.0);
	if (steps["noop_reindex"] > 0.15 * steps["full_index"])
		suspicious.push_back("a run with nothing changed costs " + std::to_string(static_cast<int>(100 * steps["noop_reindex"] / steps["full_index"])) + "% of the full index");
	if (steps["reindex_1pct"] > 0.30 * steps["full_index"])
		suspicious.push_back("changing 1% of the files costs " + std::to_string(static_cast<int>(100 * steps["reindex_1pct"] / steps["full_index"])) + "% of the full index");
	if (!originals.empty() && perFileMs > 0.0 && steps["reindex_1pct"] / static_cast<double>(originals.size()) > 10.0 * perFileMs)
		suspicious.push_back("a changed file costs " + std::to_string(static_cast<int>(steps["reindex_1pct"] / originals.size())) +
			" ms in the 1% run, over 10 times the " + std::to_string(static_cast<int>(perFileMs)) + " ms per file of the full index");
	result["suspicious"] = suspicious;
	std::filesystem::create_directories(resultsDir);
	const std::filesystem::path resultFile = resultsDir / (TodayUtc() + "-" + MachineName() + ".json");
	std::ofstream(resultFile) << result.dump(2) << "\n";
	std::cout << "[scale] " << fileCount << " files, " << symbolCount << " symbols, " << full.run.edgesWritten << " links; wrote " << resultFile.string() << "\n";
	for (const auto& [name, ms] : steps)
		std::cout << "[scale] " << name << ": " << static_cast<long long>(ms) << " ms\n";
	for (const std::string& note : suspicious)
		std::cout << "[scale] SUSPICIOUS: " << note << "\n";

	// baseline
	Json baselines = Json::object();
	if (std::filesystem::exists(baselineFile))
	{
		try
		{
			baselines = Json::parse(ReadAll(baselineFile));
		}
		catch (const std::exception& problem)
		{
			ADD_FAILURE() << "baseline file is not valid JSON: " << problem.what();
		}
	}
	Json& platforms = baselines["baselines"];
	if (!platforms.is_object())
		platforms = Json::object();
	if (updateBaseline || Env("REDSQUIRREL_SCALE_UPDATE_BASELINE") == "1")
	{
		platforms[PlatformName()] = { { "date", TodayUtc() }, { "machine", MachineName() }, { "files", fileCount }, { "symbols", symbolCount },
			{ "steps_ms", stepsJson } };
		std::ofstream(baselineFile) << baselines.dump(2) << "\n";
		std::cout << "[scale] baseline for " << PlatformName() << " written to " << baselineFile.string() << "\n";
		return;
	}
	if (!platforms.contains(PlatformName()))
	{
		std::cout << "[scale] no baseline for " << PlatformName() << " yet (run with --update-baseline); nothing compared\n";
		return;
	}
	const Json& baseline = platforms[PlatformName()];
	const int baselineFiles = baseline.value("files", 0);
	if (std::abs(baselineFiles - fileCount) > std::max(5, baselineFiles / 20))
	{
		ADD_FAILURE() << "the baseline was taken on " << baselineFiles << " files, this repository has " << fileCount
			<< "; generate the same size or run with --update-baseline";
		return;
	}
	for (const auto& [name, ms] : steps)
	{
		if (!baseline["steps_ms"].contains(name))
			continue;
		const double was = baseline["steps_ms"][name].get<double>();
		// A step must be both over the tolerance and over a small absolute margin: 1 ms steps jitter by 50%.
		if (ms > was * (1.0 + tolerance) && ms - was > 40.0)
			ADD_FAILURE() << name << " is " << static_cast<int>(100.0 * (ms / was - 1.0)) << "% slower than the baseline (" << static_cast<long long>(ms)
				<< " ms, was " << static_cast<long long>(was) << " ms)";
	}
}

int main(int argc, char** argv)
{
	::testing::InitGoogleTest(&argc, argv);
	for (int index = 1; index < argc; ++index)
		if (std::string(argv[index]) == "--update-baseline")
			updateBaseline = true;
	return RUN_ALL_TESTS();
}

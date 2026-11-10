#include "RedSquirrelTestCommands.h"

#include <cstdlib>
#include <fstream>
#include <regex>
#include <sstream>

#include "TestBench/ApaceLink.h"
#include "RedSquirrelPaths.h"
#include "TestBench/Support.h"
#include "TestBench/TestRunner.h"
#include "TestBench/TestSuite.h"

namespace redsquirrel
{
	namespace
	{
		namespace fs = std::filesystem;
		using namespace testbench;

		struct FoundSuite
		{
			TestSuite suite;
			std::string owner;   // team (in the repository) or yours (in the data folder)
		};

		std::vector<FoundSuite> AllSuites(const TestSources& sources, std::vector<std::string>* problems = nullptr)
		{
			std::vector<FoundSuite> found;
			const std::pair<fs::path, const char*> folders[] = { { sources.root / ".redsquirrel" / "tests", "team" }, { sources.testData / "suites", "yours" } };
			for (const auto& [folder, owner] : folders)
			{
				std::error_code error;
				if (!fs::is_directory(folder, error))
					continue;
				for (const auto& entry : fs::directory_iterator(folder, error))
				{
					if (entry.path().extension() != ".json")
						continue;
					std::vector<std::string> suiteProblems;
					if (std::optional<TestSuite> suite = LoadSuite(entry.path().string(), suiteProblems))
						found.push_back({ std::move(*suite), owner });
					else if (problems != nullptr)
						problems->push_back(ToUtf8(entry.path().filename()) + ": " + (suiteProblems.empty() ? "does not load" : suiteProblems.front()));
				}
			}
			return found;
		}

		const FoundSuite* Find(const std::vector<FoundSuite>& suites, const std::string& name)
		{
			for (const FoundSuite& found : suites)
				if (found.suite.name == name)
					return &found;
			return nullptr;
		}

		std::string PersonName()
		{
			for (const char* variable : { "USERNAME", "USER" })
				if (const char* value = std::getenv(variable); value != nullptr && *value != '\0')
					return value;
			return "unknown";
		}

		bool SameCommit(const std::string& left, const std::string& right)
		{
			if (left.empty() || right.empty())
				return false;
			return (left.rfind(right, 0) == 0 || right.rfind(left, 0) == 0);
		}
	}

	fs::path TestDataFolder(const fs::path& dataFolder)
	{
		return (dataFolder / "TestBench");
	}

	Json LatestTestRun(const fs::path& testData, const std::string& suite, const std::string& commit)
	{
		std::ifstream history(testData / "history.jsonl", std::ios::binary);
		Json latest;
		for (std::string line; std::getline(history, line);)
		{
			Json run = Json::parse(line, nullptr, false);
			if (run.is_object() && run.value("suite", "") == suite && SameCommit(run.value("commit", ""), commit))
				latest = std::move(run);   // the file is in time order: the last match is the newest
		}
		if (latest.is_null())
			return latest;
		// The run's own record adds each failure's reason and the report's path.
		if (const std::string folder = latest.value("folder", ""); !folder.empty())
		{
			std::ifstream runFile(FromUtf8(folder) / "run.json", std::ios::binary);
			std::stringstream text;
			text << runFile.rdbuf();
			Json full = Json::parse(text.str(), nullptr, false);
			if (full.is_object())
			{
				full["folder"] = folder;
				return full;
			}
		}
		return latest;
	}

	void AddTestCommands(CommandRegistry& registry, const TestSources& sources, bool forHosts)
	{
		registry.Add({ "test", "test_list", "List the integration test suites (team and yours) by session, with their tests and whether a person approved them.",
			{ { "session", ParameterKind::Text, "Only this session, e.g. Nightly", false, "", {}, {}, {} } },
			CommandTier::Navigate, [sources](const Json& arguments)
			{
				const std::string session = arguments["session"].get<std::string>();
				const Approvals approvals(sources.testData / "approvals.json");
				std::vector<std::string> problems;
				CommandResult result;
				result.data = Json::array();
				for (const FoundSuite& found : AllSuites(sources, &problems))
				{
					const TestSuite& suite = found.suite;
					if (!session.empty() && suite.session != session)
						continue;
					Json tests = Json::array();
					for (const TestCase& test : suite.tests)
						tests.push_back({ { "name", test.name }, { "tags", test.tags }, { "steps", test.steps.size() } });
					const std::string trust = TrustName(approvals.TrustOf(suite, sources.root));
					result.data.push_back({ { "name", suite.name }, { "session", suite.session }, { "description", suite.description }, { "owner", found.owner },
						{ "trust", trust }, { "environments", suite.environments }, { "usesApace", suite.usesApace }, { "tests", tests }, { "path", suite.path } });
					result.text += suite.session + " · " + suite.name + " (" + found.owner + ", " + trust + "): " + std::to_string(suite.tests.size()) + " tests" +
						(suite.usesApace ? ", APACE steps" : "") + "\n";
				}
				for (const std::string& problem : problems)
					result.text += "Not loaded: " + problem + "\n";
				if (result.text.empty())
					result.text = "No suites yet. Team suites go in .redsquirrel/tests, yours in the TestBench data folder; test_import drafts one.";
				return result;
			} });

		registry.Add({ "test", "test_stats", "Statistics per test over the last runs: pass rate, flaky, a new failure, mean and p95 time.",
			{ { "suite", ParameterKind::Text, "Only this suite", false, "", {}, {}, {} },
			  { "window", ParameterKind::Integer, "How many runs back", false, 20, {}, 1, 500 } },
			CommandTier::Navigate, [sources](const Json& arguments)
			{
				const std::vector<TestStatistics> statistics = Statistics(sources.testData / "history.jsonl", arguments["suite"].get<std::string>(),
					arguments["window"].get<int>());
				CommandResult result;
				result.data = Json::array();
				for (const TestStatistics& row : statistics)
					result.data.push_back({ { "suite", row.suite }, { "test", row.test }, { "runs", row.runs }, { "passed", row.passed },
						{ "passRate", row.passRate }, { "flaky", row.flaky }, { "newFailure", row.newFailure }, { "lastStatus", row.lastStatus },
						{ "meanMs", row.meanMs }, { "p95Ms", row.p95Ms } });
				result.text = statistics.empty() ? "No runs yet." : StatisticsToMarkdown(statistics);
				return result;
			} });

		registry.Add({ "test", "test_import", "Save a test suite (rs-testsuite/1 JSON) as a draft in your suites. It runs only after a person approves it.",
			{ { "name", ParameterKind::Text, "File name, letters, digits, - and _ only", true, {}, {}, {}, {} },
			  { "suite", ParameterKind::Text, "The suite's JSON", true, {}, {}, {}, {} } },
			CommandTier::Change, [sources](const Json& arguments)
			{
				const std::string name = arguments["name"].get<std::string>();
				if (!std::regex_match(name, std::regex("[A-Za-z0-9_-]{1,64}")))
					return CommandResult::Failed("Name it with letters, digits, - and _ only");
				if (name == "bench" || name == "approvals" || name == "history")
					return CommandResult::Failed("That name is taken by TestBench's own files");
				const std::string text = arguments["suite"].get<std::string>();
				std::vector<std::string> problems;
				const std::optional<TestSuite> suite = ParseSuite(text, name + ".json", problems);
				if (!suite)
				{
					std::string why;
					for (const std::string& problem : problems)
						why += (why.empty() ? "" : "; ") + problem;
					return CommandResult::Failed("Not a valid suite: " + why);
				}
				const fs::path folder = sources.testData / "suites";
				std::error_code error;
				fs::create_directories(folder, error);
				std::ofstream(folder / (name + ".json"), std::ios::binary) << text;   // never approved here: a changed file is a draft again
				CommandResult result;
				result.data = { { "name", suite->name }, { "file", ToUtf8(folder / (name + ".json")) }, { "tests", suite->tests.size() },
					{ "usesApace", suite->usesApace }, { "trust", "draft" } };
				result.text = "Saved " + suite->name + " as a draft (" + std::to_string(suite->tests.size()) + " tests). A person approves it in the Tests panel before it can run.";
				return result;
			} });

		if (forHosts)
			return;   // outside hosts read and draft; history, approving and running stay in the app

		registry.Add({ "test", "test_history", "The last runs: suite, commit, status, how long, and each test's result.",
			{ { "suite", ParameterKind::Text, "Only this suite", false, "", {}, {}, {} },
			  { "last", ParameterKind::Integer, "How many runs", false, 10, {}, 1, 200 } },
			CommandTier::Navigate, [sources](const Json& arguments)
			{
				const std::string suite = arguments["suite"].get<std::string>();
				std::vector<Json> runs;
				std::ifstream history(sources.testData / "history.jsonl", std::ios::binary);
				for (std::string line; std::getline(history, line);)
				{
					Json run = Json::parse(line, nullptr, false);
					if (run.is_object() && (suite.empty() || run.value("suite", "") == suite))
						runs.push_back(std::move(run));
				}
				const std::size_t keep = static_cast<std::size_t>(arguments["last"].get<int>());
				if (runs.size() > keep)
					runs.erase(runs.begin(), runs.end() - static_cast<std::ptrdiff_t>(keep));
				CommandResult result;
				result.data = runs;
				for (auto run = runs.rbegin(); run != runs.rend(); ++run)
					result.text += run->value("started", "") + "  " + run->value("suite", "") + "  " + run->value("status", "") + "  " +
						run->value("commit", "") + "  " + std::to_string(run->value("ms", 0LL) / 1000) + " s\n";
				if (result.text.empty())
					result.text = "No runs yet.";
				return result;
			} });

		registry.Add({ "test", "test_approve", "Approve a suite as it is now (pinned by SHA-256). A person only; its APACE lines that ask will then run.",
			{ { "suite", ParameterKind::Text, "The suite's name", true, {}, {}, {}, {} } },
			CommandTier::Approve, [sources](const Json& arguments)
			{
				const std::vector<FoundSuite> suites = AllSuites(sources);
				const FoundSuite* found = Find(suites, arguments["suite"].get<std::string>());
				if (found == nullptr)
					return CommandResult::Failed("No suite " + arguments["suite"].get<std::string>());
				Approvals approvals(sources.testData / "approvals.json");
				std::string problem;
				if (!approvals.Approve(found->suite, sources.root, PersonName(), problem))
					return CommandResult::Failed(problem);
				CommandResult result;
				result.text = "Approved " + found->suite.name + " (sha256 " + Sha256Hex(found->suite.sourceText).substr(0, 16) + "...)";
				return result;
			} });

		registry.Add({ "test", "test_run", "Run an approved suite now. APACE lines go through RS Guard; drafts and changed suites are refused.",
			{ { "suite", ParameterKind::Text, "The suite's name", true, {}, {}, {}, {} },
			  { "tag", ParameterKind::Text, "Only tests with this tag", false, "", {}, {}, {} } },
			CommandTier::Approve, [sources](const Json& arguments)
			{
				const std::vector<FoundSuite> suites = AllSuites(sources);
				const FoundSuite* found = Find(suites, arguments["suite"].get<std::string>());
				if (found == nullptr)
					return CommandResult::Failed("No suite " + arguments["suite"].get<std::string>());
				const Approvals approvals(sources.testData / "approvals.json");
				std::string benchProblem;
				const BenchSettings bench = LoadBenchSettings(sources.testData / "bench.json", benchProblem);   // read only: a suite never changes it
				ApaceLink link(bench);
				RunOptions options;
				options.repositoryRoot = sources.root;
				options.runsFolder = sources.testData / "runs";
				options.trigger = "app";
				if (const std::string tag = arguments["tag"].get<std::string>(); !tag.empty())
					options.tags.push_back(tag);
				const RunRecord run = RunSuite(found->suite, approvals, found->suite.usesApace ? &link : nullptr, options);
				AppendHistory(sources.testData / "history.jsonl", run);
				CommandResult result;
				result.data = RunToJson(run);
				result.data["folder"] = ToUtf8(run.folder);
				result.text = RunToMarkdown(run);
				return result;
			} });
	}
}

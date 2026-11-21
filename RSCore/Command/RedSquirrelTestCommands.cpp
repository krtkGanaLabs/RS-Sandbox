#include "RedSquirrelTestCommands.h"

#include <cstdlib>
#include <fstream>
#include <regex>
#include <sstream>

#include "TestBench/ApaceLink.h"
#include "RedSquirrelAgentNodes.h"
#include "RedSquirrelFlowXml.h"
#include "RedSquirrelPaths.h"
#include "RedSquirrelProvider.h"
#include "RedSquirrelTestFlows.h"
#include "TestBench/Support.h"
#include "TestBench/TestRunner.h"
#include "TestBench/TestSuite.h"

namespace redsquirrel
{
	namespace
	{
		namespace fs = std::filesystem;
		using namespace testbench;

		// A script or app step runs a file of the repository: its path must not be absolute and must not climb out with "..".
		bool PathStaysInside(const std::string& path)
		{
			if (path.empty() || path.front() == '/' || path.front() == '\\' || path.front() == '~' || (path.size() > 1 && path[1] == ':'))
				return false;
			std::string part;
			for (std::size_t index = 0; index <= path.size(); ++index)
			{
				if (index == path.size() || path[index] == '/' || path[index] == '\\')
				{
					if (part == "..")
						return false;
					part.clear();
				}
				else
					part += path[index];
			}
			return true;
		}

		// The first script/app path of the suite that leaves the repository, or empty.
		std::string PathOutsideRepository(const TestSuite& suite)
		{
			const auto check = [](const std::vector<Step>& steps) -> std::string
			{
				for (const Step& step : steps)
					if ((step.kind == StepKind::Script || step.kind == StepKind::App) && !PathStaysInside(step.text))
						return step.text;
				return {};
			};
			for (const std::vector<Step>* steps : { &suite.setup, &suite.teardown, &suite.onFailure })
				if (const std::string found = check(*steps); !found.empty())
					return found;
			for (const TestCase& test : suite.tests)
				for (const std::vector<Step>* steps : { &test.steps, &test.onFailure })
					if (const std::string found = check(*steps); !found.empty())
						return found;
			return {};
		}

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
				if (std::string value = ReadEnvironment(variable); !value.empty())
					return value;
			return "unknown";
		}

		// The suite's flow next to the personal flows, so the flow editor lists it under Tests. Returns the file, or empty.
		std::string WriteFlow(const TestSources& sources, const std::string& fileName, const Json& suite)
		{
			if (sources.flows.empty())
				return {};
			FlowRegistry registry;
			RegisterAgentNodes(registry);
			const std::unique_ptr<FlowGraph> flow = SuiteToFlow(registry, suite);
			if (!flow)
				return {};
			std::error_code error;
			fs::create_directories(sources.flows, error);
			const fs::path file = sources.flows / ("test-" + fileName + ".xml");
			return (SaveFlow(*flow, file) ? ToUtf8(file) : std::string());
		}

		bool SaveDraft(const TestSources& sources, const std::string& fileName, const std::string& text)
		{
			const fs::path folder = sources.testData / "suites";
			std::error_code error;
			fs::create_directories(folder, error);
			std::ofstream file(folder / (fileName + ".json"), std::ios::binary);
			file << text;   // never approved here: a changed file is a draft again
			return (static_cast<bool>(file));
		}

		bool SameCommit(const std::string& left, const std::string& right)
		{
			if (left.empty() || right.empty())
				return false;
			return (left.rfind(right, 0) == 0 || right.rfind(left, 0) == 0);
		}
	}

	std::shared_ptr<testbench::TestSuite> FindTestSuite(const TestSources& sources, const std::string& name)
	{
		const std::vector<FoundSuite> suites = AllSuites(sources);
		const FoundSuite* found = Find(suites, name);
		return (found == nullptr ? nullptr : std::make_shared<testbench::TestSuite>(found->suite));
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
			  { "suite", ParameterKind::Text, std::string("The suite's JSON. ") + TestSuiteFormatGuide(), true, {}, {}, {}, {} } },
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
				if (const std::string outside = PathOutsideRepository(*suite); !outside.empty())
					return CommandResult::Failed("Not saved: the script path \"" + outside + "\" is absolute or leaves the repository with \"..\"; use a path inside the repository");
				if (!SaveDraft(sources, name, text))
					return CommandResult::Failed("Could not write the suite");
				const std::string flowFile = WriteFlow(sources, name, Json::parse(text, nullptr, false));
				CommandResult result;
				result.data = { { "name", suite->name }, { "file", ToUtf8(sources.testData / "suites" / (name + ".json")) }, { "tests", suite->tests.size() },
					{ "usesApace", suite->usesApace }, { "trust", "draft" }, { "flow", flowFile } };
				result.text = "Saved " + suite->name + " as a draft (" + std::to_string(suite->tests.size()) + " tests)" +
					(flowFile.empty() ? "" : ", with its playbook \"" + TestFlowName(suite->name) + "\" in the playbook editor") +
					". A person approves it in the Tests panel before it can run.";
				return result;
			} });

		// The APACE processes that exist, read from the process folder of bench.json (TestBench's catalog). Read only.
		registry.Add({ "test", "test_processes", "List the existing APACE processes from the bench's process folder: name, nodes, description. Nothing is created or changed.",
			{}, CommandTier::Navigate, [sources](const Json&)
			{
				std::string problem;
				const testbench::BenchSettings bench = testbench::LoadBenchSettings(sources.testData / "bench.json", problem);
				std::vector<std::string> problems;
				const std::vector<testbench::ApaceProcess> catalog = testbench::LoadProcessCatalog(bench.processes.folder, problems);
				CommandResult result;
				result.data = Json::array();
				for (const testbench::ApaceProcess& process : catalog)
				{
					result.data.push_back({ { "name", process.name }, { "nodes", process.nodes }, { "description", process.description }, { "file", ToUtf8(process.file) } });
					result.text += process.name + " · " + std::to_string(process.nodes) + " nodes" + (process.description.empty() ? "" : " · " + process.description) + "\n";
				}
				for (const std::string& note : problems)
					result.text += "Not loaded: " + note + "\n";
				if (result.text.empty())
					result.text = "No processes: set processes.folder in the bench settings (bench.json).";
				return result;
			} });

		registry.Add({ "test", "test_draft_processes", "Draft a test suite with one test per existing APACE process into your suites (apace-processes). It is always a draft: "
			"a person approves it in the Tests panel before anything runs, and no process is created, edited or started here.",
			{ { "name", ParameterKind::Text, "File name of the draft, letters, digits, - and _ only", false, "apace-processes", {}, {}, {} } },
			CommandTier::Change, [sources](const Json& arguments)
			{
				const std::string name = arguments["name"].get<std::string>();
				if (!std::regex_match(name, std::regex("[A-Za-z0-9_-]{1,64}")) || name == "bench" || name == "approvals" || name == "history")
					return CommandResult::Failed("Name it with letters, digits, - and _ only, and not bench, approvals or history");
				std::string problem;
				const testbench::BenchSettings bench = testbench::LoadBenchSettings(sources.testData / "bench.json", problem);
				std::vector<std::string> problems;
				const std::vector<testbench::ApaceProcess> catalog = testbench::LoadProcessCatalog(bench.processes.folder, problems);
				if (catalog.empty())
					return CommandResult::Failed("No APACE processes in the process folder of bench.json, so there is nothing to draft");
				const std::string text = testbench::DraftProcessSuite(catalog, bench.programs.contains("apace"));
				std::vector<std::string> parseProblems;
				const std::optional<TestSuite> suite = ParseSuite(text, name + ".json", parseProblems);
				if (!suite)
					return CommandResult::Failed("The drafted suite did not parse");
				std::string fileName = name;
				if (fs::exists(sources.testData / "suites" / (fileName + ".json")))
					fileName += "-new";   // a suite a person may have edited is kept
				if (!SaveDraft(sources, fileName, text))
					return CommandResult::Failed("Could not write the suite");
				CommandResult result;
				result.data = { { "name", suite->name }, { "file", ToUtf8(sources.testData / "suites" / (fileName + ".json")) }, { "tests", suite->tests.size() },
					{ "trust", "draft" } };
				result.text = "Drafted " + std::to_string(suite->tests.size()) + " tests into " + fileName + ".json. A person approves it before it runs.";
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

		registry.Add({ "test", "test_schema", "The test suite format (rs-testsuite/1) with every step kind, for writing a suite that test_import accepts.",
			{}, CommandTier::Navigate, [](const Json&)
			{
				CommandResult result;
				result.text = TestSuiteFormatGuide();
				return result;
			} });

		registry.Add({ "test", "test_samples", "Add the sample suites to your suites, for every repository: shared C++ checks (index, googletest) and "
			"RedSquirrel's own tests, plus this repository's starter suites. Existing files are kept; each comes as a draft with its playbook.",
			{}, CommandTier::Change, [sources](const Json&)
			{
				std::vector<std::pair<std::string, std::string>> samples = SampleSuites();
				std::error_code error;
				for (const auto& entry : fs::directory_iterator(sources.root / "beta" / "TestBench" / "suites", error))
					if (entry.path().extension() == ".json")
					{
						std::ifstream file(entry.path(), std::ios::binary);
						std::stringstream text;
						text << file.rdbuf();
						samples.push_back({ ToUtf8(entry.path().stem()), text.str() });
					}
				CommandResult result;
				result.data = Json::array();
				for (const auto& [fileName, text] : samples)
				{
					const bool exists = fs::exists(sources.testData / "suites" / (fileName + ".json"));
					if (!exists && (!SaveDraft(sources, fileName, text) || WriteFlow(sources, fileName, Json::parse(text, nullptr, false)).empty()))
						return CommandResult::Failed("Could not write " + fileName);
					result.data.push_back({ { "file", fileName }, { "added", !exists } });
					result.text += (exists ? "kept " : "added ") + fileName + "\n";
				}
				return result;
			} });

		registry.Add({ "test", "test_from_flow", "Make a suite again from its playbook (\"Test · <suite>\") after its test nodes were edited in the playbook editor; "
			"saved as a draft, so a person approves it again.",
			{ { "suite", ParameterKind::Text, "The suite's name", true, {}, {}, {}, {} } },
			CommandTier::Change, [sources](const Json& arguments)
			{
				const std::string name = arguments["suite"].get<std::string>();
				const std::vector<FoundSuite> suites = AllSuites(sources);
				const FoundSuite* found = Find(suites, name);
				if (found == nullptr)
					return CommandResult::Failed("No suite " + name);
				const std::string fileName = ToUtf8(fs::path(FromUtf8(found->suite.path)).stem());
				FlowRegistry registry;
				RegisterAgentNodes(registry);
				const LoadedFlow loaded = LoadFlow(registry, sources.flows / ("test-" + fileName + ".xml"));
				if (!loaded.flow)
					return CommandResult::Failed("No playbook for " + name + (loaded.warnings.empty() ? "" : ": " + loaded.warnings.front()));
				std::string problem;
				const Json suite = FlowToSuite(*loaded.flow, Json::parse(found->suite.sourceText, nullptr, false), problem);
				if (!problem.empty())
					return CommandResult::Failed(problem);
				std::vector<std::string> problems;
				if (!ParseSuite(suite.dump(2), fileName + ".json", problems))
					return CommandResult::Failed("The edited tests do not make a valid suite: " + (problems.empty() ? std::string() : problems.front()));
				if (!SaveDraft(sources, fileName, suite.dump(2)))
					return CommandResult::Failed("Could not write the suite");
				CommandResult result;
				result.data = suite;
				result.text = "Saved " + name + " from its playbook as a draft (" + std::to_string(suite["tests"].size()) + " tests); approve it again to run it.";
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

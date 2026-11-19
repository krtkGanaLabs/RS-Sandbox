#include "RedSquirrelNightlyReal.h"

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <mutex>
#include <set>
#include <sstream>
#include <system_error>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

#include "RedSquirrelBenchNodes.h"   // kTestBenchNotInBuild
#include "RedSquirrelPaths.h"
#include "nlohmann/json.hpp"

namespace redsquirrel
{
	namespace
	{
		using Json = nlohmann::json;
		namespace fs = std::filesystem;

		std::string Lower(std::string text)
		{
			std::transform(text.begin(), text.end(), text.begin(), [](unsigned char letter) { return static_cast<char>(std::tolower(letter)); });
			return text;
		}

		std::string Trim(const std::string& text)
		{
			std::size_t first = 0;
			std::size_t last = text.size();
			while (first < last && std::isspace(static_cast<unsigned char>(text[first])) != 0)
				++first;
			while (last > first && std::isspace(static_cast<unsigned char>(text[last - 1])) != 0)
				--last;
			return text.substr(first, last - first);
		}

		std::string ReadFile(const fs::path& file)
		{
			std::ifstream stream(file, std::ios::binary);
			if (!stream)
				return {};
			std::ostringstream text;
			text << stream.rdbuf();
			return text.str();
		}

		std::string Slashes(const fs::path& path)
		{
			std::string text = ToUtf8(path);
			std::replace(text.begin(), text.end(), '\\', '/');
			return text;
		}

		double ToSeconds(const std::string& text)
		{
			// "0.001s"
			char* end = nullptr;
			const double value = std::strtod(text.c_str(), &end);
			return (end != text.c_str() ? value : 0.0);
		}

		std::string LastLines(const std::string& text, int count)
		{
			std::vector<std::string> lines;
			std::istringstream stream(text);
			std::string line;
			while (std::getline(stream, line))
			{
				line = Trim(line);
				if (!line.empty())
					lines.push_back(line);
			}
			std::string joined;
			for (std::size_t index = lines.size() > static_cast<std::size_t>(count) ? lines.size() - static_cast<std::size_t>(count) : 0; index < lines.size(); ++index)
				joined += (joined.empty() ? "" : " | ") + lines[index];
			return joined;
		}

		// One child program: the log file gets the command line, the exit and everything it printed.
		void WriteLog(const NightlyConfig& config, const std::string& relative, const std::string& program, const std::vector<std::string>& arguments,
			const ProcessResult& result, bool append = false)
		{
			if (config.outFolder.empty() || relative.empty())
				return;
			const fs::path file = config.outFolder / fs::path(relative);
			std::error_code ignored;
			fs::create_directories(file.parent_path(), ignored);
			std::ofstream stream(file, std::ios::binary | (append ? std::ios::app : std::ios::trunc));
			stream << "$ " << program;
			for (const std::string& argument : arguments)
				stream << ' ' << argument;
			stream << "\nexit code: " << result.exitCode << (result.timedOut ? " (timed out)" : "") << "\n";
			if (!result.output.empty())
				stream << "--- output ---\n" << result.output << (result.output.back() == '\n' ? "" : "\n");
			if (!result.errors.empty())
				stream << "--- errors ---\n" << result.errors << (result.errors.back() == '\n' ? "" : "\n");
		}

		NightlyProcessRunner Runner(const NightlyProcessRunner& given)
		{
			return given ? given : NightlyProcessRunner(RunNightlyProcess);
		}

		std::string ExeName(const std::string& name)
		{
#ifdef _WIN32
			return name + ".exe";
#else
			return name;
#endif
		}

		// What the whole run shares: the freeze and screenshot lines for the report, and whether the build failed.
		struct RealState
		{
			std::mutex mutex;
			std::vector<std::string> freezes;
			std::vector<std::string> screenshots;
			std::atomic<bool> buildFailed{ false };
			void AddFreeze(const std::string& line)
			{
				std::lock_guard<std::mutex> lock(mutex);
				freezes.push_back(line);
			}
			void AddScreenshot(const std::string& line)
			{
				std::lock_guard<std::mutex> lock(mutex);
				screenshots.push_back(line);
			}
		};
	}

	fs::path NightlyRunningExecutable()
	{
#ifdef _WIN32
		wchar_t path[MAX_PATH] = {};
		const DWORD length = GetModuleFileNameW(nullptr, path, MAX_PATH);
		return (length > 0 ? fs::path(path) : fs::path());
#else
		std::error_code error;
		const fs::path self = fs::read_symlink("/proc/self/exe", error);
		return (error ? fs::path() : self);
#endif
	}

	// ---- Settings text -------------------------------------------------------------------------------------------------
	std::vector<std::string> SplitNightlyList(const std::string& text)
	{
		std::vector<std::string> items;
		std::string word;
		for (const char letter : text + ",")
		{
			if (letter == ',' || letter == ';' || letter == '\n')
			{
				if (!Trim(word).empty())
					items.push_back(Trim(word));
				word.clear();
			}
			else
				word += letter;
		}
		return items;
	}

	std::set<std::string> ParseNightlySteps(const std::string& text)
	{
		static const std::set<std::string> known = { "unit", "ui", "testbench", "static", "scale" };
		std::set<std::string> steps;
		for (const std::string& item : SplitNightlyList(Lower(text)))
			if (known.count(item) != 0)
				steps.insert(item);
		return steps;
	}

	std::string FormatNightlySteps(const std::set<std::string>& steps)
	{
		std::string text;
		for (const char* id : { "unit", "ui", "testbench", "static", "scale" })
			if (steps.count(id) != 0)
				text += (text.empty() ? "" : ",") + std::string(id);
		return text;
	}

	std::vector<std::string> SplitCommandLine(const std::string& line)
	{
		std::vector<std::string> words;
		std::string word;
		bool quoted = false;
		bool started = false;
		for (const char letter : line)
		{
			if (letter == '"')
			{
				quoted = !quoted;
				started = true;
			}
			else if (!quoted && std::isspace(static_cast<unsigned char>(letter)) != 0)
			{
				if (started)
					words.push_back(word);
				word.clear();
				started = false;
			}
			else
			{
				word += letter;
				started = true;
			}
		}
		if (started)
			words.push_back(word);
		return words;
	}

	fs::path BuildFolderOfCommand(const std::vector<std::string>& command, const fs::path& base)
	{
		for (std::size_t index = 0; index + 1 < command.size(); ++index)
			if (command[index] == "--build")
			{
				const fs::path folder = FromUtf8(command[index + 1]);
				return (folder.is_absolute() ? folder : base / folder);
			}
		return {};
	}

	ProcessResult RunNightlyProcess(const std::string& program, const std::vector<std::string>& arguments, const fs::path& folder,
		std::chrono::seconds timeout, const ProcessEnvironment& environment, const std::atomic<bool>& cancel)
	{
		return RunProcess(program, arguments, folder, {}, std::chrono::duration_cast<std::chrono::milliseconds>(timeout), environment, &cancel);
	}

	// ---- Unit tests ----------------------------------------------------------------------------------------------------
	bool ParseGtestJson(const std::string& text, std::vector<NightlyTest>& tests)
	{
		const Json json = Json::parse(text, nullptr, false);
		if (json.is_discarded() || !json.is_object() || !json.contains("testsuites") || !json["testsuites"].is_array())
			return false;
		for (const Json& suite : json["testsuites"])
		{
			if (!suite.is_object() || !suite.contains("testsuite") || !suite["testsuite"].is_array())
				continue;
			const std::string suiteName = suite.value("name", "");
			for (const Json& test : suite["testsuite"])
			{
				if (!test.is_object())
					continue;
				NightlyTest result;
				result.name = suiteName + "." + test.value("name", "");
				const std::string outcome = test.value("result", "COMPLETED");
				const bool failures = test.contains("failures") && test["failures"].is_array() && !test["failures"].empty();
				if (failures)
					result.state = NightlyTestState::Failed;
				else if (outcome == "SKIPPED" || outcome == "SUPPRESSED" || test.value("status", "RUN") == "NOTRUN")
					result.state = NightlyTestState::Skipped;
				else
					result.state = NightlyTestState::Passed;
				result.seconds = test.contains("time") && test["time"].is_string() ? ToSeconds(test["time"].get<std::string>()) : 0.0;
				tests.push_back(std::move(result));
			}
		}
		return true;
	}

	std::string GtestFilter(const std::vector<std::string>& names)
	{
		std::string filter;
		for (const std::string& name : names)
			filter += (filter.empty() ? "" : ":") + name;
		return filter;
	}

	std::optional<fs::path> FindProgramFile(const std::string& name, const std::vector<fs::path>& folders, int depth)
	{
		const std::string wanted = ExeName(name);
		for (const fs::path& folder : folders)
		{
			std::error_code error;
			if (folder.empty() || !fs::is_directory(folder, error))
				continue;
			std::vector<fs::path> found;
			fs::recursive_directory_iterator iterator(folder, fs::directory_options::skip_permission_denied, error);
			const fs::recursive_directory_iterator end;
			for (; !error && iterator != end; iterator.increment(error))
			{
				if (iterator->is_directory(error))
				{
					const std::string directory = iterator->path().filename().string();
					if (iterator.depth() + 1 >= depth || directory == "CMakeFiles" || directory == ".git" || directory == "_deps")
						iterator.disable_recursion_pending();
					continue;
				}
				if (iterator->path().filename().string() == wanted)
					found.push_back(iterator->path());
			}
			if (found.empty())
				continue;
			const auto score = [](const fs::path& path)
			{
				for (const fs::path& part : path)
					if (part.string() == "Release")
						return 0;
				return 1;
			};
			std::sort(found.begin(), found.end(), [&score](const fs::path& a, const fs::path& b)
				{ return score(a) != score(b) ? score(a) < score(b) : a.native().size() < b.native().size(); });
			return found.front();
		}
		return std::nullopt;
	}

	std::vector<NightlyExecutable> FindGtestExecutables(const std::vector<fs::path>& folders, int depth)
	{
		std::vector<NightlyExecutable> found;
		for (const char* name : { "RSCoreTests", "RedSquirrelTests", "RedSquirrelGearRecorderTests", "DreyTests" })
			if (const std::optional<fs::path> path = FindProgramFile(name, folders, depth))
				found.push_back({ name, *path });
		return found;
	}

	NightlySuite MakeGtestSuite(const NightlyConfig& config, const NightlyExecutable& executable, NightlyProcessRunner given)
	{
		const NightlyProcessRunner runner = Runner(given);
		NightlySuite suite;
		suite.name = executable.name;
		suite.tier = "fast";
		suite.part = "unit";
		suite.log = "logs/unit-" + executable.name + ".log";
		const auto noMatch = std::make_shared<std::string>();
		suite.skipAfter = [noMatch]() { return *noMatch; };
		suite.run = [config, executable, runner, noMatch, log = suite.log](const std::vector<std::string>& only, const std::atomic<bool>& cancel)
		{
			const bool rerun = !only.empty();
			std::vector<NightlyTest> tests;
			// A crash or a timeout was one failed test with a made-up name; there is nothing to rerun by name.
			const auto endsWith = [](const std::string& name, const std::string& tail) { return name.size() >= tail.size() && name.compare(name.size() - tail.size(), tail.size(), tail) == 0; };
			const bool onlyMadeUp = rerun && std::all_of(only.begin(), only.end(), [&endsWith](const std::string& name)
				{ return endsWith(name, ".crash") || endsWith(name, ".timeout"); });
			if (onlyMadeUp)
				return tests;
			const std::string stem = "logs/unit-" + executable.name + (rerun ? "-rerun" : "");
			const fs::path jsonFile = config.outFolder / (stem + ".json");
			std::error_code ignored;
			fs::create_directories(jsonFile.parent_path(), ignored);
			fs::remove(jsonFile, ignored);
			std::vector<std::string> arguments = { "--gtest_output=json:" + Slashes(jsonFile) };
			if (rerun)
				arguments.push_back("--gtest_filter=" + GtestFilter(only));   // what failed is inside the setting's filter already
			else if (!config.gtestFilter.empty())
				arguments.push_back("--gtest_filter=" + config.gtestFilter);
			const ProcessResult result = runner(ToUtf8(executable.path), arguments, executable.path.parent_path(),
				std::chrono::seconds(config.unitTimeoutSeconds), {}, cancel);
			WriteLog(config, rerun ? stem + ".log" : log, ToUtf8(executable.path), arguments, result);
			const bool parsed = ParseGtestJson(ReadFile(jsonFile), tests);
			// A filter that matches no test runs nothing: that is a skip, not "0 passed 0 failed".
			if (!rerun)
				*noMatch = parsed && tests.empty() && !config.gtestFilter.empty() ? "no test matches the filter " + config.gtestFilter : std::string();
			if (!parsed && !cancel.load())
			{
				NightlyTest broken;
				broken.name = executable.name + (result.timedOut ? ".timeout" : ".crash");
				broken.state = NightlyTestState::Failed;
				tests.push_back(broken);
			}
			return tests;
		};
		return suite;
	}

	// ---- Static findings -----------------------------------------------------------------------------------------------
	std::string NightlyFindingKey(const NightlyFinding& finding)
	{
		return finding.rule + '\x1f' + finding.file + '\x1f' + finding.message;
	}

	NightlyStaticVerdict JudgeStaticFindings(const std::vector<NightlyFinding>& current, const std::optional<std::vector<std::string>>& previous)
	{
		NightlyStaticVerdict verdict;
		verdict.total = static_cast<int>(current.size());
		if (!previous)
		{
			verdict.baseline = true;
			return verdict;
		}
		std::multiset<std::string> known(previous->begin(), previous->end());
		for (const NightlyFinding& finding : current)
		{
			const auto found = known.find(NightlyFindingKey(finding));
			if (found != known.end())
			{
				known.erase(found);   // each earlier finding explains one current one
				continue;
			}
			verdict.added.push_back(finding);
			verdict.newErrors += finding.severity == "error";
		}
		return verdict;
	}

	std::string StaticVerdictNote(const NightlyStaticVerdict& verdict)
	{
		if (verdict.baseline)
			return "baseline set: " + std::to_string(verdict.total) + " findings";
		return std::to_string(verdict.added.size()) + " new";
	}

	std::vector<std::string> StaticVerdictDetails(const NightlyStaticVerdict& verdict, std::size_t limit)
	{
		std::vector<std::string> lines;
		for (std::size_t index = 0; index < verdict.added.size() && index < limit; ++index)
		{
			const NightlyFinding& finding = verdict.added[index];
			lines.push_back(finding.file + ":" + std::to_string(finding.line) + " " + finding.rule + ": " + finding.message);
		}
		if (verdict.added.size() > limit)
			lines.push_back("... and " + std::to_string(verdict.added.size() - limit) + " more (all of them in logs/static.md)");
		return lines;
	}

	bool WriteStaticKeys(const fs::path& file, const std::vector<NightlyFinding>& findings)
	{
		Json keys = Json::array();
		for (const NightlyFinding& finding : findings)
			keys.push_back(NightlyFindingKey(finding));
		std::error_code ignored;
		fs::create_directories(file.parent_path(), ignored);
		std::ofstream stream(file, std::ios::binary | std::ios::trunc);
		stream << Json({ { "keys", keys } }).dump();
		return static_cast<bool>(stream);
	}

	std::optional<std::vector<std::string>> ReadStaticKeys(const fs::path& file)
	{
		const std::string text = ReadFile(file);
		if (text.empty())
			return std::nullopt;
		const Json json = Json::parse(text, nullptr, false);
		if (!json.is_object() || !json.contains("keys") || !json["keys"].is_array())
			return std::nullopt;
		std::vector<std::string> keys;
		for (const Json& key : json["keys"])
			if (key.is_string())
				keys.push_back(key.get<std::string>());
		return keys;
	}

	fs::path PreviousStaticKeysFile(const fs::path& storeRoot, const std::vector<NightlyReport>& newestFirst)
	{
		std::error_code error;
		for (const NightlyReport& report : newestFirst)
		{
			const fs::path file = storeRoot / report.folder / "logs" / "static-keys.json";
			if (!report.folder.empty() && fs::is_regular_file(file, error))
				return file;
		}
		return {};
	}

	// ---- Click-through tests -------------------------------------------------------------------------------------------
	int NightlyTierRank(const std::string& tier)
	{
		int rank = 0;
		for (const char* known : { "fast", "merge", "full", "nightly" })
		{
			if (tier == known)
				return rank;
			++rank;
		}
		return -1;
	}

	bool ParseUiManifest(const std::string& text, std::vector<UiScript>& scripts, std::string& problem)
	{
		const Json json = Json::parse(text, nullptr, false);
		if (json.is_discarded() || !json.is_object() || !json.contains("scripts") || !json["scripts"].is_array())
		{
			problem = "not a click-script manifest (no \"scripts\" list)";
			return false;
		}
		for (const Json& item : json["scripts"])
		{
			if (!item.is_object())
				continue;
			UiScript script;
			script.name = item.value("name", "");
			script.maker = item.value("maker", "");
			script.tier = item.value("tier", "");
			script.limitSeconds = item.value("limit", 60);
			script.frozen = item.value("frozen", false);
			if (script.name.empty() || NightlyTierRank(script.tier) < 0)
				continue;
			scripts.push_back(std::move(script));
		}
		return true;
	}

	std::vector<UiScript> SelectUiScripts(const std::vector<UiScript>& all, const std::string& tier)
	{
		static const char* const makerOrder[] = { "focus", "replay", "git", "guidelines", "llama", "world" };
		const auto makerRank = [](const std::string& maker)
		{
			int rank = 0;
			for (const char* known : makerOrder)
			{
				if (maker == known)
					return rank;
				++rank;
			}
			return rank;
		};
		const int top = NightlyTierRank(tier) < 0 ? NightlyTierRank("nightly") : NightlyTierRank(tier);
		std::vector<UiScript> chosen;
		for (const UiScript& script : all)
			if (NightlyTierRank(script.tier) <= top)
				chosen.push_back(script);
		std::sort(chosen.begin(), chosen.end(), [&makerRank](const UiScript& a, const UiScript& b)
			{ return makerRank(a.maker) != makerRank(b.maker) ? makerRank(a.maker) < makerRank(b.maker) : a.name < b.name; });
		return chosen;
	}

	bool ParseUiReport(const std::string& text, UiReport& report)
	{
		const Json json = Json::parse(text, nullptr, false);
		if (json.is_discarded() || !json.is_object() || !json.contains("passed") || !json.contains("failed"))
			return false;
		report.passed = json.value("passed", 0);
		report.failed = json.value("failed", 0);
		if (json.contains("steps") && json["steps"].is_array())
			for (const Json& step : json["steps"])
				if (step.is_object() && !step.value("passed", true))
					report.failedSteps.push_back({ step.value("line", 0), step.value("step", ""), step.value("detail", "") });
		if (json.contains("freezes") && json["freezes"].is_array())
			for (const Json& freeze : json["freezes"])
				if (freeze.is_object())
					report.freezes.push_back({ freeze.value("at", 0.0), freeze.value("milliseconds", 0.0), freeze.value("place", ""), freeze.value("line", 0) });
		if (json.contains("screenshots_changed") && json["screenshots_changed"].is_array())
			for (const Json& shot : json["screenshots_changed"])
				if (shot.is_object())
					report.shots.push_back({ shot.value("name", ""), shot.value("status", ""), shot.value("percent", 0.0) });
		if (json.contains("imgui_errors") && json["imgui_errors"].is_array())
			report.imguiErrors = static_cast<int>(json["imgui_errors"].size());
		return true;
	}

	fs::path FindGitBash(const NightlyConfig& config)
	{
		std::error_code error;
		if (!config.gitBash.empty())
			return (fs::exists(config.gitBash, error) ? config.gitBash : fs::path());
#ifdef _WIN32
		for (const char* candidate : { "C:/Program Files/Git/bin/bash.exe", "C:/Program Files (x86)/Git/bin/bash.exe", "D:/Program Files/Git/bin/bash.exe" })
			if (fs::exists(candidate, error))
				return candidate;
#else
		for (const char* candidate : { "/usr/bin/bash", "/bin/bash" })
			if (fs::exists(candidate, error))
				return candidate;
#endif
		return {};
	}

	MakerResult PrepareMaker(const NightlyConfig& config, const std::string& maker, const std::string& script, const NightlyProcessRunner& given,
		const std::atomic<bool>& cancel)
	{
		MakerResult result;
		std::error_code error;
		const auto need = [&](const std::string& reason)
		{
			result.available = false;
			result.reason = reason;
			return result;
		};
		const auto needLlama = [&]() -> bool { return !config.llamaFolder.empty() && fs::is_directory(config.llamaFolder, error); };
		if (maker == "llama")
		{
			if (!needLlama())
				return need("set the llama.cpp folder in the Nightly settings");
			result.available = true;
			result.repository = config.llamaFolder;
			return result;
		}
		const fs::path ui = config.repoRoot / "tests" / "ui";
		fs::path fixture;
		std::vector<std::string> extra;
		std::string repoName;
		if (maker == "focus")
		{
			fixture = ui / "fixtures" / "focus_repo.sh";
			repoName = "focus-demo";
		}
		else if (maker == "replay" || maker == "git")
		{
			fixture = ui / "fixtures" / "replay_repo.sh";
			repoName = "replay-demo";
		}
		else if (maker == "guidelines")
			fixture = ui / "guidelines_repo.sh";
		else if (maker == "world")
		{
			if (!needLlama())
				return need("set the llama.cpp folder in the Nightly settings");
			fixture = ui / "fixtures" / "world_repo.sh";
			repoName = "world-demo";
			extra.push_back(Slashes(config.llamaFolder));
		}
		else
			return need("unknown maker");
		if (!fs::exists(fixture, error))
			return need("fixture script " + fixture.filename().string() + " not found");
		const fs::path bash = FindGitBash(config);
		if (bash.empty())
			return need("git bash not found (set its path in the Nightly settings)");
		// A fresh fixture for every script: a script may change it.
		const fs::path folder = config.workFolder / "fixtures" / script;
		fs::remove_all(folder, error);
		fs::create_directories(folder.parent_path(), error);
		std::vector<std::string> arguments = { Slashes(fixture), Slashes(folder) };
		arguments.insert(arguments.end(), extra.begin(), extra.end());
		const NightlyProcessRunner runner = Runner(given);
		const ProcessResult made = runner(ToUtf8(bash), arguments, config.repoRoot, std::chrono::minutes(15), {}, cancel);
		WriteLog(config, "logs/maker-" + script + ".log", ToUtf8(bash), arguments, made);
		if (!made.Succeeded())
			return need("the fixture script failed: " + (made.timedOut ? std::string("timed out") : LastLines(made.errors.empty() ? made.output : made.errors, 2)));
		result.repository = repoName.empty() ? folder : folder / repoName;
		if (!fs::is_directory(result.repository, error))
			return need("the fixture script made no " + (repoName.empty() ? std::string("folder") : repoName));
		result.available = true;
		return result;
	}

	// ---- TestBench -----------------------------------------------------------------------------------------------------
	std::vector<TestBenchLine> ParseTestBenchOutput(const std::string& output)
	{
		std::vector<TestBenchLine> lines;
		std::istringstream stream(output);
		std::string line;
		const std::string separator = "\xC2\xB7";   // the middle dot rstest prints, UTF-8
		while (std::getline(stream, line))
		{
			if (!line.empty() && line.back() == '\r')
				line.pop_back();
			const std::size_t colon = line.find(": ");
			const std::size_t dot = line.find(separator);
			if (line.empty() || line[0] == ' ' || colon == std::string::npos || dot == std::string::npos || dot < colon)
				continue;
			TestBenchLine entry;
			entry.suite = line.substr(0, colon);
			entry.status = Trim(line.substr(colon + 2, dot - colon - 2));
			std::string rest = line.substr(dot + separator.size());
			const std::size_t second = rest.find(separator);
			if (second != std::string::npos)
			{
				entry.reason = Trim(rest.substr(second + separator.size()));
				rest = rest.substr(0, second);
			}
			const auto count = [&rest](const char* word)
			{
				const std::size_t at = rest.find(word);
				if (at == std::string::npos)
					return 0;
				std::size_t begin = at;
				while (begin > 0 && std::isdigit(static_cast<unsigned char>(rest[begin - 1])) != 0)
					--begin;
				return begin == at ? 0 : std::atoi(rest.substr(begin, at - begin).c_str());
			};
			entry.passed = count(" passed");
			entry.failed = count(" failed");
			entry.skipped = count(" skipped");
			lines.push_back(std::move(entry));
		}
		return lines;
	}

	std::string NightlyTestBenchSkipReason(const NightlyConfig& config)
	{
#ifndef REDSQUIRREL_WITH_TESTBENCH
		(void)config;
		return kTestBenchNotInBuild;   // the zip has no TestBench: the step is never run, whatever the settings say
#else
		std::error_code error;
		if (config.testBenchConfig.empty())
			return "TestBench not set up: no bench config path in the Nightly settings";
		if (!fs::is_regular_file(config.testBenchConfig, error))
			return "TestBench not set up: bench config " + ToUtf8(config.testBenchConfig) + " not found";
		if (!FindProgramFile("rstest", { config.buildFolder, config.appExe.parent_path() }, 4))
			return "TestBench not set up: rstest not found next to the build";
		return {};
#endif
	}

	std::string NightlyScaleSkipReason(const NightlyConfig& config)
	{
		std::error_code error;
		if (!fs::is_regular_file(config.repoRoot / "tests" / "scale" / "gen_scale_repo.py", error))
			return "tests/scale/gen_scale_repo.py not found";
		if (!FindProgramFile("RSScaleTests", { config.buildFolder, config.appExe.parent_path() }, 4))
			return "RSScaleTests not found next to the build";
		return {};
	}

	namespace
	{
		// ---- The build ---------------------------------------------------------------------------------------------
		NightlyStepRun BuildStep(const NightlyConfig& config, const NightlyProcessRunner& runner, const std::shared_ptr<RealState>& state)
		{
			return [config, runner, state](const std::atomic<bool>& cancel)
			{
				NightlyStepOutcome outcome;
				outcome.log = "logs/build.log";
				const std::vector<std::string> command = SplitCommandLine(config.buildCommand);
				if (command.empty())
				{
					state->buildFailed = true;
					outcome.ok = false;
					outcome.note = "no build command set in the Nightly settings";
					return outcome;
				}
				const std::vector<std::string> arguments(command.begin() + 1, command.end());
				const ProcessResult result = runner(command.front(), arguments, config.repoRoot, std::chrono::seconds(config.buildTimeoutSeconds), {}, cancel);
				WriteLog(config, outcome.log, command.front(), arguments, result);
				outcome.ok = result.Succeeded();
				if (!outcome.ok)
					state->buildFailed = true;
				outcome.note = outcome.ok ? "built" : result.timedOut ? "timed out" : cancel.load() ? "stopped" : "failed, exit " + std::to_string(result.exitCode);
				return outcome;
			};
		}

		// ---- The click scripts -------------------------------------------------------------------------------------
		struct UiRun
		{
			std::mutex mutex;
			std::string skip;
			std::vector<NightlyTest> failed;
		};

		fs::path ResolveApp(const NightlyConfig& config)
		{
			if (!config.useInstalledBuild)
				if (const std::optional<fs::path> built = FindProgramFile("RedSquirrelApp", { config.buildFolder }, 5))
					return *built;
			return config.appExe;
		}

		// One run of a click script in the app. suffix "" is the first run; "-rerun" is the rerun, which does not change what the suite
		// remembers about the first run (info) and keeps its own shots and app data folders.
		std::vector<NightlyTest> RunUiScriptOnce(const NightlyConfig& config, const UiScript& script, const NightlyProcessRunner& runner,
			const std::shared_ptr<RealState>& state, const std::shared_ptr<UiRun>& info, const std::string& name, const std::string& log,
			const std::string& suffix, const std::atomic<bool>& cancel)
		{
			const bool rerun = !suffix.empty();
			std::vector<NightlyTest> tests;
			const auto skip = [&info, rerun](const std::string& reason)
			{
				if (rerun)
					return;
				std::lock_guard<std::mutex> lock(info->mutex);
				info->skip = reason;
			};
			const auto fail = [&tests, &info, rerun](const std::string& what)
			{
				NightlyTest test;
				test.name = what;
				test.state = NightlyTestState::Failed;
				tests.push_back(test);
				if (rerun)
					return;
				std::lock_guard<std::mutex> lock(info->mutex);
				info->failed.push_back(test);
			};
			if (cancel.load())
				return tests;
			const MakerResult maker = PrepareMaker(config, script.maker, script.name, runner, cancel);
			if (!maker.available)
			{
				skip("maker " + script.maker + " not available: " + maker.reason);
				return tests;
			}
			const fs::path app = ResolveApp(config);
			std::error_code error;
			if (app.empty() || !fs::exists(app, error))
			{
				skip("the app executable was not found");
				return tests;
			}
			const fs::path rsui = config.repoRoot / "tests" / "ui" / (script.name + ".rsui");
			if (!fs::exists(rsui, error))
			{
				fail("script file tests/ui/" + script.name + ".rsui not found");
				return tests;
			}
			const fs::path shots = config.outFolder / "ui" / (script.name + suffix);
			fs::create_directories(shots, error);
			const fs::path appData = config.workFolder / "appdata" / (script.name + suffix);
			fs::remove_all(appData, error);
			fs::create_directories(appData, error);
#ifdef _WIN32
			const ProcessEnvironment environment = { { "LOCALAPPDATA", ToUtf8(appData) } };
#else
			const ProcessEnvironment environment = { { "XDG_DATA_HOME", ToUtf8(appData) } };
#endif
			const std::vector<std::string> arguments = { "--script", ToUtf8(rsui), "--shots", ToUtf8(shots), "--repo", ToUtf8(maker.repository) };
			const ProcessResult result = runner(ToUtf8(app), arguments, config.repoRoot, std::chrono::seconds(script.limitSeconds), environment, cancel);
			WriteLog(config, log, ToUtf8(app), arguments, result);
			if (cancel.load())
				return tests;
			UiReport report;
			const bool read = ParseUiReport(ReadFile(shots / "report.json"), report);
			if (result.timedOut)
				fail("timed out after " + std::to_string(script.limitSeconds) + " s");
			if (!read)
			{
				if (!result.timedOut)
					fail("no report (exit code " + std::to_string(result.exitCode) + ")");
				return tests;
			}
			for (const UiFailedStep& step : report.failedSteps)
				fail("line " + std::to_string(step.line) + ": " + step.step + (step.detail.empty() ? "" : " (" + step.detail + ")"));
			for (int index = 0; index < report.passed; ++index)
			{
				NightlyTest test;
				test.name = "step " + std::to_string(index + 1);
				tests.push_back(test);
			}
			for (const UiFreeze& freeze : report.freezes)
			{
				if (rerun)
					break;   // the first run's freezes are listed; a rerun only decides pass or fail
				char milliseconds[32];
				std::snprintf(milliseconds, sizeof(milliseconds), "%.0f", freeze.milliseconds);
				state->AddFreeze(name + ": " + milliseconds + " ms in " + freeze.place + " at line " + std::to_string(freeze.line));
			}
			if (!report.freezes.empty())
				fail("freezes: " + std::to_string(report.freezes.size()));
			if (report.imguiErrors > 0)
				fail("ImGui errors: " + std::to_string(report.imguiErrors));
			for (const UiShot& shot : report.shots)
			{
				if (rerun)
					break;
				char percent[32];
				std::snprintf(percent, sizeof(percent), "%.2f", shot.percent);
				state->AddScreenshot(name + " / " + shot.name + ": " + shot.status + (shot.status == "changed" ? std::string(", ") + percent + "% different" : std::string())
					+ " (ui/" + script.name + "/" + shot.name + ".png)");
			}
			return tests;
		}

		NightlySuite UiScriptSuite(const NightlyConfig& config, const UiScript& script, const NightlyProcessRunner& runner, const std::shared_ptr<RealState>& state)
		{
			NightlySuite suite;
			suite.name = "ui/" + script.name;
			suite.tier = script.tier;
			suite.part = "ui";
			suite.log = "logs/ui-" + script.name + ".log";
			const auto info = std::make_shared<UiRun>();
			suite.skipBefore = [state]() -> std::string { return state->buildFailed.load() ? "build failed" : std::string(); };
			suite.skipAfter = [info]() { std::lock_guard<std::mutex> lock(info->mutex); return info->skip; };
			suite.rerunLog = "logs/ui-" + script.name + "-rerun.log";
			suite.run = [config, script, runner, state, info, log = suite.log, rerunLog = suite.rerunLog, name = suite.name](const std::vector<std::string>& only, const std::atomic<bool>& cancel)
			{
				const bool rerun = !only.empty();
				std::vector<NightlyTest> tests;
				if (rerun)
				{
					// A click script is rerun whole, once, with fresh app data and its own shots folder; the failures of the first run are
					// the names. A clean rerun passes them all (flaky); any failure in it leaves them failed (the rerun's own are returned).
					std::vector<std::string> firstFailures;
					{
						std::lock_guard<std::mutex> lock(info->mutex);
						for (const NightlyTest& test : info->failed)
							if (std::find(only.begin(), only.end(), test.name) != only.end())
								firstFailures.push_back(test.name);
					}
					if (cancel.load() || firstFailures.empty())
						return tests;
					const std::vector<NightlyTest> second = RunUiScriptOnce(config, script, runner, state, info, name, rerunLog, "-rerun", cancel);
					const bool clean = !second.empty() && std::none_of(second.begin(), second.end(), [](const NightlyTest& test) { return test.state != NightlyTestState::Passed; });
					if (!clean)
						return second;
					for (const std::string& failure : firstFailures)
					{
						NightlyTest test;
						test.name = failure;
						tests.push_back(test);
					}
					return tests;
				}
				return RunUiScriptOnce(config, script, runner, state, info, name, log, "", cancel);
			};
			return suite;
		}

		NightlySuite SkippedSuite(const std::string& name, const std::string& part, const std::string& reason)
		{
			NightlySuite suite;
			suite.name = name;
			suite.tier = "-";
			suite.part = part;
			suite.skipBefore = [reason] { return reason; };
			suite.run = [](const std::vector<std::string>&, const std::atomic<bool>&) { return std::vector<NightlyTest>(); };
			return suite;
		}

		// ---- TestBench ---------------------------------------------------------------------------------------------
		NightlySuite TestBenchSuite(const NightlyConfig& config, const std::string& suiteName, bool session, const NightlyProcessRunner& runner,
			const std::shared_ptr<RealState>& state)
		{
			NightlySuite suite;
			suite.name = "testbench/" + (session ? std::string("session Nightly") : suiteName);
			suite.tier = "nightly";
			suite.part = "testbench";
			std::string stem = suite.name;
			std::replace(stem.begin(), stem.end(), '/', '-');
			std::replace(stem.begin(), stem.end(), ' ', '_');
			suite.log = "logs/" + stem + ".log";
			const auto info = std::make_shared<UiRun>();
			suite.skipBefore = [state]() -> std::string { return state->buildFailed.load() ? "build failed" : std::string(); };
			suite.skipAfter = [info]() { std::lock_guard<std::mutex> lock(info->mutex); return info->skip; };
			suite.run = [config, suiteName, session, runner, info, log = suite.log, stem](const std::vector<std::string>& only, const std::atomic<bool>& cancel)
			{
				std::vector<NightlyTest> tests;
				if (!only.empty())
				{
					std::lock_guard<std::mutex> lock(info->mutex);   // TestBench retries inside a test itself; a failed test stays failed
					for (const NightlyTest& test : info->failed)
						if (std::find(only.begin(), only.end(), test.name) != only.end())
							tests.push_back(test);
					return tests;
				}
				if (cancel.load())
					return tests;
				const std::optional<fs::path> rstest = FindProgramFile("rstest", { config.buildFolder, config.appExe.parent_path() }, 4);
				if (!rstest)
				{
					std::lock_guard<std::mutex> lock(info->mutex);
					info->skip = "TestBench not set up: rstest not found next to the build";
					return tests;
				}
				std::error_code made;
				fs::create_directories(config.outFolder / "logs", made);   // rstest writes the summary there
				std::vector<std::string> arguments = { "run" };
				if (session)
				{
					arguments.push_back("--session");
					arguments.push_back("Nightly");
				}
				else
					arguments.push_back(suiteName);
				arguments.insert(arguments.end(), { "--repo", ToUtf8(config.repoRoot), "--data", ToUtf8(config.testBenchConfig.parent_path()),
					"--summary", ToUtf8(config.outFolder / ("logs/" + stem + ".summary.md")), "--trigger", "nightly" });
				const ProcessResult result = runner(ToUtf8(*rstest), arguments, config.repoRoot, std::chrono::seconds(config.testBenchTimeoutSeconds), {}, cancel);
				WriteLog(config, log, ToUtf8(*rstest), arguments, result);
				if (cancel.load())
					return tests;
				const std::vector<TestBenchLine> lines = ParseTestBenchOutput(result.output);
				const auto fail = [&](const std::string& what)
				{
					NightlyTest test;
					test.name = what;
					test.state = NightlyTestState::Failed;
					tests.push_back(test);
					std::lock_guard<std::mutex> lock(info->mutex);
					info->failed.push_back(test);
				};
				if (lines.empty())
				{
					fail(result.timedOut ? std::string("timed out") : "no result from rstest (exit code " + std::to_string(result.exitCode) + ")");
					return tests;
				}
				for (const TestBenchLine& line : lines)
				{
					if (line.status == "refused")
					{
						std::lock_guard<std::mutex> lock(info->mutex);
						const bool approval = line.reason.find("approve") != std::string::npos;
						info->skip = (approval ? "waiting for approval: " : "refused: ") + line.reason;
						return tests;
					}
					if (line.status == "aborted")
						fail(line.suite + " aborted" + (line.reason.empty() ? "" : ": " + line.reason));
					for (int index = 0; index < line.failed; ++index)
						fail(line.suite + " failed test " + std::to_string(index + 1));
					for (int index = 0; index < line.passed; ++index)
					{
						NightlyTest test;
						test.name = line.suite + " test " + std::to_string(index + 1);
						tests.push_back(test);
					}
					for (int index = 0; index < line.skipped; ++index)
					{
						NightlyTest test;
						test.name = line.suite + " skipped " + std::to_string(index + 1);
						test.state = NightlyTestState::Skipped;
						tests.push_back(test);
					}
				}
				return tests;
			};
			return suite;
		}

		// ---- The scale run -----------------------------------------------------------------------------------------
		NightlyStepRun ScaleStep(const NightlyConfig& config, const NightlyProcessRunner& runner)
		{
			return [config, runner](const std::atomic<bool>& cancel)
			{
				NightlyStepOutcome outcome;
				outcome.log = "logs/scale.log";
				if (const std::string reason = NightlyScaleSkipReason(config); !reason.empty())
				{
					outcome.skipped = true;
					outcome.note = reason;
					return outcome;
				}
				const std::optional<fs::path> exe = FindProgramFile("RSScaleTests", { config.buildFolder, config.appExe.parent_path() }, 4);
				const fs::path repository = config.workFolder / "scale_repo";
				std::error_code error;
				fs::remove_all(repository, error);
				const fs::path generator = config.repoRoot / "tests" / "scale" / "gen_scale_repo.py";
				const std::vector<std::string> generate = { Slashes(generator), Slashes(repository), "--files", "5000", "--modules", "40", "--seed", "1" };
#ifdef _WIN32
				const char* const pythons[] = { "python", "py" };
#else
				const char* const pythons[] = { "python3", "python" };
#endif
				ProcessResult made;
				for (const char* python : pythons)
				{
					made = runner(python, generate, config.repoRoot, std::chrono::seconds(1800), {}, cancel);
					WriteLog(config, outcome.log, python, generate, made);
					if (made.Succeeded() || cancel.load() || made.exitCode != -1)
						break;
				}
				if (!made.Succeeded())
				{
					outcome.ok = false;
					outcome.note = cancel.load() ? "stopped" : made.exitCode == -1 ? "Python was not found, so the scale repository was not made" : "the scale repository could not be made";
					return outcome;
				}
				const ProcessEnvironment environment = { { "REDSQUIRREL_SCALE_REPO", ToUtf8(repository) },
					{ "REDSQUIRREL_SCALE_RESULTS", ToUtf8(config.outFolder / "scale") } };
				const std::vector<std::string> none;
				const ProcessResult ran = runner(ToUtf8(*exe), none, config.repoRoot, std::chrono::seconds(config.scaleTimeoutSeconds), environment, cancel);
				WriteLog(config, outcome.log, ToUtf8(*exe), none, ran, true);
				fs::remove_all(repository, error);
				outcome.ok = ran.Succeeded();
				outcome.note = outcome.ok ? "within tests/scale/baseline.json" : ran.timedOut ? "timed out" : cancel.load() ? "stopped" : "slower than tests/scale/baseline.json or failed, see the log";
				return outcome;
			};
		}
	}

	NightlyPlan BuildRealNightlyPlan(const NightlyConfig& config, const NightlyRealParts& parts)
	{
		const NightlyProcessRunner runner = Runner(parts.runner);
		const auto state = std::make_shared<RealState>();
		NightlyPlan plan;
		if (!config.useInstalledBuild)
			plan.build = BuildStep(config, runner, state);

		const auto skipIfBuildFailed = [state](NightlySuite& suite)
		{
			if (!suite.skipBefore)
				suite.skipBefore = [state]() -> std::string { return state->buildFailed.load() ? "build failed" : std::string(); };
		};

		// Unit tests. Installed build: the executables that exist now. After a build they are found when the suite runs.
		if (config.StepOn("unit"))
		{
			std::vector<fs::path> folders = { config.buildFolder };
			fs::path ancestor = config.buildFolder;
			for (int up = 0; up < 3 && ancestor.has_parent_path() && ancestor != ancestor.parent_path(); ++up)
			{
				ancestor = ancestor.parent_path();
				folders.push_back(ancestor);
			}
			if (config.useInstalledBuild)
			{
				const std::vector<NightlyExecutable> found = FindGtestExecutables(folders, 3);
				for (const NightlyExecutable& executable : found)
					plan.suites.push_back(MakeGtestSuite(config, executable, runner));
				if (found.empty())
					plan.suites.push_back(SkippedSuite("unit tests", "unit", "no unit test executables found next to the build"));
			}
			else
				for (const char* name : { "RSCoreTests", "RedSquirrelTests", "RedSquirrelGearRecorderTests", "DreyTests" })
				{
					// Found when its turn comes, because the build has just made it.
					NightlySuite lazy;
					lazy.name = name;
					lazy.tier = "fast";
					lazy.part = "unit";
					lazy.log = std::string("logs/unit-") + name + ".log";
					const auto missing = std::make_shared<std::string>();
					lazy.skipBefore = [state]() -> std::string { return state->buildFailed.load() ? "build failed" : std::string(); };
					lazy.skipAfter = [missing] { return *missing; };
					lazy.run = [config, folders, runner, missing, name = std::string(name)](const std::vector<std::string>& only, const std::atomic<bool>& cancel)
					{
						const std::optional<fs::path> path = FindProgramFile(name, folders, 3);
						if (!path)
						{
							*missing = name + " was not built";
							return std::vector<NightlyTest>();
						}
						NightlySuite real = MakeGtestSuite(config, { name, *path }, runner);
						return real.run(only, cancel);
					};
					plan.suites.push_back(std::move(lazy));
				}
		}

		// Click-through tests by tier.
		if (config.StepOn("ui"))
		{
			std::vector<UiScript> manifest;
			std::string problem;
			std::error_code error;
			const fs::path manifestFile = config.repoRoot / "tests" / "ui" / "suite.json";
			if (!fs::is_regular_file(manifestFile, error))
				plan.suites.push_back(SkippedSuite("click-through tests", "ui", "tests/ui/suite.json not found in the repository"));
			else if (!ParseUiManifest(ReadFile(manifestFile), manifest, problem))
				plan.suites.push_back(SkippedSuite("click-through tests", "ui", "tests/ui/suite.json: " + problem));
			else
				for (const UiScript& script : SelectUiScripts(manifest, config.tier))
					plan.suites.push_back(UiScriptSuite(config, script, runner, state));
		}

		// TestBench suites.
		if (config.StepOn("testbench"))
		{
			const std::string reason = NightlyTestBenchSkipReason(config);
			// After a build rstest may be new, so only a missing bench config skips at once.
			if (!reason.empty() && (config.useInstalledBuild || reason.find("rstest") == std::string::npos))
				plan.suites.push_back(SkippedSuite("testbench", "testbench", reason));
			else if (config.testBenchSuites.empty())
				plan.suites.push_back(TestBenchSuite(config, "", true, runner, state));
			else
				for (const std::string& name : config.testBenchSuites)
					plan.suites.push_back(TestBenchSuite(config, name, false, runner, state));
		}
		for (NightlySuite& suite : plan.suites)
			skipIfBuildFailed(suite);

		if (config.StepOn("static"))
			plan.staticAnalysis = parts.staticAnalysis;
		if (config.StepOn("scale"))
			plan.scale = ScaleStep(config, runner);

		plan.freezes = [state]() { std::lock_guard<std::mutex> lock(state->mutex); return state->freezes; };
		plan.screenshots = [state]() { std::lock_guard<std::mutex> lock(state->mutex); return state->screenshots; };
		return plan;
	}
}

#include "RedSquirrelAgentBuildTools.h"

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <set>
#include <sstream>
#include <system_error>
#include <thread>

#include "RedSquirrelPaths.h"

namespace redsquirrel
{
	namespace fs = std::filesystem;

	namespace
	{
		ToolResult Fail(const std::string& text)
		{
			return { text, true };
		}

		std::string Seconds(std::chrono::steady_clock::time_point since)
		{
			const double seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - since).count();
			std::ostringstream text;
			text.setf(std::ios::fixed);
			text.precision(1);
			text << seconds << " s";
			return text.str();
		}

		std::string Trimmed(const std::string& text)
		{
			std::size_t first = 0;
			std::size_t last = text.size();
			while (first < last && std::isspace(static_cast<unsigned char>(text[first])) != 0)
				++first;
			while (last > first && std::isspace(static_cast<unsigned char>(text[last - 1])) != 0)
				--last;
			return text.substr(first, last - first);
		}

		std::vector<std::string> Lines(const std::string& text)
		{
			std::vector<std::string> lines;
			std::istringstream stream(text);
			for (std::string line; std::getline(stream, line);)
			{
				line = Trimmed(line);
				if (!line.empty())
					lines.push_back(line);
			}
			return lines;
		}

		bool Has(const std::string& text, const char* part)
		{
			return (text.find(part) != std::string::npos);
		}

		bool StartsWith(const std::string& text, const std::string& prefix)
		{
			return (text.compare(0, prefix.size(), prefix) == 0);
		}

		// Polls the job's cancel check while a child runs and turns it into the flag the process runner watches.
		class CancelBridge
		{
		public:
			explicit CancelBridge(const AgentBuildSettings& settings)
			{
				const std::shared_ptr<std::function<bool()>> check = settings.cancelled;
				if (!check || !*check)
					return;
				watcher = std::thread([this, check]()
					{
						while (!finished.load())
						{
							bool asked = false;
							try
							{
								asked = (*check)();
							}
							catch (...)
							{
								asked = true;   // a check that throws on this thread would end the process: treat it as "stop"
							}
							if (asked)
							{
								stop.store(true);
								return;
							}
							std::this_thread::sleep_for(std::chrono::milliseconds(50));
						}
					});
			}
			~CancelBridge()
			{
				finished.store(true);
				if (watcher.joinable())
					watcher.join();
			}
			CancelBridge(const CancelBridge&) = delete;
			CancelBridge& operator=(const CancelBridge&) = delete;
			const std::atomic<bool>& Flag() const { return stop; }
			bool Stopped() const { return stop.load(); }

		private:
			std::atomic<bool> stop{ false };
			std::atomic<bool> finished{ false };
			std::thread watcher;
		};

		NightlyProcessRunner RunnerOf(const AgentBuildSettings& settings)
		{
			return (settings.runner ? settings.runner : NightlyProcessRunner(RunNightlyProcess));
		}

		std::string Joined(const ProcessResult& result)
		{
			return (result.output + (result.output.empty() || result.errors.empty() ? "" : "\n") + result.errors);
		}

		bool SafeFilter(const std::string& filter)
		{
			if (filter.empty() || filter[0] == '-')
				return false;
			return std::all_of(filter.begin(), filter.end(), [](char letter) { return (static_cast<unsigned char>(letter) >= 0x20 && letter != '"'); });
		}
	}

	AgentBuildSettings AgentMakeBuildSettings(const std::string& repositoryName, const std::string& buildCommand, int buildTimeoutSeconds, int testTimeoutSeconds)
	{
		AgentBuildSettings settings;
		settings.repositoryName = repositoryName;
		settings.buildCommand = buildCommand;
		if (buildTimeoutSeconds > 0)
			settings.buildTimeoutSeconds = buildTimeoutSeconds;
		if (testTimeoutSeconds > 0)
			settings.testTimeoutSeconds = testTimeoutSeconds;
		settings.cancelled = std::make_shared<std::function<bool()>>();
		return settings;
	}

	std::string AgentBuildRefusal(const AgentBuildSettings& settings, const AgentSandbox& sandbox)
	{
		if (SplitCommandLine(settings.buildCommand).empty())
			return ("No build command for " + (settings.repositoryName.empty() ? std::string("this repository") : settings.repositoryName) + ": set it in Settings > Nightly");
		std::error_code error;
		if (sandbox.root.empty() || !fs::is_directory(sandbox.root, error))
			return "The job's worktree is missing, so nothing can be built.";
		if (!sandbox.personRepo.empty())
		{
			const fs::path root = fs::weakly_canonical(sandbox.root, error);
			const fs::path person = fs::weakly_canonical(sandbox.personRepo, error);
			if (root == person)
				return "The build never runs in your repository folder; it needs the job's own worktree.";
		}
		return {};
	}

	fs::path AgentBuildFolder(const AgentBuildSettings& settings, const AgentSandbox& sandbox)
	{
		if (!settings.buildFolder.empty())
			return settings.buildFolder;
		fs::path root = sandbox.root;
		if (!root.empty() && !root.has_filename())
			root = root.parent_path();
		return (root.parent_path() / (root.filename().string() + "-build"));
	}

	std::vector<AgentBuildStep> AgentPlanBuild(const AgentBuildSettings& settings, const AgentSandbox& sandbox, const std::string& target)
	{
		std::vector<AgentBuildStep> steps;
		const std::vector<std::string> words = SplitCommandLine(settings.buildCommand);
		if (words.empty())
			return steps;
		const fs::path folder = AgentBuildFolder(settings, sandbox);
		const auto flag = std::find(words.begin(), words.end(), "--build");
		if (flag == words.end() || flag + 1 == words.end())
		{
			AgentBuildStep step;
			step.label = "build";
			step.program = words.front();
			step.arguments.assign(words.begin() + 1, words.end());
			if (!target.empty())
				step.arguments.push_back(target);
			step.folder = sandbox.root;
			steps.push_back(step);
			return steps;
		}
		std::error_code error;
		if (!fs::exists(folder / "CMakeCache.txt", error))
		{
			AgentBuildStep configure;
			configure.label = "configure";
			configure.program = words.front();
			configure.arguments = { "-S", ToUtf8(sandbox.root), "-B", ToUtf8(folder), "-DFETCHCONTENT_FULLY_DISCONNECTED=ON" };
			configure.folder = sandbox.root;
			steps.push_back(configure);
		}
		AgentBuildStep build;
		build.label = "build";
		build.program = words.front();
		for (std::size_t index = 1; index < words.size(); ++index)
		{
			build.arguments.push_back(words[index]);
			if (words[index] == "--build" && index + 1 < words.size())
			{
				build.arguments.push_back(ToUtf8(folder));
				++index;
			}
		}
		if (!target.empty())
		{
			build.arguments.push_back("--target");
			build.arguments.push_back(target);
		}
		build.folder = sandbox.root;
		steps.push_back(build);
		return steps;
	}

	std::vector<std::string> AgentBuildErrorLines(const std::string& output, std::size_t maxLines)
	{
		const std::vector<std::string> lines = Lines(output);
		std::vector<std::string> msvc;
		std::vector<std::string> other;
		std::set<std::string> seen;
		for (const std::string& line : lines)
		{
			const bool isMsvc = (Has(line, "error C") || Has(line, "error LNK") || Has(line, "fatal error C"));
			const bool isOther = (Has(line, "error:") || Has(line, "fatal error") || Has(line, "CMake Error") || Has(line, "undefined reference") || StartsWith(line, "ninja: error"));
			if ((!isMsvc && !isOther) || !seen.insert(line).second)
				continue;
			(isMsvc ? msvc : other).push_back(line);
		}
		std::vector<std::string> found = msvc;
		found.insert(found.end(), other.begin(), other.end());
		if (found.empty())
			found.assign(lines.size() > maxLines ? lines.end() - static_cast<std::ptrdiff_t>(maxLines) : lines.begin(), lines.end());
		if (found.size() > maxLines)
			found.resize(maxLines);
		return found;
	}

	AgentGtestSummary AgentParseGtestText(const std::string& output)
	{
		AgentGtestSummary summary;
		std::set<std::string> passed;
		std::set<std::string> failed;
		std::set<std::string> skipped;
		const std::vector<std::string> lines = Lines(output);
		const auto nameAfter = [](const std::string& line)
		{
			std::string name = Trimmed(line.substr(line.find(']') + 1));
			const std::size_t space = name.find(' ');
			if (space != std::string::npos)
				name = name.substr(0, space);
			return name;
		};
		const auto isTestName = [](const std::string& name) { return (name.find('.') != std::string::npos && std::isdigit(static_cast<unsigned char>(name[0])) == 0); };
		for (std::size_t index = 0; index < lines.size(); ++index)
		{
			const std::string& line = lines[index];
			if (StartsWith(line, "[==========] Running "))
			{
				summary.sawRun = true;
				const std::string count = line.substr(21);
				summary.announced = std::atoi(count.c_str());
			}
			else if (StartsWith(line, "[       OK ]"))
			{
				const std::string name = nameAfter(line);
				if (isTestName(name))
					passed.insert(name);
			}
			else if (StartsWith(line, "[  FAILED  ]"))
			{
				const std::string name = nameAfter(line);
				if (isTestName(name))
					failed.insert(name);
			}
			else if (StartsWith(line, "[  SKIPPED ]"))
			{
				const std::string name = nameAfter(line);
				if (isTestName(name))
					skipped.insert(name);
			}
			else if (line.size() > 9 && line.compare(line.size() - 9, 9, ": Failure") == 0 && summary.failureLines.size() < 30)
			{
				summary.failureLines.push_back(line);
				for (std::size_t next = index + 1; next < lines.size() && next <= index + 3 && summary.failureLines.size() < 30; ++next)
				{
					if (lines[next].empty() || lines[next][0] == '[')
						break;
					summary.failureLines.push_back(lines[next]);
				}
			}
		}
		for (const std::string& name : failed)
		{
			passed.erase(name);
			summary.failedTests.push_back(name);
		}
		summary.passed = static_cast<int>(passed.size());
		summary.failed = static_cast<int>(failed.size());
		summary.skipped = static_cast<int>(skipped.size());
		return summary;
	}

	ToolResult AgentBuildTool(const AgentBuildSettings& settings, const AgentSandbox& sandbox, const Json& arguments)
	{
		if (const std::string refusal = AgentBuildRefusal(settings, sandbox); !refusal.empty())
			return Fail(refusal);
		const std::string target = (arguments.is_object() && arguments.contains("target") && arguments["target"].is_string() ? arguments["target"].get<std::string>() : std::string());
		if (!target.empty() && !SafeFilter(target))
			return Fail("The build target must be a name, not an option.");
		const std::vector<AgentBuildStep> steps = AgentPlanBuild(settings, sandbox, target);
		const NightlyProcessRunner runner = RunnerOf(settings);
		const auto started = std::chrono::steady_clock::now();
		CancelBridge bridge(settings);
		std::error_code ignored;
		fs::create_directories(AgentBuildFolder(settings, sandbox), ignored);
		for (const AgentBuildStep& step : steps)
		{
			const auto left = std::chrono::seconds(settings.buildTimeoutSeconds) - std::chrono::duration_cast<std::chrono::seconds>(std::chrono::steady_clock::now() - started);
			if (left.count() <= 0)
				return Fail("timed out after " + std::to_string(settings.buildTimeoutSeconds) + " s (" + step.label + " not started)");
			const ProcessResult result = runner(step.program, step.arguments, step.folder, left, {}, bridge.Flag());
			if (bridge.Stopped())
				return Fail("stopped: the job was cancelled during the " + step.label + " (" + Seconds(started) + ")");
			if (result.timedOut)
				return Fail("timed out after " + std::to_string(settings.buildTimeoutSeconds) + " s during the " + step.label);
			if (!result.Succeeded())
			{
				std::string text = "failed at " + step.label + " (exit " + std::to_string(result.exitCode) + ", " + Seconds(started) + ")";
				for (const std::string& line : AgentBuildErrorLines(Joined(result)))
					text += "\n" + line;
				return { text, true };
			}
		}
		return { "ok (" + std::to_string(steps.size()) + (steps.size() == 1 ? " step, " : " steps, ") + Seconds(started) + ")", false };
	}

	ToolResult AgentTestsRunTool(const AgentBuildSettings& settings, const AgentSandbox& sandbox, const Json& arguments)
	{
		if (const std::string refusal = AgentBuildRefusal(settings, sandbox); !refusal.empty())
			return Fail(refusal);
		const std::string filter = (arguments.is_object() && arguments.contains("filter") && arguments["filter"].is_string() ? arguments["filter"].get<std::string>() : std::string());
		if (!SafeFilter(filter))
			return Fail("tests.run needs a gtest filter such as Axis.Home*, not an option.");
		const std::string only = (arguments.is_object() && arguments.contains("program") && arguments["program"].is_string() ? arguments["program"].get<std::string>() : std::string());
		std::vector<std::string> names = settings.testPrograms;
		if (!only.empty())
		{
			if (std::find(names.begin(), names.end(), only) == names.end())
				return Fail(only + " is not a test program of this repository (" + GtestFilter(names) + ")");
			names = { only };
		}
		const fs::path folder = AgentBuildFolder(settings, sandbox);
		std::vector<NightlyExecutable> programs;
		for (const std::string& name : names)
			if (const std::optional<fs::path> found = FindProgramFile(name, { folder, sandbox.root }, 6))
				programs.push_back({ name, *found });
		if (programs.empty())
			return Fail("No test program found in " + ToUtf8(folder) + " (looked for " + GtestFilter(names) + "): run build first.");
		const NightlyProcessRunner runner = RunnerOf(settings);
		const auto started = std::chrono::steady_clock::now();
		CancelBridge bridge(settings);
		AgentGtestSummary total;
		std::string crash;
		for (const NightlyExecutable& program : programs)
		{
			const auto left = std::chrono::seconds(settings.testTimeoutSeconds) - std::chrono::duration_cast<std::chrono::seconds>(std::chrono::steady_clock::now() - started);
			if (left.count() <= 0)
				return Fail("timed out after " + std::to_string(settings.testTimeoutSeconds) + " s before " + program.name);
			const std::vector<std::string> flags = { "--gtest_filter=" + filter, "--gtest_color=no" };
			const ProcessResult result = runner(ToUtf8(program.path), flags, program.path.parent_path(), left, {}, bridge.Flag());
			if (bridge.Stopped())
				return Fail("stopped: the job was cancelled while " + program.name + " ran (" + Seconds(started) + ")");
			if (result.timedOut)
				return Fail("timed out after " + std::to_string(settings.testTimeoutSeconds) + " s in " + program.name);
			const AgentGtestSummary part = AgentParseGtestText(Joined(result));
			total.passed += part.passed;
			total.failed += part.failed;
			total.skipped += part.skipped;
			total.announced += part.announced;
			total.sawRun = (total.sawRun || part.sawRun);
			total.failedTests.insert(total.failedTests.end(), part.failedTests.begin(), part.failedTests.end());
			total.failureLines.insert(total.failureLines.end(), part.failureLines.begin(), part.failureLines.end());
			if (!result.Succeeded() && part.failed == 0 && crash.empty())
			{
				crash = program.name + " ended with exit code " + std::to_string(result.exitCode) + " before it finished";
				for (const std::string& line : AgentBuildErrorLines(Joined(result), 4))
					crash += "\n" + line;
			}
		}
		const int ran = total.passed + total.failed;
		if (!crash.empty())
			return { "failed: " + crash, false };
		if (ran == 0 && total.skipped == 0)
			return Fail("no test matches the filter " + filter);
		const std::string time = Seconds(started);
		if (total.failed > 0)
		{
			std::string text = "failed " + std::to_string(total.failed) + " of " + std::to_string(ran) + " tests, " + std::to_string(total.skipped) + " skipped (" + time + ")";
			for (const std::string& name : total.failedTests)
				text += "\nFAILED " + name;
			for (const std::string& line : total.failureLines)
				text += "\n" + line;
			return { text, false };
		}
		return { "passed " + std::to_string(total.passed) + " tests, " + std::to_string(total.skipped) + " skipped (" + time + ")", false };
	}
}

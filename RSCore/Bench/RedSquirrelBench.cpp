#include "RedSquirrelBench.h"

#include <algorithm>
#include <cmath>
#include <cctype>
#include <fstream>
#include <mutex>
#include <set>
#include <sstream>
#include <thread>

#include "RedSquirrelAgentBuildTools.h"
#include "RedSquirrelPaths.h"
#include "RedSquirrelThreads.h"

namespace redsquirrel
{
	namespace
	{
		namespace fs = std::filesystem;
		using Json = nlohmann::json;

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

		bool WriteFile(const fs::path& file, const std::string& text)
		{
			std::error_code ignored;
			fs::create_directories(file.parent_path(), ignored);
			std::ofstream stream(file, std::ios::binary | std::ios::trunc);
			stream << text;
			return stream.good();
		}

		std::string Slashes(const fs::path& path)
		{
			std::string text = ToUtf8(path);
			std::replace(text.begin(), text.end(), '\\', '/');
			return text;
		}

		std::string Format1(double value)
		{
			char buffer[32];
			std::snprintf(buffer, sizeof(buffer), "%.1f", value);
			return buffer;
		}

		NightlyProcessRunner RunnerOf(const BenchSettings& settings)
		{
			return (settings.runner ? settings.runner : NightlyProcessRunner(RunNightlyProcess));
		}

		double SecondsSince(std::chrono::steady_clock::time_point start)
		{
			return std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
		}

		std::string ProgramStem(const fs::path& file)
		{
#ifdef _WIN32
			return ToUtf8(file.stem());
#else
			return ToUtf8(file.filename());
#endif
		}

		bool LooksExecutable(const fs::path& file)
		{
#ifdef _WIN32
			return (file.extension() == ".exe");
#else
			std::error_code error;
			const fs::perms permissions = fs::status(file, error).permissions();
			return (!error && file.extension().empty() && (permissions & (fs::perms::owner_exec | fs::perms::group_exec | fs::perms::others_exec)) != fs::perms::none);
#endif
		}

		// ---- XML ---------------------------------------------------------------------------------------------------------
		std::string Unescape(std::string text)
		{
			static const std::pair<const char*, char> kEntities[] = { { "&lt;", '<' }, { "&gt;", '>' }, { "&quot;", '"' }, { "&apos;", '\'' }, { "&amp;", '&' } };
			for (const auto& entity : kEntities)
			{
				const std::string name = entity.first;
				for (std::size_t at = text.find(name); at != std::string::npos; at = text.find(name, at + 1))
					text.replace(at, name.size(), 1, entity.second);
			}
			return text;
		}

		std::string Attribute(const std::string& tag, const std::string& name)
		{
			const std::string key = " " + name + "=\"";
			const std::size_t at = tag.find(key);
			if (at == std::string::npos)
				return {};
			const std::size_t from = at + key.size();
			const std::size_t to = tag.find('"', from);
			return (to == std::string::npos ? std::string() : Unescape(tag.substr(from, to - from)));
		}

		double ToSeconds(const std::string& text)
		{
			char* end = nullptr;
			const double value = std::strtod(text.c_str(), &end);
			return (end != text.c_str() ? value : 0.0);
		}

		// ---- Shared state of a run ------------------------------------------------------------------------------------------
		struct Shared
		{
			std::mutex mutex;
			BenchRun run;
			std::vector<BenchTest> tests;
			std::map<std::string, std::string> programLogs;   // program -> joined text of the lanes
			BenchPublish publish;

			BenchLane* Find(const std::string& id)
			{
				for (BenchLane& lane : run.lanes)
					if (lane.id == id)
						return &lane;
				return nullptr;
			}
			// Under the lock: apply the change and publish a copy.
			template <class Change>
			void Edit(Change change)
			{
				std::lock_guard<std::mutex> lock(mutex);
				change(run);
				if (publish)
					publish(run);
			}
			void Lane(const std::string& id, const std::function<void(BenchLane&)>& change)
			{
				Edit([&](BenchRun& value)
					{
						if (BenchLane* lane = Find(id))
						{
							change(*lane);
							// A lane that runs shows its elapsed time as of this change.
							if (lane->state == BenchLaneState::Running)
								lane->seconds = std::max(0.0, SecondsSince(value.began) - lane->startOffset);
						}
					});
			}
			void AddTests(std::vector<BenchTest> added)
			{
				Edit([&](BenchRun& value)
					{
						tests.insert(tests.end(), added.begin(), added.end());
						BenchSummarize(tests, value);
					});
			}
			void AddLog(const std::string& program, const std::string& heading, const std::string& text)
			{
				std::lock_guard<std::mutex> lock(mutex);
				programLogs[program] += "=== " + heading + " ===\n" + text + "\n";
			}
		};

		void StartLane(Shared& shared, const std::string& id)
		{
			shared.Lane(id, [&shared](BenchLane& lane)
				{
					lane.state = BenchLaneState::Running;
					lane.startOffset = SecondsSince(shared.run.began);
				});
		}

		void EndLane(Shared& shared, const std::string& id, BenchLaneState state, const std::string& note)
		{
			shared.Edit([&](BenchRun& value)
				{
					if (BenchLane* lane = shared.Find(id))
					{
						lane->state = state;
						lane->note = note;
						lane->seconds = std::max(0.0, SecondsSince(value.began) - lane->startOffset);
					}
				});
		}

		std::string JoinedOutput(const ProcessResult& result)
		{
			return (result.errors.empty() ? result.output : result.output + (result.output.empty() || result.output.back() == '\n' ? "" : "\n") + result.errors);
		}

		// One gtest program in one lane. shardIndex < 0: not sharded. Returns true when the lane should stop going on (cancelled).
		struct ProgramRun
		{
			std::vector<BenchTest> tests;
			bool crashed = false;
			bool timedOut = false;
			std::string output;
		};

		ProgramRun RunProgram(const BenchSettings& settings, const NightlyProcessRunner& runner, const NightlyExecutable& program, const std::string& filter,
			const BenchLaneHome& home, const std::string& laneId, const std::atomic<bool>& cancel)
		{
			ProgramRun result;
			const fs::path xml = home.home / "results" / (program.name + ".xml");
			std::error_code ignored;
			fs::create_directories(xml.parent_path(), ignored);
			fs::remove(xml, ignored);
			const std::vector<std::string> arguments = { "--gtest_filter=" + filter, "--gtest_output=xml:" + Slashes(xml) };
			const ProcessResult ran = runner(ToUtf8(program.path), arguments, program.path.parent_path(), std::chrono::seconds(settings.testTimeoutSeconds), home.environment, cancel);
			result.output = JoinedOutput(ran);
			result.timedOut = ran.timedOut;
			std::vector<NightlyTest> parsed;
			const bool readable = ParseGtestXml(ReadFile(xml), parsed);
			for (const NightlyTest& test : parsed)
			{
				BenchTest item;
				item.name = test.name;
				item.program = program.name;
				item.lane = laneId;
				item.state = test.state;
				item.seconds = test.seconds;
				result.tests.push_back(std::move(item));
			}
			if (!readable && !cancel.load())
			{
				// A crash or a timeout is one failed test, never a silent pass.
				BenchTest broken;
				broken.name = program.name + (ran.timedOut ? ".timeout" : ".crash");
				broken.program = program.name;
				broken.lane = laneId;
				broken.state = NightlyTestState::Failed;
				result.tests.push_back(std::move(broken));
				result.crashed = true;
			}
			return result;
		}

		BenchLaneState EndStateOf(const std::vector<BenchTest>& tests, bool broken, const std::atomic<bool>& cancel)
		{
			if (cancel.load())
				return BenchLaneState::Stopped;
			const bool failed = broken || std::any_of(tests.begin(), tests.end(), [](const BenchTest& test) { return test.state == NightlyTestState::Failed; });
			return (failed ? BenchLaneState::Failed : BenchLaneState::Passed);
		}

		// A test lane: every program, one after the other, with the filter and (for a shard) the shard variables.
		void RunTestLane(Shared& shared, const BenchSettings& settings, const NightlyProcessRunner& runner, const std::vector<NightlyExecutable>& programs,
			const std::filesystem::path& tempRoot, const std::string& laneId, const std::string& heading, const std::string& filter, int shards, int shardIndex,
			const std::atomic<bool>& cancel)
		{
			StartLane(shared, laneId);
			const BenchLaneHome home = BenchMakeLaneHome(tempRoot, settings.runId, laneId, shards, shardIndex);
			std::vector<BenchTest> mine;
			std::string laneLog;
			bool broken = false;
			for (const NightlyExecutable& program : programs)
			{
				if (cancel.load())
					break;
				ProgramRun ran = RunProgram(settings, runner, program, filter, home, laneId, cancel);
				laneLog += "=== " + program.name + " ===\n" + ran.output + "\n";
				shared.AddLog(program.name, heading, ran.output);
				broken = broken || ran.crashed;
				mine.insert(mine.end(), ran.tests.begin(), ran.tests.end());
				shared.AddTests(std::move(ran.tests));
				shared.Lane(laneId, [](BenchLane& lane) { ++lane.done; });
			}
			const std::string logName = "logs/bench-" + laneId + ".log";
			WriteFile(settings.reportFolder / logName, laneLog);
			const BenchLaneState state = EndStateOf(mine, broken, cancel);
			const int failed = static_cast<int>(std::count_if(mine.begin(), mine.end(), [](const BenchTest& test) { return test.state == NightlyTestState::Failed; }));
			shared.Lane(laneId, [&](BenchLane& lane) { lane.log = logName; });
			EndLane(shared, laneId, state, state == BenchLaneState::Failed ? std::to_string(failed) + " failed" : std::to_string(mine.size()) + " tests");
			std::error_code ignored;
			fs::remove_all(home.home, ignored);
		}

		std::string GitText(const NightlyProcessRunner& runner, const fs::path& repo, const std::vector<std::string>& arguments, const std::atomic<bool>& cancel)
		{
			if (repo.empty())
				return {};
			const ProcessResult result = runner("git", arguments, repo, std::chrono::seconds(60), { { "LC_ALL", "C" } }, cancel);
			return (result.Succeeded() ? result.output : std::string());
		}

		std::string SourceFingerprint(const NightlyProcessRunner& runner, const fs::path& repo, const std::atomic<bool>& cancel)
		{
			return (GitText(runner, repo, { "rev-parse", "HEAD" }, cancel) + "|" + GitText(runner, repo, { "--no-optional-locks", "status", "--porcelain" }, cancel));
		}
	}

	// ---- Settings helpers --------------------------------------------------------------------------------------------------
	int DefaultBenchShards(unsigned cores)
	{
		return std::max(1, std::min(4, static_cast<int>(cores / 2)));
	}

	std::string BenchSerialFilter(const std::string& serialFilter)
	{
		std::string text = Trim(serialFilter);
		if (!text.empty() && text.front() == '-')
			text.erase(0, 1);
		return text;
	}

	std::string BenchShardFilter(const std::string& serialFilter)
	{
		const std::string serial = BenchSerialFilter(serialFilter);
		return (serial.empty() ? std::string("*") : "-" + serial);
	}

	std::string BenchShardFilterFor(const std::string& onlyFilter, const std::string& serialFilter)
	{
		const std::string only = Trim(onlyFilter);
		return (only.empty() ? BenchShardFilter(serialFilter) : only);
	}

	std::string BenchSerialFilterFor(const std::string& onlyFilter, const std::string& serialFilter)
	{
		return (Trim(onlyFilter).empty() ? BenchSerialFilter(serialFilter) : std::string());
	}

	bool BenchGlobMatches(const std::string& pattern, const std::string& text)
	{
		std::size_t p = 0, t = 0, star = std::string::npos, mark = 0;
		while (t < text.size())
		{
			if (p < pattern.size() && (pattern[p] == '?' || pattern[p] == text[t]))
			{
				++p;
				++t;
			}
			else if (p < pattern.size() && pattern[p] == '*')
			{
				star = p++;
				mark = t;
			}
			else if (star != std::string::npos)
			{
				p = star + 1;
				t = ++mark;
			}
			else
				return false;
		}
		while (p < pattern.size() && pattern[p] == '*')
			++p;
		return (p == pattern.size());
	}

	std::vector<NightlyExecutable> BenchFindPrograms(const fs::path& folder, const std::vector<std::string>& patterns, int depth)
	{
		std::vector<NightlyExecutable> found;
		std::error_code error;
		if (folder.empty() || !fs::is_directory(folder, error))
			return found;
		std::vector<fs::path> files;
		for (fs::recursive_directory_iterator walk(folder, fs::directory_options::skip_permission_denied, error), end; !error && walk != end; walk.increment(error))
		{
			if (walk.depth() >= depth)
				walk.disable_recursion_pending();
			std::error_code kind;
			if (walk->is_regular_file(kind) && LooksExecutable(walk->path()))
				files.push_back(walk->path());
		}
		// A Release folder first, then by path, so the choice does not depend on the order the file system lists.
		std::sort(files.begin(), files.end(), [](const fs::path& a, const fs::path& b)
			{
				const bool aRelease = ToUtf8(a).find("Release") != std::string::npos;
				const bool bRelease = ToUtf8(b).find("Release") != std::string::npos;
				return (aRelease != bRelease ? aRelease : a < b);
			});
		std::set<std::string> taken;
		for (const std::string& pattern : patterns)
		{
			std::vector<NightlyExecutable> matches;
			for (const fs::path& file : files)
			{
				const std::string stem = ProgramStem(file);
				if (taken.count(stem) == 0 && BenchGlobMatches(pattern, stem))
				{
					taken.insert(stem);
					matches.push_back({ stem, file });
				}
			}
			std::sort(matches.begin(), matches.end(), [](const NightlyExecutable& a, const NightlyExecutable& b) { return a.name < b.name; });
			found.insert(found.end(), matches.begin(), matches.end());
		}
		return found;
	}

	// ---- Where children run ------------------------------------------------------------------------------------------------
	bool BenchInsideGitRepository(const fs::path& path)
	{
		std::error_code error;
		fs::path current = fs::absolute(path, error);
		if (error)
			current = path;
		while (!current.empty())
		{
			if (fs::exists(current / ".git", error))
				return true;
			const fs::path parent = current.parent_path();
			if (parent == current)
				break;
			current = parent;
		}
		return false;
	}

	fs::path BenchChooseTempRoot(const std::vector<fs::path>& candidates)
	{
		for (const fs::path& candidate : candidates)
			if (!candidate.empty() && !BenchInsideGitRepository(candidate))
				return candidate;
		return {};
	}

	BenchLaneHome BenchMakeLaneHome(const fs::path& tempRoot, const std::string& runId, const std::string& lane, int shards, int shardIndex)
	{
		BenchLaneHome result;
		const fs::path runFolder = tempRoot / runId;
		result.home = runFolder / lane;
		std::error_code ignored;
		fs::remove_all(result.home, ignored);
		fs::create_directories(result.home / "tmp", ignored);
		fs::create_directories(result.home / "appdata", ignored);
		const std::string temp = ToUtf8(result.home / "tmp");
		result.environment = { { "TMP", temp }, { "TEMP", temp }, { "TMPDIR", temp }, { "LOCALAPPDATA", ToUtf8(result.home / "appdata") },
			{ "GIT_CEILING_DIRECTORIES", ToUtf8(runFolder) } };
		if (shards > 1)
		{
			result.environment.emplace_back("GTEST_TOTAL_SHARDS", std::to_string(shards));
			result.environment.emplace_back("GTEST_SHARD_INDEX", std::to_string(shardIndex));
		}
		return result;
	}

	// ---- gtest XML -----------------------------------------------------------------------------------------------------------
	bool ParseGtestXml(const std::string& text, std::vector<NightlyTest>& tests)
	{
		if (text.find("<testsuites") == std::string::npos)
			return false;
		const std::string open = "<testcase ";
		for (std::size_t at = text.find(open); at != std::string::npos; at = text.find(open, at + 1))
		{
			const std::size_t tagEnd = text.find('>', at);
			if (tagEnd == std::string::npos)
				break;
			const std::string tag = text.substr(at, tagEnd - at);
			std::string body;
			if (tag.empty() || tag.back() != '/')
			{
				const std::size_t close = text.find("</testcase>", tagEnd);
				body = text.substr(tagEnd, close == std::string::npos ? std::string::npos : close - tagEnd);
			}
			NightlyTest test;
			const std::string suite = Attribute(tag, "classname");
			test.name = (suite.empty() ? std::string() : suite + ".") + Attribute(tag, "name");
			test.seconds = ToSeconds(Attribute(tag, "time"));
			const std::string status = Attribute(tag, "status");
			const std::string result = Attribute(tag, "result");
			if (body.find("<failure") != std::string::npos)
				test.state = NightlyTestState::Failed;
			else if (body.find("<skipped") != std::string::npos || status == "notrun" || result == "skipped" || result == "suppressed")
				test.state = NightlyTestState::Skipped;
			tests.push_back(std::move(test));
		}
		return true;
	}

	// ---- The run model -------------------------------------------------------------------------------------------------------
	const char* BenchLaneStateName(BenchLaneState state)
	{
		switch (state)
		{
		case BenchLaneState::Waiting: return "Waiting";
		case BenchLaneState::Running: return "Running";
		case BenchLaneState::Passed: return "Passed";
		case BenchLaneState::Failed: return "Failed";
		case BenchLaneState::Stopped: return "Stopped";
		case BenchLaneState::Skipped: return "Skipped";
		}
		return "Waiting";
	}

	void BenchSummarize(const std::vector<BenchTest>& tests, BenchRun& run, std::size_t limit)
	{
		run.passed = run.failed = run.skipped = 0;
		run.testSeconds = 0.0;
		run.failedTests.clear();
		std::vector<BenchTest> ran;
		for (const BenchTest& test : tests)
		{
			if (test.state == NightlyTestState::Skipped)
			{
				++run.skipped;
				continue;
			}
			run.testSeconds += test.seconds;
			ran.push_back(test);
			if (test.state == NightlyTestState::Failed)
			{
				++run.failed;
				run.failedTests.push_back(test);
			}
			else
				++run.passed;
		}
		std::stable_sort(ran.begin(), ran.end(), [](const BenchTest& a, const BenchTest& b) { return (a.seconds != b.seconds ? a.seconds > b.seconds : a.name < b.name); });
		if (ran.size() > limit)
			ran.resize(limit);
		run.slowest = std::move(ran);
	}

	// ---- Learning ----------------------------------------------------------------------------------------------------------
	void BenchHistory::Add(const std::vector<BenchTest>& tests)
	{
		for (const BenchTest& test : tests)
		{
			if (test.state == NightlyTestState::Skipped)
				continue;
			std::vector<double>& list = samples[test.name];
			list.push_back(test.seconds);
			if (list.size() > kKeep)
				list.erase(list.begin(), list.begin() + static_cast<std::ptrdiff_t>(list.size() - kKeep));
		}
	}

	double BenchHistory::Average(const std::string& name) const
	{
		const auto found = samples.find(name);
		if (found == samples.end() || found->second.empty())
			return 0.0;
		double sum = 0.0;
		for (double value : found->second)
			sum += value;
		return (sum / static_cast<double>(found->second.size()));
	}

	std::optional<BenchHistory> BenchLoadHistory(const fs::path& file)
	{
		const Json json = Json::parse(ReadFile(file), nullptr, false);
		if (json.is_discarded() || !json.is_object() || !json.contains("tests") || !json["tests"].is_object())
			return std::nullopt;
		BenchHistory history;
		for (auto item = json["tests"].begin(); item != json["tests"].end(); ++item)
			if (item.value().is_array())
				for (const Json& value : item.value())
					if (value.is_number())
						history.samples[item.key()].push_back(value.get<double>());
		return history;
	}

	bool BenchSaveHistory(const fs::path& file, const BenchHistory& history)
	{
		Json tests = Json::object();
		for (const auto& item : history.samples)
			tests[item.first] = item.second;
		return WriteFile(file, Json{ { "version", 1 }, { "tests", tests } }.dump(1));
	}

	BenchSuggestion BenchSuggest(const BenchHistory& history, unsigned cores)
	{
		BenchSuggestion suggestion;
		if (history.samples.empty())
			return suggestion;
		std::vector<std::pair<std::string, double>> averages;
		for (const auto& item : history.samples)
			averages.emplace_back(item.first, history.Average(item.first));
		std::vector<double> sorted;
		for (const auto& item : averages)
		{
			suggestion.testSeconds += item.second;
			suggestion.longestSeconds = std::max(suggestion.longestSeconds, item.second);
			sorted.push_back(item.second);
		}
		std::sort(sorted.begin(), sorted.end());
		const double median = sorted[sorted.size() / 2];
		const double target = std::max(suggestion.longestSeconds, 30.0);
		const int most = std::max(1, static_cast<int>(cores));
		suggestion.shards = std::max(1, std::min(most, static_cast<int>(std::ceil(suggestion.testSeconds / target))));
		for (const auto& item : averages)
			if (item.second > 2.0 && item.second > 3.0 * median)
			{
				BenchTest slow;
				slow.name = item.first;
				slow.seconds = item.second;
				suggestion.slow.push_back(std::move(slow));
			}
		std::sort(suggestion.slow.begin(), suggestion.slow.end(), [](const BenchTest& a, const BenchTest& b) { return (a.seconds != b.seconds ? a.seconds > b.seconds : a.name < b.name); });
		if (suggestion.slow.size() > 10)
			suggestion.slow.resize(10);
		suggestion.text = std::to_string(suggestion.shards) + (suggestion.shards == 1 ? " shard" : " shards") + " would balance " + Format1(suggestion.testSeconds)
			+ " s of tests (longest test " + Format1(suggestion.longestSeconds) + " s)";
		return suggestion;
	}

	// ---- Running -----------------------------------------------------------------------------------------------------------
	BenchOutcome RunBench(const BenchSettings& given, const NightlyReport* previous, const std::atomic<bool>& cancel, const BenchPublish& publish)
	{
		SetThreadRoleName("bench run");
		BenchSettings settings = given;
		const NightlyProcessRunner runner = RunnerOf(settings);
		const auto began = std::chrono::steady_clock::now();
		Shared shared;
		shared.publish = publish;
		shared.run.began = began;
		shared.run.state = "Running";
		shared.run.reportFolder = ToUtf8(settings.reportFolder);
		const int shardCount = settings.scriptsOnly ? 0 : (settings.shards > 0 ? settings.shards : DefaultBenchShards(std::thread::hardware_concurrency()));
		shared.run.shards = shardCount;
		const std::string serialFilter = settings.scriptsOnly ? std::string() : BenchSerialFilterFor(settings.onlyFilter, settings.serialFilter);
		const std::string shardFilter = BenchShardFilterFor(settings.onlyFilter, settings.serialFilter);
		const bool hasScripts = !settings.scripts.empty() || !settings.tier.empty();

		const auto addLane = [&shared](const std::string& id, const std::string& title, int total)
		{
			BenchLane lane;
			lane.id = id;
			lane.title = title;
			lane.total = total;
			shared.run.lanes.push_back(std::move(lane));
		};
		addLane("build", "Build", 1);
		for (int shard = 1; shard <= shardCount; ++shard)
			addLane("shard" + std::to_string(shard), "Shard " + std::to_string(shard), 0);
		if (!serialFilter.empty())
			addLane("serial", "Serial", 0);
		if (hasScripts)
			addLane("scripts", "Scripts", 0);
		shared.Edit([](BenchRun&) {});

		// Read-only guard: where the source stands before the run.
		std::string before;
		if (settings.checkSource)
		{
			before = SourceFingerprint(runner, settings.repoRoot, cancel);
			if (settings.commit.empty())
				settings.commit = Trim(GitText(runner, settings.repoRoot, { "rev-parse", "HEAD" }, cancel));
		}
		shared.Edit([&](BenchRun& run) { run.commit = settings.commit; });

		// Where the children keep their temporary files: outside any git repository.
		const fs::path tempRoot = BenchChooseTempRoot({ settings.tempRoot, fs::temp_directory_path() / "redsquirrel-bench" });   // the set folder first; the system temp when it lies inside a repository
		std::string refusal;
		if (tempRoot.empty())
			refusal = "no temp folder outside a git repository: set one for Bench";
		std::error_code ignored;
		fs::create_directories(settings.reportFolder / "logs", ignored);

		// Build: one lane.
		bool buildFailed = false;
		if (!refusal.empty())
		{
			buildFailed = true;
			EndLane(shared, "build", BenchLaneState::Skipped, refusal);
		}
		else if (settings.buildCommand.empty())
			EndLane(shared, "build", BenchLaneState::Skipped, "no build command: tests run from " + ToUtf8(settings.buildFolder));
		else
		{
			StartLane(shared, "build");
			AgentBuildSettings buildSettings;
			buildSettings.buildCommand = settings.buildCommand;
			buildSettings.buildFolder = settings.buildFolder;
			AgentSandbox sandbox;
			sandbox.root = settings.repoRoot;
			sandbox.personRepo = settings.repoRoot;
			sandbox.task = false;
			fs::create_directories(settings.buildFolder, ignored);
			std::string log;
			std::string note = "built";
			BenchLaneState state = BenchLaneState::Passed;
			const std::vector<AgentBuildStep> steps = AgentPlanBuild(buildSettings, sandbox, "");
			if (steps.empty())
			{
				state = BenchLaneState::Failed;
				note = "the build command is empty";
			}
			for (const AgentBuildStep& step : steps)
			{
				const double left = settings.buildTimeoutSeconds - SecondsSince(began);
				const ProcessResult result = runner(step.program, step.arguments, step.folder, std::chrono::seconds(std::max(1, static_cast<int>(left))), {}, cancel);
				log += "$ " + step.program + "\n" + JoinedOutput(result) + "\n";
				if (cancel.load())
				{
					state = BenchLaneState::Stopped;
					note = "stopped";
					break;
				}
				if (!result.Succeeded())
				{
					state = BenchLaneState::Failed;
					const std::vector<std::string> lines = AgentBuildErrorLines(JoinedOutput(result), 3);
					note = (result.timedOut ? std::string("timed out") : "failed at " + step.label + ", exit " + std::to_string(result.exitCode)) + (lines.empty() ? std::string() : ": " + lines.front());
					break;
				}
			}
			WriteFile(settings.reportFolder / "logs/build.log", log);
			buildFailed = (state != BenchLaneState::Passed);
			shared.Lane("build", [](BenchLane& lane) { lane.done = 1; lane.log = "logs/build.log"; });
			EndLane(shared, "build", state, note);
		}

		// The test programs: given, or found in the build folder now that it is built.
		std::vector<NightlyExecutable> programs;
		if (!buildFailed && !cancel.load())
		{
			programs = settings.programs.empty() ? BenchFindPrograms(settings.buildFolder, settings.testPrograms) : settings.programs;
			if (programs.empty() && !settings.scriptsOnly)
			{
				const std::string note = "no test programs found in " + ToUtf8(settings.buildFolder);
				for (const BenchLane& lane : std::vector<BenchLane>(shared.run.lanes))
					if (lane.id != "build" && lane.id != "scripts")
						EndLane(shared, lane.id, BenchLaneState::Failed, note);
				shared.Edit([&](BenchRun& run) { run.message = note; });
			}
		}
		const auto skipRest = [&](const std::string& why)
		{
			for (const BenchLane& lane : std::vector<BenchLane>(shared.run.lanes))
				if (lane.id != "build" && lane.state == BenchLaneState::Waiting)
					EndLane(shared, lane.id, cancel.load() ? BenchLaneState::Stopped : BenchLaneState::Skipped, why);
		};
		if (buildFailed || cancel.load())
			skipRest(buildFailed ? "build failed" : "stopped");
		else if (!programs.empty())
		{
			for (BenchLane& lane : shared.run.lanes)
				if (lane.id != "build" && lane.id != "scripts")
					lane.total = static_cast<int>(programs.size());
			// The shards, in parallel, each on a thread of its own.
			std::vector<std::thread> threads;
			for (int shard = 1; shard <= shardCount; ++shard)
				threads.emplace_back([&, shard]
					{
						SetThreadRoleName("bench lane");
						try
						{
							RunTestLane(shared, settings, runner, programs, tempRoot, "shard" + std::to_string(shard), "shard " + std::to_string(shard) + " of " + std::to_string(shardCount),
								shardFilter, shardCount, shard - 1, cancel);
						}
						catch (...)
						{
							// the other lanes go on; an escape would end the process
							EndLane(shared, "shard" + std::to_string(shard), BenchLaneState::Failed, "stopped by an error");
						}
					});
			// The click scripts run beside the shards, N at a time.
			std::vector<NightlySuiteReport> scriptReports;
			if (hasScripts)
			{
				threads.emplace_back([&]
					{
						SetThreadRoleName("bench lane");
						StartLane(shared, "scripts");
						NightlyConfig config;
						config.tier = settings.tier.empty() ? std::string("nightly") : settings.tier;
						config.steps = { "ui" };
						config.repoRoot = settings.repoRoot;
						config.appExe = settings.appExe;
						config.buildFolder = settings.buildFolder;
						config.outFolder = settings.reportFolder;
						config.workFolder = tempRoot / settings.runId / "scripts-work";
						config.unitTimeoutSeconds = settings.scriptTimeoutSeconds;
						NightlyRealParts parts;
						parts.runner = runner;
						NightlyPlan plan = BuildRealNightlyPlan(config, parts);
						std::vector<NightlySuite> chosen;
						for (NightlySuite& suite : plan.suites)
							if (settings.scripts.empty() || std::find(settings.scripts.begin(), settings.scripts.end(), suite.name) != settings.scripts.end())
								chosen.push_back(std::move(suite));
						shared.Lane("scripts", [&](BenchLane& lane) { lane.total = static_cast<int>(chosen.size()); });
						std::atomic<std::size_t> next{ 0 };
						std::vector<std::thread> workers;
						const int width = std::max(1, settings.scriptParallel);
						for (int worker = 0; worker < width; ++worker)
							workers.emplace_back([&]
								{
									SetThreadRoleName("bench script");
									try
									{
										for (std::size_t index = next.fetch_add(1); index < chosen.size() && !cancel.load(); index = next.fetch_add(1))
										{
											const NightlySuite& suite = chosen[index];
											std::vector<BenchTest> mine;
											const std::string skip = suite.skipBefore ? suite.skipBefore() : std::string();
											if (skip.empty())
												for (const NightlyTest& test : suite.run({}, cancel))
												{
													BenchTest item;
													item.name = test.name;
													item.program = suite.name;
													item.lane = "scripts";
													item.state = test.state;
													item.seconds = test.seconds;
													mine.push_back(std::move(item));
												}
											shared.AddTests(std::move(mine));
											shared.Lane("scripts", [](BenchLane& lane) { ++lane.done; });
										}
									}
									catch (...)
									{
										// this worker ends; the others take what is left and the lane reports what ran
									}
								});
						for (std::thread& worker : workers)
							worker.join();
						bool failed = false;
						{
							std::lock_guard<std::mutex> lock(shared.mutex);
							for (const BenchTest& test : shared.tests)
								failed = failed || (test.lane == "scripts" && test.state == NightlyTestState::Failed);
						}
						EndLane(shared, "scripts", cancel.load() ? BenchLaneState::Stopped : failed ? BenchLaneState::Failed : BenchLaneState::Passed,
							std::to_string(chosen.size()) + " scripts");
					});
			}
			for (std::thread& thread : threads)
				thread.join();
			// The serial-only tests, alone, after the shards.
			if (!serialFilter.empty())
			{
				if (cancel.load())
					EndLane(shared, "serial", BenchLaneState::Stopped, "stopped");
				else
					RunTestLane(shared, settings, runner, programs, tempRoot, "serial", "serial", serialFilter, 1, 0, cancel);
			}
		}

		// The totals, what was learned, and the report.
		BenchOutcome outcome;
		std::map<std::string, std::string> programLogs;
		{
			std::lock_guard<std::mutex> lock(shared.mutex);
			outcome.tests = shared.tests;
			programLogs = shared.programLogs;
			outcome.run = shared.run;
		}
		for (const auto& item : programLogs)   // the disk after the lock: a reader of the live run never waits for it
			WriteFile(settings.reportFolder / ("logs/unit-" + item.first + ".log"), item.second);
		BenchRun& run = outcome.run;
		run.wallSeconds = SecondsSince(began);
		BenchSummarize(outcome.tests, run);
		if (settings.checkSource)
			run.sourceChanged = (before != SourceFingerprint(runner, settings.repoRoot, cancel));
		if (!settings.historyFile.empty() && !cancel.load())
		{
			BenchHistory history = BenchLoadHistory(settings.historyFile).value_or(BenchHistory());
			history.Add(outcome.tests);
			BenchSaveHistory(settings.historyFile, history);
			run.suggestion = BenchSuggest(history, std::thread::hardware_concurrency());
		}
		const bool laneFailed = std::any_of(run.lanes.begin(), run.lanes.end(), [](const BenchLane& lane) { return lane.state == BenchLaneState::Failed; });
		run.state = cancel.load() ? kNightlyStopped : (run.failed > 0 || laneFailed) ? "Failed" : "Done";
		outcome.report = BenchMakeReport(settings, run, outcome.tests, previous);
		if (publish)
			publish(run);
		std::error_code cleanup;
		fs::remove_all(tempRoot / settings.runId, cleanup);
		return outcome;
	}

	// ---- The report --------------------------------------------------------------------------------------------------------
	namespace
	{
		std::string StepState(BenchLaneState state)
		{
			switch (state)
			{
			case BenchLaneState::Passed: return "passed";
			case BenchLaneState::Failed: return "failed";
			case BenchLaneState::Stopped: return "stopped";
			default: return "skipped";
			}
		}
	}

	NightlyReport BenchMakeReport(const BenchSettings& settings, const BenchRun& run, const std::vector<BenchTest>& tests, const NightlyReport* previous)
	{
		NightlyReport report;
		report.kind = "bench";
		report.started = settings.started;
		report.manual = true;
		report.seconds = run.wallSeconds;
		report.commit = run.commit;
		report.overall = run.state == kNightlyStopped ? kNightlyStopped : (run.state == "Failed" ? kNightlyFailed : kNightlyPassed);

		const bool stopped = (run.state == kNightlyStopped);
		NightlyStepReport build;
		build.id = "build";
		build.title = "Build";
		build.state = "off";
		for (const BenchLane& lane : run.lanes)
			if (lane.id == "build")
			{
				build.state = StepState(lane.state);
				build.seconds = lane.seconds;
				build.note = lane.note;
				build.log = lane.log;
			}
		report.steps.push_back(build);

		// One suite per program (a click script is a suite too), in the order the programs first appear.
		std::vector<std::string> order;
		std::map<std::string, NightlySuiteReport> suites;
		for (const BenchTest& test : tests)
		{
			if (suites.find(test.program) == suites.end())
			{
				order.push_back(test.program);
				NightlySuiteReport suite;
				suite.name = test.program;
				suite.tier = "fast";
				suite.part = (test.lane == "scripts" ? "ui" : "unit");
				suite.log = (test.lane == "scripts" ? "" : "logs/unit-" + test.program + ".log");
				suites[test.program] = suite;
			}
			NightlySuiteReport& suite = suites[test.program];
			suite.seconds += test.seconds;
			if (test.state == NightlyTestState::Failed)
			{
				++suite.failed;
				suite.failedNames.push_back(test.name);
				report.failed.push_back({ test.program, test.name });
			}
			else if (test.state == NightlyTestState::Skipped)
				++suite.skipped;
			else
				++suite.passed;
		}
		for (const std::string& name : order)
			report.suites.push_back(suites[name]);
		for (const NightlyTestRef& test : report.failed)
		{
			const bool known = (previous != nullptr && std::any_of(previous->failed.begin(), previous->failed.end(),
				[&test](const NightlyTestRef& old) { return old.suite == test.suite && old.name == test.name; }));
			if (!known)
				report.newFailures.push_back(test);
		}

		NightlyStepReport suitesStep;
		suitesStep.id = "suites";
		suitesStep.title = "Run suites";
		bool anyFailed = false, ranUnit = false, ranUi = false;
		double unitSeconds = 0.0, uiSeconds = 0.0;
		int unitPassed = 0, unitFailed = 0, uiPassed = 0, uiFailed = 0;
		for (const NightlySuiteReport& suite : report.suites)
		{
			anyFailed = anyFailed || suite.failed > 0;
			if (suite.part == "ui")
			{
				ranUi = true;
				uiSeconds += suite.seconds;
				uiPassed += suite.passed;
				uiFailed += suite.failed;
			}
			else
			{
				ranUnit = true;
				unitSeconds += suite.seconds;
				unitPassed += suite.passed;
				unitFailed += suite.failed;
			}
		}
		const auto part = [&](const char* id, const char* title, double seconds, int passed, int failed)
		{
			NightlyStepReport item;
			item.id = id;
			item.title = title;
			item.seconds = seconds;
			item.state = stopped ? "stopped" : failed > 0 ? "failed" : "passed";
			item.note = std::to_string(passed) + " passed, " + std::to_string(failed) + " failed";
			suitesStep.parts.push_back(std::move(item));
		};
		if (ranUnit)
			part("unit", "Unit tests", unitSeconds, unitPassed, unitFailed);
		if (ranUi)
			part("ui", "Click-through tests", uiSeconds, uiPassed, uiFailed);
		const bool testsRan = !tests.empty();
		suitesStep.state = stopped ? "stopped" : !testsRan ? "skipped" : anyFailed ? "failed" : "passed";
		suitesStep.seconds = run.wallSeconds;
		suitesStep.note = std::to_string(run.passed) + " passed, " + std::to_string(run.failed) + " failed on " + std::to_string(run.shards) + " shards";
		if (!testsRan && !run.message.empty())
			suitesStep.note = run.message;
		report.steps.push_back(suitesStep);

		for (const char* off : { "static", "scale" })
		{
			NightlyStepReport item;
			item.id = off;
			item.title = std::string(off) == "static" ? "Static analysis" : "Scale benchmark";
			item.state = "off";
			report.steps.push_back(item);
		}
		NightlyStepReport last;
		last.id = "report";
		last.title = "Morning report";
		last.state = "passed";
		report.steps.push_back(last);
		return report;
	}

	Json BenchRunToJson(const BenchRun& run)
	{
		Json lanes = Json::array();
		for (const BenchLane& lane : run.lanes)
			lanes.push_back({ { "id", lane.id }, { "title", lane.title }, { "state", BenchLaneStateName(lane.state) }, { "done", lane.done }, { "total", lane.total },
				{ "seconds", lane.seconds }, { "note", lane.note }, { "log", lane.log } });
		const auto list = [](const std::vector<BenchTest>& tests)
		{
			Json items = Json::array();
			for (const BenchTest& test : tests)
				items.push_back({ { "name", test.name }, { "program", test.program }, { "lane", test.lane }, { "seconds", test.seconds } });
			return items;
		};
		return { { "kind", "bench" }, { "state", run.state }, { "commit", run.commit }, { "shards", run.shards }, { "passed", run.passed }, { "failed", run.failed },
			{ "skipped", run.skipped }, { "wall_seconds", run.wallSeconds }, { "test_seconds", run.testSeconds }, { "source_changed", run.sourceChanged },
			{ "lanes", lanes }, { "failed_tests", list(run.failedTests) }, { "slowest", list(run.slowest) }, { "suggestion", run.suggestion.text } };
	}

	fs::path BenchSaveReport(const NightlyStore& store, NightlyReport& report, const BenchRun& run)
	{
		const fs::path folder = store.Save(report);
		if (folder.empty())
			return folder;
		WriteFile(folder / "bench.json", BenchRunToJson(run).dump(1));
		std::string section = "\n## Bench\n\n";
		section += "Parallel build and test: " + std::to_string(run.shards) + " shards, " + Format1(run.wallSeconds) + " s wall time for " + Format1(run.testSeconds) + " s of test time.\n\n";
		section += "| Lane | State | Progress | Seconds |\n|---|---|---|---|\n";
		for (const BenchLane& lane : run.lanes)
			section += "| " + lane.title + " | " + BenchLaneStateName(lane.state) + " | " + std::to_string(lane.done) + " of " + std::to_string(lane.total) + " | " + Format1(lane.seconds) + " |\n";
		section += "\nSlowest tests:\n\n";
		for (const BenchTest& test : run.slowest)
			section += "- " + test.name + " " + Format1(test.seconds) + " s\n";
		if (!run.suggestion.text.empty())
			section += "\nSuggestion: " + run.suggestion.text + "\n";
		std::ofstream markdown(folder / "report.md", std::ios::binary | std::ios::app);
		markdown << section;
		return folder;
	}

	// ---- Settings and the stub ---------------------------------------------------------------------------------------------
	std::string BenchRepoKey(const fs::path& repoRoot)
	{
		std::string name = ToUtf8(repoRoot.filename());
		if (name.empty())
			name = ToUtf8(repoRoot.parent_path().filename());
		for (char& letter : name)
			if (std::isalnum(static_cast<unsigned char>(letter)) == 0 && letter != '-' && letter != '_' && letter != '.')
				letter = '_';
		char hash[16];
		std::snprintf(hash, sizeof(hash), "%08x", static_cast<unsigned>(std::hash<std::string>{}(Slashes(repoRoot)) & 0xffffffffu));
		return ((name.empty() ? std::string("repo") : name) + "-" + hash);
	}

	BenchSettings ReadBenchSettings(const std::function<std::string(const char*)>& setting, const fs::path& repoRoot, const fs::path& dataFolder)
	{
		BenchSettings settings;
		const auto number = [&setting](const char* key, int fallback)
		{
			const std::string text = Trim(setting(key));
			char* end = nullptr;
			const long value = std::strtol(text.c_str(), &end, 10);
			return (!text.empty() && end != text.c_str() && value > 0 && value < 100000 ? static_cast<int>(value) : fallback);
		};
		settings.repoRoot = repoRoot;
		const fs::path root = dataFolder / "bench" / BenchRepoKey(repoRoot);
		const std::string folder = Trim(setting("bench_build_folder"));
		settings.buildFolder = folder.empty() ? root / "build" : FromUtf8(folder);
		settings.historyFile = root / "history.json";
		settings.buildCommand = Trim(setting("bench_build_command"));
		if (settings.buildCommand.empty())
			settings.buildCommand = Trim(setting("nightly_build_command"));
		const std::vector<std::string> programs = SplitNightlyList(setting("bench_test_programs"));
		if (!programs.empty())
			settings.testPrograms = programs;
		settings.shards = number("bench_shards", 0);
		const std::string serial = setting("bench_serial_filter");
		if (!Trim(serial).empty() || serial == "-")
			settings.serialFilter = (Trim(serial) == "-" ? std::string() : Trim(serial));
		// A tier name (fast, merge, full, nightly) picks the scripts of that tier; anything else is a list of script names.
		const std::vector<std::string> scripts = SplitNightlyList(setting("bench_scripts"));
		if (scripts.size() == 1 && NightlyTierRank(scripts[0]) >= 0)
			settings.tier = scripts[0];
		else
			settings.scripts = scripts;
		settings.scriptParallel = number("bench_script_parallel", 2);
		settings.buildTimeoutSeconds = number("bench_build_timeout_minutes", 120) * 60;
		settings.testTimeoutSeconds = number("bench_test_timeout_minutes", 30) * 60;
		settings.scriptTimeoutSeconds = number("bench_script_timeout_minutes", 30) * 60;
		settings.appExe = NightlyRunningExecutable();
		return settings;
	}

	NightlyProcessRunner BenchStubRunner(double phaseSeconds)
	{
		return [phaseSeconds](const std::string& program, const std::vector<std::string>& arguments, const fs::path& folder, std::chrono::seconds timeout,
			const ProcessEnvironment& environment, const std::atomic<bool>& cancel)
		{
			if (program == "git")
				return RunNightlyProcess(program, arguments, folder, timeout, environment, cancel);
			const auto began = std::chrono::steady_clock::now();
			while (SecondsSince(began) < (program == "stub-build" ? phaseSeconds * 0.7 : phaseSeconds) && !cancel.load())
				std::this_thread::sleep_for(std::chrono::milliseconds(20));
			ProcessResult result;
			if (cancel.load())
			{
				result.exitCode = -1;
				return result;
			}
			result.exitCode = 0;
			if (program == "stub-build")
			{
				result.output = "stub build: nothing compiled\n";
				return result;
			}
			std::string xmlFile;
			for (const std::string& argument : arguments)
				if (argument.rfind("--gtest_output=xml:", 0) == 0)
					xmlFile = argument.substr(19);
			std::string index = "0";
			for (const auto& item : environment)
				if (item.first == "GTEST_SHARD_INDEX")
					index = item.second;
			struct Row
			{
				const char* suite;
				const char* name;
				const char* seconds;
				bool fails;
			};
			static const std::vector<Row> kShard0 = { { "Axis", "HomesToZero", "0.120", false }, { "Axis", "MovesAbsolute", "0.310", false },
				{ "Io", "ReadsBack", "0.200", false }, { "Io", "WritesAtomic", "0.180", false } };
			static const std::vector<Row> kShard1 = { { "Axis", "RetriggerKeepsTarget", "0.300", true }, { "Axis", "Jogs", "0.400", false },
				{ "Watcher", "CountsStarts", "0.250", false }, { "Io", "RoundTrip", "0.150", false } };
			static const std::vector<Row> kShard2 = { { "Watcher", "FullRescan", "4.800", false }, { "Recipe", "Parses", "0.220", false },
				{ "Recipe", "Saves", "0.330", false }, { "Recipe", "Validates", "0.270", false } };
			const std::vector<Row>& rows = (index == "1" ? kShard1 : index == "2" ? kShard2 : kShard0);
			std::string xml = "<?xml version=\"1.0\"?>\n<testsuites tests=\"4\" name=\"AllTests\">\n";
			for (const Row& row : rows)
			{
				xml += std::string("<testcase name=\"") + row.name + "\" status=\"run\" result=\"completed\" time=\"" + row.seconds + "\" classname=\"" + row.suite + "\"";
				xml += row.fails ? "><failure message=\"Expected equality of these values: 12 Which is: 7\" type=\"\"><![CDATA[tests/AxisTests.cpp:12\nFailure\nExpected equality of these values:\n  target\n    Which is: 12\n  7\n]]></failure></testcase>\n" : " />\n";
			}
			xml += "</testsuites>\n";
			WriteFile(FromUtf8(xmlFile), xml);
			result.output = "[==========] stub gtest, shard " + index + "\n";
			for (const Row& row : rows)
				if (row.fails)
				{
					result.output += std::string("[ RUN      ] ") + row.suite + "." + row.name + "\ntests/AxisTests.cpp:12: Failure\nExpected equality of these values:\n  target\n    Which is: 12\n  7\n";
					result.output += std::string("[  FAILED  ] ") + row.suite + "." + row.name + " (300 ms)\n";
					result.exitCode = 1;
				}
			return result;
		};
	}

	BenchSettings BenchStubSettings(const BenchSettings& base, const fs::path& scratchFolder, double phaseSeconds)
	{
		BenchSettings settings = base;
		settings.runner = BenchStubRunner(phaseSeconds);
		settings.buildCommand = "stub-build";
		settings.buildFolder = scratchFolder / "build";
		settings.tempRoot = scratchFolder / "tmp";
		settings.historyFile = scratchFolder / "history.json";
		std::error_code ignored;
		fs::remove(settings.historyFile, ignored);
		settings.programs = { { "RSCoreTests", scratchFolder / "build" / "RSCoreTests" } };
		settings.shards = 3;
		settings.serialFilter.clear();
		settings.tier.clear();
		settings.scripts.clear();
		return settings;
	}
}

#include "RedSquirrelAnalysisRunner.h"
#include "RedSquirrelLog.h"

#include <algorithm>
#include <cctype>

#include <algorithm>
#include <atomic>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <thread>

#include <nlohmann/json.hpp>

#include "RedSquirrelAnalysisRuleNames.h"
#include "RedSquirrelHash.h"

namespace redsquirrel
{
	namespace fs = std::filesystem;
	using Json = nlohmann::json;

	namespace
	{
		std::string FindingsToJson(const std::vector<SarifFinding>& findings)
		{
			Json list = Json::array();
			for (const SarifFinding& finding : findings)
			{
				list.push_back({ { "tool", finding.tool }, { "version", finding.toolVersion }, { "rule", finding.ruleId }, { "ruleName", finding.ruleName },
					{ "level", finding.level }, { "message", finding.message }, { "path", finding.path }, { "line", finding.line },
					{ "column", finding.column }, { "endLine", finding.endLine }, { "helpUri", finding.helpUri },
					{ "fix", finding.fix }, { "suppressed", finding.suppressed } });
			}
			return list.dump();
		}

		std::optional<std::vector<SarifFinding>> FindingsFromJson(const std::string& text)
		{
			try
			{
				const Json list = Json::parse(text);
				if (!list.is_array())
				{
					return std::nullopt;
				}
				std::vector<SarifFinding> findings;
				for (const Json& item : list)
				{
					SarifFinding finding;
					finding.tool = item.value("tool", std::string());
					finding.toolVersion = item.value("version", std::string());
					finding.ruleId = item.value("rule", std::string());
					finding.ruleName = item.value("ruleName", std::string());
					finding.level = item.value("level", std::string());
					finding.message = item.value("message", std::string());
					finding.path = item.value("path", std::string());
					finding.line = item.value("line", 0);
					finding.column = item.value("column", 0);
					finding.endLine = item.value("endLine", 0);
					finding.helpUri = item.value("helpUri", std::string());
					finding.fix = item.value("fix", std::string());
					finding.suppressed = item.value("suppressed", false);
					findings.push_back(std::move(finding));
				}
				return findings;
			}
			catch (const std::exception&)
			{
				return std::nullopt;
			}
		}

		std::string ReadWholeFile(const fs::path& file, bool& ok)
		{
			std::ifstream stream(file, std::ios::binary);
			ok = stream.good();
			std::ostringstream content;
			content << stream.rdbuf();
			return content.str();
		}

		std::string HashOf(const std::string& text)
		{
			Sha256 hash;
			hash.Update(text);
			return hash.HexDigest();
		}

		void ReplaceAll(std::string& text, const std::string& from, const std::string& to)
		{
			if (from.empty())
			{
				return;
			}
			size_t position = 0;
			while ((position = text.find(from, position)) != std::string::npos)
			{
				text.replace(position, from.size(), to);
				position += to.size();
			}
		}

		// The arguments as one text, with the run's own paths (output file, scratch folder) taken out.
		std::string StableArguments(const AnalysisJob& job, const std::string& scratchFolder)
		{
			std::string joined;
			for (const std::string& argument : job.arguments)
			{
				std::string stable = argument;
				ReplaceAll(stable, job.outputFile, "<out>");
				ReplaceAll(stable, scratchFolder, "<scratch>");
				joined += stable;
				joined += '\n';
			}
			return joined;
		}

		bool IsOutsideRoot(const std::string& path)
		{
			return (path.empty() || path[0] == '/' || (path.size() > 1 && path[1] == ':'));
		}

		bool InRanges(const std::vector<std::pair<int, int>>& ranges, int line)
		{
			return std::any_of(ranges.begin(), ranges.end(), [line](const std::pair<int, int>& range) { return (line >= range.first && line <= range.second); });
		}

		// check id -> the SARIF rule name, for the findings that carry one.
		void CollectRuleNames(const std::vector<SarifFinding>& findings, const std::string& checkPrefix, std::map<std::string, std::string>& names)
		{
			for (const SarifFinding& finding : findings)
			{
				if (!finding.ruleName.empty())
				{
					names.emplace(checkPrefix + finding.ruleId, finding.ruleName);
				}
			}
		}

		// One provider on one file.
		struct Unit
		{
			size_t providerIndex = 0;
			std::string file;
			std::optional<AnalysisJob> job;
			std::string key;
			fs::path scratch;
			std::vector<StaticFinding> findings;
			std::map<std::string, std::string> ruleNames;
			bool cached = false;
			bool failed = false;
			bool skipped = false;
			std::string skipWhy;
		};
	}

	namespace
	{
		// A tool also reports what the compiler says. Compile errors mean the file could not be analysed with these flags
		// (often guessed ones): that is the file failing, not a bug in it. Plain compiler warnings are what every Visual
		// Studio build shows already, so they are left out. MSVC: C1xxx-C3xxx errors, C4xxx warnings, C6xxx/C26xxx/C28xxx
		// analysis; clang-tidy: clang-diagnostic-error, clang-diagnostic-<warning>.
		std::string FirstLines(const std::string& text, int count)
		{
			std::string result;
			std::size_t start = 0;
			for (int line = 0; line < count && start < text.size(); )
			{
				std::size_t end = text.find('\n', start);
				if (end == std::string::npos)
					end = text.size();
				std::string piece = text.substr(start, end - start);
				while (!piece.empty() && (piece.back() == '\r' || piece.back() == ' '))
					piece.pop_back();
				if (!piece.empty())
				{
					result += (result.empty() ? "" : " | ") + piece;
					++line;
				}
				start = end + 1;
			}
			return (result.size() > 400 ? result.substr(0, 400) + "..." : result);
		}

		std::string Shorten(const std::string& text, std::size_t most)
		{
			return (text.size() > most ? text.substr(0, most) + "..." : text);
		}

		std::string JoinArguments(const AnalysisJob& job)
		{
			std::string joined = job.program;
			for (const std::string& argument : job.arguments)
				joined += " " + argument;
			return joined;
		}

		bool IsCompileError(const SarifFinding& finding)
		{
			const std::string& rule = finding.ruleId;
			if (rule == "clang-diagnostic-error")
				return true;
			return (rule.size() == 5 && rule[0] == 'C' && rule[1] >= '1' && rule[1] <= '3' && std::isdigit(static_cast<unsigned char>(rule[2])) != 0);
		}

		bool IsCompilerWarning(const SarifFinding& finding)
		{
			const std::string& rule = finding.ruleId;
			if (rule.rfind("clang-diagnostic-", 0) == 0)
				return true;
			return (rule.size() == 5 && rule[0] == 'C' && rule[1] == '4');
		}

		// Keeps the analysis findings; returns the first compile error's text when there is one.
		std::string KeepAnalysisFindings(std::vector<SarifFinding>& findings)
		{
			std::string firstError;
			for (const SarifFinding& finding : findings)
				if (IsCompileError(finding) && firstError.empty())
					firstError = finding.message;
			findings.erase(std::remove_if(findings.begin(), findings.end(),
				[](const SarifFinding& finding) { return (IsCompileError(finding) || IsCompilerWarning(finding)); }), findings.end());
			return firstError;
		}
	}

	AnalysisCache::AnalysisCache(Database& database) : database(&database)
	{
	}

	std::unique_ptr<AnalysisCache> AnalysisCache::InMemory()
	{
		return std::unique_ptr<AnalysisCache>(new AnalysisCache());
	}

	void AnalysisCache::EnsureTable()
	{
		if (!tableReady)
		{
			database->ForThisThread().Execute("CREATE TABLE IF NOT EXISTS analysis_cache("
				"key TEXT PRIMARY KEY, findings TEXT NOT NULL, updated INTEGER NOT NULL);");
			tableReady = true;
		}
	}

	std::optional<std::vector<SarifFinding>> AnalysisCache::Get(const std::string& key)
	{
		if (database == nullptr)
		{
			std::lock_guard<std::mutex> lock(mutex);
			const auto found = memory.find(key);
			return ((found == memory.end()) ? std::nullopt : FindingsFromJson(found->second));
		}
		try
		{
			EnsureTable();
			Statement statement = database->ForThisThread().Prepare("SELECT findings FROM analysis_cache WHERE key = ?1;");
			statement.Bind(1, key);
			if (statement.Step())
			{
				return FindingsFromJson(statement.Text(0));
			}
		}
		catch (const DatabaseError&)
		{
		}
		return std::nullopt;
	}

	void AnalysisCache::Put(const std::string& key, const std::vector<SarifFinding>& findings)
	{
		const std::string json = FindingsToJson(findings);
		if (database == nullptr)
		{
			std::lock_guard<std::mutex> lock(mutex);
			memory[key] = json;
			return;
		}
		try
		{
			EnsureTable();
			Statement statement = database->ForThisThread().Prepare(
				"INSERT OR REPLACE INTO analysis_cache(key, findings, updated) VALUES(?1, ?2, ?3);");
			statement.Bind(1, key).Bind(2, json).Bind(3, static_cast<std::int64_t>(std::time(nullptr)));
			statement.Run();
		}
		catch (const DatabaseError&)
		{
		}
	}

	void AnalysisCache::Clear()
	{
		if (database == nullptr)
		{
			std::lock_guard<std::mutex> lock(mutex);
			memory.clear();
			return;
		}
		try
		{
			EnsureTable();
			database->ForThisThread().Execute("DELETE FROM analysis_cache;");
		}
		catch (const DatabaseError&)
		{
		}
	}

	AnalysisOutcome RunAnalysis(const AnalysisRequest& request, const std::vector<const AnalysisProvider*>& providers, AnalysisCache* cache,
		JobRunner runner)
	{
		const auto started = std::chrono::steady_clock::now();
		if (!runner)
		{
			runner = [](const AnalysisJob& job, std::chrono::seconds timeout)
			{
				return RunProcess(job.program, job.arguments, job.workingDirectory, {}, timeout, job.environment);
			};
		}
		AnalysisOutcome outcome;
		for (const AnalysisProvider* provider : providers)
		{
			AnalysisToolSummary summary;
			summary.id = provider->Id();
			summary.name = provider->Name();
			summary.version = provider->Tool().version;
			outcome.tools.push_back(std::move(summary));
		}
		const auto isCancelled = [&request] { return (request.cancelled && request.cancelled()); };

		// Jobs and cache keys first, on this thread; only the misses go to the workers.
		std::vector<Unit> units;
		for (size_t providerIndex = 0; providerIndex < providers.size(); ++providerIndex)
		{
			for (const std::string& file : request.files)
			{
				Unit unit;
				unit.providerIndex = providerIndex;
				unit.file = file;
				units.push_back(std::move(unit));
			}
		}
		const int total = static_cast<int>(units.size());
		std::atomic<int> finished{ 0 };
		const auto reportDone = [&]
		{
			const int doneCount = ++finished;   // the counter is copied; the callback runs with no lock held
			if (request.progress)
			{
				request.progress(doneCount, total);
			}
		};

		std::vector<size_t> pending;
		int unitNumber = 0;
		for (size_t index = 0; index < units.size(); ++index)
		{
			Unit& unit = units[index];
			if (isCancelled())
			{
				outcome.cancelled = true;
				break;
			}
			const AnalysisProvider& provider = *providers[unit.providerIndex];
			const std::string absolute = request.root + "/" + unit.file;
			const FileCommand* command = (request.db != nullptr) ? request.db->Find(absolute) : nullptr;
			if (command == nullptr)
			{
				unit.skipped = true;
				unit.skipWhy = "no compile command (a header is checked through the files that include it)";
				reportDone();
				continue;
			}
			std::string why;
			fs::path scratch;
			if (!request.scratchFolder.empty())
			{
				scratch = fs::path(request.scratchFolder) / std::to_string(unitNumber++);
				std::error_code error;
				fs::create_directories(scratch, error);
			}
			unit.scratch = scratch;
			unit.job = provider.BuildJob(*command, request.level, scratch.generic_string(), why);
			if (!unit.job)
			{
				unit.skipped = true;
				unit.skipWhy = why.empty() ? std::string("the tool cannot check this file") : why;
				reportDone();
				continue;
			}
			bool readable = false;
			const std::string content = ReadWholeFile(absolute, readable);
			if (!readable)
			{
				unit.skipped = true;
				unit.skipWhy = "cannot read the file";
				reportDone();
				continue;
			}
			unit.key = provider.CacheKey(request.level) + "|" + HashOf(StableArguments(*unit.job, scratch.generic_string())) + "|" + HashOf(content);
			if (cache != nullptr)
			{
				if (const auto hit = cache->Get(unit.key))
				{
					unit.cached = true;
					std::vector<SarifFinding> kept = *hit;
					if (const std::string error = KeepAnalysisFindings(kept); !error.empty())
					{
						unit.failed = true;
						unit.skipWhy = "could not be compiled with these flags: " + error;
					}
					unit.findings = ToStaticFindings(kept, provider.Id() + ":");
					CollectRuleNames(kept, provider.Id() + ":", unit.ruleNames);
					// Filtering happens below with the others.
					reportDone();
					continue;
				}
			}
			pending.push_back(index);
		}

		// Workers take the misses one by one.
		std::atomic<size_t> nextPending{ 0 };
		std::atomic<bool> stopped{ outcome.cancelled };
		const auto work = [&]
		{
			for (;;)
			{
				if (isCancelled())
				{
					stopped = true;
				}
				if (stopped)
				{
					return;
				}
				const size_t slot = nextPending++;
				if (slot >= pending.size())
				{
					return;
				}
				Unit& unit = units[pending[slot]];
				const AnalysisProvider& provider = *providers[unit.providerIndex];
				try
				{
					const ProcessResult result = runner(*unit.job, request.perFileTimeout);
					std::string outputText;
					bool outputMissing = false;
					if (!unit.job->outputFile.empty())
					{
						bool readable = false;
						outputText = ReadWholeFile(unit.job->outputFile, readable);
						outputMissing = !readable;
						std::error_code error;
						fs::remove(unit.job->outputFile, error);
					}
					const bool couldNotStart = (result.exitCode == -1 && result.output.empty() && !result.errors.empty());
					// A tool that writes its report to a file and wrote none did not analyse the file, whatever it printed
					// (cl prints "Command line error D8021" to stdout): that is a failure with its first words, never "0 findings".
					if (result.timedOut || couldNotStart || outputMissing)
					{
						unit.failed = true;
						const std::string said = FirstLines(result.output + (result.output.empty() ? "" : "\n") + result.errors, 3);
						unit.skipWhy = result.timedOut ? std::string("timed out") : couldNotStart ? ("could not start: " + said)
							: ("wrote no report" + (said.empty() ? std::string() : ": " + said));
						Log(LogLevel::Info, "Analysis: " + provider.Id() + " " + unit.file + " failed (" + unit.skipWhy + "); exit " +
							std::to_string(result.exitCode) + "; command: " + Shorten(JoinArguments(*unit.job), 900));
					}
					else
					{
						const std::vector<SarifFinding> read = provider.ReadOutput(result.output, outputText, request.root);
						Log(LogLevel::Debug, "Analysis: " + provider.Id() + " " + unit.file + ": exit " + std::to_string(result.exitCode) + ", report " +
							std::to_string(outputText.size()) + " bytes, " + std::to_string(read.size()) + " results; printed: " +
							FirstLines(result.output + "\n" + result.errors, 4) + "; report starts: " + Shorten(outputText, 700));
						if (cache != nullptr)
						{
							cache->Put(unit.key, read);
						}
						std::vector<SarifFinding> kept = read;
						if (const std::string error = KeepAnalysisFindings(kept); !error.empty())
						{
							unit.failed = true;
							unit.skipWhy = "could not be compiled with these flags: " + error;
						}
						unit.findings = ToStaticFindings(kept, provider.Id() + ":");
					CollectRuleNames(kept, provider.Id() + ":", unit.ruleNames);
					}
				}
				catch (const std::exception&)
				{
					unit.failed = true;
				}
				catch (...)
				{
					unit.failed = true;   // a thrown non-std type must not end the process from a worker thread
				}
				if (!unit.scratch.empty())
				{
					std::error_code error;
					fs::remove_all(unit.scratch, error);
				}
				reportDone();
			}
		};
		int workerCount = request.jobs;
		if (workerCount <= 0)
		{
			workerCount = std::max(1, static_cast<int>(std::thread::hardware_concurrency()) - 1);
		}
		workerCount = std::max(1, std::min(workerCount, static_cast<int>(pending.size())));
		if (!pending.empty())
		{
			std::vector<std::thread> workers;
			for (int worker = 1; worker < workerCount; ++worker)
			{
				workers.emplace_back(work);
			}
			work();
			for (std::thread& worker : workers)
			{
				worker.join();
			}
		}
		if (stopped)
		{
			outcome.cancelled = true;
		}

		// Merge in unit order, so the result does not depend on which thread was first.
		for (const Unit& unit : units)
		{
			AnalysisToolSummary& summary = outcome.tools[unit.providerIndex];
			if (unit.skipped)
			{
				summary.skipped.push_back(unit.file + ": " + unit.skipWhy);
				continue;
			}
			if (!unit.job)
			{
				continue;   // never reached: cancelled
			}
			if (unit.failed)
			{
				++summary.failed;
				summary.skipped.push_back(unit.file + ": " + (unit.skipWhy.empty() ? std::string("the tool did not finish (timed out or could not start)") : unit.skipWhy));
				continue;
			}
			++summary.files;
			outcome.ruleNames.insert(unit.ruleNames.begin(), unit.ruleNames.end());
			if (unit.cached)
			{
				++summary.cached;
			}
			for (const StaticFinding& finding : unit.findings)
			{
				if (IsOutsideRoot(finding.path))
				{
					continue;
				}
				if (!request.changedLines.empty())
				{
					const auto changed = request.changedLines.find(finding.path);
					if (changed == request.changedLines.end() || !InRanges(changed->second, finding.line))
					{
						continue;
					}
				}
				++summary.findings;
				outcome.findings.push_back(finding);
			}
		}
		std::stable_sort(outcome.findings.begin(), outcome.findings.end(), [](const StaticFinding& left, const StaticFinding& right)
		{
			if (left.path != right.path)
			{
				return (left.path < right.path);
			}
			if (left.line != right.line)
			{
				return (left.line < right.line);
			}
			return (left.check < right.check);
		});
		outcome.seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - started).count();
		return outcome;
	}

	void MergeAnalysisIntoRun(StaticRun& run, const AnalysisOutcome& outcome, const std::vector<const AnalysisProvider*>& providers)
	{
		run.findings.insert(run.findings.end(), outcome.findings.begin(), outcome.findings.end());
		for (const AnalysisToolSummary& tool : outcome.tools)
		{
			const std::string wildcard = tool.id + ":*";
			if (std::find(run.checks.begin(), run.checks.end(), wildcard) == run.checks.end())
			{
				run.checks.push_back(wildcard);
			}
		}
		std::vector<StaticCheck> announced;
		for (const StaticFinding& finding : outcome.findings)
		{
			const bool known = std::any_of(announced.begin(), announced.end(), [&](const StaticCheck& check) { return (check.id == finding.check); });
			if (known)
			{
				continue;
			}
			const size_t colon = finding.check.find(':');
			const std::string toolId = (colon == std::string::npos) ? std::string() : finding.check.substr(0, colon);
			StaticCheck check;
			check.id = finding.check;
			const std::string ruleId = (colon == std::string::npos) ? finding.check : finding.check.substr(colon + 1);
			const auto sarifName = outcome.ruleNames.find(finding.check);
			std::string ruleName = (sarifName != outcome.ruleNames.end()) ? sarifName->second : AnalysisRuleName(toolId, ruleId);
			if (ruleName.empty())
			{
				ruleName = ruleId;
			}
			// Every tool keeps its rule id beside the name, so a rule can still be searched for and looked up.
			const bool showId = (ruleName != ruleId);
			check.name = showId ? (ruleName + " (" + ruleId + ")") : ruleName;
			check.category = toolId;
			for (const AnalysisProvider* provider : providers)
			{
				if (provider->Id() == toolId)
				{
					check.category = provider->Name();
				}
			}
			check.level = 1;
			check.severity = finding.severity;
			announced.push_back(std::move(check));
		}
		RegisterRuleChecks(announced);
		for (const StaticCheck& check : announced)
		{
			const bool inRun = std::any_of(run.checkInfo.begin(), run.checkInfo.end(), [&](const StaticCheck& known) { return (known.id == check.id); });
			if (!inRun)
			{
				run.checkInfo.push_back(check);
			}
		}
	}

	TaskId StartAnalysisTask(TaskHub& hub, const std::string& title, AnalysisRequest request, std::vector<const AnalysisProvider*> providers,
		AnalysisCache* cache, std::function<void(AnalysisOutcome)> done)
	{
		return hub.Submit(title, TaskKind::Checks, [request = std::move(request), providers = std::move(providers), cache, done = std::move(done)](TaskContext& task)
		{
			const int total = static_cast<int>(request.files.size() * providers.size());
			task.Progress(0, total);
			AnalysisRequest mine = request;
			mine.cancelled = [&task, asked = request.cancelled]
			{
				if (task.ShouldPause() && !task.WaitWhilePaused())
				{
					return true;
				}
				return (task.Cancelled() || (asked && asked()));
			};
			mine.progress = [&task, asked = request.progress](int finished, int count)
			{
				task.Progress(finished, count);
				if (asked)
				{
					asked(finished, count);
				}
			};
			AnalysisOutcome outcome = RunAnalysis(mine, providers, cache);
			if (done)
			{
				done(std::move(outcome));
			}
		},
		SubmitOptions{ TaskLane::Background, std::string(), 0.0, true, ActionSource::Person });
	}
}

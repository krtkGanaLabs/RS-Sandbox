#include "RedSquirrelTriageJob.h"

#include <chrono>
#include <fstream>
#include <sstream>

#include "RedSquirrelAgentBranch.h"
#include "RedSquirrelAgentPacket.h"
#include "RedSquirrelIds.h"
#include "RedSquirrelPaths.h"
#include "RedSquirrelTriageSources.h"

namespace redsquirrel
{
	using Json = nlohmann::json;

	struct TriageJobState
	{
		TriageJobConfig config;
		std::mutex lock;
		std::shared_ptr<const TriageResult> result;
		// Working data of the steps, used on the thread of Advance only.
		NightlyReport report;
		std::vector<NightlyReport> older;
		TriageReaders readers;
		std::vector<TriageFailure> failures;
		std::vector<TriageHistoryRun> history;
		TriageResult working;
	};

	std::shared_ptr<const TriageResult> TriageJobHandle::Result() const
	{
		if (!state)
			return nullptr;
		std::lock_guard<std::mutex> guard(state->lock);
		return state->result;
	}

	std::vector<std::string> TriageStepTitles()
	{
		return { "Read the report", "Collect evidence", "Group failures", "Check known flaky", "Suspect commits", "Draft bug reports" };
	}

	std::string TriageJobTitle(const std::string& reportStarted)
	{
		return "Triage Nightly " + reportStarted;
	}

	std::string TriageReportProblem(const std::filesystem::path& storeRoot, int reportSeq, NightlyReport* report)
	{
		const std::vector<NightlyReport> kept = NightlyStore(storeRoot).Load();   // newest first
		if (kept.empty())
			return "There is no Nightly report yet.";
		for (const NightlyReport& each : kept)
			if (reportSeq == 0 || each.seq == reportSeq)
			{
				if (report != nullptr)
					*report = each;
				return (each.FailedCount() > 0 ? std::string() : "The Nightly report of " + each.started + " has no failed test.");
			}
		return "There is no Nightly report number " + std::to_string(reportSeq) + ".";
	}

	namespace
	{
		std::string Short(const std::string& sha)
		{
			return sha.substr(0, 7);
		}

		long long Millis(std::chrono::steady_clock::time_point since)
		{
			return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - since).count();
		}

		AgentJobFinding FindingOf(const TriageGroup& group, int rank)
		{
			AgentJobFinding finding("triage", group.file, group.line, (group.flaky ? "note" : "error"), group.Title());
			finding.id = "triage@" + group.test;
			finding.evidence = group.message.substr(0, group.message.find('\n'));
			finding.source = "rules";
			finding.explainedBy = "rules";
			finding.confidence = (group.suspects.empty() ? "low" : "medium");
			finding.rank = rank;
			finding.symbol = group.test;
			return finding;
		}
	}

	TriageJobHandle MakeTriageJob(const TriageJobConfig& config)
	{
		TriageJobHandle handle;
		NightlyReport chosen;
		if (config.report)
		{
			chosen = *config.report;
			if (chosen.FailedCount() == 0)
			{
				handle.error = "The Nightly report of " + chosen.started + " has no failed test.";
				return handle;
			}
		}
		else if (const std::string problem = TriageReportProblem(config.storeRoot, config.reportSeq, &chosen); !problem.empty())
		{
			handle.error = problem;
			return handle;
		}
		const std::string title = TriageJobTitle(chosen.started);
		AgentPacket packet;
		packet.jobKind = AgentJobKind::Review;
		packet.taskTitle = title;
		packet.origin.repository = config.repositoryName;
		packet.contextMarkdown = "Triage of the Nightly report of " + chosen.started + ": " + std::to_string(chosen.FailedCount()) + " failed tests.";
		packet.limits.maxSteps = 8;
		packet.limits.tokenBudget = 20000;
		FinishAgentPacket(packet);
		handle.id = AgentSlug(title) + "-" + AgentNewId(packet.contentId + chosen.started + title);

		AgentJobRunSetup setup;
		setup.meta.id = handle.id;
		setup.meta.title = title;
		setup.meta.kind = "review";
		setup.meta.preset = kTriagePreset;
		setup.meta.packetId = packet.contentId;
		setup.meta.executor = "local";
		setup.meta.repo = (config.repoRoot.empty() ? std::string() : AgentRepoKey(config.repoRoot));
		setup.meta.started = NowUtc();
		setup.meta.budget = AgentJobBudget::ForKind("review");
		setup.dataFolder = config.dataFolder;
		setup.script.kind = "review";
		setup.script.toolsJob = true;
		setup.script.collectNode = true;
		setup.script.noTokens = true;
		setup.script.stepMillis = 0;
		setup.script.model = "rules";
		for (const std::string& step : TriageStepTitles())
			setup.script.steps.push_back({ step, "", "" });
		setup.stepMillisNow = config.stepMillisNow;

		handle.state = std::make_shared<TriageJobState>();
		handle.state->config = config;
		handle.state->report = chosen;
		handle.state->readers = TriageFileReaders(config.storeRoot);
		const std::shared_ptr<TriageJobState> state = handle.state;
		const auto holder = std::make_shared<std::weak_ptr<AgentJobRun>>();

		setup.doStep = [state, holder](int index, std::string&) -> std::string
		{
			const std::shared_ptr<AgentJobRun> run = holder->lock();
			if (!run)
				return "The job is gone";
			const std::vector<std::string> titles = TriageStepTitles();
			const std::string step = titles[static_cast<std::size_t>(index)];
			const auto started = std::chrono::steady_clock::now();
			std::string tool;
			std::string inputs;
			std::string result;
			switch (index)
			{
			case 0:
			{
				tool = "nightly.report";
				const std::vector<NightlyReport> kept = NightlyStore(state->config.storeRoot).Load();
				bool after = false;
				for (const NightlyReport& each : kept)
				{
					if (after)
						state->older.push_back(each);
					else if (each.seq == state->report.seq)
						after = true;
				}
				inputs = "report " + state->report.started;
				result = state->report.overall + ", " + std::to_string(state->report.FailedCount()) + " failed tests, commit "
					+ (state->report.commit.empty() ? std::string("not recorded") : Short(state->report.commit));
				break;
			}
			case 1:
			{
				tool = "nightly.log";
				state->failures = TriageCollect(state->report, state->readers);
				int withBlock = 0;
				int shots = 0;
				for (const TriageFailure& failure : state->failures)
				{
					withBlock += (failure.Location().empty() ? 0 : 1);
					shots += static_cast<int>(failure.screenshots.size());
				}
				inputs = std::to_string(state->failures.size()) + " failed tests";
				result = std::to_string(withBlock) + " with an assert location, " + std::to_string(shots) + (shots == 1 ? " screenshot" : " screenshots");
				break;
			}
			case 2:
			{
				tool = "triage.group";
				state->working.groups = TriageGroupFailures(state->failures);
				state->working.failures = static_cast<int>(state->failures.size());
				state->working.reportStarted = state->report.started;
				state->working.reportSeq = state->report.seq;
				state->working.commit = state->report.commit;
				inputs = std::to_string(state->failures.size()) + " failures";
				result = std::to_string(state->working.groups.size()) + (state->working.groups.size() == 1 ? " group" : " groups");
				break;
			}
			case 3:
			{
				tool = "nightly.history";
				state->history = TriageHistory(state->older, state->readers);
				TriageMarkFlaky(state->working.groups, state->history);
				inputs = std::to_string(state->older.size()) + " older reports";
				result = std::to_string(state->working.FlakyCount()) + " known flaky";
				break;
			}
			case 4:
			{
				tool = "git.log";
				if (const TriageHistoryRun* green = TriageLastGreen(state->history))
				{
					state->working.greenStarted = green->started;
					state->working.greenCommit = green->commit;
				}
				if (state->working.greenCommit.empty() || state->working.commit.empty() || state->config.repoRoot.empty())
				{
					inputs = "no range";
					result = (state->working.greenCommit.empty() ? "no green report with a commit before this one: no suspects" : "no commit recorded or no repository: no suspects");
					break;
				}
				const std::vector<TriageCommit> commits = TriageGitCommits(state->config.repoRoot, state->working.greenCommit, state->working.commit);
				state->working.commitsScanned = static_cast<int>(commits.size());
				TriageAddSuspects(state->working.groups, commits);
				inputs = Short(state->working.greenCommit) + ".." + Short(state->working.commit);
				result = std::to_string(commits.size()) + (commits.size() == 1 ? " commit" : " commits") + " in range";
				break;
			}
			default:
			{
				tool = "triage.draft";
				TriageContext context;
				context.reportStarted = state->working.reportStarted;
				context.commit = state->working.commit;
				context.greenStarted = state->working.greenStarted;
				context.greenCommit = state->working.greenCommit;
				TriageDraftAll(state->working.groups, context);
				inputs = std::to_string(state->working.groups.size()) + " groups";
				result = std::to_string(state->working.groups.size()) + (state->working.groups.size() == 1 ? " draft" : " drafts");
				break;
			}
			}
			run->AddToolEntry(step, tool, "read", "allowed", std::string(), inputs, result, Millis(started));
			return std::string();
		};
		setup.collect = [state](std::vector<AgentJobFinding>& findings, std::string& note) -> std::string
		{
			auto result = std::make_shared<TriageResult>(state->working);
			int rank = 0;
			for (const TriageGroup& group : result->groups)
				findings.push_back(FindingOf(group, ++rank));
			note = result->Summary();
			{
				std::lock_guard<std::mutex> guard(state->lock);
				state->result = result;
			}
			return note;
		};
		const std::function<void(const AgentJobMeta&)> after = config.onEnd;
		const std::filesystem::path dataFolder = config.dataFolder;
		const std::string id = handle.id;
		setup.onEnd = [state, dataFolder, id, after](const AgentJobMeta& meta)
		{
			std::shared_ptr<const TriageResult> result;
			{
				std::lock_guard<std::mutex> guard(state->lock);
				result = state->result;
			}
			if (result)
				TriageJobSaveResult(dataFolder, id, *result);
			if (after)
				after(meta);
		};
		handle.run = std::make_shared<AgentJobRun>(std::move(setup));
		*holder = handle.run;
		return handle;
	}

	bool TriageJobSaveResult(const std::filesystem::path& dataFolder, const std::string& id, const TriageResult& result)
	{
		const std::filesystem::path folder = AgentJobFolder(dataFolder, id);
		std::error_code error;
		std::filesystem::create_directories(folder, error);
		const std::filesystem::path temporary = folder / "triage.json.tmp";
		{
			std::ofstream output(temporary, std::ios::binary);
			if (!output)
				return false;
			output << TriageResultToJson(result).dump(2);
		}
		std::filesystem::rename(temporary, folder / "triage.json", error);
		return !error;
	}

	std::shared_ptr<const TriageResult> TriageJobLoadResult(const std::filesystem::path& dataFolder, const std::string& id)
	{
		std::ifstream input(AgentJobFolder(dataFolder, id) / "triage.json", std::ios::binary);
		if (!input)
			return nullptr;
		std::stringstream text;
		text << input.rdbuf();
		const Json json = Json::parse(text.str(), nullptr, false);
		if (!json.is_object())
			return nullptr;
		return std::make_shared<const TriageResult>(TriageResultFromJson(json));
	}
}

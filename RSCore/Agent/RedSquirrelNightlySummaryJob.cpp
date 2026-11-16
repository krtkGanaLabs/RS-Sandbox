#include "RedSquirrelNightlySummaryJob.h"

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

	struct NightlySummaryJobState
	{
		NightlySummaryJobConfig config;
		std::mutex lock;
		std::shared_ptr<const NightlySummary> result;
		// Working data of the steps, used on the thread of Advance only.
		NightlyReport report;
		std::vector<NightlyReport> older;
		TriageReaders readers;
		NightlySummaryWork work;
		NightlySummary working;
	};

	std::shared_ptr<const NightlySummary> NightlySummaryJobHandle::Result() const
	{
		if (!state)
			return nullptr;
		std::lock_guard<std::mutex> guard(state->lock);
		return state->result;
	}

	std::vector<std::string> NightlySummaryStepTitles()
	{
		return { "Read the reports", "Group failures", "Compare the nights", "Check timings", "Count commits", "Write the summary" };
	}

	std::string NightlySummaryJobTitle(const std::string& reportStarted)
	{
		return "Nightly summary " + reportStarted;
	}

	std::string NightlySummaryReportProblem(const std::filesystem::path& storeRoot, int reportSeq, NightlyReport* report)
	{
		const std::vector<NightlyReport> kept = NightlyStore(storeRoot).Load();   // newest first
		if (kept.empty())
			return "There is no Nightly report yet.";
		for (const NightlyReport& each : kept)
			if (reportSeq == 0 || each.seq == reportSeq)
			{
				if (report != nullptr)
					*report = each;
				return std::string();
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
	}

	NightlySummaryJobHandle MakeNightlySummaryJob(const NightlySummaryJobConfig& config)
	{
		NightlySummaryJobHandle handle;
		NightlyReport chosen;
		if (config.report)
			chosen = *config.report;
		else if (const std::string problem = NightlySummaryReportProblem(config.storeRoot, config.reportSeq, &chosen); !problem.empty())
		{
			handle.error = problem;
			return handle;
		}
		const std::string title = NightlySummaryJobTitle(chosen.started);
		AgentPacket packet;
		packet.jobKind = AgentJobKind::Review;
		packet.taskTitle = title;
		packet.origin.repository = config.repositoryName;
		packet.contextMarkdown = "Summary of the Nightly report of " + chosen.started + " (" + chosen.overall + ") and the reports before it.";
		packet.limits.maxSteps = 8;
		packet.limits.tokenBudget = 20000;
		FinishAgentPacket(packet);
		handle.id = AgentSlug(title) + "-" + AgentNewId(packet.contentId + chosen.started + title);

		AgentJobRunSetup setup;
		setup.meta.id = handle.id;
		setup.meta.title = title;
		setup.meta.kind = "review";
		setup.meta.preset = kNightlySummaryPreset;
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
		for (const std::string& step : NightlySummaryStepTitles())
			setup.script.steps.push_back({ step, "", "" });
		setup.stepMillisNow = config.stepMillisNow;

		handle.state = std::make_shared<NightlySummaryJobState>();
		handle.state->config = config;
		handle.state->report = chosen;
		handle.state->readers = TriageFileReaders(config.storeRoot);
		const std::shared_ptr<NightlySummaryJobState> state = handle.state;
		const auto holder = std::make_shared<std::weak_ptr<AgentJobRun>>();

		setup.doStep = [state, holder](int index, std::string&) -> std::string
		{
			const std::shared_ptr<AgentJobRun> run = holder->lock();
			if (!run)
				return "The job is gone";
			const std::vector<std::string> titles = NightlySummaryStepTitles();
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
				result = state->report.overall + ", " + std::to_string(state->report.FailedCount()) + " failed tests, " + std::to_string(state->older.size()) + " older reports, commit "
					+ (state->report.commit.empty() ? std::string("not recorded") : Short(state->report.commit));
				break;
			}
			case 1:
			{
				tool = "triage.group";
				NightlySummaryGroup(state->working, state->work, state->report, state->readers);
				inputs = std::to_string(state->working.failures) + " failures";
				result = std::to_string(state->working.groups) + (state->working.groups == 1 ? " group" : " groups");
				break;
			}
			case 2:
			{
				tool = "nightly.history";
				NightlySummaryCompare(state->working, state->work, state->report, state->older, state->readers);
				inputs = std::to_string(state->older.size()) + " older reports";
				result = std::to_string(state->working.newFailures.size()) + " new, " + std::to_string(state->working.fixed.size()) + " fixed, "
					+ std::to_string(state->working.stillFailing.size()) + " still failing, " + std::to_string(state->working.flaky.size()) + " flaky";
				break;
			}
			case 3:
			{
				tool = "nightly.timings";
				NightlySummaryTimings(state->working, state->report, state->older);
				inputs = "last " + std::to_string(state->working.timingReports) + " reports";
				result = (state->working.hasTimings ? std::to_string(state->working.changes.size()) + " timing changes over 20 %" : std::string("no timings in these reports"));
				break;
			}
			case 4:
			{
				tool = "git.log";
				const std::filesystem::path repoRoot = state->config.repoRoot;
				NightlySummaryCommits(state->working, state->work, state->report, state->older, repoRoot.empty() ? std::function<std::vector<TriageCommit>(const std::string&, const std::string&)>()
					: std::function<std::vector<TriageCommit>(const std::string&, const std::string&)>([repoRoot](const std::string& from, const std::string& to) { return TriageGitCommits(repoRoot, from, to); }));
				if (state->working.rangeCommit.empty() || state->report.commit.empty() || state->working.commitsInRange < 0)
				{
					inputs = "no range";
					result = "commits not known (no commit recorded, no earlier report, or no repository)";
				}
				else
				{
					inputs = Short(state->working.rangeCommit) + ".." + Short(state->report.commit);
					result = std::to_string(state->working.commitsInRange) + (state->working.commitsInRange == 1 ? " commit" : " commits") + " in range";
				}
				break;
			}
			default:
			{
				tool = "summary.write";
				inputs = "headline " + state->working.Headline();
				result = std::to_string(state->working.Markdown().size()) + " characters of markdown";
				break;
			}
			}
			run->AddToolEntry(step, tool, "read", "allowed", std::string(), inputs, result, Millis(started));
			return std::string();
		};
		setup.collect = [state](std::vector<AgentJobFinding>&, std::string& note) -> std::string
		{
			auto result = std::make_shared<NightlySummary>(state->working);
			note = result->Headline();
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
			std::shared_ptr<const NightlySummary> result;
			{
				std::lock_guard<std::mutex> guard(state->lock);
				result = state->result;
			}
			if (result)
				NightlySummaryJobSaveResult(dataFolder, id, *result);
			if (after)
				after(meta);
		};
		handle.run = std::make_shared<AgentJobRun>(std::move(setup));
		*holder = handle.run;
		return handle;
	}

	bool NightlySummaryJobSaveResult(const std::filesystem::path& dataFolder, const std::string& id, const NightlySummary& result)
	{
		const std::filesystem::path folder = AgentJobFolder(dataFolder, id);
		std::error_code error;
		std::filesystem::create_directories(folder, error);
		const std::filesystem::path temporary = folder / "nightlysummary.json.tmp";
		{
			std::ofstream output(temporary, std::ios::binary);
			if (!output)
				return false;
			output << NightlySummaryToJson(result).dump(2);
		}
		std::filesystem::rename(temporary, folder / "nightlysummary.json", error);
		return !error;
	}

	std::shared_ptr<const NightlySummary> NightlySummaryJobLoadResult(const std::filesystem::path& dataFolder, const std::string& id)
	{
		std::ifstream input(AgentJobFolder(dataFolder, id) / "nightlysummary.json", std::ios::binary);
		if (!input)
			return nullptr;
		std::stringstream text;
		text << input.rdbuf();
		const Json json = Json::parse(text.str(), nullptr, false);
		if (!json.is_object())
			return nullptr;
		return std::make_shared<const NightlySummary>(NightlySummaryFromJson(json));
	}
}

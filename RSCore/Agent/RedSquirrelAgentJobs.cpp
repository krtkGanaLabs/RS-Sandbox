#include "RedSquirrelAgentJobs.h"
#include "RedSquirrelActionLog.h"

#include <algorithm>
#include <cctype>
#include <fstream>
#include <sstream>

#include "RedSquirrelAgentContext.h"
#include "RedSquirrelIds.h"
#include "RedSquirrelPaths.h"
#include "RedSquirrelUserData.h"
#include "RedSquirrelUtf8.h"

namespace redsquirrel
{
	using Json = nlohmann::json;

	namespace
	{
		constexpr std::size_t kClipBytes = 200;

		std::string ReadText(const std::filesystem::path& file)
		{
			std::ifstream stream(file, std::ios::binary);
			if (!stream)
				return std::string();
			std::ostringstream text;
			text << stream.rdbuf();
			return text.str();
		}

		Json ReadJson(const std::filesystem::path& file)
		{
			const std::string text = ReadText(file);
			if (text.empty())
				return Json();
			return Json::parse(text, nullptr, false);
		}

		bool Write(const std::filesystem::path& file, const Json& json, std::string& error)
		{
			const ActionQuietScope housekeeping;   // a save of the app's own data: kept in the action log at detail level
			return WriteFileAtomic(file, json.dump(1) + "\n", error, false, false);   // rewritten after every step: no flush to the disk
		}

		Json BudgetToJson(const AgentJobBudget& budget)
		{
			return { { "steps", { { "limit", budget.stepsLimit }, { "used", budget.stepsUsed } } },
				{ "minutes", { { "limit", budget.minutesLimit }, { "used", budget.minutesUsed } } },
				{ "tokens", { { "limit", budget.tokensLimit }, { "used", budget.tokensUsed } } } };
		}

		void BudgetFromJson(const Json& json, AgentJobBudget& budget)
		{
			if (!json.is_object())
				return;
			if (json.contains("steps") && json["steps"].is_object())
			{
				budget.stepsLimit = json["steps"].value("limit", budget.stepsLimit);
				budget.stepsUsed = json["steps"].value("used", 0);
			}
			if (json.contains("minutes") && json["minutes"].is_object())
			{
				budget.minutesLimit = json["minutes"].value("limit", budget.minutesLimit);
				budget.minutesUsed = json["minutes"].value("used", 0.0);
			}
			if (json.contains("tokens") && json["tokens"].is_object())
			{
				budget.tokensLimit = json["tokens"].value("limit", budget.tokensLimit);
				budget.tokensUsed = json["tokens"].value("used", 0);
			}
		}

		std::string Number(double value)
		{
			std::ostringstream text;
			text.precision(1);
			text << std::fixed << value;
			return text.str();
		}
	}

	// ---- budget -----------------------------------------------------------------------------------------------------------------

	AgentJobBudget AgentJobBudget::ForKind(const std::string& kind)
	{
		AgentJobBudget budget;
		if (kind == "review")
		{
			budget.stepsLimit = 8;
			budget.minutesLimit = 10;
			budget.tokensLimit = 20000;
		}
		return budget;
	}

	std::string AgentJobBudget::Exhausted() const
	{
		if (stepsUsed >= stepsLimit)
			return "steps";
		if (minutesUsed >= static_cast<double>(minutesLimit))
			return "minutes";
		if (tokensUsed >= tokensLimit)
			return "tokens";
		return std::string();
	}

	std::string AgentJobBudget::Summary() const
	{
		return (std::to_string(stepsUsed) + " of " + std::to_string(stepsLimit) + " steps, " + Number(minutesUsed) + " of " + std::to_string(minutesLimit)
			+ " min, " + std::to_string(tokensUsed) + " of " + std::to_string(tokensLimit) + " tokens");
	}

	std::string AgentJobMeta::StopReason() const
	{
		static const std::string prefix = "Budget reached: ";
		if (status == "Stopped" && endReason.rfind(prefix, 0) == 0)
			return endReason.substr(prefix.size());
		return "none";
	}

	// ---- json -------------------------------------------------------------------------------------------------------------------

	Json AgentJobMetaToJson(const AgentJobMeta& meta)
	{
		return { { "version", meta.version }, { "id", meta.id }, { "title", meta.title }, { "kind", meta.kind }, { "preset", meta.preset },
			{ "packet_id", meta.packetId }, { "executor", meta.executor }, { "status", meta.status }, { "end_reason", meta.endReason },
			{ "budget", BudgetToJson(meta.budget) }, { "started", meta.started }, { "ended", meta.ended }, { "repo", meta.repo }, { "branch", meta.branch },
			{ "mode", meta.mode }, { "confirms_asked", meta.confirmsAsked } };
	}

	bool AgentJobMetaFromJson(const Json& json, AgentJobMeta& meta)
	{
		if (!json.is_object() || !json.contains("id") || !json["id"].is_string() || json["id"].get<std::string>().empty())
			return false;
		const auto text = [&json](const char* name) { return (json.contains(name) && json[name].is_string() ? json[name].get<std::string>() : std::string()); };
		meta = AgentJobMeta();
		meta.version = json.value("version", 1);
		meta.id = text("id");
		meta.title = text("title");
		meta.kind = (text("kind") == "review" ? "review" : "task");
		meta.preset = text("preset");
		meta.packetId = text("packet_id");
		meta.executor = text("executor");
		meta.status = text("status");
		meta.endReason = text("end_reason");
		meta.started = text("started");
		meta.ended = text("ended");
		meta.repo = text("repo");
		meta.branch = text("branch");
		meta.mode = AgentTaskModeName(AgentTaskModeFromText(text("mode")));
		meta.confirmsAsked = (json.contains("confirms_asked") && json["confirms_asked"].is_number_integer() ? (std::max)(json["confirms_asked"].get<int>(), 0) : 0);
		meta.budget = AgentJobBudget::ForKind(meta.kind);
		if (json.contains("budget"))
			BudgetFromJson(json["budget"], meta.budget);
		if (meta.status != "Running" && meta.status != "Waiting for you" && meta.status != "Done" && meta.status != "Failed" && meta.status != "Stopped")
			meta.status = "Stopped";
		return true;
	}

	Json AgentJobEntryToJson(const AgentJobEntry& entry)
	{
		Json json = { { "n", entry.n }, { "time", entry.time }, { "step", entry.step }, { "tool", entry.tool }, { "inputs", entry.inputs }, { "result", entry.result },
			{ "model", entry.model }, { "tokens", entry.tokens }, { "duration_ms", entry.durationMs }, { "state", entry.state } };
		if (entry.IsToolCall())
		{
			json["class"] = entry.cls;
			json["outcome"] = entry.outcome;
			json["reason"] = entry.reason;
		}
		if (entry.depth > 0)
		{
			json["parent"] = entry.parent;
			json["depth"] = entry.depth;
		}
		return json;
	}

	AgentJobEntry AgentJobEntryFromJson(const Json& json)
	{
		AgentJobEntry entry;
		if (!json.is_object())
			return entry;
		const auto text = [&json](const char* name) { return (json.contains(name) && json[name].is_string() ? json[name].get<std::string>() : std::string()); };
		entry.n = json.value("n", 0);
		entry.time = text("time");
		entry.step = text("step");
		entry.tool = text("tool");
		entry.inputs = text("inputs");
		entry.result = text("result");
		entry.model = text("model");
		entry.tokens = json.value("tokens", 0);
		entry.durationMs = json.value("duration_ms", 0LL);
		entry.state = text("state").empty() ? "done" : text("state");
		entry.cls = text("class");
		entry.outcome = text("outcome");
		entry.reason = text("reason");
		entry.parent = json.value("parent", 0);
		entry.depth = json.value("depth", 0);
		return entry;
	}

	std::string AgentJobClip(const std::string& text)
	{
		return Utf8Prefix(ValidUtf8(RedactSecrets(text)), kClipBytes);
	}

	// ---- the files --------------------------------------------------------------------------------------------------------------

	std::filesystem::path AgentJobsFolder(const std::filesystem::path& dataFolder)
	{
		return (dataFolder / "jobs");
	}

	std::filesystem::path AgentJobFolder(const std::filesystem::path& dataFolder, const std::string& id)
	{
		return (AgentJobsFolder(dataFolder) / id);
	}

	bool AgentJobSaveMeta(const std::filesystem::path& dataFolder, const AgentJobMeta& meta, std::string& error)
	{
		return Write(AgentJobFolder(dataFolder, meta.id) / "job.json", AgentJobMetaToJson(meta), error);
	}

	bool AgentJobSaveJournal(const std::filesystem::path& dataFolder, const std::string& id, const std::vector<AgentJobEntry>& journal, std::string& error)
	{
		Json entries = Json::array();
		for (const AgentJobEntry& entry : journal)
			entries.push_back(AgentJobEntryToJson(entry));
		return Write(AgentJobFolder(dataFolder, id) / "journal.json", { { "version", 1 }, { "job", id }, { "entries", entries } }, error);
	}

	bool AgentJobSaveFindings(const std::filesystem::path& dataFolder, const std::string& id, const std::vector<AgentJobFinding>& findings, std::string& error,
		const std::string& note)
	{
		Json list = Json::array();
		for (const AgentJobFinding& finding : findings)
			list.push_back({ { "check", finding.check }, { "path", finding.path }, { "line", finding.line }, { "severity", finding.severity }, { "text", finding.text },
				{ "id", finding.id }, { "evidence", finding.evidence }, { "source", finding.source }, { "explained_by", finding.explainedBy },
				{ "confidence", finding.confidence }, { "rank", finding.rank }, { "symbol", finding.symbol }, { "also_seen_by", finding.alsoSeenBy } });
		return Write(AgentJobFolder(dataFolder, id) / "result.json", { { "version", 1 }, { "job", id }, { "findings", list }, { "note", note } }, error);
	}

	std::string AgentJobLoadResultNote(const std::filesystem::path& dataFolder, const std::string& id)
	{
		const Json json = ReadJson(AgentJobFolder(dataFolder, id) / "result.json");
		return (json.is_object() ? json.value("note", std::string()) : std::string());
	}

	std::vector<AgentJobEntry> AgentJobLoadJournal(const std::filesystem::path& dataFolder, const std::string& id)
	{
		std::vector<AgentJobEntry> journal;
		const Json json = ReadJson(AgentJobFolder(dataFolder, id) / "journal.json");
		if (json.is_object() && json.contains("entries") && json["entries"].is_array())
			for (const Json& item : json["entries"])
				journal.push_back(AgentJobEntryFromJson(item));
		return journal;
	}

	std::vector<AgentJobFinding> AgentJobLoadFindings(const std::filesystem::path& dataFolder, const std::string& id)
	{
		std::vector<AgentJobFinding> findings;
		const Json json = ReadJson(AgentJobFolder(dataFolder, id) / "result.json");
		if (json.is_object() && json.contains("findings") && json["findings"].is_array())
			for (const Json& item : json["findings"])
				if (item.is_object())
				{
					AgentJobFinding finding{ item.value("check", std::string()), item.value("path", std::string()), item.value("line", 0),
						item.value("severity", std::string()), item.value("text", std::string()) };
					finding.id = item.value("id", std::string());
					finding.evidence = item.value("evidence", std::string());
					finding.source = item.value("source", std::string());
					finding.explainedBy = item.value("explained_by", std::string());
					finding.confidence = item.value("confidence", std::string());
					finding.rank = item.value("rank", 0);
					finding.symbol = item.value("symbol", std::string());
					if (item.contains("also_seen_by") && item["also_seen_by"].is_array())
						for (const Json& other : item["also_seen_by"])
							if (other.is_string())
								finding.alsoSeenBy.push_back(other.get<std::string>());
					findings.push_back(std::move(finding));
				}
		return findings;
	}

	std::vector<AgentJobMeta> AgentJobLoadAll(const std::filesystem::path& dataFolder)
	{
		std::vector<AgentJobMeta> jobs;
		std::error_code error;
		for (std::filesystem::directory_iterator it(AgentJobsFolder(dataFolder), error), end; !error && it != end; it.increment(error))
		{
			AgentJobMeta meta;
			if (it->is_directory(error) && AgentJobMetaFromJson(ReadJson(it->path() / "job.json"), meta))
				jobs.push_back(std::move(meta));
		}
		std::sort(jobs.begin(), jobs.end(), [](const AgentJobMeta& left, const AgentJobMeta& right)
			{ return (left.started != right.started ? left.started < right.started : left.id < right.id); });
		return jobs;
	}

	std::vector<std::string> AgentJobsMarkStopped(const std::filesystem::path& dataFolder)
	{
		std::vector<std::string> rewritten;
		for (AgentJobMeta& meta : AgentJobLoadAll(dataFolder))
		{
			if (!meta.Active())
				continue;
			meta.status = "Stopped";
			meta.endReason = "Stopped (app closed)";
			if (meta.ended.empty())
				meta.ended = NowUtc();
			std::string error;
			if (AgentJobSaveMeta(dataFolder, meta, error))
				rewritten.push_back(meta.id);
		}
		return rewritten;
	}

	const char* AgentTaskModeName(AgentTaskMode mode)
	{
		return (mode == AgentTaskMode::Auto ? "auto" : "step");
	}

	AgentTaskMode AgentTaskModeFromText(const std::string& text, AgentTaskMode fallback)
	{
		std::string lower;
		for (const char letter : text)
			lower += static_cast<char>(std::tolower(static_cast<unsigned char>(letter)));
		if (lower == "auto")
			return AgentTaskMode::Auto;
		if (lower == "step")
			return AgentTaskMode::Step;
		return fallback;
	}

	std::string AgentWaitingReason(const AgentJobMeta& meta, bool escalation, bool approval, bool confirmCard)
	{
		if (meta.status == "Waiting for you")
		{
			if (approval)
				return (confirmCard ? "merge_confirm" : "approval");
			if (escalation)
				return "escalation";
			return "step_confirm";
		}
		if (meta.Over() && meta.StopReason() != "none")
			return "budget";
		return "none";
	}

	AgentConfirmPhase AgentConfirmCardPhase(const AgentJobMeta& meta, bool asksSomethingElse)
	{
		if (meta.Over() || asksSomethingElse)
			return AgentConfirmPhase::None;
		return (meta.status == "Waiting for you") ? AgentConfirmPhase::Paused : AgentConfirmPhase::Running;
	}

	std::string AgentJobRefusal(const std::vector<AgentJobMeta>& jobs, const std::string& kind, const std::string& repo)
	{
		if (kind != "task")
			return std::string();
		for (const AgentJobMeta& other : jobs)
			if (other.IsTask() && other.Active() && other.repo == repo)
				return "A Task job is already running on this repo (" + other.title + "). Finish or stop it first.";
		return std::string();
	}
}

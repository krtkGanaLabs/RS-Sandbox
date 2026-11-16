#include "RedSquirrelTriageEval.h"

#include <algorithm>
#include <fstream>
#include <memory>
#include <sstream>

#include "RedSquirrelPaths.h"

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#endif

namespace redsquirrel
{
	using Json = nlohmann::json;

	namespace
	{
		std::filesystem::path ProgramFolder()
		{
#ifdef _WIN32
			wchar_t path[MAX_PATH] = {};
			const DWORD length = GetModuleFileNameW(nullptr, path, MAX_PATH);
			return (length > 0 ? std::filesystem::path(path).parent_path() : std::filesystem::path());
#else
			std::error_code error;
			const std::filesystem::path self = std::filesystem::read_symlink("/proc/self/exe", error);
			return (error ? std::filesystem::path() : self.parent_path());
#endif
		}

		std::vector<std::string> StringsOf(const Json& json)
		{
			std::vector<std::string> result;
			if (json.is_array())
				for (const Json& item : json)
					if (item.is_string())
						result.push_back(item.get<std::string>());
			return result;
		}

		// A report from the compact form of the case file. Logs go into `logs` under "<started>|<relative>".
		NightlyReport ReportOf(const Json& json, bool current, int seq, std::map<std::string, std::string>& logs)
		{
			NightlyReport report;
			report.seq = seq;
			report.started = json.value("started", "");
			report.commit = json.value("commit", "");
			report.overall = (json.value("green", !current) ? kNightlyPassed : kNightlyFailed);
			std::vector<NightlyTestRef> failed;
			if (json.contains("failed") && json["failed"].is_array())
				for (const Json& item : json["failed"])
				{
					if (item.is_object())
						failed.push_back({ item.value("suite", ""), item.value("test", "") });
				}
			for (const Json& item : json.value("suites", Json::array()))
			{
				NightlySuiteReport suite;
				suite.name = item.value("name", "");
				suite.tier = "fast";
				suite.part = item.value("part", "unit");
				const bool ran = item.value("ran", true);
				suite.waiting = !ran;
				suite.passed = ran ? item.value("passed", 1) : 0;
				suite.log = "logs/" + suite.name + ".log";
				suite.failedNames = StringsOf(item.value("failed", Json::array()));
				for (const NightlyTestRef& ref : failed)
					if (ref.suite == suite.name)
						suite.failedNames.push_back(ref.name);
				suite.failed = static_cast<int>(suite.failedNames.size());
				logs[report.started + "|" + suite.log] = item.value("log", "");
				report.suites.push_back(std::move(suite));
			}
			if (current)
				report.failed = failed;
			return report;
		}
	}

	int TriageEvalRun::Expected() const { int total = 0; for (const TriageRow& row : rows) total += row.expected; return total; }
	int TriageEvalRun::Found() const { int total = 0; for (const TriageRow& row : rows) total += row.found; return total; }
	int TriageEvalRun::Missed() const { return (Expected() - Found()); }
	int TriageEvalRun::Invented() const { int total = 0; for (const TriageRow& row : rows) total += row.invented; return total; }
	int TriageEvalRun::Wrong() const { int total = 0; for (const TriageRow& row : rows) total += row.wrong; return total; }
	int TriageEvalRun::SuspectsExpected() const { int total = 0; for (const TriageRow& row : rows) total += row.suspectsExpected; return total; }
	int TriageEvalRun::SuspectsHit() const { int total = 0; for (const TriageRow& row : rows) total += row.suspectsHit; return total; }

	std::string TriageEvalRun::Score() const
	{
		return "Score " + std::to_string(Found()) + " of " + std::to_string(Expected()) + " groups found, " + std::to_string(Invented()) + " invented, "
			+ std::to_string(Wrong()) + " wrong labels, suspects " + std::to_string(SuspectsHit()) + " of " + std::to_string(SuspectsExpected());
	}

	std::vector<TriageCase> ReadTriageCases(const std::filesystem::path& file, std::string& error)
	{
		std::vector<TriageCase> cases;
		error.clear();
		std::ifstream input(file, std::ios::binary);
		if (!input)
		{
			error = "No triage case file at " + ToUtf8(file);
			return cases;
		}
		std::stringstream text;
		text << input.rdbuf();
		const Json json = Json::parse(text.str(), nullptr, false);
		if (!json.is_object() || !json.contains("cases") || !json["cases"].is_array())
		{
			error = ToUtf8(file.filename()) + " is not a triage case file (it needs a \"cases\" list)";
			return cases;
		}
		for (const Json& item : json["cases"])
		{
			if (!item.is_object() || !item.contains("report"))
				continue;
			TriageCase one;
			one.id = item.value("id", "T" + std::to_string(cases.size() + 1));
			one.title = item.value("title", "");
			const auto logs = std::make_shared<std::map<std::string, std::string>>();
			one.input.report = ReportOf(item["report"], true, 100, *logs);
			int seq = 99;
			for (const Json& older : item.value("history", Json::array()))
				one.input.olderNewestFirst.push_back(ReportOf(older, false, seq--, *logs));
			one.input.readers.readLog = [logs](const NightlyReport& report, const std::string& relative) -> std::string
			{
				const auto found = logs->find(report.started + "|" + relative);
				return (found == logs->end() ? std::string() : found->second);
			};
			const auto commits = std::make_shared<std::vector<TriageCommit>>();
			for (const Json& commit : item.value("commits", Json::array()))
				commits->push_back({ commit.value("sha", ""), commit.value("subject", ""), commit.value("author", ""), StringsOf(commit.value("files", Json::array())) });
			one.input.commits = [commits](const std::string&, const std::string&) { return *commits; };
			for (const Json& entry : item.value("expect", Json::array()))
			{
				TriageExpect expect;
				expect.test = entry.value("test", "");
				expect.file = entry.value("file", "");
				expect.line = entry.value("line", 0);
				expect.failures = entry.value("failures", 0);
				expect.flaky = entry.contains("flaky") && entry["flaky"].is_boolean() ? (entry["flaky"].get<bool>() ? 1 : 0) : -1;
				expect.topSuspect = entry.value("top_suspect", "");
				one.expect.push_back(std::move(expect));
			}
			one.mustNot = StringsOf(item.value("must_not", Json::array()));
			cases.push_back(std::move(one));
		}
		if (cases.empty())
			error = ToUtf8(file.filename()) + " has no cases";
		return cases;
	}

	TriageRow ScoreTriage(const TriageCase& triageCase, const TriageResult& result)
	{
		TriageRow row;
		row.id = triageCase.id;
		row.expected = static_cast<int>(triageCase.expect.size());
		row.groups = static_cast<int>(result.groups.size());
		row.failures = result.failures;
		std::vector<bool> used(result.groups.size(), false);
		for (const TriageExpect& expect : triageCase.expect)
		{
			const TriageGroup* match = nullptr;
			for (std::size_t index = 0; index < result.groups.size(); ++index)
			{
				const TriageGroup& group = result.groups[index];
				if (!used[index] && group.test == expect.test && group.file == expect.file && group.line == expect.line)
				{
					used[index] = true;
					match = &group;
					break;
				}
			}
			if (match == nullptr)
			{
				row.missed.push_back(expect.test + " " + expect.file + ":" + std::to_string(expect.line));
				if (!expect.topSuspect.empty())
					++row.suspectsExpected;
				continue;
			}
			++row.found;
			if (expect.failures > 0 && match->Failures() != expect.failures)
			{
				++row.wrong;
				row.wrongLabels.push_back(expect.test + ": " + std::to_string(match->Failures()) + " failures, expected " + std::to_string(expect.failures));
			}
			if (expect.flaky >= 0 && (match->flaky ? 1 : 0) != expect.flaky)
			{
				++row.wrong;
				row.wrongLabels.push_back(expect.test + ": flaky is " + (match->flaky ? "yes" : "no") + ", expected " + (expect.flaky == 1 ? "yes" : "no"));
			}
			if (!expect.topSuspect.empty())
			{
				++row.suspectsExpected;
				bool hit = false;
				if (expect.topSuspect == "none")
					hit = match->suspects.empty();
				else
					for (std::size_t at = 0; at < match->suspects.size() && at < 3; ++at)
						hit = hit || (match->suspects[at].subject.find(expect.topSuspect) != std::string::npos);
				row.suspectsHit += (hit ? 1 : 0);
			}
		}
		for (std::size_t index = 0; index < result.groups.size(); ++index)
		{
			const bool forbidden = std::find(triageCase.mustNot.begin(), triageCase.mustNot.end(), result.groups[index].test) != triageCase.mustNot.end();
			if (!used[index] || forbidden)
			{
				++row.invented;
				row.inventedGroups.push_back(result.groups[index].test + " " + result.groups[index].Location());
			}
		}
		return row;
	}

	TriageRow RunTriageCase(const TriageCase& triageCase)
	{
		return ScoreTriage(triageCase, RunTriage(triageCase.input));
	}

	TriageEvalRun RunTriageEval(const std::vector<TriageCase>& cases)
	{
		TriageEvalRun run;
		for (const TriageCase& each : cases)
			run.rows.push_back(RunTriageCase(each));
		return run;
	}

	std::filesystem::path TriageCasesFile()
	{
		std::vector<std::filesystem::path> candidates;
		if (const std::filesystem::path program = ProgramFolder(); !program.empty())
			candidates.push_back(program / "data" / "eval" / "triage.json");
#ifdef REDSQUIRREL_SOURCE_TRIAGE
		candidates.push_back(FromUtf8(REDSQUIRREL_SOURCE_TRIAGE));
#endif
		std::error_code error;
		for (const std::filesystem::path& candidate : candidates)
			if (std::filesystem::is_regular_file(candidate, error))
				return candidate;
		return (candidates.empty() ? std::filesystem::path() : candidates.front());
	}
}

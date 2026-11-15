#include "RedSquirrelNightlyStatic.h"

#include <algorithm>
#include <cctype>
#include <fstream>
#include <map>
#include <optional>
#include <set>
#include <sstream>
#include <system_error>

#include "RedSquirrelGitStatus.h"
#include "RedSquirrelPaths.h"
#include "RedSquirrelProcess.h"
#include "RedSquirrelReview.h"
#include "RedSquirrelRules.h"
#include "RedSquirrelStaticChecks.h"
#include "RedSquirrelUserData.h"

namespace redsquirrel
{
	namespace
	{
		const std::set<std::string>& CppExtensions()
		{
			static const std::set<std::string> extensions = { ".c", ".cc", ".cpp", ".cxx", ".h", ".hh", ".hpp", ".hxx", ".inl", ".ixx" };
			return extensions;
		}

		bool Intersects(const std::vector<std::pair<int, int>>& ranges, int first, int last)
		{
			return std::any_of(ranges.begin(), ranges.end(), [first, last](const std::pair<int, int>& range) { return first <= range.second && last >= range.first; });
		}
	}

	NightlyStepRun MakeNightlyStaticStep(const NightlyConfig& config)
	{
		return [config](const std::atomic<bool>& cancel)
		{
			NightlyStepOutcome outcome;
			outcome.log = "logs/static.md";
			const auto skip = [&outcome](const std::string& reason)
			{
				outcome.skipped = true;
				outcome.note = reason;
				return outcome;
			};
			const std::string root = ToUtf8(config.repoRoot);
			const GitSnapshot snapshot = GitStatus(config.repoRoot).Read();
			if (!snapshot.repository)
				return skip("the repository folder is not a git repository");
			if (snapshot.base.empty())
				return skip("the branch has no main or master to compare with");
			const std::string baseRef = PreferRemoteBranch(config.repoRoot, snapshot.base);
			const ProcessResult names = RunProcess("git", { "diff", "--name-only", "--diff-filter=ACMR", baseRef + "...HEAD" }, config.repoRoot, {}, std::chrono::seconds(60), {}, &cancel);
			if (!names.Succeeded())
			{
				outcome.ok = false;
				outcome.note = cancel.load() ? "stopped" : "git diff against " + baseRef + " failed";
				return outcome;
			}
			std::vector<std::string> files;
			std::istringstream lines(names.output);
			std::string line;
			while (std::getline(lines, line))
			{
				if (!line.empty() && line.back() == '\r')
					line.pop_back();
				const std::size_t dot = line.find_last_of('.');
				if (dot == std::string::npos)
					continue;
				std::string extension = line.substr(dot);
				std::transform(extension.begin(), extension.end(), extension.begin(), [](unsigned char letter) { return static_cast<char>(std::tolower(letter)); });
				if (CppExtensions().count(extension) != 0)
					files.push_back(line);
			}
			if (files.empty())
			{
				outcome.note = "the branch changes no C or C++ file against " + baseRef;
				return outcome;
			}
			const ProcessResult diff = RunProcess("git", { "diff", "--unified=0", baseRef + "...HEAD" }, config.repoRoot, {}, std::chrono::seconds(60), {}, &cancel);
			std::map<std::string, std::vector<std::pair<int, int>>> changed;
			if (diff.Succeeded())
				for (const std::string& file : files)
				{
					std::vector<std::pair<int, int>> ranges = ChangedLines(diff.output, file);
					if (!ranges.empty())
						changed[file] = std::move(ranges);
				}
			const RuleSet rules = LoadRules(config.repoRoot, UserDataFolder());
			StaticOptions options;
			options.rules = &rules;
			options.cancelled = [&cancel] { return cancel.load(); };
			StaticRun run = RunStaticChecks(root, StaticFilesUnder(root, files), options);
			if (run.cancelled || cancel.load())
			{
				outcome.ok = false;
				outcome.note = "stopped";
				return outcome;
			}
			std::vector<StaticFinding> kept;
			for (const StaticFinding& finding : run.findings)
			{
				const auto found = changed.find(finding.path);
				if (found == changed.end() || Intersects(found->second, finding.line, (std::max)(finding.line, finding.endLine)))
					kept.push_back(finding);
			}
			run.findings = std::move(kept);
			run.findingKeys.clear();
			run.scope = "Branch " + snapshot.branch + " against " + baseRef + ", changed lines";
			int errors = 0, warnings = 0, notes = 0;
			for (const StaticFinding& finding : run.findings)
			{
				const std::string severity = FindingSeverity(finding);
				errors += severity == "error";
				warnings += severity == "warning";
				notes += severity == "note";
			}
			const std::filesystem::path logFile = config.outFolder / "logs" / "static.md";
			std::error_code ignored;
			std::filesystem::create_directories(logFile.parent_path(), ignored);
			std::ofstream(logFile, std::ios::binary | std::ios::trunc) << StaticReportMarkdown(run);
			// Pass or fail on the findings that are new against the previous report; the counts of the whole run are information.
			std::vector<NightlyFinding> current;
			for (const StaticFinding& finding : run.findings)
				current.push_back({ finding.check, finding.path, finding.message, FindingSeverity(finding), finding.line });
			std::optional<std::vector<std::string>> previous;
			if (!config.previousStaticKeys.empty())
				previous = ReadStaticKeys(config.previousStaticKeys);
			const NightlyStaticVerdict verdict = JudgeStaticFindings(current, previous);
			WriteStaticKeys(config.outFolder / "logs" / "static-keys.json", current);
			outcome.ok = verdict.baseline || verdict.newErrors == 0;
			outcome.note = std::to_string(files.size()) + " files, " + std::to_string(errors) + " errors, " + std::to_string(warnings) + " warnings, "
				+ std::to_string(notes) + " notes; " + StaticVerdictNote(verdict);
			outcome.details = StaticVerdictDetails(verdict);
			return outcome;
		};
	}
}

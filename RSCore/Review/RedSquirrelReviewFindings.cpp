#include "RedSquirrelReviewFindings.h"

#include <algorithm>
#include <cctype>
#include <charconv>
#include <cstdlib>
#include <sstream>

#include "RedSquirrelStaticChecks.h"

namespace redsquirrel
{
	namespace
	{
		bool StartsWith(const std::string& text, const char* prefix)
		{
			return (text.rfind(prefix, 0) == 0);
		}

		int ConfidenceOrder(const std::string& confidence)
		{
			return (confidence == "high" ? 0 : confidence == "medium" ? 1 : confidence == "low" ? 2 : 3);
		}

		// An analyser's id has a tool prefix; a team rule does not.
		bool IsAnalyserRule(const std::string& rule)
		{
			return (StartsWith(rule, "msvc:") || StartsWith(rule, "clang-tidy:") || StartsWith(rule, "cppcheck:"));
		}

		int Specificity(const std::string& rule)
		{
			return (IsAnalyserRule(rule) ? 0 : StartsWith(rule, "h-") ? 1 : 2);
		}

		bool ParseInt(const std::string& text, int& value)
		{
			const char* first = text.data();
			const char* last = text.data() + text.size();
			const auto result = std::from_chars(first, last, value);
			return (result.ec == std::errc() && result.ptr == last);
		}

		void AddOnce(std::vector<std::string>& list, const std::string& value)
		{
			if (!value.empty() && std::find(list.begin(), list.end(), value) == list.end())
				list.push_back(value);
		}
	}

	std::string ReviewFindingId(const std::string& rule, const std::string& path, int line)
	{
		return rule + "@" + path + ":" + std::to_string(line);
	}

	std::string ReviewFindingPlace(const ReviewFinding& finding)
	{
		return finding.path + ":" + std::to_string(finding.line);
	}

	nlohmann::json ReviewFindingToJson(const ReviewFinding& finding)
	{
		return { { "id", finding.id }, { "path", finding.path }, { "line", finding.line }, { "rule", finding.rule }, { "severity", finding.severity },
			{ "reason", finding.reason }, { "evidence", finding.evidence }, { "source", finding.source }, { "explained_by", finding.explainedBy },
			{ "confidence", finding.confidence }, { "rank", finding.rank }, { "model_priority", finding.modelPriority }, { "symbol", finding.symbol }, { "also_seen_by", finding.alsoSeenBy } };
	}

	ReviewFinding ReviewFindingFromJson(const nlohmann::json& json)
	{
		ReviewFinding finding;
		if (!json.is_object())
			return finding;
		finding.id = json.value("id", std::string());
		finding.path = json.value("path", std::string());
		finding.line = json.value("line", 0);
		finding.rule = json.value("rule", std::string());
		finding.severity = json.value("severity", std::string());
		finding.reason = json.value("reason", std::string());
		finding.evidence = json.value("evidence", std::string());
		finding.source = json.value("source", std::string("rules"));
		finding.explainedBy = json.value("explained_by", std::string("rules"));
		finding.confidence = json.value("confidence", std::string("high"));
		finding.rank = json.value("rank", 0);
		finding.modelPriority = json.value("model_priority", 0);
		finding.symbol = json.value("symbol", std::string());
		if (json.contains("also_seen_by") && json["also_seen_by"].is_array())
			for (const nlohmann::json& item : json["also_seen_by"])
				if (item.is_string())
					finding.alsoSeenBy.push_back(item.get<std::string>());
		if (finding.id.empty())
			finding.id = ReviewFindingId(finding.rule, finding.path, finding.line);
		return finding;
	}

	bool ReviewFindingComplete(const ReviewFinding& finding)
	{
		return (!finding.path.empty() && finding.line > 0 && !finding.rule.empty() && !finding.severity.empty() && !finding.reason.empty()
			&& !finding.evidence.empty() && !finding.source.empty() && !finding.confidence.empty());
	}

	std::string ReviewRuleMeaning(const std::string& rule)
	{
		static const std::map<std::string, std::string> same = {
			{ "msvc:C26409", "h-raw-new" }, { "msvc:C26401", "h-raw-new" }, { "clang-tidy:cppcoreguidelines-owning-memory", "h-raw-new" },
			{ "clang-tidy:cppcoreguidelines-no-malloc", "h-raw-new" }, { "clang-tidy:clang-analyzer-cplusplus.NewDelete", "h-raw-new" },
			{ "clang-tidy:bugprone-unused-raii", "thread-never-joined" }, { "cppcheck:threadsafety", "thread-unlocked-member" } };
		if (const auto found = same.find(rule); found != same.end())
			return found->second;
		for (const char* prefix : { "msvc:", "clang-tidy:", "cppcheck:" })
			if (StartsWith(rule, prefix))
				return rule.substr(std::string(prefix).size());
		return rule;
	}

	std::vector<ReviewFinding> DedupeFindings(const std::vector<ReviewFinding>& findings)
	{
		std::vector<ReviewFinding> kept;
		for (const ReviewFinding& incoming : findings)
		{
			ReviewFinding candidate = incoming;
			const std::string meaning = ReviewRuleMeaning(candidate.rule);
			ReviewFinding* same = nullptr;
			for (ReviewFinding& existing : kept)
				if (existing.path == candidate.path && ((ReviewRuleMeaning(existing.rule) == meaning && std::abs(existing.line - candidate.line) <= kReviewDedupeLines)
					|| (existing.line == candidate.line && ReviewRuleGroup(existing.rule) == 3 && ReviewRuleGroup(candidate.rule) == 3)))
				{
					same = &existing;
					break;
				}
			if (same == nullptr)
			{
				candidate.id = ReviewFindingId(candidate.rule, candidate.path, candidate.line);
				kept.push_back(std::move(candidate));
				continue;
			}
			// One defect: the higher severity and the more specific rule win; the other tool is listed.
			if (ReviewSeverityOrder(candidate.severity) < ReviewSeverityOrder(same->severity))
				same->severity = candidate.severity;
			if (Specificity(candidate.rule) > Specificity(same->rule))
			{
				AddOnce(same->alsoSeenBy, same->rule);
				same->rule = candidate.rule;
				same->reason = candidate.reason;
			}
			else if (candidate.rule != same->rule)
				AddOnce(same->alsoSeenBy, candidate.rule);
			if (ConfidenceOrder(candidate.confidence) < ConfidenceOrder(same->confidence))
				same->confidence = candidate.confidence;
			if (same->evidence.find(candidate.evidence) == std::string::npos && !candidate.evidence.empty())
				same->evidence += (same->evidence.empty() ? "" : "\n") + candidate.evidence;
			if (candidate.source != same->source)
				AddOnce(same->alsoSeenBy, candidate.source);
			same->id = ReviewFindingId(same->rule, same->path, same->line);
		}
		return kept;
	}

	int ReviewSeverityOrder(const std::string& severity)
	{
		return (severity == "error" ? 0 : severity == "warning" ? 1 : severity == "note" ? 2 : 3);
	}

	int ReviewRuleGroup(const std::string& rule)
	{
		if (StartsWith(rule, "h-"))
			return 4;
		const StaticCheck* check = FindStaticCheck(rule);
		if (check == nullptr)
			return 5;
		if (check->category == "Risky constructs")
			return 0;
		if (check->category == "Concurrency")
			return 1;
		if (check->category == "Naming")
			return 3;
		if (check->category == "Rules" || check->category == "Headers and includes" || check->category == "Hygiene")
			return 2;
		return 5;
	}

	void RankFindings(std::vector<ReviewFinding>& findings)
	{
		std::stable_sort(findings.begin(), findings.end(), [](const ReviewFinding& left, const ReviewFinding& right)
			{
				if (ReviewSeverityOrder(left.severity) != ReviewSeverityOrder(right.severity))
					return (ReviewSeverityOrder(left.severity) < ReviewSeverityOrder(right.severity));
				if (ConfidenceOrder(left.confidence) != ConfidenceOrder(right.confidence))
					return (ConfidenceOrder(left.confidence) < ConfidenceOrder(right.confidence));
				if (left.modelPriority != right.modelPriority && left.modelPriority > 0 && right.modelPriority > 0)
					return (left.modelPriority < right.modelPriority);
				if (ReviewRuleGroup(left.rule) != ReviewRuleGroup(right.rule))
					return (ReviewRuleGroup(left.rule) < ReviewRuleGroup(right.rule));
				if (left.path != right.path)
					return (left.path < right.path);
				if (left.line != right.line)
					return (left.line < right.line);
				return (left.rule < right.rule);
			});
		for (std::size_t index = 0; index < findings.size(); ++index)
			findings[index].rank = static_cast<int>(index) + 1;
	}

	std::map<std::string, std::set<int>> DiffAddedLines(const std::string& diff)
	{
		std::map<std::string, std::set<int>> added;
		std::istringstream stream(diff);
		std::string path;
		int next = 0;
		bool inHunk = false;
		for (std::string line; std::getline(stream, line);)
		{
			if (!line.empty() && line.back() == '\r')
				line.pop_back();
			if (StartsWith(line, "diff --git "))
			{
				path.clear();
				inHunk = false;
				continue;
			}
			if (!inHunk && StartsWith(line, "+++ "))
			{
				const std::string target = line.substr(4);
				path = (StartsWith(target, "b/") ? target.substr(2) : target == "/dev/null" ? std::string() : target);
				continue;
			}
			if (StartsWith(line, "@@ "))
			{
				const std::size_t plus = line.find('+');
				next = 0;
				if (plus != std::string::npos)
				{
					std::size_t end = plus + 1;
					while (end < line.size() && std::isdigit(static_cast<unsigned char>(line[end])) != 0)
						++end;
					ParseInt(line.substr(plus + 1, end - plus - 1), next);
				}
				inHunk = true;
				continue;
			}
			if (!inHunk || path.empty())
				continue;
			if (line.empty())
			{
				++next;   // an empty context line (some tools strip the space)
				continue;
			}
			if (line[0] == '+')
			{
				added[path].insert(next);
				++next;
			}
			else if (line[0] == ' ')
				++next;
			// '-' lines and "\ No newline" do not move the new side
		}
		return added;
	}

	std::map<std::string, std::vector<std::string>> DiffRemovedLines(const std::string& diff)
	{
		std::map<std::string, std::vector<std::string>> removed;
		std::istringstream stream(diff);
		std::string path;
		bool inHunk = false;
		for (std::string line; std::getline(stream, line);)
		{
			if (!line.empty() && line.back() == '\r')
				line.pop_back();
			if (StartsWith(line, "diff --git "))
			{
				path.clear();
				inHunk = false;
			}
			else if (!inHunk && StartsWith(line, "+++ "))
			{
				const std::string target = line.substr(4);
				path = (StartsWith(target, "b/") ? target.substr(2) : target == "/dev/null" ? std::string() : target);
			}
			else if (StartsWith(line, "@@ "))
				inHunk = true;
			else if (inHunk && !path.empty() && !line.empty() && line[0] == '-')
				removed[path].push_back(line.substr(1));
		}
		return removed;
	}

	std::vector<std::string> DiffNewPaths(const std::string& diff)
	{
		std::vector<std::string> paths;
		std::istringstream stream(diff);
		bool inHunk = false;
		for (std::string line; std::getline(stream, line);)
		{
			if (StartsWith(line, "diff --git "))
				inHunk = false;
			else if (StartsWith(line, "@@ "))
				inHunk = true;
			else if (!inHunk && StartsWith(line, "+++ b/"))
			{
				std::string path = line.substr(6);
				if (!path.empty() && path.back() == '\r')
					path.pop_back();
				if (std::find(paths.begin(), paths.end(), path) == paths.end())
					paths.push_back(path);
			}
		}
		return paths;
	}
}

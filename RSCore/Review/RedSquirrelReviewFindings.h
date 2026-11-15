#pragma once

// The findings of a PR review job (Phase 3, step 4): one format for every source (rules, a local model's reason sentence, an API),
// the dedupe that makes two hits on one defect one finding, the rank that orders the card, and the reading of a unified diff into the
// lines a branch changed. Pure data and text: no files, no git, no model. Plan: docs/plans/prreview.md.

#include <map>
#include <set>
#include <string>
#include <vector>

#include "nlohmann/json.hpp"

namespace redsquirrel
{
	// Two findings of one rule on one file are one defect when their lines are this close (the delete after the new in one function).
	constexpr int kReviewDedupeLines = 2;

	struct ReviewFinding
	{
		std::string id;            // <rule>@<path>:<line>: stable, used for dedupe and for "Fix this"
		std::string path;          // relative, '/'
		int line = 0;              // 1-based
		std::string rule;          // thread-unlocked-member, naming-class, h-raw-new ...
		std::string severity;      // error, warning, note
		std::string reason;        // one or two plain sentences
		std::string evidence;      // the changed line(s) as written (at most 3) and, when used, the caller or test that points at it
		std::string source = "rules";        // rules, local, api:<name>: where the finding itself came from
		std::string explainedBy = "rules";   // rules or local: where the reason sentence came from
		std::string confidence = "high";     // high, medium, low
		int rank = 0;              // 1 = look first; 0 until RankFindings
		int modelPriority = 0;     // the local model's order hint, 1 = look first, 0 = none; only moves findings that are otherwise equal
		std::string symbol;        // the function it is in, when known
		std::vector<std::string> alsoSeenBy;   // other tools that reported the same defect (dedupe)
	};

	std::string ReviewFindingId(const std::string& rule, const std::string& path, int line);
	// "path:line" as the card shows it.
	std::string ReviewFindingPlace(const ReviewFinding& finding);

	nlohmann::json ReviewFindingToJson(const ReviewFinding& finding);
	ReviewFinding ReviewFindingFromJson(const nlohmann::json& json);
	bool ReviewFindingComplete(const ReviewFinding& finding);   // path, line, rule, severity, reason, evidence, source and confidence all set

	// The rule as one meaning across tools: an analyser's id ("msvc:C26409", "clang-tidy:cppcoreguidelines-owning-memory") maps to the team's
	// own id when they say the same thing ("h-raw-new"); any other id is returned as it is, without a tool prefix.
	std::string ReviewRuleMeaning(const std::string& rule);

	// Merges findings that are one defect: the same path, the same rule meaning and lines within kReviewDedupeLines of the first (the line of the
	// first stays), or two naming findings on one line (a type and its member named in one declaration are one thing to rename); the higher severity and the more specific rule (a team rule over an analyser id) win, the other source is listed in alsoSeenBy
	// and the evidence. The order of the input is kept for the survivors. Ids are set.
	std::vector<ReviewFinding> DedupeFindings(const std::vector<ReviewFinding>& findings);

	// Orders by severity (error, warning, note), confidence (high, medium, low), rule group (risky constructs, concurrency, guidelines, naming,
	// heuristics), path, line, rule; sets rank 1..n.
	void RankFindings(std::vector<ReviewFinding>& findings);
	// The group a rule sorts under: 0 risky constructs, 1 concurrency, 2 guidelines, 3 naming, 4 heuristics (h- rules), 5 anything else.
	int ReviewRuleGroup(const std::string& rule);
	int ReviewSeverityOrder(const std::string& severity);   // error 0, warning 1, note 2, other 3

	// The lines a unified diff adds, by new path ("+++ b/path"); a deleted file has none. Lines of a hunk are counted from its "@@ -a,b +c,d @@".
	std::map<std::string, std::set<int>> DiffAddedLines(const std::string& diff);
	// The text of the lines a unified diff removes, by path (the old side), in order.
	std::map<std::string, std::vector<std::string>> DiffRemovedLines(const std::string& diff);
	// The paths a unified diff names (new side), in order of appearance, a deleted file left out.
	std::vector<std::string> DiffNewPaths(const std::string& diff);
}

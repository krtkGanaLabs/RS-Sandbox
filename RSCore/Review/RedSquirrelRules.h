#pragma once

#include <filesystem>
#include <string>
#include <vector>

#include "RedSquirrelRuleCitation.h"

namespace redsquirrel
{
	// The rules the static checks follow. Three layers, merged in this order: the built-in catalogue (what RedSquirrel
	// checks without any file), the team's .redsquirrel/rules.json in the repository, and the person's own rules.json in
	// UserData. A file lists only what it changes or adds; a field it leaves out keeps the value from the layer below.
	//
	// A rule is one of these kinds:
	//   static       one of the built-in checks by id ("check"), with its level, severity, on/off and its limit
	//                (long-function: lines, complexity: decision points, deep-nesting: blocks, many-parameters, large-file: lines)
	//   pattern      a regular expression tried on every line of the files matching a glob, with the message to show
	//   naming       a regular expression the names of one kind of symbol (function, class, struct, enum, member, namespace) must match
	//   include      the #include lines of the files matching a glob: patterns that must not appear ("forbidden"), that must
	//                ("required"), and groups that must come in order ("order"); each is tried on the include as written,
	//                with its <> or "" ("<windows.h>", "\"Foo.h\"")
	//   banned-api   names that must not be called ("match": "call") or used at all ("identifier"), with the text to use instead
	//   file-header  a regular expression the first lines (options.limit, 10 when not set) of the files matching a glob must match
	//   pr           a check of the pull request, its commits and its diff instead of the code; "check" names which
	//                (PrCheckIds: commit-subject, subject-length, work-item, work-item-title, pr-description, tests-touched,
	//                branch-name, diff-content, target-branch). The default pr rules and cards load with LoadRules; a rules file changes them by id. CheckPullRequest (RedSquirrelPrCheck.h) runs them.
	// Every rule may name its "source" ({doc, section, url}): the team document it enforces. Findings, reports and the
	// packet's Checks card carry it, so a finding says "Style guide §3.2" instead of only the rule id.
	// The team may mark a rule "locked": the person's file can then only make it stricter (a higher severity, a lower limit,
	// an earlier level); turning it off or loosening it is ignored and said in RuleSet::notes.
	enum class RuleKind { Static, Pattern, Naming, Include, BannedApi, FileHeader, Pr };
	enum class RuleSource { Default, Team, Personal };

	struct Rule
	{
		std::string id;               // "long-function", or the team's own: "no-printf"
		std::string title;
		int level = 1;                // 0 Essentials, 1 Team, 2 Style, 3 Everything: the rule runs at this level and above
		std::string severity = "warning";   // "error", "warning", "note"
		bool enabled = true;
		bool locked = false;
		RuleKind kind = RuleKind::Static;
		std::string check;            // static: the built-in check id (empty: the rule's own id)
		int limit = 0;                // static, where the check has a threshold; 0: not used
		std::string pattern;          // pattern and naming: the regular expression (ECMAScript)
		std::string files = "**/*";   // pattern: the files, as a glob
		std::string symbol;           // naming: "function", "class", "struct", "enum", "member" or "namespace"
		std::string message;          // the team's own rules: shown for a finding; empty: a standard text
		std::vector<std::string> forbidden;   // include: includes that must not appear (regular expressions); pr diff-content: added lines
		std::vector<std::string> required;    // include: includes each matching file must have
		std::vector<std::string> order;       // include: the groups, in the order they must come; an include in no group is free
		std::vector<std::string> names;       // banned-api: "strcpy", "std::auto_ptr"; pr diff-content: words added lines must not have
		std::string replacement;              // banned-api: what to use instead, shown with the finding
		std::string match = "call";           // banned-api: "call" (only calls) or "identifier" (any use of the name)
		bool members = false;                 // banned-api: a plain name also as a member, obj.free() and ptr->free()
		std::vector<std::string> sources;     // pr tests-touched: globs of the source files
		std::vector<std::string> tests;       // pr tests-touched: globs of the test files
		RuleSource source = RuleSource::Default;   // the layer it came from (not the "source" of the file: that is citation)
		RuleCitation citation;        // "source" in the file: the team document and section the rule enforces
	};

	// A guideline card: one rule of the team's guidelines as a person reads it, with a stable id ("G-NAM-03") so a review
	// checklist and a link keep pointing at it. Kept in the same rules.json ("guidelines"); the person's file can add cards
	// and change a team card's text, the same id replaces field by field. The packet's Guidelines card takes the cards
	// whose tags a flow names (RedSquirrelGuidelines.h).
	struct GuidelineCard
	{
		std::string id;                     // "G-NAM-03": letters, digits and '-'
		std::string title;
		std::string text;                   // Markdown
		std::vector<std::string> tags;      // "naming", "threading", "ui", "process", ...: lower case, digits and '-'
		RuleCitation citation;              // "source" in the file
		bool checkable = false;             // false: only a person can judge it (the review checklist has it); true: rules check it
		std::vector<std::string> checks;    // the ids of the rules that check it; empty until a person writes them
		RuleSource source = RuleSource::Team;   // the layer it came from
	};

	struct RuleSet
	{
		std::vector<Rule> rules;            // catalogue order first, then the added rules in file order
		std::vector<GuidelineCard> guidelines;   // team cards in file order, then the person's own
		std::vector<std::string> notes;     // files that could not be read, rules left out, loosening that was ignored

		const Rule* Find(const std::string& id) const;
		const GuidelineCard* FindGuideline(const std::string& id) const;
		// The ids of the enabled code rules at or below a level; what the engine runs. Same order as rules. The pr rules are
		// not in it: CheckPullRequest runs those.
		std::vector<std::string> ChecksUpTo(int level) const;
		// The limit of a static check (long-function ...), or fallback when the rule has none.
		int LimitOf(const std::string& checkId, int fallback) const;
	};

	const char* RuleKindName(RuleKind kind);       // "static", "pattern", "naming", "include", "banned-api", "file-header", "pr"
	const char* RuleSourceName(RuleSource source); // "default", "team", "personal"
	// The switch a static rule sits under on the Tests page: Team (APACE conventions and the team's guidelines file, on), My style
	// (the person's own taste, off, kept per user), More = risky constructs, concurrency and test design (on), Size and complexity
	// (off), Hygiene (TODOs, commented-out code, headers and includes; off). The three that are off are opt-in.
	enum class RuleGroup { Team, MyStyle, More, Size, Hygiene };
	constexpr int kRuleGroupCount = 5;
	// Whether a group is on in a fresh install.
	bool RuleGroupOnByDefault(RuleGroup group);
	RuleGroup RuleGroupOf(const Rule& rule);
	const char* RuleGroupName(RuleGroup group);   // "Team", "My style", "Risky, concurrency, tests", "Size and complexity", "Hygiene"
	// The checks a pr rule can name: commit-subject, subject-length, work-item, pr-description, tests-touched, branch-name, diff-content.
	const std::vector<std::string>& PrCheckIds();

	// Today's catalogue as rules, with the limits the engine always used. Nothing else changes without a rules file.
	RuleSet DefaultRules();
	// Applies one rules file's text onto the set: its "rules" and its "guidelines" (a file may have either or both). A damaged
	// file changes nothing (false, and a note); a rule or card that does not check out is left out with a note while the
	// others apply. For the personal layer, locked team rules cannot be loosened.
	bool ApplyRulesFile(RuleSet& set, const std::string& text, RuleSource source, const std::string& fileLabel = "rules.json");
	// Team (<root>/.redsquirrel/rules.json) then personal (<userDataFolder>/rules.json); a missing file is fine.
	RuleSet LoadRules(const std::filesystem::path& repositoryRoot, const std::filesystem::path& userDataFolder);
	// The same, with the team's rules.json given as text (null: the repository has none), for a tree read from git objects.
	RuleSet LoadRulesFromText(const std::string* teamRulesText, const std::filesystem::path& userDataFolder);
	std::filesystem::path TeamRulesFile(const std::filesystem::path& repositoryRoot);
	std::filesystem::path PersonalRulesFile(const std::filesystem::path& userDataFolder);

	// The text of a rules file for these rules and cards (schema "rules"), every field written out. For saving what a person edited.
	std::string RulesFileText(const std::vector<Rule>& rules, const std::vector<GuidelineCard>& guidelines = {});
	// Writes the rules; the file's guidelines stay as they are. A file that is there but damaged is not overwritten (false).
	bool SaveRulesFile(const std::filesystem::path& file, const std::vector<Rule>& rules, std::string& error);
	// Writes the guideline cards; the file's rules stay as they are. A damaged file is not overwritten (false).
	bool SaveGuidelinesFile(const std::filesystem::path& file, const std::vector<GuidelineCard>& guidelines, std::string& error);
	// A card's problems as one line each: a bad id or tag, no title, a source without a doc. Empty: the card is fine.
	std::vector<std::string> ValidateGuideline(const GuidelineCard& card);
	// A rule's problems as one line each: a bad level, severity or regular expression, a missing id. Empty: the rule is fine.
	std::vector<std::string> ValidateRule(const Rule& rule);
}

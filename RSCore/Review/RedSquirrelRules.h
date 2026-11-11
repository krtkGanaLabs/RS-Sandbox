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
	// A rule is one of three kinds:
	//   static   one of the built-in checks by id ("check"), with its level, severity, on/off and its limit
	//            (long-function: lines, complexity: decision points, deep-nesting: blocks, many-parameters, large-file: lines)
	//   pattern  a regular expression tried on every line of the files matching a glob, with the message to show
	//   naming   a regular expression the names of one kind of symbol (function, class, struct, enum, member, namespace) must match
	// Every rule may name its "source" ({doc, section, url}): the team document it enforces. Findings, reports and the
	// packet's Checks card carry it, so a finding says "Style guide §3.2" instead of only the rule id.
	// The team may mark a rule "locked": the person's file can then only make it stricter (a higher severity, a lower limit,
	// an earlier level); turning it off or loosening it is ignored and said in RuleSet::notes.
	enum class RuleKind { Static, Pattern, Naming };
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
		std::string message;          // pattern and naming: shown for a finding; empty: a standard text
		RuleSource source = RuleSource::Default;   // the layer it came from (not the "source" of the file: that is citation)
		RuleCitation citation;        // "source" in the file: the team document and section the rule enforces
	};

	struct RuleSet
	{
		std::vector<Rule> rules;            // catalogue order first, then the added rules in file order
		std::vector<std::string> notes;     // files that could not be read, rules left out, loosening that was ignored

		const Rule* Find(const std::string& id) const;
		// The ids of the enabled rules at or below a level; what the engine runs. Same order as rules.
		std::vector<std::string> ChecksUpTo(int level) const;
		// The limit of a static check (long-function ...), or fallback when the rule has none.
		int LimitOf(const std::string& checkId, int fallback) const;
	};

	const char* RuleKindName(RuleKind kind);       // "static", "pattern", "naming"
	const char* RuleSourceName(RuleSource source); // "default", "team", "personal"

	// Today's catalogue as rules, with the limits the engine always used. Nothing else changes without a rules file.
	RuleSet DefaultRules();
	// Applies one rules file's text onto the set. A damaged file changes nothing (false, and a note); a rule that does not
	// check out is left out with a note while the others apply. For the personal layer, locked team rules cannot be loosened.
	bool ApplyRulesFile(RuleSet& set, const std::string& text, RuleSource source, const std::string& fileLabel = "rules.json");
	// Team (<root>/.redsquirrel/rules.json) then personal (<userDataFolder>/rules.json); a missing file is fine.
	RuleSet LoadRules(const std::filesystem::path& repositoryRoot, const std::filesystem::path& userDataFolder);
	std::filesystem::path TeamRulesFile(const std::filesystem::path& repositoryRoot);
	std::filesystem::path PersonalRulesFile(const std::filesystem::path& userDataFolder);

	// The text of a rules file for these rules (schema "rules"), every field written out. For saving what a person edited.
	std::string RulesFileText(const std::vector<Rule>& rules);
	bool SaveRulesFile(const std::filesystem::path& file, const std::vector<Rule>& rules, std::string& error);
	// A rule's problems as one line each: a bad level, severity or regular expression, a missing id. Empty: the rule is fine.
	std::vector<std::string> ValidateRule(const Rule& rule);
}

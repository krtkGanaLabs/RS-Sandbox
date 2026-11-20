#include "RedSquirrelRules.h"

#include <algorithm>
#include <cctype>
#include <fstream>
#include <regex>
#include <set>
#include <sstream>

#include "RedSquirrelPaths.h"
#include "RedSquirrelStaticChecks.h"
#include "RedSquirrelUserData.h"
#include "nlohmann/json.hpp"

namespace redsquirrel
{
	namespace
	{
		using Json = nlohmann::json;

		// The built-in limits, as the engine always had them.
		int DefaultLimit(const std::string& checkId)
		{
			if (checkId == "long-function") return 80;
			if (checkId == "deep-nesting") return 4;
			if (checkId == "many-parameters") return 6;
			if (checkId == "complexity") return 15;
			if (checkId == "large-file") return 1500;
			if (checkId == "test-many-assertions") return 12;
			return 0;
		}

		int SeverityRank(const std::string& severity)
		{
			if (severity == "error")
				return 2;
			return (severity == "warning" ? 1 : 0);
		}

		bool KnownSeverity(const std::string& severity)
		{
			return (severity == "error" || severity == "warning" || severity == "note");
		}

		bool KnownSymbol(const std::string& symbol)
		{
			static const std::set<std::string> kinds = { "function", "class", "struct", "enum", "member", "namespace" };
			return (kinds.count(symbol) != 0);
		}

		// A group with a repeat inside that is repeated itself, (x+)+ or (a*b)*: on a line that almost matches it tries every
		// split, which takes for ever. Escapes and [...] sets are skipped.
		bool NestedRepeat(const std::string& pattern)
		{
			std::vector<bool> repeatInside;   // one per open group
			bool inSet = false;
			for (std::size_t index = 0; index < pattern.size(); ++index)
			{
				const char letter = pattern[index];
				if (letter == '\\')
				{
					++index;
					continue;
				}
				if (inSet)
				{
					inSet = letter != ']';
					continue;
				}
				if (letter == '[')
					inSet = true;
				else if (letter == '(')
					repeatInside.push_back(false);
				else if ((letter == '+' || letter == '*' || letter == '{') && !repeatInside.empty())
					repeatInside.back() = true;
				else if (letter == ')' && !repeatInside.empty())
				{
					const bool inner = repeatInside.back();
					repeatInside.pop_back();
					const char after = index + 1 < pattern.size() ? pattern[index + 1] : '\0';
					if (inner && (after == '+' || after == '*' || after == '{'))
						return true;
					if (inner && !repeatInside.empty())
						repeatInside.back() = true;   // ((a+)b)+ repeats it too
				}
			}
			return false;
		}

		bool RegexFine(const std::string& pattern, std::string& problem)
		{
			if (pattern.size() > 300)
			{
				problem = "it is longer than 300 characters";
				return false;
			}
			if (NestedRepeat(pattern))
			{
				problem = "a repeated group with a repeat inside, like (x+)+, can take for ever on a long line";
				return false;
			}
			try
			{
				const std::regex compiled(pattern, std::regex::ECMAScript);
				(void)compiled;
				return true;
			}
			catch (const std::regex_error& error)
			{
				problem = error.what();
				return false;
			}
		}

		RuleKind KindFromName(const std::string& name, bool& known)
		{
			known = true;
			if (name == "static") return RuleKind::Static;
			if (name == "pattern") return RuleKind::Pattern;
			if (name == "naming") return RuleKind::Naming;
			if (name == "include") return RuleKind::Include;
			if (name == "banned-api") return RuleKind::BannedApi;
			if (name == "file-header") return RuleKind::FileHeader;
			if (name == "pr") return RuleKind::Pr;
			known = false;
			return RuleKind::Static;
		}

		// Reads the fields the object has onto the rule; the rest keeps its value. Returns the problem, empty when it is fine.
		std::string ApplyFields(Rule& rule, const Json& object)
		{
			const auto text = [&](const char* key, std::string& target)
			{
				if (object.contains(key) && object[key].is_string())
					target = object[key].get<std::string>();
			};
			text("title", rule.title);
			text("severity", rule.severity);
			text("check", rule.check);
			text("pattern", rule.pattern);
			text("files", rule.files);
			text("symbol", rule.symbol);
			text("message", rule.message);
			text("replacement", rule.replacement);
			text("match", rule.match);
			const auto list = [&](const char* key, std::vector<std::string>& target)
			{
				if (!object.contains(key) || !object[key].is_array())
					return;
				target.clear();
				for (const Json& item : object[key])
					if (item.is_string() && !item.get<std::string>().empty())
						target.push_back(item.get<std::string>());
			};
			list("forbidden", rule.forbidden);
			list("required", rule.required);
			list("order", rule.order);
			list("names", rule.names);
			list("sources", rule.sources);
			list("tests", rule.tests);
			if (object.contains("level") && object["level"].is_number_integer())
				rule.level = object["level"].get<int>();
			if (object.contains("enabled") && object["enabled"].is_boolean())
				rule.enabled = object["enabled"].get<bool>();
			if (object.contains("locked") && object["locked"].is_boolean())
				rule.locked = object["locked"].get<bool>();
			if (object.contains("members") && object["members"].is_boolean())
				rule.members = object["members"].get<bool>();
			if (object.contains("options") && object["options"].is_object() && object["options"].contains("limit") &&
				object["options"]["limit"].is_number_integer())
				rule.limit = object["options"]["limit"].get<int>();
			if (object.contains("source"))
				rule.citation = RuleCitation::FromJson(object["source"]);
			if (object.contains("kind") && object["kind"].is_string())
			{
				bool known = false;
				const RuleKind kind = KindFromName(object["kind"].get<std::string>(), known);
				if (!known)
					return "unknown kind \"" + object["kind"].get<std::string>() + "\"";
				rule.kind = kind;
			}
			return std::string();
		}

		std::vector<std::string> StringList(const Json& value)
		{
			std::vector<std::string> list;
			if (value.is_array())
				for (const Json& item : value)
					if (item.is_string() && !item.get<std::string>().empty())
						list.push_back(item.get<std::string>());
			return list;
		}

		// Reads the fields the object has onto the card; the rest keeps its value. Tags are kept in lower case.
		void ApplyCardFields(GuidelineCard& card, const Json& object)
		{
			if (object.contains("title") && object["title"].is_string())
				card.title = object["title"].get<std::string>();
			if (object.contains("text") && object["text"].is_string())
				card.text = object["text"].get<std::string>();
			if (object.contains("source"))
				card.citation = RuleCitation::FromJson(object["source"]);
			if (object.contains("checkable") && object["checkable"].is_boolean())
				card.checkable = object["checkable"].get<bool>();
			if (object.contains("checks") && object["checks"].is_array())
				card.checks = StringList(object["checks"]);
			if (object.contains("tags") && object["tags"].is_array())
			{
				card.tags = StringList(object["tags"]);
				for (std::string& tag : card.tags)
					std::transform(tag.begin(), tag.end(), tag.begin(), [](unsigned char letter) { return static_cast<char>(std::tolower(letter)); });
			}
		}

		Json CardJson(const GuidelineCard& card)
		{
			Json object = { { "id", card.id }, { "title", card.title }, { "text", card.text }, { "tags", card.tags }, { "checkable", card.checkable },
				{ "checks", card.checks } };
			if (!card.citation.Empty())
				object["source"] = card.citation.ToJson();
			return object;
		}

		// The file as JSON: an empty object when it is missing; false when it is there but damaged, so a save does not
		// overwrite what a person may still want to repair.
		bool ExistingFile(const std::filesystem::path& file, Json& document, std::string& error)
		{
			document = Json::object();
			std::error_code code;
			if (!std::filesystem::exists(file, code))
				return true;
			std::ifstream stream(file, std::ios::binary);
			if (!stream)
			{
				error = "Cannot read " + file.filename().string() + "; it was not overwritten.";
				return false;
			}
			std::ostringstream buffer;
			buffer << stream.rdbuf();
			const Json parsed = Json::parse(buffer.str(), nullptr, false);
			if (parsed.is_discarded() || !parsed.is_object())
			{
				error = file.filename().string() + " is damaged (not a JSON object); repair or remove it first, it was not overwritten.";
				return false;
			}
			document = parsed;
			return true;
		}

		// What the person's file may do to a locked team rule: nothing that makes it weaker.
		Rule StricterOnly(const Rule& team, const Rule& wanted, std::vector<std::string>& notes)
		{
			Rule result = team;
			const std::string label = "Personal rule \"" + team.id + "\" is locked by the team: ";
			result.title = wanted.title;
			if (!wanted.enabled && team.enabled)
				notes.push_back(label + "it cannot be turned off.");
			if (SeverityRank(wanted.severity) >= SeverityRank(team.severity))
				result.severity = wanted.severity;
			else
				notes.push_back(label + "its severity cannot be lowered.");
			if (wanted.level <= team.level)
				result.level = wanted.level;
			else
				notes.push_back(label + "it cannot be moved to a later level.");
			if (team.limit > 0 && wanted.limit > 0)
			{
				if (wanted.limit <= team.limit)
					result.limit = wanted.limit;
				else
					notes.push_back(label + "its limit cannot be raised.");
			}
			if (wanted.pattern != team.pattern || wanted.files != team.files || wanted.symbol != team.symbol || wanted.kind != team.kind ||
				wanted.check != team.check || wanted.forbidden != team.forbidden || wanted.required != team.required || wanted.order != team.order ||
				wanted.names != team.names || wanted.match != team.match || wanted.members != team.members || wanted.sources != team.sources || wanted.tests != team.tests)
				notes.push_back(label + "what it matches cannot be changed.");
			result.message = wanted.message.empty() ? team.message : wanted.message;
			return result;
		}
	}

	const char* RuleKindName(RuleKind kind)
	{
		switch (kind)
		{
		case RuleKind::Static: return "static";
		case RuleKind::Pattern: return "pattern";
		case RuleKind::Naming: return "naming";
		case RuleKind::Include: return "include";
		case RuleKind::BannedApi: return "banned-api";
		case RuleKind::FileHeader: return "file-header";
		case RuleKind::Pr: return "pr";
		}
		return "static";
	}

	const char* RuleSourceName(RuleSource source)
	{
		switch (source)
		{
		case RuleSource::Default: return "default";
		case RuleSource::Team: return "team";
		case RuleSource::Personal: return "personal";
		}
		return "default";
	}

	RuleGroup RuleGroupOf(const Rule& rule)
	{
		const auto startsWith = [&rule](const char* prefix) { return rule.id.rfind(prefix, 0) == 0; };
		// My style: the person's own taste (parentheses around computed returns, descriptive names), never the team's.
		if (startsWith("my-") || startsWith("style-") || rule.id == "return-parens" || rule.id == "descriptive-names" || (rule.source == RuleSource::Personal && rule.kind != RuleKind::Static))
			return RuleGroup::MyStyle;
		// Team: the APACE conventions (PascalCase files, classes and methods, camelCase members, CREATE_THREAD thread functions)
		// and whatever the team's guidelines file adds.
		if (rule.source == RuleSource::Team || startsWith("naming-") || startsWith("thread-") || rule.id == "detached-thread")
			return RuleGroup::Team;
		// The rest by the catalogue's category: size and hygiene are opt-in, the risky, concurrency and test checks run.
		const StaticCheck* check = FindStaticCheck(rule.kind == RuleKind::Static && !rule.check.empty() ? rule.check : rule.id);
		if (check != nullptr && check->category == "Size and complexity")
			return RuleGroup::Size;
		if (check != nullptr && (check->category == "Hygiene" || check->category == "Headers and includes"))
			return RuleGroup::Hygiene;
		return RuleGroup::More;
	}

	const char* RuleGroupName(RuleGroup group)
	{
		switch (group)
		{
		case RuleGroup::Team: return "Team";
		case RuleGroup::MyStyle: return "My style";
		case RuleGroup::More: return "Risky, concurrency, tests";
		case RuleGroup::Size: return "Size and complexity";
		case RuleGroup::Hygiene: return "Hygiene";
		}
		return "Risky, concurrency, tests";
	}

	bool RuleGroupOnByDefault(RuleGroup group)
	{
		return (group == RuleGroup::Team || group == RuleGroup::More);
	}

	const std::vector<std::string>& PrCheckIds()
	{
		static const std::vector<std::string> ids = { "commit-subject", "subject-length", "work-item", "pr-description", "tests-touched", "branch-name",
			"diff-content", "target-branch", "work-item-title" };
		return ids;
	}

	const Rule* RuleSet::Find(const std::string& id) const
	{
		for (const Rule& rule : rules)
			if (rule.id == id)
				return &rule;
		return nullptr;
	}

	const GuidelineCard* RuleSet::FindGuideline(const std::string& id) const
	{
		for (const GuidelineCard& card : guidelines)
			if (card.id == id)
				return &card;
		return nullptr;
	}

	std::vector<std::string> ValidateGuideline(const GuidelineCard& card)
	{
		static const std::regex idForm(R"(^[A-Za-z][A-Za-z0-9]*(-[A-Za-z0-9]+)*$)");
		static const std::regex tagForm(R"(^[a-z0-9][a-z0-9-]*$)");
		std::vector<std::string> problems;
		if (card.id.empty() || card.id.size() > 64 || !std::regex_match(card.id, idForm))
			problems.push_back("The id must be letters and digits in parts joined by '-', like G-NAM-03.");
		if (card.title.empty())
			problems.push_back("The card has no title.");
		for (const std::string& tag : card.tags)
			if (tag.size() > 40 || !std::regex_match(tag, tagForm))
				problems.push_back("The tag \"" + tag + "\" must be lower case letters, digits and '-'.");
		if (!card.citation.Empty() && card.citation.doc.empty())
			problems.push_back("The source needs a doc (the document's name).");
		if (card.citation.url.find_first_of(" \t\r\n") != std::string::npos)
			problems.push_back("The source url cannot contain spaces or line breaks.");
		return problems;
	}

	std::vector<std::string> RuleSet::ChecksUpTo(int level) const
	{
		std::vector<std::string> ids;
		for (const Rule& rule : rules)
			if (rule.enabled && rule.level <= level && rule.kind != RuleKind::Pr)
				ids.push_back(rule.id);
		return ids;
	}

	int RuleSet::LimitOf(const std::string& checkId, int fallback) const
	{
		const Rule* rule = Find(checkId);
		return ((rule != nullptr && rule->limit > 0) ? rule->limit : fallback);
	}

	// The pull request rules every team gets until its own rules.json says otherwise (same id: the file overrides). Added by
	// LoadRules, not part of DefaultRules(): the catalogue of code checks stays what the engine ships. To add a rule, add a prRule line.
	void AddDefaultPrRules(RuleSet& set)
	{
		const auto prRule = [&set](const char* id, const char* title, const char* severity, int limit)
		{
			Rule rule;
			rule.id = id;
			rule.title = title;
			rule.kind = RuleKind::Pr;
			rule.check = id;
			rule.level = 1;
			rule.severity = severity;
			rule.limit = limit;
			set.rules.push_back(rule);
		};
		prRule("commit-subject", "Commit subject follows <type>(<scope>): <summary>", "warning", 0);
		prRule("subject-length", "Commit subject is at most 72 characters", "warning", 72);
		prRule("branch-name", "Branch is <story|bugfix|refactor|docs>/<id>-<kebab-title>, at most 60 characters", "warning", 0);
		set.rules.back().pattern = R"(^(?=.{1,60}$)(story|bugfix|refactor|docs)/[0-9]+-[a-z0-9-]+$)";
		prRule("target-branch", "The pull request targets master", "warning", 0);
		set.rules.back().pattern = "^master$";
		prRule("work-item", "A work item is linked (#1234, AB#1234 or a story/NNNN branch)", "warning", 0);
		prRule("work-item-title", "Work item title is <Component> - <Short description>", "note", 0);
		prRule("pr-description", "The description says what changed, why, and what to look at", "note", 40);
		prRule("tests-touched", "Changed sources come with a test change", "note", 0);
	}

	// The guideline cards every team gets until its own rules.json says otherwise (same id: the file changes it field by field).
	// Plain English, no names: they travel in the packet and in Copy to agent. Ids are stable; do not reuse one.
	void AddDefaultGuidelines(RuleSet& set)
	{
		const auto card = [&set](const char* id, const char* title, std::vector<std::string> tags, bool checkable, const char* text, std::vector<std::string> checks = {})
		{
			GuidelineCard added;
			added.id = id;
			added.title = title;
			added.tags = std::move(tags);
			added.checkable = checkable;
			added.text = text;
			added.checks = std::move(checks);
			added.source = RuleSource::Default;
			set.guidelines.push_back(std::move(added));
		};
		card("test-design-method", "Test design method: basis, model, coverage items, cases", { "testing", "test-design" }, false,
			"Design tests in order (ISO/IEC/IEEE 29119-2) before writing any `EXPECT_*`:\n\n"
			"1. **Test basis**: what the code must do (requirements, work item, interface, existing behaviour).\n"
			"2. **TD1, test model**: describe the basis as inputs, ranges, states, conditions and effects.\n"
			"3. **TD2, coverage items**: list what must be covered, e.g. each input class, each boundary, each rule of a decision table.\n"
			"4. **TD3, test cases**: for each item write preconditions, inputs or actions, expected results, and which coverage item the case executes.\n\n"
			"Four questions to answer first:\n\n"
			"- What is the code supposed to do?\n"
			"- Which inputs, states and conditions matter?\n"
			"- Which items must be covered, and with which technique?\n"
			"- Which cases are still missing?\n\n"
			"Day to day: do not start with `EXPECT_*`. Write the model and the list of coverage items first (a comment or the work item is enough), "
			"then one test per item, named after what it covers. Keep traceability: every test says why it exists and which item it covers, "
			"and every item has a test or is listed as missing. GoogleTest is the framework; the method is independent of it.",
			{ "test-no-assertion", "test-constant-assertion", "test-name-vague", "test-many-assertions" });
		card("test-design-techniques", "Test design techniques: which one for which code", { "testing", "test-design" }, false,
			"Pick the technique from the shape of the code under test:\n\n"
			"| Code shape | Technique | Coverage items |\n"
			"|---|---|---|\n"
			"| Input falls into classes (valid, invalid, kinds, sizes) | Equivalence Partitioning (EP) | one value per class |\n"
			"| Ranges, limits, thresholds, `<`, `<=`, min, max, array bounds | Boundary Value Analysis (BVA) | just below, on and just above each boundary |\n"
			"| Several conditions combine into effects (`if` chains, flags, modes) | Decision Table (DT) | each rule (column) of the table |\n"
			"| Many parameters, too many combinations | Combinatorial: pairwise or base choice | each pair of values, or each change from the base case |\n"
			"| Ranged input with its own classes | EP + BVA | classes, then the boundaries of each |\n"
			"| Classes that decide a rule | EP + DT | classes as the conditions of the table |\n\n"
			"Rules of thumb:\n\n"
			"- Compare floating-point boundaries with a tolerance (`EXPECT_NEAR`), never with `EXPECT_EQ`.\n"
			"- A boundary in the code (`<` versus `<=`) needs a case on each side of it.\n"
			"- One test, one coverage item: a failure then says which class, boundary or rule broke.\n"
			"- Name tests after the item they cover, not `Test1`.",
			{ "test-float-expect-eq", "test-many-assertions", "test-name-vague" });
		card("branch-and-pr-workflow", "Branch and pull request workflow", { "process", "git", "pr" }, false,
			"**Branch**\n\n"
			"- Create the branch from the work item (the branch tool links it and sets the item Active).\n"
			"- Prefix by kind: `story/` new functionality, `bugfix/` a bug, `refactor/` no behaviour change, `docs/` documentation only.\n"
			"- Form `<prefix>/<id>-<short-kebab-title>`, at most 60 characters.\n"
			"- Commit often, one logical change each: `<type>(<scope>): <summary>` with type feat, fix, refactor, test, docs or chore; English, short.\n\n"
			"**Keep it current**\n\n"
			"- Sync with the remote regularly.\n"
			"- To pick up new work from master, **rebase onto master** (preferred). If conflicts make that impractical, merge master into your branch (fallback).\n"
			"- Never merge your branch into master by hand: integration happens through the pull request.\n\n"
			"**Pull request**\n\n"
			"- Target master, at least one reviewer, work item linked.\n"
			"- Description: what changed, why, and what reviewers should look at.\n"
			"- Complete with **squash** (default) or **fast-forward** (a few clean, meaningful commits). No other merge type.\n"
			"- Tick: complete the work items, delete the source branch. Afterwards delete the local branch too.",
			{ "commit-subject", "subject-length", "branch-name", "target-branch", "work-item", "pr-description" });
		card("backlog-and-board", "Backlog and board", { "process", "backlog" }, false,
			"**Backlog**\n\n"
			"- All work starts in the backlog, not in chat messages, private to-do lists or standalone items.\n"
			"- Structure: **Feature** (why it exists) > **User Story** (what to achieve); a **Bug** is linked to a Feature and treated like any other item.\n"
			"- Create stories and bugs with the + next to their Feature, so they land under it. New items go to the bottom; order decides priority (top = next).\n"
			"- Title: `<Component> - <Short description>`, e.g. `Node Editor - Reorganize node categories`.\n\n"
			"**Board columns**\n\n"
			"New, Selected, Active, Resolved (Closed stays collapsed).\n\n"
			"- New: created and prioritised by backlog position.\n"
			"- Selected: ready to be worked on.\n"
			"- Active: in progress.\n"
			"- Resolved: implemented, ready to be closed.\n\n"
			"**On hold**\n\n"
			"Items tagged `ToDescribe` (not described enough), `ToReview` (needs review by the change board) or `ToDiscuss` (needs a decision) "
			"are not ready: **do not start them**. They stay in New until the tag is removed and the item is selected. Tags show missing readiness, not progress.",
			{ "work-item-title" });
		card("pr-description-contents", "PR description says what, why and what to check", { "process", "pr", "checklist" }, false,
			"The description names what was changed, why it was changed and anything the reviewers should pay attention to. "
			"It saves review time and reduces rounds of feedback.");
		card("pr-merge-type", "Merge type: squash by default, fast-forward when commits are clean", { "process", "pr", "checklist" }, false,
			"The completion settings use **Squash commit** unless the branch holds a few clean, meaningful commits that are worth keeping, "
			"in which case **Merge (fast-forward)** is fine. Other merge types are not used. "
			"Complete the linked work items and delete the source branch.");
	}

	RuleSet DefaultRules()
	{
		RuleSet set;
		for (const StaticCheck& check : StaticCatalogue())
		{
			Rule rule;
			rule.id = check.id;
			rule.title = check.name;
			rule.level = check.level;
			rule.severity = check.severity;
			rule.check = check.id;
			rule.limit = DefaultLimit(check.id);
			if (check.id.rfind("naming-", 0) == 0 || check.id.rfind("thread-", 0) == 0 || check.id.rfind("my-", 0) == 0)
				rule.citation.doc = "RedSquirrel built-in rules";
			if (check.id == "naming-file")
				rule.enabled = false;   // most repositories (third-party code) use lower-case file names: a repository turns it on in its rules.json   // the source of the rules that ship with the app
			set.rules.push_back(rule);
		}
		return set;
	}

	std::vector<std::string> ValidateRule(const Rule& rule)
	{
		std::vector<std::string> problems;
		std::string problem;
		if (rule.id.empty())
			problems.push_back("The rule has no id.");
		if (rule.level < 0 || rule.level > 3)
			problems.push_back("The level must be 0 to 3.");
		if (!KnownSeverity(rule.severity))
			problems.push_back("The severity must be error, warning or note.");
		if (!rule.citation.Empty() && rule.citation.doc.empty())
			problems.push_back("The source needs a doc (the document's name).");
		if (rule.citation.url.find_first_of(" \t\r\n") != std::string::npos)
			problems.push_back("The source url cannot contain spaces or line breaks.");
		if (rule.kind == RuleKind::Static)
		{
			const std::string& check = rule.check.empty() ? rule.id : rule.check;
			const auto& catalogue = StaticCatalogue();
			if (std::none_of(catalogue.begin(), catalogue.end(), [&](const StaticCheck& known) { return known.id == check; }))
				problems.push_back("\"" + check + "\" is not a built-in check.");
			if (rule.limit < 0)
				problems.push_back("The limit cannot be negative.");
		}
		else if (rule.kind == RuleKind::Include)
		{
			if (rule.forbidden.empty() && rule.required.empty() && rule.order.empty())
				problems.push_back("The include rule needs forbidden, required or order.");
			for (const std::vector<std::string>* list : { &rule.forbidden, &rule.required, &rule.order })
				for (const std::string& pattern : *list)
					if (!RegexFine(pattern, problem))
						problems.push_back("\"" + pattern + "\" is not a valid regular expression: " + problem);
		}
		else if (rule.kind == RuleKind::Pr)
		{
			const std::string& check = rule.check.empty() ? rule.id : rule.check;
			const std::vector<std::string>& known = PrCheckIds();
			if (std::find(known.begin(), known.end(), check) == known.end())
				problems.push_back("\"" + check + "\" is not a pull request check (commit-subject, subject-length, work-item, work-item-title, pr-description, "
					"tests-touched, branch-name, diff-content, target-branch).");
			if ((check == "branch-name" || check == "target-branch") && rule.pattern.empty())
				problems.push_back("The branch-name check needs a pattern.");
			if (!rule.pattern.empty() && !RegexFine(rule.pattern, problem))
				problems.push_back("The pattern is not a valid regular expression: " + problem);
			for (const std::string& pattern : rule.forbidden)
				if (!RegexFine(pattern, problem))
					problems.push_back("\"" + pattern + "\" is not a valid regular expression: " + problem);
			if (rule.limit < 0)
				problems.push_back("The limit cannot be negative.");
		}
		else if (rule.kind == RuleKind::BannedApi)
		{
			static const std::regex name(R"(^(::)?[A-Za-z_~][A-Za-z0-9_]*(::[A-Za-z_~][A-Za-z0-9_]*)*$)");
			if (rule.names.empty())
				problems.push_back("The banned-api rule needs names.");
			for (const std::string& banned : rule.names)
				if (!std::regex_match(banned, name))
					problems.push_back("\"" + banned + "\" is not a name (letters, digits, _ and ::).");
			if (rule.match != "call" && rule.match != "identifier")
				problems.push_back("The match must be call or identifier.");
		}
		else
		{
			if (rule.pattern.empty())
				problems.push_back("The rule needs a pattern.");
			else if (!RegexFine(rule.pattern, problem))
				problems.push_back("The pattern is not a valid regular expression: " + problem);
			if (rule.kind == RuleKind::Naming && !KnownSymbol(rule.symbol))
				problems.push_back("The symbol must be function, class, struct, enum, member or namespace.");
			if (rule.kind == RuleKind::FileHeader && (rule.limit < 0 || rule.limit > 500))
				problems.push_back("The header's lines (options.limit) must be 1 to 500.");
		}
		if ((rule.kind == RuleKind::Pattern || rule.kind == RuleKind::Include || rule.kind == RuleKind::BannedApi || rule.kind == RuleKind::FileHeader)
			&& rule.files.empty())
			problems.push_back("The rule needs a files glob.");
		return problems;
	}

	bool ApplyRulesFile(RuleSet& set, const std::string& text, RuleSource source, const std::string& fileLabel)
	{
		const Json document = Json::parse(text, nullptr, false);
		const bool hasRules = document.is_object() && document.contains("rules") && document["rules"].is_array();
		const bool hasGuidelines = document.is_object() && document.contains("guidelines") && document["guidelines"].is_array();
		const bool badList = document.is_object() && ((document.contains("rules") && !hasRules) || (document.contains("guidelines") && !hasGuidelines));
		if (document.is_discarded() || !document.is_object() || (!hasRules && !hasGuidelines) || badList)
		{
			set.notes.push_back(fileLabel + " is not a rules file (an object with a \"rules\" or \"guidelines\" list); it was ignored.");
			return false;
		}
		RuleSet next = set;
		std::set<std::string> seen;
		for (const Json& object : document.value("rules", Json::array()))
		{
			const std::string id = (object.is_object() && object.contains("id") && object["id"].is_string()) ? object["id"].get<std::string>() : std::string();
			// Checks that MSVC Code Analysis now covers were removed; an old file may still name them, and they are ignored.
			if (id == "raw-new-delete" || id == "c-style-cast" || id == "implicit-constructor")
				continue;
			if (id.empty() || !seen.insert(id).second)
			{
				next.notes.push_back(fileLabel + ": a rule without an id, or an id used twice, was left out.");
				continue;
			}
			const auto existing = std::find_if(next.rules.begin(), next.rules.end(), [&](const Rule& rule) { return rule.id == id; });
			Rule rule;
			if (existing != next.rules.end())
				rule = *existing;
			else
			{
				rule.id = id;
				rule.title = id;
				rule.kind = RuleKind::Pattern;   // a new rule without a kind is a pattern rule; the checks below say what is missing
			}
			const std::string kindProblem = ApplyFields(rule, object);
			std::vector<std::string> problems = ValidateRule(rule);
			if (!kindProblem.empty())
				problems.insert(problems.begin(), kindProblem);
			if (!problems.empty())
			{
				next.notes.push_back(fileLabel + ": rule \"" + id + "\" was left out. " + problems.front());
				continue;
			}
			rule.source = source;
			if (existing != next.rules.end())
			{
				if (existing->locked && source == RuleSource::Personal)
				{
					Rule kept = StricterOnly(*existing, rule, next.notes);
					kept.source = existing->source;   // still the team's rule, only stricter
					*existing = kept;
				}
				else
					*existing = rule;
			}
			else
				next.rules.push_back(rule);
		}
		std::set<std::string> seenCards;
		for (const Json& object : document.value("guidelines", Json::array()))
		{
			const std::string id = (object.is_object() && object.contains("id") && object["id"].is_string()) ? object["id"].get<std::string>() : std::string();
			if (id.empty() || !seenCards.insert(id).second)
			{
				next.notes.push_back(fileLabel + ": a guideline card without an id, or an id used twice, was left out.");
				continue;
			}
			const auto existing = std::find_if(next.guidelines.begin(), next.guidelines.end(), [&](const GuidelineCard& card) { return card.id == id; });
			GuidelineCard card;
			if (existing != next.guidelines.end())
				card = *existing;
			else
			{
				card.id = id;
				card.title = id;
			}
			ApplyCardFields(card, object);
			const std::vector<std::string> problems = ValidateGuideline(card);
			if (!problems.empty())
			{
				next.notes.push_back(fileLabel + ": guideline \"" + id + "\" was left out. " + problems.front());
				continue;
			}
			card.source = source;
			for (const std::string& check : card.checks)
				if (next.Find(check) == nullptr)
					next.notes.push_back(fileLabel + ": guideline \"" + id + "\" names the check \"" + check + "\", which is not a rule.");
			if (existing != next.guidelines.end())
				*existing = card;
			else
				next.guidelines.push_back(card);
		}
		set = std::move(next);
		return true;
	}

	std::filesystem::path TeamRulesFile(const std::filesystem::path& repositoryRoot)
	{
		return (repositoryRoot / ".redsquirrel" / "rules.json");
	}

	std::filesystem::path PersonalRulesFile(const std::filesystem::path& userDataFolder)
	{
		return (userDataFolder / "rules.json");
	}

	namespace
	{
		// The file's text; when it is missing or cut short, its .bak (a crash between the two renames of a save leaves only that).
		bool ReadWhole(const std::filesystem::path& file, std::string& text)
		{
			text.clear();
			std::ifstream stream(file, std::ios::binary);
			if (stream)
			{
				std::ostringstream buffer;
				buffer << stream.rdbuf();
				text = buffer.str();
				if (!nlohmann::json::parse(text, nullptr, false).is_discarded())
					return true;
			}
			if (const std::optional<nlohmann::json> backup = ReadJsonWithBackup(file))
			{
				text = backup->dump();
				return true;
			}
			return !text.empty();   // damaged and no backup: the text still tells the person so
		}
	}

	RuleSet LoadRules(const std::filesystem::path& repositoryRoot, const std::filesystem::path& userDataFolder)
	{
		std::string teamText;
		const bool hasTeam = (!repositoryRoot.empty() && ReadWhole(TeamRulesFile(repositoryRoot), teamText));
		return LoadRulesFromText(hasTeam ? &teamText : nullptr, userDataFolder);
	}

	RuleSet LoadRulesFromText(const std::string* teamRulesText, const std::filesystem::path& userDataFolder)
	{
		RuleSet set = DefaultRules();
		AddDefaultPrRules(set);
		AddDefaultGuidelines(set);
		std::string text;
		if (teamRulesText != nullptr)
			ApplyRulesFile(set, *teamRulesText, RuleSource::Team, "The team's rules.json");
		if (!userDataFolder.empty() && ReadWhole(PersonalRulesFile(userDataFolder), text))
			ApplyRulesFile(set, text, RuleSource::Personal, "Your rules.json");
		return set;
	}

	std::string RulesFileText(const std::vector<Rule>& rules, const std::vector<GuidelineCard>& guidelines)
	{
		Json list = Json::array();
		for (const Rule& rule : rules)
		{
			Json object = { { "id", rule.id }, { "title", rule.title }, { "level", rule.level }, { "severity", rule.severity },
				{ "enabled", rule.enabled }, { "kind", RuleKindName(rule.kind) } };
			if (rule.locked)
				object["locked"] = true;
			if (!rule.citation.Empty())
				object["source"] = rule.citation.ToJson();
			if (rule.kind == RuleKind::Static)
			{
				if (!rule.check.empty() && rule.check != rule.id)
					object["check"] = rule.check;
				if (rule.limit > 0)
					object["options"] = { { "limit", rule.limit } };
			}
			else
			{
				object["message"] = rule.message;
				if (rule.kind != RuleKind::Naming)
					object["files"] = rule.files;
				if (rule.kind == RuleKind::Pattern || rule.kind == RuleKind::Naming || rule.kind == RuleKind::FileHeader)
					object["pattern"] = rule.pattern;
				if (rule.kind == RuleKind::Naming)
					object["symbol"] = rule.symbol;
				if (rule.kind == RuleKind::FileHeader && rule.limit > 0)
					object["options"] = { { "limit", rule.limit } };
				if (rule.kind == RuleKind::Include)
				{
					object["forbidden"] = rule.forbidden;
					object["required"] = rule.required;
					object["order"] = rule.order;
				}
				if (rule.kind == RuleKind::Pr)
				{
					object.erase("files");
					object["check"] = rule.check.empty() ? rule.id : rule.check;
					if (!rule.pattern.empty())
						object["pattern"] = rule.pattern;
					if (rule.limit > 0)
						object["options"] = { { "limit", rule.limit } };
					const auto listed = [&](const char* key, const std::vector<std::string>& values)
					{
						if (!values.empty())
							object[key] = values;
					};
					listed("forbidden", rule.forbidden);
					listed("names", rule.names);
					listed("sources", rule.sources);
					listed("tests", rule.tests);
				}
				if (rule.kind == RuleKind::BannedApi)
				{
					object["names"] = rule.names;
					object["match"] = rule.match;
					if (rule.members)
						object["members"] = true;
					if (!rule.replacement.empty())
						object["replacement"] = rule.replacement;
				}
			}
			list.push_back(object);
		}
		Json document = { { "$schema", "rs-schema/rules.schema.json" }, { "version", 1 }, { "rules", list } };
		if (!guidelines.empty())
		{
			Json cards = Json::array();
			for (const GuidelineCard& card : guidelines)
				cards.push_back(CardJson(card));
			document["guidelines"] = cards;
		}
		return (document.dump(2) + "\n");
	}

	bool SaveRulesFile(const std::filesystem::path& file, const std::vector<Rule>& rules, std::string& error)
	{
		for (const Rule& rule : rules)
		{
			const std::vector<std::string> problems = ValidateRule(rule);
			if (!problems.empty())
			{
				error = "Rule \"" + rule.id + "\": " + problems.front();
				return false;
			}
		}
		// The cards in the file are not the rules editor's: they stay as they are.
		Json document = Json::parse(RulesFileText(rules));
		Json existing;
		if (!ExistingFile(file, existing, error))
			return false;
		if (existing.contains("guidelines") && existing["guidelines"].is_array())
			document["guidelines"] = existing["guidelines"];
		// No .bak: the team's file is in the repository, where a stray backup would show up as a change.
		return WriteFileAtomic(file, document.dump(2) + "\n", error, false);
	}

	bool SaveGuidelinesFile(const std::filesystem::path& file, const std::vector<GuidelineCard>& guidelines, std::string& error)
	{
		std::set<std::string> ids;
		for (const GuidelineCard& card : guidelines)
		{
			const std::vector<std::string> problems = ValidateGuideline(card);
			if (!problems.empty() || !ids.insert(card.id).second)
			{
				error = "Guideline \"" + card.id + "\": " + (problems.empty() ? std::string("the id is used twice.") : problems.front());
				return false;
			}
		}
		Json document;
		if (!ExistingFile(file, document, error))
			return false;
		document["$schema"] = "rs-schema/rules.schema.json";
		document["version"] = 1;
		if (!document.contains("rules") || !document["rules"].is_array())
			document["rules"] = Json::array();
		Json cards = Json::array();
		for (const GuidelineCard& card : guidelines)
			cards.push_back(CardJson(card));
		document["guidelines"] = cards;
		return WriteFileAtomic(file, document.dump(2) + "\n", error, false);
	}
}

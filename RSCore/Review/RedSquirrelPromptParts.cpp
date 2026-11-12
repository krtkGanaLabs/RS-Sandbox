#include "RedSquirrelPromptParts.h"

#include <algorithm>
#include <cstdlib>
#include <fstream>
#include <sstream>

#include "RedSquirrelAgentNodes.h"
#include "RedSquirrelFlowDsl.h"
#include "RedSquirrelFlowRun.h"
#include "RedSquirrelPrContext.h"
#include "nlohmann/json.hpp"

namespace redsquirrel
{
	namespace
	{
		using Json = nlohmann::json;

		PromptPart Header(const std::string& id, const std::string& title, const std::string& text)
		{
			return { id, PromptPartKind::Header, title, text, {}, 400 };
		}

		PromptPart Footer(const std::string& id, const std::string& title, const std::string& text)
		{
			return { id, PromptPartKind::Footer, title, text, {}, 300 };
		}

		PromptPart Cards(const std::string& id, const std::string& title, std::vector<std::string> cards, int budget)
		{
			return { id, PromptPartKind::Cards, title, {}, std::move(cards), budget };
		}

		// The text cut to about `tokens` tokens at a line end, with a note saying so.
		std::string CutTo(const std::string& text, int tokens)
		{
			const std::size_t most = static_cast<std::size_t>((std::max)(tokens, 0)) * 4;
			if (text.size() <= most)
				return text;
			std::size_t end = text.rfind('\n', most);
			if (end == std::string::npos || end < most / 2)
				end = most;
			return (text.substr(0, end) + "\n\n(cut to about " + std::to_string(tokens) + " tokens)");
		}

		const std::string* FirstSet(const std::map<std::string, std::string>& values, const std::vector<std::string>& names)
		{
			for (const std::string& name : names)
			{
				const auto found = values.find(name);
				if (found != values.end() && found->second.find_first_not_of(" \t\r\n") != std::string::npos)
					return &found->second;
			}
			return nullptr;
		}

		std::string JoinList(const std::vector<std::string>& items, const std::string& separator)
		{
			std::string text;
			for (const std::string& item : items)
				text += (text.empty() ? "" : separator) + item;
			return text;
		}

		PromptPartKind KindFrom(const std::string& name, bool& known)
		{
			known = true;
			if (name == "header")
				return PromptPartKind::Header;
			if (name == "footer")
				return PromptPartKind::Footer;
			if (name == "cards")
				return PromptPartKind::Cards;
			known = false;
			return PromptPartKind::Header;
		}
	}

	const char* PromptPartKindName(PromptPartKind kind)
	{
		switch (kind)
		{
		case PromptPartKind::Header: return "header";
		case PromptPartKind::Footer: return "footer";
		case PromptPartKind::Cards: return "cards";
		}
		return "header";
	}

	const std::vector<PromptCard>& PromptCards()
	{
		// Priority: 0 is kept first; the changes are never cut.
		static const std::vector<PromptCard> cards = {
			{ "story", "Story", { "packet.card.story", "story" }, 1500, "No story: the Azure DevOps copy has none for this branch.", 2 },
			{ "pr", "Pull request", { "packet.card.pr", "pr" }, 1500, "No pull request in the Azure DevOps copy for this branch.", 3 },
			{ "changes", "Changes", { "packet.card.changes", "diff", "changes" }, 6000, "No changed files.", 0, true },
			{ "context", "Gather Context", { "packet.card.context" }, 24000, "No context was gathered.", 1 },
			{ "checks", "Checks", { "packet.card.checks", "findings", "joined" }, 2000, "No new findings on the changed lines.", 4 },
			{ "guidelines", "Guidelines", { "packet.card.guidelines", "guidelines" }, 2000, "No guidelines page is pinned (Settings, Wiki).", 5 },
			{ "callers", "Callers", { "callers" }, 2000, "No callers were looked up.", 8 },
			{ "callees", "Callees", { "callees" }, 1500, "No callees were looked up.", 11 },
			{ "code", "Code", { "code" }, 3000, "No code was read.", 6 },
			{ "tests", "Tests", { "tests", "testRun", "packet.card.tests" }, 2000, "No tests were listed or run.", 10 },
			{ "history", "Test history", { "history", "stats" }, 1500, "No test history.", 12 },
			{ "commits", "Commits", { "commits", "results" }, 1500, "No commits were listed.", 13 },
			{ "findings", "Findings", { "joined", "results", "findings", "baseline" }, 4000, "No findings.", 7 },
			{ "overview", "Overview", { "overview", "view", "symbols", "family", "slots", "found" }, 3000, "No overview was made.", 9 },
			{ "ui", "UI state", { "ui.state" }, 800, "No UI state was recorded.", 14 },
			{ "notes", "Notes", { "reply", "feedback" }, 1000, "(no notes)", 15 },
		};
		return cards;
	}

	const PromptCard* FindPromptCard(const std::string& id)
	{
		const std::vector<PromptCard>& cards = PromptCards();
		const auto found = std::find_if(cards.begin(), cards.end(), [&](const PromptCard& card) { return card.id == id; });
		return (found == cards.end() ? nullptr : &*found);
	}

	const std::vector<PromptPart>& BuiltInPromptParts()
	{
		static const std::vector<PromptPart> parts = {
			// Headers: what the model is and does
			Header("review.strict", "Review, strict", "Review the pull request below as a strict senior C++ reviewer who did not write it. Check it against "
				"the story and the guidelines. Everything you need is in the cards below; do not search the repository."),
			Header("review.friendly", "Review, friendly", "Review the pull request below as a helpful colleague: real problems first, then what could be "
				"simpler. Keep it short and kind; everything you need is in the cards below."),
			Header("review.safety", "Review, machine safety", "Review the change below for a motion-control code base: threads, lifetimes, units, limits "
				"and error paths first, style last."),
			Header("review_perf", "Review, efficiency", "Review the change below for efficiency: needless copies, allocations in loops, work repeated per "
				"call, heavy includes and lock contention."),
			Header("self.strict", "Self-review, strict", "Review my change below as a strict senior C++ reviewer before I open the pull request. Look for "
				"bugs, unsafe changes, threading and lifetime problems, and missing tests."),
			Header("self.quick", "Self-review, quick", "Give my change below a quick look before I push: only problems that would block the merge."),
			Header("describe.plain", "Describe, plain", "Write the pull request description for the change below."),
			Header("describe.reviewer", "Describe, for reviewers", "Write the pull request description for its reviewers: what changed, what to look "
				"at first and why."),
			Header("testplan.cases", "Test plan, cases", "Plan the tests for the change below. The callers show what else the change reaches."),
			Header("testplan.risk", "Test plan, by risk", "Plan tests for the change below by risk: what is most likely to break, and which test would show it."),
			Header("risk.rate", "Risk, per function", "Assess the risk of the change below for a motion-control code base."),
			Header("risk.release", "Risk, before a release", "Decide whether the change below is safe to merge before a release, and name what could "
				"go wrong on the machine."),
			Header("brief.reviewer", "Reviewer brief", "Write a short brief for the person who reviews the change below: where to start, what is risky, "
				"what can be skimmed."),
			Header("replies.threads", "Replies, by thread", "Draft replies to the open review threads of the pull request below. Agree where the "
				"reviewer is right and say what changes; explain briefly where not."),
			Header("replies.friendly", "Replies, friendly", "Draft short, friendly replies to the review comments below, one per thread, each opening "
				"with what was done about it."),
			Header("blast.radius", "Blast radius", "Name everything the change below can reach: callers, overrides, threads, files that include the "
				"changed headers, and the tests that cover them."),
			Header("api.break", "API break check", "Check the change below for breaking changes to interfaces others use: signatures, virtual "
				"functions, enums, constants and headers."),
			Header("explain.symbol", "Explain a symbol", "Explain the code below to a developer new to it: what it does, why, and what calls it."),
			Header("where.used", "Where it is used", "Say where the symbol below is used and what each use expects from it."),
			Header("reach.path", "How X reaches Y", "Explain how the first thing named in the question reaches the second, step by step, with "
				"file:line for each step."),
			Header("impact.change", "Impact of a change", "Say what would be affected if the code below changed: callers, the data it touches, tests."),
			Header("tour.module", "Module tour", "Give an onboarding tour of the module below: its parts, where to start reading, and the main paths "
				"through it."),
			Header("triage.failure", "Failure triage", "Draft a triage of the failing tests below: the likely cause, the code to look at, and the next "
				"step to confirm it."),
			Header("efficiency.scan", "Efficiency scan", "Go through the findings and code below for efficiency problems and rank them by how much "
				"time they cost."),
			Header("hotspots", "Hotspots", "Name the hotspots below: the functions most worth simplifying, and why."),
			Header("include.cost", "Include cost", "Say which includes below cost the most build time and how to cut them."),
			Header("complexity.trend", "Complexity trend", "Describe how the complexity changed across the tags below and which parts grew most."),
			Header("commit.check", "Commit message check", "Check the commit messages below against the team format <type>(<scope>): <summary> "
				"(feat, fix, refactor, test, docs, chore): a short imperative subject in English, one logical change per commit."),
			Header("pr.hygiene", "PR hygiene", "Check the pull request below for hygiene: title, description, linked story, size, tests and open threads."),
			// Footers: the form of the answer
			Footer("findings_json", "Findings as JSON", "Answer only with JSON: {\"findings\": [{\"file\": \"path\", \"line\": 1, \"severity\": "
				"\"must-fix\" or \"suggestion\", \"problem\": \"...\", \"fix\": \"...\"}]}. An empty list when nothing is found."),
			Footer("steps_json", "Steps as JSON", "Answer only with JSON: {\"steps\": [{\"step\": 1, \"what\": \"...\", \"where\": \"path:line\"}]}."),
			Footer("short_md", "Short Markdown", "Answer in short Markdown: at most 10 bullets, with file:line where it helps. Say \"nothing found\" "
				"when there is nothing."),
			Footer("checklist", "Checklist", "Answer as a Markdown checklist (- [ ] item), one item per thing to check or do."),
			Footer("reply_drafts", "Reply drafts", "Answer with one reply per thread: the thread in one line, then the reply to paste. Short and "
				"friendly, no boilerplate."),
			Footer("list", "List with fixes", "Answer as a list: file:line, the problem, the fix. Separate must-fix from suggestions. Say \"nothing "
				"found\" when there is nothing."),
			Footer("headings", "Description headings", "Use the headings Summary, Why, What changed, How it was tested, Risks. Plain language, no "
				"marketing."),
			Footer("testcases", "Test cases", "List test cases with inputs and expected results, and mark which existing tests already cover them."),
			Footer("rating", "Risk rating", "Rate each changed function low, medium or high with one reason each, then name the riskiest one."),
			Footer("table", "Table", "Answer as a Markdown table with one row per item, then one line with the thing to do first."),
			// Card sets: the context, in reading order
			Cards("pr.small", "PR, small", { "story", "pr", "changes", "context:4000", "checks", "guidelines" }, 10000),
			Cards("pr.full", "PR, full", { "story", "pr", "changes", "context", "checks", "guidelines" }, 32000),
			Cards("self.small", "Self-review, small", { "story", "changes", "context:4000", "checks", "guidelines" }, 9000),
			Cards("self.full", "Self-review, full", { "story", "changes", "context", "checks", "guidelines", "tests" }, 30000),
			Cards("describe", "Describe", { "story", "pr", "changes" }, 7000),
			Cards("story", "Story only", { "story" }, 1500),
			Cards("changes", "Changes and checks", { "changes", "checks" }, 8000),
			Cards("callers", "Code and callers", { "code", "callers", "callees" }, 6500),
			Cards("tests", "Tests", { "tests", "history" }, 3500),
			Cards("tests.design", "Tests with test-design guidelines", { "tests", "history", "guidelines" }, 6000),
			Cards("history", "History", { "commits", "history" }, 3000),
			Cards("checks", "Checks and guidelines", { "findings", "guidelines" }, 6000),
			Cards("guidelines", "Guidelines only", { "guidelines" }, 2000),
			Cards("ui", "UI state", { "ui" }, 800),
			Cards("replies", "Threads", { "pr", "changes", "guidelines", "notes" }, 7500),
			Cards("analysis", "Analysis", { "findings", "overview", "code" }, 9000),
			Cards("code", "Code", { "code", "overview", "callers" }, 7000),
		};
		return parts;
	}

	std::filesystem::path PromptPartsFile(const std::filesystem::path& repoRoot)
	{
		return (repoRoot / ".redsquirrel" / "flows" / "parts.json");
	}

	bool ReadPromptPartsFile(const std::filesystem::path& file, std::vector<PromptPart>& parts, std::vector<std::string>* notes)
	{
		const auto note = [notes](const std::string& text)
		{
			if (notes != nullptr)
				notes->push_back(text);
		};
		std::error_code code;
		if (!std::filesystem::is_regular_file(file, code))
			return false;
		std::ifstream stream(file, std::ios::binary);
		std::ostringstream text;
		text << stream.rdbuf();
		const Json document = Json::parse(text.str(), nullptr, false);
		const std::string label = file.filename().string();
		if (document.is_discarded() || !document.is_object() || !document.contains("parts") || !document["parts"].is_array())
		{
			note(label + " is not { \"parts\": [ ... ] }; its parts are not used");
			return false;
		}
		// Every field is checked for its type: a wrong one is a note and that part or field is left out.
		const auto string = [](const Json& item, const char* key) { return (item.contains(key) && item[key].is_string() ? item[key].get<std::string>() : std::string()); };
		for (const Json& item : document["parts"])
		{
			if (!item.is_object())
			{
				note(label + ": a part that is not an object was left out");
				continue;
			}
			bool known = false;
			const PromptPartKind kind = KindFrom(string(item, "kind"), known);
			const std::string id = string(item, "id");
			if (!known || id.empty())
			{
				note(label + ": a part without an id or a kind (header, footer, cards) was left out");
				continue;
			}
			const int fallback = kind == PromptPartKind::Cards ? 8000 : 400;
			int budget = fallback;
			if (item.contains("budget"))
			{
				if (item["budget"].is_number_integer() && item["budget"].get<long long>() > 0 && item["budget"].get<long long>() <= 1000000)
					budget = static_cast<int>(item["budget"].get<long long>());
				else
					note(label + ": the budget of " + id + " is not a positive whole number; " + std::to_string(fallback) + " is used");
			}
			PromptPart part{ id, kind, string(item, "title").empty() ? id : string(item, "title"), string(item, "text"), {}, budget };
			if (item.contains("cards") && item["cards"].is_array())
			{
				for (const Json& card : item["cards"])
				{
					if (!card.is_string())
						continue;
					const std::string entry = card.get<std::string>();
					const std::size_t colon = entry.find(':');
					if (FindPromptCard(entry.substr(0, colon)) == nullptr)
					{
						note(label + ": " + id + " names no card \"" + entry.substr(0, colon) + "\"");
						continue;
					}
					char* end = nullptr;
					const long tokens = colon == std::string::npos ? 1 : std::strtol(entry.c_str() + colon + 1, &end, 10);
					if (colon != std::string::npos && (end == nullptr || *end != '\0' || tokens <= 0))
					{
						note(label + ": \"" + entry + "\" in " + id + " has no token budget; the card's own is used");
						part.cards.push_back(entry.substr(0, colon));
						continue;
					}
					part.cards.push_back(entry);
				}
			}
			else if (kind == PromptPartKind::Cards)
				note(label + ": the card set " + id + " lists no cards");
			const auto same = std::find_if(parts.begin(), parts.end(), [&](const PromptPart& other) { return other.kind == kind && other.id == id; });
			if (same != parts.end())
				*same = std::move(part);
			else
				parts.push_back(std::move(part));
		}
		return true;
	}

	std::string PromptPartsJson(const std::vector<PromptPart>& parts)
	{
		Json list = Json::array();
		for (const PromptPart& part : parts)
		{
			Json item = { { "id", part.id }, { "kind", PromptPartKindName(part.kind) }, { "title", part.title }, { "budget", part.budgetTokens } };
			if (part.kind == PromptPartKind::Cards)
				item["cards"] = part.cards;
			else
				item["text"] = part.text;
			list.push_back(item);
		}
		return (Json({ { "parts", list } }).dump(1) + "\n");
	}

	std::vector<PromptPart> LoadPromptParts(const std::filesystem::path& repoRoot, std::vector<std::string>* notes)
	{
		std::vector<PromptPart> parts = BuiltInPromptParts();
		if (!repoRoot.empty())
			ReadPromptPartsFile(PromptPartsFile(repoRoot), parts, notes);
		return parts;
	}

	const PromptPart* FindPromptPart(const std::vector<PromptPart>& parts, PromptPartKind kind, const std::string& id)
	{
		const auto found = std::find_if(parts.begin(), parts.end(), [&](const PromptPart& part) { return part.kind == kind && part.id == id; });
		return (found == parts.end() ? nullptr : &*found);
	}

	AssembledPrompt AssemblePrompt(const PromptRequest& request, const std::map<std::string, std::string>& values)
	{
		struct Slot
		{
			const PromptCard* card = nullptr;
			std::string title;
			std::string text;
			int budget = 0;
			bool included = true;
		};
		AssembledPrompt prompt;
		if (request.header != nullptr && !request.header->text.empty())
			prompt.text += request.header->text + "\n\n";
		std::vector<Slot> slots;
		if (request.cards != nullptr)
			for (const std::string& entry : request.cards->cards)
			{
				const std::size_t colon = entry.find(':');
				const PromptCard* card = FindPromptCard(entry.substr(0, colon));
				if (card == nullptr)
				{
					prompt.notes.push_back("no card \"" + entry.substr(0, colon) + "\"");
					continue;
				}
				Slot slot{ card, card->title, {}, card->budgetTokens, true };
				if (colon != std::string::npos)
				{
					char* end = nullptr;
					const long budget = std::strtol(entry.c_str() + colon + 1, &end, 10);
					if (end != nullptr && *end == '\0' && budget > 0 && budget <= 1000000)
						slot.budget = static_cast<int>(budget);
					else
						prompt.notes.push_back("\"" + entry + "\": the budget is not a number of tokens; the card's own " + std::to_string(card->budgetTokens) + " is used");
				}
				const std::string* value = FirstSet(values, card->values);
				slot.text = value != nullptr ? *value : card->empty;
				if (value == nullptr)
					prompt.missing.push_back(card->id);
				if (card->id == "guidelines" && !request.guidelineTags.empty())
				{
					// The slot for guideline cards chosen by tag: the tags are named, the page follows.
					slot.title += " (tags: " + JoinList(request.guidelineTags, ", ") + ")";
					slot.text = "Tags: " + JoinList(request.guidelineTags, ", ") + "\n\n" + slot.text;
				}
				slots.push_back(std::move(slot));
			}
		// The budget goes to the cards by priority, and the changed code is never cut: it is reserved first, then the most
		// related cards get theirs, and the least related are cut or left out first. They are written in reading order.
		int remaining = request.budgetTokens > 0 ? request.budgetTokens : request.cards != nullptr ? request.cards->budgetTokens : 0;
		const bool limited = remaining > 0;
		std::vector<std::size_t> order(slots.size());
		for (std::size_t index = 0; index < order.size(); ++index)
			order[index] = index;
		std::stable_sort(order.begin(), order.end(), [&](std::size_t left, std::size_t right) { return slots[left].card->priority < slots[right].card->priority; });
		for (const std::size_t index : order)
		{
			Slot& slot = slots[index];
			const int tokens = EstimateTokens(slot.text);
			if (slot.card->neverCut)
			{
				if (limited && tokens > remaining)
					prompt.cut.push_back(slot.card->id + " (kept whole: " + std::to_string(tokens - remaining) + " tokens over the budget)");
				remaining -= tokens;
				continue;
			}
			int budget = slot.budget;
			if (limited)
			{
				if (remaining < 100)
				{
					slot.included = false;
					prompt.cut.push_back(slot.card->id + " (left out: budget)");
					continue;
				}
				budget = (std::min)(budget, remaining);
			}
			if (tokens > budget)
			{
				prompt.cut.push_back(slot.card->id + " (cut to " + std::to_string(budget) + " of " + std::to_string(tokens) + " tokens)");
				slot.text = CutTo(slot.text, budget);
			}
			if (limited)
				remaining -= (std::min)(EstimateTokens(slot.text), remaining);
		}
		for (const Slot& slot : slots)
		{
			if (!slot.included)
				continue;
			prompt.cards.push_back(slot.card->id);
			prompt.text += "## " + slot.title + "\n\n" + slot.text + (slot.text.empty() || slot.text.back() != '\n' ? "\n\n" : "\n");
		}
		if (!prompt.cut.empty())
			prompt.text += "## Not included (budget)\n\n- " + JoinList(prompt.cut, "\n- ") + "\n\n";
		if (!request.extra.empty())
			prompt.text += request.extra + "\n\n";
		if (request.footer != nullptr && !request.footer->text.empty())
			prompt.text += request.footer->text + "\n";
		prompt.tokens = EstimateTokens(prompt.text);
		return prompt;
	}

	NodePromptParts::NodePromptParts()
	{
		AddProperty({ "header", "Header", PropertyKind::Text, "review.strict", {}, "A header part: review.strict, self.strict, describe.plain, explain.symbol, ..." });
		AddProperty({ "cards", "Cards", PropertyKind::Text, "pr.small", {}, "A card set: pr.small, pr.full, story, changes, callers, tests, history, checks, guidelines, ui, ..." });
		AddProperty({ "footer", "Footer", PropertyKind::Text, "list", {}, "A footer part: findings_json, steps_json, short_md, checklist, reply_drafts, list, ..." });
		AddProperty({ "extra", "Extra", PropertyKind::MultilineText, "", {}, "Text after the cards and before the footer; {{name}} is replaced by that value" });
		AddProperty({ "guidelineTags", "Guideline tags", PropertyKind::List, "", {}, "Tags of the guideline cards to include, one per line (the slot for guideline selection)" });
		AddProperty({ "budget", "Token budget", PropertyKind::Number, "0", {}, "Most tokens of all cards; 0 uses the card set's" });
		AddProperty({ "output", "Writes", PropertyKind::Text, "prompt", {}, "The prompt; <name>.tokens, .cut and .missing get the rest" });
	}

	NodeResult NodePromptParts::Execute(FlowContext& context)
	{
		const std::vector<PromptPart> parts = LoadPromptParts(context.services != nullptr ? context.services->root : std::filesystem::path());
		PromptRequest request;
		request.header = FindPromptPart(parts, PromptPartKind::Header, Text("header"));
		request.cards = FindPromptPart(parts, PromptPartKind::Cards, Text("cards"));
		request.footer = FindPromptPart(parts, PromptPartKind::Footer, Text("footer"));
		const std::pair<const char*, const PromptPart*> chosen[] = { { "header", request.header }, { "cards", request.cards }, { "footer", request.footer } };
		for (const auto& [key, found] : chosen)
			if (!Text(key).empty() && found == nullptr)
				return NodeResult(std::string("Unknown ") + key + " part \"" + Text(key) + "\"");
		request.extra = FillValues(Text("extra"), context.values);
		request.guidelineTags = List("guidelineTags");
		request.budgetTokens = Number("budget", 0);
		const AssembledPrompt prompt = AssemblePrompt(request, context.values);
		const std::string output = Text("output");
		context.values[output] = prompt.text;
		context.values[output + ".tokens"] = std::to_string(prompt.tokens);
		context.values[output + ".cut"] = JoinList(prompt.cut, "\n");
		context.values[output + ".missing"] = JoinList(prompt.missing, "\n");
		context.values[output + ".notes"] = JoinList(prompt.notes, "\n");
		context.values["prompt.guidelineTags"] = JoinList(request.guidelineTags, "\n");
		return { NodeState::Done, kPin1, std::to_string(prompt.tokens) + " tokens" + (prompt.cut.empty() ? "" : ", " + std::to_string(prompt.cut.size()) + " cut") };
	}

	std::vector<std::string> NodePromptParts::Problems() const
	{
		std::vector<std::string> problems;
		const std::vector<PromptPart>& parts = BuiltInPromptParts();
		const auto check = [&](const char* key, PromptPartKind kind)
		{
			if (!Text(key).empty() && FindPromptPart(parts, kind, Text(key)) == nullptr)
				problems.push_back(std::string("no built-in ") + PromptPartKindName(kind) + " part \"" + Text(key) + "\" (a team part in parts.json is found when it runs)");
		};
		check("header", PromptPartKind::Header);
		check("cards", PromptPartKind::Cards);
		check("footer", PromptPartKind::Footer);
		if (Text("output").empty())
			problems.push_back("the prompt goes nowhere (set Writes)");
		return problems;
	}

	void RegisterPromptPartNodes(FlowRegistry& registry)
	{
		registry.Register<NodePromptParts>("PR/PromptParts");
		AllowInDryRun("NodePromptParts");   // it only writes values from values
		// llm.prompt:<id> uses the header part of that id as its instructions.
		SetPromptPartResolver([](const std::string& id) -> std::optional<std::string>
		{
			const PromptPart* part = FindPromptPart(BuiltInPromptParts(), PromptPartKind::Header, id);
			return (part != nullptr ? std::optional<std::string>(part->text) : std::nullopt);
		});
	}
}

#pragma once

// Prompt parts: the pieces a packet prompt is made of, kept by id so a flow names them and a tester mixes them.
//   header  what the model is asked to be and do ("review.strict", "describe", "explain")
//   footer  the form of the answer ("findings_json", "steps_json", "short_md", "checklist", "reply_drafts")
//   cards   a set of context cards in reading order, each card with its own token budget and the set with a total
//           ("pr.small", "pr.full", "story", "changes", "callers", "tests", "history", "checks", "guidelines", "ui")
// A card takes its text from a run value (the Gather Context packet's cards, a command's output); a card with nothing
// gets its empty-state line, so the model knows it is missing rather than searching for it. Cards over their budget are
// cut at the end of their text, the least related first (the changed code never), and the cut ones are listed under
// "Not included (budget)".
//
// The Guidelines card is a slot: it reads the pinned guidelines page and takes tags (guidelineTags), which a later
// guideline selection fills; today the tags are shown on the card and handed on as prompt.guidelineTags.

#include <filesystem>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "RedSquirrelFlowRegistry.h"

namespace redsquirrel
{
	enum class PromptPartKind { Header, Footer, Cards };
	const char* PromptPartKindName(PromptPartKind kind);   // "header", "footer", "cards"

	struct PromptCard
	{
		std::string id;                    // "story"
		std::string title;                 // "Story"
		std::vector<std::string> values;   // run values to read, the first that is set wins
		int budgetTokens = 0;              // most tokens of this card
		std::string empty;                 // shown when no value is set
		int priority = 0;                  // the budget goes to lower numbers first; higher ones are cut first
		bool neverCut = false;             // the changed code: kept whole even over the budget (said in the cut list)
	};

	struct PromptPart
	{
		std::string id;
		PromptPartKind kind = PromptPartKind::Header;
		std::string title;                 // for the picker
		std::string text;                  // header and footer
		std::vector<std::string> cards;    // cards: ids, "context:4000" sets that card's budget in this set
		int budgetTokens = 0;              // header/footer: most tokens of the text; cards: of all cards together
	};

	const std::vector<PromptCard>& PromptCards();
	const PromptCard* FindPromptCard(const std::string& id);
	const std::vector<PromptPart>& BuiltInPromptParts();
	// The built-in parts and the team's (<repo>/.redsquirrel/flows/parts.json, a same id and kind replaces); `notes` tells
	// what the file got wrong; a field of the wrong type is a note, never an error.
	std::vector<PromptPart> LoadPromptParts(const std::filesystem::path& repoRoot, std::vector<std::string>* notes = nullptr);
	const PromptPart* FindPromptPart(const std::vector<PromptPart>& parts, PromptPartKind kind, const std::string& id);
	std::filesystem::path PromptPartsFile(const std::filesystem::path& repoRoot);
	// Adds the parts of a parts file (a same id and kind replaces); false when the file is missing or not readable.
	bool ReadPromptPartsFile(const std::filesystem::path& file, std::vector<PromptPart>& parts, std::vector<std::string>* notes = nullptr);
	// A parts file's text: { "parts": [ { id, kind, title, text or cards, budget } ] }.
	std::string PromptPartsJson(const std::vector<PromptPart>& parts);

	struct AssembledPrompt
	{
		std::string text;                  // header, cards, extra, footer
		int tokens = 0;
		std::vector<std::string> cards;    // the card ids in the text
		std::vector<std::string> cut;      // "context (cut to 4000 of 9100 tokens)", "tests (left out: budget)"
		std::vector<std::string> missing;  // cards with no value
		std::vector<std::string> notes;    // a card id or budget that did not read
	};

	struct PromptRequest
	{
		const PromptPart* header = nullptr;
		const PromptPart* cards = nullptr;
		const PromptPart* footer = nullptr;
		std::string extra;
		std::vector<std::string> guidelineTags;
		int budgetTokens = 0;              // 0: the card set's
	};

	AssembledPrompt AssemblePrompt(const PromptRequest& request, const std::map<std::string, std::string>& values);

	// PR/Prompt: the prompt made of parts named by id, from the run's values. No model; runs in a dry run too.
	class NodePromptParts : public FlowNode
	{
	public:
		static constexpr std::string_view typeDescription =
			"Makes the prompt from parts named by id: a header, a set of context cards (each with a token budget) and a footer, "
			"plus extra text. Reads the cards from the run's values (the Gather Context packet, command results). Writes the "
			"prompt, its tokens and what the budget cut.";
		static constexpr std::string_view typeSummary = "Makes a prompt from header, cards and footer";
		NodePromptParts();
		NodeResult Execute(FlowContext& context) override;
		std::vector<std::string> Problems() const override;
	};

	void RegisterPromptPartNodes(FlowRegistry& registry);
}

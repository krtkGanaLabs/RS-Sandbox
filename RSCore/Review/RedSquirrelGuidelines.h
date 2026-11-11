#pragma once

#include <string>
#include <vector>

#include "RedSquirrelRules.h"

namespace redsquirrel
{
	class UserDataStore;

	// The team's guideline cards (rules.json "guidelines", see RedSquirrelRules.h) where people and the packet use them:
	// the packet's Guidelines card takes the cards of the tags a PR flow names, and a review checklist keeps, per pull
	// request, each card open, ok or not ok with a note.

	// The cards with at least one of the tags (any case), in the set's order; no tags: every card.
	std::vector<GuidelineCard> SelectGuidelines(const RuleSet& rules, const std::vector<std::string>& tags);
	// Every tag the cards use, sorted, once each: what a flow can choose from.
	std::vector<std::string> GuidelineTags(const RuleSet& rules);
	// "naming, threading ui" -> { "naming", "threading", "ui" }: commas or spaces, lower case, once each.
	std::vector<std::string> ParseTagList(const std::string& text);
	std::string JoinTagList(const std::vector<std::string>& tags);   // "naming, threading"

	// The Guidelines card of the packet: the cards (id, title, tags, source, text), then the pinned guidelines page.
	// No cards: the page alone, as the card was before guideline cards existed.
	std::string GuidelinesMarkdown(const std::vector<GuidelineCard>& cards, const std::string& pinnedPage = std::string(),
		const std::vector<std::string>& tags = {});

	// ---- The review checklist ------------------------------------------------------------------------------------------
	enum class ChecklistState { Open, Ok, NotOk };
	const char* ChecklistStateName(ChecklistState state);                        // "open", "ok", "not-ok"
	bool ChecklistStateFromName(const std::string& name, ChecklistState& state);

	struct ChecklistItem
	{
		std::string guideline;   // the card's id
		std::string title;       // the card's title now
		ChecklistState state = ChecklistState::Open;
		std::string note;
		long long when = 0;      // seconds since 1970 of the last change; 0: never set
	};

	struct PrChecklist
	{
		std::string repository;
		std::string pullRequest;   // PacketId: the pull request number, else the branch with '/' as '-'
		std::vector<ChecklistItem> items;

		int Count(ChecklistState state) const;
		bool Done() const { return (Count(ChecklistState::Open) == 0); }
	};

	// The cards a person judges in a review: those of the tags that are not checkable (rules check the others).
	std::vector<GuidelineCard> ChecklistCards(const RuleSet& rules, const std::vector<std::string>& tags);

	// UserData area "pr-checklist" (pr-checklist.json, schema "pr-checklist"): repositories > pull request > card id >
	// { state, note, when }. One item per card given, open unless a state was saved; saved items of cards that are gone stay
	// in the file but are not listed.
	PrChecklist LoadPrChecklist(const UserDataStore& store, const std::string& repositoryId, const std::string& pullRequestKey,
		const std::vector<GuidelineCard>& cards);
	// Sets one item and saves the area at once (atomic write); false when the file could not be written.
	bool SetChecklistItem(UserDataStore& store, const std::string& repositoryId, const std::string& pullRequestKey, const std::string& guidelineId,
		ChecklistState state, const std::string& note);
	// "- [x] G-NAM-03 Names say what they hold: ok", for a review comment or the packet.
	std::string ChecklistMarkdown(const PrChecklist& checklist);
}

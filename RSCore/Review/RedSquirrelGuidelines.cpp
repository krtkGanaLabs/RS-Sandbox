#include "RedSquirrelGuidelines.h"

#include <algorithm>
#include <cctype>
#include <ctime>
#include <set>

#include "RedSquirrelUserData.h"
#include "nlohmann/json.hpp"

namespace redsquirrel
{
	namespace
	{
		using Json = nlohmann::json;
		constexpr const char* kArea = "pr-checklist";

		std::string Lower(std::string text)
		{
			std::transform(text.begin(), text.end(), text.begin(), [](unsigned char letter) { return static_cast<char>(std::tolower(letter)); });
			return text;
		}

		bool HasAnyTag(const GuidelineCard& card, const std::vector<std::string>& tags)
		{
			for (const std::string& tag : card.tags)
				for (const std::string& wanted : tags)
					if (tag == Lower(wanted))
						return true;
			return false;
		}

		// A card's text on one indented block below its bullet, so a multi-line text stays in the list.
		std::string Indented(const std::string& text)
		{
			std::string out = "  ";
			for (const char letter : text)
			{
				out += letter;
				if (letter == '\n')
					out += "  ";
			}
			while (!out.empty() && (out.back() == ' ' || out.back() == '\n'))
				out.pop_back();
			return out;
		}
	}

	std::vector<GuidelineCard> SelectGuidelines(const RuleSet& rules, const std::vector<std::string>& tags)
	{
		std::vector<GuidelineCard> cards;
		for (const GuidelineCard& card : rules.guidelines)
			if (tags.empty() || HasAnyTag(card, tags))
				cards.push_back(card);
		return cards;
	}

	std::vector<std::string> GuidelineTags(const RuleSet& rules)
	{
		std::set<std::string> tags;
		for (const GuidelineCard& card : rules.guidelines)
			tags.insert(card.tags.begin(), card.tags.end());
		return std::vector<std::string>(tags.begin(), tags.end());
	}

	std::vector<std::string> ParseTagList(const std::string& text)
	{
		std::vector<std::string> tags;
		std::string current;
		const auto finish = [&]
		{
			if (!current.empty() && std::find(tags.begin(), tags.end(), current) == tags.end())
				tags.push_back(current);
			current.clear();
		};
		for (const char letter : text)
		{
			if (letter == ',' || letter == ';' || std::isspace(static_cast<unsigned char>(letter)))
				finish();
			else
				current += static_cast<char>(std::tolower(static_cast<unsigned char>(letter)));
		}
		finish();
		return tags;
	}

	std::string JoinTagList(const std::vector<std::string>& tags)
	{
		std::string text;
		for (const std::string& tag : tags)
			text += (text.empty() ? "" : ", ") + tag;
		return text;
	}

	std::string GuidelinesMarkdown(const std::vector<GuidelineCard>& cards, const std::string& pinnedPage, const std::vector<std::string>& tags)
	{
		if (cards.empty())
			return pinnedPage;
		std::string text = "The team's guideline cards" + (tags.empty() ? std::string() : " for " + JoinTagList(tags)) + ", " + std::to_string(cards.size()) +
			(cards.size() == 1 ? " card" : " cards") + ". Check the change against each; say which card a problem breaks.\n\n";
		for (const GuidelineCard& card : cards)
		{
			std::string line = "- **" + card.id + " " + card.title + "**";
			if (!card.tags.empty())
				line += " · " + JoinTagList(card.tags);
			if (!card.citation.Empty())
				line += " · " + (card.citation.Label().empty() ? card.citation.url : card.citation.Label());
			text += line + "\n";
			if (!card.text.empty() && card.text != card.title)
				text += Indented(card.text) + "\n";
		}
		if (!pinnedPage.empty())
			text += "\n### Guidelines page\n\n" + pinnedPage + (pinnedPage.back() == '\n' ? "" : "\n");
		return text;
	}

	const char* ChecklistStateName(ChecklistState state)
	{
		switch (state)
		{
		case ChecklistState::Open: return "open";
		case ChecklistState::Ok: return "ok";
		case ChecklistState::NotOk: return "not-ok";
		}
		return "open";
	}

	bool ChecklistStateFromName(const std::string& name, ChecklistState& state)
	{
		for (const ChecklistState known : { ChecklistState::Open, ChecklistState::Ok, ChecklistState::NotOk })
			if (name == ChecklistStateName(known))
			{
				state = known;
				return true;
			}
		return false;
	}

	int PrChecklist::Count(ChecklistState state) const
	{
		return static_cast<int>(std::count_if(items.begin(), items.end(), [state](const ChecklistItem& item) { return item.state == state; }));
	}

	std::vector<GuidelineCard> ChecklistCards(const RuleSet& rules, const std::vector<std::string>& tags)
	{
		std::vector<GuidelineCard> cards = SelectGuidelines(rules, tags);
		cards.erase(std::remove_if(cards.begin(), cards.end(), [](const GuidelineCard& card) { return card.checkable; }), cards.end());
		return cards;
	}

	PrChecklist LoadPrChecklist(const UserDataStore& store, const std::string& repositoryId, const std::string& pullRequestKey,
		const std::vector<GuidelineCard>& cards)
	{
		PrChecklist checklist;
		checklist.repository = repositoryId;
		checklist.pullRequest = pullRequestKey;
		const Json saved = store.At(kArea, { "repositories", repositoryId, pullRequestKey });
		for (const GuidelineCard& card : cards)
		{
			ChecklistItem item;
			item.guideline = card.id;
			item.title = card.title;
			if (saved.is_object() && saved.contains(card.id) && saved[card.id].is_object())
			{
				// Each field is read only when it has its type: a damaged or hand-edited file never stops the review.
				const Json& entry = saved[card.id];
				ChecklistState state = ChecklistState::Open;
				if (entry.contains("state") && entry["state"].is_string() && ChecklistStateFromName(entry["state"].get<std::string>(), state))
					item.state = state;
				if (entry.contains("note") && entry["note"].is_string())
					item.note = entry["note"].get<std::string>();
				if (entry.contains("when") && entry["when"].is_number_integer())
					item.when = entry["when"].get<long long>();
			}
			checklist.items.push_back(item);
		}
		return checklist;
	}

	bool SetChecklistItem(UserDataStore& store, const std::string& repositoryId, const std::string& pullRequestKey, const std::string& guidelineId,
		ChecklistState state, const std::string& note)
	{
		if (repositoryId.empty() || pullRequestKey.empty() || guidelineId.empty())
			return false;
		const long long now = static_cast<long long>(std::time(nullptr));
		store.SetAt(kArea, { "repositories", repositoryId, pullRequestKey, guidelineId },
			Json{ { "state", ChecklistStateName(state) }, { "note", note }, { "when", now } });
		// A review decision is saved at once, not with the next 30 s save: a crash must not lose it.
		return store.Save(kArea);
	}

	std::string ChecklistMarkdown(const PrChecklist& checklist)
	{
		std::string text = "Review checklist for " + checklist.pullRequest + ": " + std::to_string(checklist.Count(ChecklistState::Ok)) + " ok, " +
			std::to_string(checklist.Count(ChecklistState::NotOk)) + " not ok, " + std::to_string(checklist.Count(ChecklistState::Open)) + " open.\n\n";
		for (const ChecklistItem& item : checklist.items)
		{
			const char* box = item.state == ChecklistState::Open ? "[ ]" : "[x]";
			text += std::string("- ") + box + " " + item.guideline + " " + item.title + ": " + ChecklistStateName(item.state) +
				(item.note.empty() ? "" : " (" + item.note + ")") + "\n";
		}
		return text;
	}
}

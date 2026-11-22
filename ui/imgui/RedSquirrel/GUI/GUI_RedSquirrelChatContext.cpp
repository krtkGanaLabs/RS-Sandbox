#include "GUI_RedSquirrelChat.h"

#include <algorithm>
#include <chrono>
#include <future>
#include <cstdio>
#include <set>
#include <utility>
#include <vector>

#include "GUI_RedSquirrelAgentCopy.h"
#include "GUI_RedSquirrelBlocks.h"
#include "GUI_RedSquirrelWidgets.h"
#include "IconsFontAwesome7.h"
#include "RedSquirrelCapabilities.h"
#include "RedSquirrelQuickModel.h"
#include "RedSquirrelWorkState.h"
#include "imgui.h"

namespace redsquirrel
{

	namespace
	{
		// The window a model reads at once, for the meter; an estimate, as the count is.
		constexpr int kContextBudget = 200000;

		std::string ShortCount(int count)
		{
			if (count < 1000)
				return std::to_string(count);
			char text[32];
			std::snprintf(text, sizeof(text), count % 1000 == 0 ? "%.0fK" : "%.1fK", static_cast<double>(count) / 1000.0);
			return text;
		}

		std::string PlaceLabel(const std::string& relPath, int line)
		{
			return (line > 0 ? relPath + ":" + std::to_string(line) : relPath);
		}
	}

	void GUI_RedSquirrelChat::KeepText(CardShape shape, const std::string& text)
	{
		if (text.empty())
			return;
		if (shape == CardShape::Context)
		{
			WorkState::Instance().AddContextCard(TitleFallback(text), text, "typed:" + TitleFallback(text));
			timeline.AddNotice("Kept as a context card: it goes between the headers and every brief. Memory lists it.");
			return;
		}
		PromptContext context;
		context.name = TitleFallback(text);
		context.place = shape == CardShape::Header ? ContextPlace::Header : ContextPlace::Footer;
		context.text = text;
		const bool saved = session.IsOpen() && !session.Contexts().Save(context).empty();
		promptContextsReadAt = -100.0;
		timeline.AddNotice(!saved ? "Could not save it. Check Settings > Your data, then try again." : shape == CardShape::Header
			? "Kept as a header: it goes before every request and brief. Memory lists it."
			: "Kept as a footer: it goes after every request and brief. Memory lists it.");
	}

	std::vector<GUI_RedSquirrelChat::CitedPlace> GUI_RedSquirrelChat::CitedPlaces() const
	{
		// What the answers pointed at, in the order they did: cited lines, the files a question started from, the cards
		// of an offline answer. Each place once.
		std::vector<CitedPlace> places;
		std::set<std::string> seen;
		const auto add = [&](CitedPlace place)
		{
			if (!place.label.empty() && seen.insert(place.label).second)
				places.push_back(std::move(place));
		};
		for (const ChatEntry& entry : timeline.Entries())
		{
			if (entry.fromUser || entry.notice)
				continue;
			for (const ChatCitation& citation : entry.citations)
				add({ PlaceLabel(citation.relPath, citation.line), citation.relPath, citation.line, {} });
			if (entry.meaning)
				for (const MeaningCard& card : entry.meaning->cards)
				{
					if (card.kind == "function" || card.kind == "class")
						add({ card.title, card.relPath, card.line, card.key });
					else if (!card.relPath.empty())
						add({ PlaceLabel(card.relPath, card.line), card.relPath, card.line, card.key });
				}
			for (const ChatCitation& file : entry.contextFiles)
				add({ PlaceLabel(file.relPath, file.line), file.relPath, file.line, {} });
		}
		return places;
	}

	int GUI_RedSquirrelChat::EstimatedTokens() const
	{
		// About four characters a token: the conversation, the context cards and the headers and footers that go with it.
		std::size_t characters = static_cast<std::size_t>(promptContextChars);
		int reported = 0;
		for (const ChatEntry& entry : timeline.Entries())
		{
			characters += entry.text.size();
			if (entry.meaning)
			{
				characters += entry.meaning->summary.size();
				for (const MeaningCard& card : entry.meaning->cards)
					characters += card.title.size() + card.detail.size() + card.relPath.size();
			}
			reported = (std::max)(reported, entry.contextTokens);
		}
		characters += WorkState::Instance().ContextBlock().size();
		return ((std::max)(static_cast<int>(characters / 4), reported));
	}

	std::string GUI_RedSquirrelChat::BriefMarkdown() const
	{
		std::string brief = "# Brief\n\n";
		bool any = false;
		for (const ChatEntry& entry : timeline.Entries())
		{
			if (entry.notice || entry.isPicture)
				continue;
			if (entry.fromUser)
			{
				brief += "## Question\n\n" + entry.text + "\n\n";
				any = true;
				continue;
			}
			std::string answer = entry.text;
			if (entry.meaning)
			{
				answer = entry.meaning->summary;
				for (const MeaningCard& card : entry.meaning->cards)
					answer += "\n- " + card.title + (card.relPath.empty() ? std::string() : " (" + PlaceLabel(card.relPath, card.line) + ")")
						+ (card.detail.empty() ? std::string() : ": " + card.detail);
			}
			if (!answer.empty())
				brief += "## Answer" + (entry.model.empty() ? std::string(" (offline, from the index)") : " (" + entry.model + ")") + "\n\n" + answer + "\n\n";
		}
		if (!any)
			brief += "No question asked yet.\n\n";
		const std::vector<CitedPlace> places = CitedPlaces();
		if (!places.empty())
		{
			brief += "## Cited places\n\n";
			for (const CitedPlace& place : places)
				brief += "- `" + place.label + "`\n";
			brief += "\n";
		}
		if (!sessionName.empty())
			brief += "Session: " + sessionName + (sessionDetail.empty() ? std::string() : " (" + sessionDetail + ")") + "\n";
		return brief;
	}

	void GUI_RedSquirrelChat::DrawContextPanel(const RedSquirrelTheme& theme, bool open)
	{
		ImGui::PushStyleColor(ImGuiCol_ChildBg, ToVec4(theme.Get(Token::Surface1)));
		ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(theme.metrics.Scaled(open ? 14.0f : 4.0f), theme.metrics.Scaled(12.0f)));
		const bool shown = ImGui::BeginChild("##askContext", ImVec2(0.0f, 0.0f), ImGuiChildFlags_Borders | ImGuiChildFlags_AlwaysUseWindowPadding);
		ImGui::PopStyleVar();
		ImGui::PopStyleColor();
		if (!shown)
		{
			ImGui::EndChild();
			return;
		}
		if (!open)
		{
			// Folded: one button that opens it again.
			if (MotionButton(ICON_FA_ANGLES_LEFT "##askContextShow", ImVec2(ImGui::GetFrameHeight(), 0.0f)))
				RedSquirrelCapabilities::SetSetting("ask_context_panel", "on");
			if (ImGui::IsItemHovered())
				ImGui::SetTooltip("Show the context for this chat");
			ImGui::EndChild();
			return;
		}
		// Headers and footers live in files: a task reads them now and then, not every frame, and Draw only takes its result.
		if (promptContextsRead.valid() && promptContextsRead.wait_for(std::chrono::seconds(0)) == std::future_status::ready)
		{
			const PromptContextCounts counts = promptContextsRead.get();
			headerCount = counts.headers;
			footerCount = counts.footers;
			promptContextChars = counts.characters;
		}
		if (!promptContextsRead.valid() && ImGui::GetTime() - promptContextsReadAt > 3.0)
		{
			promptContextsReadAt = ImGui::GetTime();
			if (session.IsOpen())
				promptContextsRead = std::async(std::launch::async, [store = session.Contexts()]
				{
					PromptContextCounts counts;
					try
					{
						for (const PromptContext& context : store.List())
							if (context.enabled)
							{
								++(context.place == ContextPlace::Header ? counts.headers : counts.footers);
								counts.characters += static_cast<int>(context.text.size());
							}
					}
					catch (const std::exception&)
					{
						// unreadable files count as none; the next read tries again
					}
					return counts;
				});
			else
			{
				headerCount = 0;
				footerCount = 0;
				promptContextChars = 0;
			}
		}

		// What is sent to the agent or the local model, and nothing else: the context cards added from the answers (Add to
		// context) and the files pinned to this chat. Copy to agent copies exactly these.
		const Json cards = WorkState::Instance().ContextCards();
		const std::size_t itemCount = cards.size() + pinnedFiles.size();
		ImGui::AlignTextToFramePadding();
		SectionLabel(theme, ("In context \xC2\xB7 " + std::to_string(itemCount)).c_str());
		ImGui::SameLine(ImGui::GetContentRegionMax().x - ImGui::GetFrameHeight());
		if (MotionButton(ICON_FA_ANGLES_RIGHT "##askContextHide", ImVec2(ImGui::GetFrameHeight(), 0.0f)))
			RedSquirrelCapabilities::SetSetting("ask_context_panel", "off");
		if (ImGui::IsItemHovered())
			ImGui::SetTooltip("Hide the context panel");
		if (!sessionName.empty() && sessionName != "Global")
			TextDisabledWrapped("%s", sessionName.c_str());
		ImGui::Spacing();

		const float lineHeight = ImGui::GetTextLineHeightWithSpacing();
		const float footerHeight = lineHeight * 3.0f + ImGui::GetFrameHeightWithSpacing() * 2.0f + ImGui::GetStyle().ItemSpacing.y * 4.0f;
		ImGui::BeginChild("##askInContext", ImVec2(0.0f, (std::max)(ImGui::GetContentRegionAvail().y - footerHeight, lineHeight * 3.0f)));
		std::size_t removeCard = static_cast<std::size_t>(-1);
		std::string removePin;
		std::vector<std::pair<std::string, std::string>> items;
		std::size_t characters = static_cast<std::size_t>(promptContextChars);
		const float removeWidth = ImGui::GetFrameHeight();
		for (std::size_t index = 0; index < cards.size(); ++index)
		{
			const std::string title = cards[index].value("title", std::string("Card"));
			const std::string text = cards[index].value("text", std::string());
			const std::string key = cards[index].value("key", std::string());
			items.emplace_back(title, text);
			characters += title.size() + text.size();
			ImGui::PushID(static_cast<int>(index));
			if (MotionSelectable((ICON_FA_LAYER_GROUP "  " + title + "##card").c_str(), false, ImGuiSelectableFlags_None,
				ImVec2(ImGui::GetContentRegionAvail().x - removeWidth, 0.0f)) && openKey && !key.empty() && key.rfind("typed:", 0) != 0)
				openKey(key);
			ImGui::SameLine();
			if (IconOnlyButton(ICON_FA_XMARK "##remove", ImVec2(removeWidth, 0.0f)))
				removeCard = index;
			if (ImGui::IsItemHovered())
				ImGui::SetTooltip("Take it out of the context");
			ImGui::PopID();
		}
		for (const ContextFile& file : pinnedFiles)
		{
			items.emplace_back(file.relPath, "Pinned file of this chat: " + file.relPath + ". Its content is not in this packet.");
			characters += file.relPath.size() + 40;
			ImGui::PushID(file.relPath.c_str());
			if (MotionSelectable((ICON_FA_THUMBTACK "  " + file.relPath + "##pinned").c_str(), false, ImGuiSelectableFlags_None,
				ImVec2(ImGui::GetContentRegionAvail().x - removeWidth, 0.0f)) && openFile)
				openFile(file.relPath, 0);
			ImGui::SameLine();
			if (IconOnlyButton(ICON_FA_XMARK "##removePin", ImVec2(removeWidth, 0.0f)))
				removePin = file.relPath;
			if (ImGui::IsItemHovered())
				ImGui::SetTooltip("Unpin it from this chat");
			ImGui::PopID();
		}
		if (items.empty())
			EmptyState(theme, ICON_FA_LAYER_GROUP, "Nothing in context. Add to context on an answer card puts it here; what is here is what the agent or the local model gets.");
		ImGui::EndChild();
		if (removeCard != static_cast<std::size_t>(-1))
			WorkState::Instance().RemoveContextCard(removeCard);
		if (!removePin.empty())
			bridge.RemovePin(conversationId, removePin);

		GroupSeparator(theme);
		const int tokens = static_cast<int>(characters / 4);
		ThinProgress(theme, (std::min)(1.0f, static_cast<float>(tokens) / static_cast<float>(kContextBudget)),
			("context ~" + ShortCount(tokens) + " / " + ShortCount(kContextBudget) + " tokens").c_str());
		if (headerCount + footerCount > 0)
			TextDisabledWrapped("Includes %d %s and %d %s.", headerCount, headerCount == 1 ? "header" : "headers",
				footerCount, footerCount == 1 ? "footer" : "footers");
		ImGui::Spacing();
		ImGui::BeginDisabled(items.empty());
		if (SecondaryButton(theme, ICON_FA_CLIPBOARD "  Copy to agent"))
		{
			// The last question of the chat: what the agent is asked to answer from these items.
			std::string lastQuestion;
			for (const ChatEntry& entry : timeline.Entries())
				if (entry.fromUser && !entry.notice)
					lastQuestion = entry.text;
			AgentCopyContext(items, sessionName, lastQuestion);
			panelNotice = "Copied: the " + std::to_string(items.size()) + (items.size() == 1 ? " item" : " items") + " in context, as Markdown.";
			panelNoticeUntil = ImGui::GetTime() + 4.0;
		}
		ImGui::EndDisabled();
		if (ImGui::GetTime() < panelNoticeUntil)
			TextDisabledWrapped("%s", panelNotice.c_str());
		ImGui::EndChild();
	}
}

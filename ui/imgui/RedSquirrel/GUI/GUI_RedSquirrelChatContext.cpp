#include "GUI_RedSquirrelChat.h"

#include <algorithm>
#include <cstdio>
#include <set>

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
		timeline.AddNotice(!saved ? "Could not save it." : shape == CardShape::Header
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
			if (ImGui::Button(ICON_FA_ANGLES_LEFT "##askContextShow", ImVec2(ImGui::GetFrameHeight(), 0.0f)))
				RedSquirrelCapabilities::SetSetting("ask_context_panel", "on");
			if (ImGui::IsItemHovered())
				ImGui::SetTooltip("Show the context for this chat");
			ImGui::EndChild();
			return;
		}
		// Headers and footers live in files: read them now and then, not every frame.
		if (ImGui::GetTime() - promptContextsReadAt > 3.0)
		{
			promptContextsReadAt = ImGui::GetTime();
			headerCount = 0;
			footerCount = 0;
			promptContextChars = 0;
			if (session.IsOpen())
				for (const PromptContext& context : session.Contexts().List())
					if (context.enabled)
					{
						++(context.place == ContextPlace::Header ? headerCount : footerCount);
						promptContextChars += static_cast<int>(context.text.size());
					}
		}

		ImGui::AlignTextToFramePadding();
		SectionLabel(theme, "Context for this chat");
		ImGui::SameLine(ImGui::GetContentRegionMax().x - ImGui::GetFrameHeight());
		if (ImGui::Button(ICON_FA_ANGLES_RIGHT "##askContextHide", ImVec2(ImGui::GetFrameHeight(), 0.0f)))
			RedSquirrelCapabilities::SetSetting("ask_context_panel", "off");
		if (ImGui::IsItemHovered())
			ImGui::SetTooltip("Hide the context panel");
		ImGui::Spacing();

		// The session: what the header's chip says this work is about.
		SectionLabel(theme, "From the session");
		if (sessionName.empty() || sessionName == "Global")
			EmptyState(theme, ICON_FA_LAYER_GROUP, "Global: no pull request or branch is attached. Pick a session in the header to bring its diff and story in.");
		else
		{
			ImGui::TextWrapped("%s", sessionName.c_str());
			if (!sessionDetail.empty())
				TextDisabledWrapped("%s", sessionDetail.c_str());
		}
		if (headerCount + footerCount > 0)
			TextDisabledWrapped("%d %s and %d %s go with every request.", headerCount, headerCount == 1 ? "header" : "headers",
				footerCount, footerCount == 1 ? "footer" : "footers");

		// Pinned: the context cards and the files pinned to this chat.
		GroupSeparator(theme);
		SectionLabel(theme, "Pinned");
		const Json cards = WorkState::Instance().ContextCards();
		int pinned = 0;
		for (std::size_t index = 0; index < cards.size(); ++index)
		{
			const std::string title = cards[index].value("title", std::string("Card"));
			const std::string key = cards[index].value("key", std::string());
			ImGui::PushID(static_cast<int>(index));
			if (ImGui::Selectable((ICON_FA_LAYER_GROUP "  " + title + "##card").c_str()) && openKey && !key.empty() && key.rfind("typed:", 0) != 0)
				openKey(key);
			ImGui::PopID();
			++pinned;
		}
		for (const ContextFile& file : pinnedFiles)
		{
			ImGui::PushID(file.relPath.c_str());
			if (ImGui::Selectable((ICON_FA_THUMBTACK "  " + file.relPath + "##pinned").c_str()) && openFile)
				openFile(file.relPath, 0);
			ImGui::PopID();
			++pinned;
		}
		if (pinned == 0)
			EmptyState(theme, ICON_FA_THUMBTACK, "Nothing pinned. Keep as Context card pins a text to every brief; a file pinned in the Explorer shows here.");

		// Cited: what the answers used so far; a click opens it. The list scrolls, so the meter and the buttons stay at
		// the bottom of the panel.
		GroupSeparator(theme);
		SectionLabel(theme, "Cited");
		const std::vector<CitedPlace> places = CitedPlaces();
		const float lineHeight = ImGui::GetTextLineHeightWithSpacing();
		const float footerHeight = lineHeight * 5.0f + ImGui::GetFrameHeightWithSpacing() + ImGui::GetStyle().ItemSpacing.y * 4.0f;
		ImGui::BeginChild("##askCited", ImVec2(0.0f, (std::max)(ImGui::GetContentRegionAvail().y - footerHeight, lineHeight * 3.0f)));
		constexpr std::size_t kShownPlaces = 40;
		for (std::size_t index = 0; index < places.size() && index < kShownPlaces; ++index)
		{
			const CitedPlace& place = places[index];
			ImGui::PushID(static_cast<int>(index));
			const bool isFile = place.key.empty() || place.key.rfind("file:", 0) == 0;
			if (ImGui::Selectable(((isFile ? ICON_FA_FILE_LINES "  " : ICON_FA_CUBE "  ") + place.label + "##cited").c_str()))
			{
				if (!place.relPath.empty() && openFile && (isFile || !openKey))
					openFile(place.relPath, place.line);
				else if (openKey && !place.key.empty())
					openKey(place.key);
			}
			if (ImGui::IsItemHovered() && !place.relPath.empty())
				ImGui::SetTooltip("%s", PlaceLabel(place.relPath, place.line).c_str());
			ImGui::PopID();
		}
		if (places.size() > kShownPlaces)
			ImGui::TextDisabled("and %d more", static_cast<int>(places.size() - kShownPlaces));
		if (places.empty())
			EmptyState(theme, ICON_FA_FILE_LINES, "Nothing cited yet. The files and names the answers use collect here; a click opens them.");
		ImGui::EndChild();

		// The meter: an estimate of what the conversation would take of a model's window.
		GroupSeparator(theme);
		const int tokens = EstimatedTokens();
		ThinProgress(theme, (std::min)(1.0f, static_cast<float>(tokens) / static_cast<float>(kContextBudget)),
			("context ~" + ShortCount(tokens) + " / " + ShortCount(kContextBudget) + " tokens").c_str());
		TextDisabledWrapped("An estimate: about four characters a token, with the cards, headers and footers.");

		ImGui::Spacing();
		if (SecondaryButton(theme, ICON_FA_COPY "  Copy as brief"))
		{
			const std::string brief = BriefMarkdown();
			ImGui::SetClipboardText(brief.c_str());
			WorkState::Instance().RememberPrompt("brief", brief);
			panelNotice = "Copied: questions, answers and cited places as Markdown.";
			panelNoticeUntil = ImGui::GetTime() + 4.0;
		}
		ImGui::SameLine();
		if (SecondaryButton(theme, ICON_FA_LAYER_GROUP "  Keep as"))
			ImGui::OpenPopup("##keepBrief");
		if (ImGui::BeginPopup("##keepBrief"))
		{
			ImGui::TextDisabled("Keep this conversation's brief as");
			const bool any = std::any_of(timeline.Entries().begin(), timeline.Entries().end(), [](const ChatEntry& entry) { return entry.fromUser; });
			ImGui::BeginDisabled(!any || !session.IsOpen());
			std::optional<CardShape> picked;
			if (ImGui::Selectable("Context card##keepCard"))
				picked = CardShape::Context;
			if (ImGui::Selectable("Header##keepHeader"))
				picked = CardShape::Header;
			if (ImGui::Selectable("Footer##keepFooter"))
				picked = CardShape::Footer;
			ImGui::EndDisabled();
			if (!any)
				TextDisabledWrapped("Ask something first.");
			if (picked)
			{
				KeepText(*picked, BriefMarkdown());
				panelNotice = "Kept. Memory lists it.";
				panelNoticeUntil = ImGui::GetTime() + 4.0;
			}
			ImGui::EndPopup();
		}
		if (ImGui::GetTime() < panelNoticeUntil)
			TextDisabledWrapped("%s", panelNotice.c_str());
		ImGui::EndChild();
	}
}

#include "GUI_RedSquirrelChat.h"
#include "GUI_RedSquirrelAgentCopy.h"
#include "RedSquirrelAgentCopyTargets.h"

#include <algorithm>
#include <cfloat>
#include <cmath>
#include <map>

#include "GUI_RedSquirrelBlocks.h"
#include "GUI_RedSquirrelWidgets.h"
#include "IconsFontAwesome7.h"
#include "RedSquirrelUtf8.h"
#include "RedSquirrelWorkState.h"
#include "imgui_internal.h"
#include "imgui.h"

// An offline answer's card in the chat: the thing asked about as a compact Atlas card. Its header and buttons stay
// put; its body scrolls inside a fixed height, so a long card never pushes the conversation away.
namespace redsquirrel
{
	namespace
	{
		const char* LayerName(const AnswerCard& card)
		{
			if (card.layer == "choices")
				return "several fit";
			if (card.layer == "line")
				return (card.kind == "function" || card.kind == "method" ? "small function" : card.kind.c_str());
			return (card.kind.empty() ? card.layer.c_str() : card.kind.c_str());
		}
	}

	void GUI_RedSquirrelChat::DrawAnswerCard(const RedSquirrelTheme& theme, const AnswerCard& card, size_t index)
	{
		ImGui::PushID(static_cast<int>(index) + 90000);
		const float width = (std::min)(ImGui::GetContentRegionAvail().x, theme.metrics.Scaled(760.0f));
		// The card sits in a child of its own width, so a wide chat keeps the card readable.
		const bool wrap = ImGui::BeginChild("##answerWrap", ImVec2(width, 0.0f), ImGuiChildFlags_AutoResizeY, ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoBackground);
		const bool open = wrap && BeginSectionCard(theme, "##answerCard", "Answer from the index, no model",
			{ HeaderChip{ LayerName(card), ChipState::Info } });
		if (open)
		{
			ImDrawList* drawList = ImGui::GetWindowDrawList();
			// The title in the code font, where it is beside it when there is room.
			if (codeFont != nullptr)
				ImGui::PushFont(codeFont);
			const ImVec2 titleAt = ImGui::GetCursorScreenPos();
			FittedText(card.title, ImGui::GetContentRegionAvail().x - 1.0f);
			DrawLoggedText(drawList, ImVec2(titleAt.x + 0.6f, titleAt.y), ToU32(theme.Get(Token::Text)), FitToWidth(card.title, ImGui::GetItemRectSize().x).c_str());
			if (codeFont != nullptr)
				ImGui::PopFont();
			if (!card.where.empty())
			{
				const float room = ImGui::GetContentRegionAvail().x - ImGui::GetItemRectSize().x - theme.metrics.Space(3);
				if (ImGui::CalcTextSize(card.where.c_str()).x < room)
					ImGui::SameLine(0.0f, theme.metrics.Space(3));
				if (codeFont != nullptr)
					ImGui::PushFont(codeFont);
				TextDisabledWrapped("%s", card.where.c_str());
				if (codeFont != nullptr)
					ImGui::PopFont();
			}

			if (card.layer == "choices")
			{
				// Several names fit: one chip each, the best first; a chip opens its page.
				TextDisabledWrapped("More than one name fits. Pick one:");
				for (std::size_t choice = 0; choice < card.choices.size(); ++choice)
				{
					const AnswerCardRow& row = card.choices[choice];
					const char* icon = row.detail == "file" ? ICON_FA_FILE_CODE : row.detail == "class" || row.detail == "struct" ? ICON_FA_CUBE : ICON_FA_CODE;
					// A chip never wider than the card: a long name is cut, its whole name on hover.
					const std::string label = std::string(icon) + "  " + FitToWidth(row.label, ImGui::GetContentRegionAvail().x - theme.metrics.Scaled(56.0f))
						+ "##choice" + std::to_string(choice);
					if (choice > 0)
						ImGui::SameLine();
					if (ImGui::GetContentRegionAvail().x < ImGui::CalcTextSize(row.label.c_str()).x + theme.metrics.Scaled(48.0f))
						ImGui::NewLine();
					if (ChipButton(theme, label.c_str()) && openKey && !row.key.empty())
						openKey(row.key);
					if (ImGui::IsItemHovered())
						ImGui::SetTooltip("%s: opens its page in the Atlas", row.detail.c_str());
				}
			}
			else
			{
				// The body scrolls inside a fixed height; the header above and the buttons below stay.
				ImGui::SetNextWindowSizeConstraints(ImVec2(0.0f, 0.0f), ImVec2(FLT_MAX, theme.metrics.Scaled(300.0f)));
				ImGui::PushStyleColor(ImGuiCol_ChildBg, ImVec4(0, 0, 0, 0));
				const bool body = ImGui::BeginChild("##cardBody", ImVec2(0.0f, 0.0f), ImGuiChildFlags_AutoResizeY);
				ImGui::PopStyleColor();
				if (body)
				{
					if (!card.signature.empty() && card.layer != "line")
					{
						if (codeFont != nullptr)
							ImGui::PushFont(codeFont);
						TextColoredWrapped(ToVec4(theme.Get(Token::TextSecondary)), "%s", card.signature.c_str());
						if (codeFont != nullptr)
							ImGui::PopFont();
					}
					if (!card.purpose.empty())
						ImGui::TextWrapped("%s", card.purpose.c_str());
					if (!card.code.empty())
					{
						// A small function's code on a darker strip, the line numbers muted.
						ImGui::PushStyleColor(ImGuiCol_ChildBg, ToVec4(theme.Get(Token::Surface0)));
						ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(theme.metrics.Scaled(10.0f), theme.metrics.Scaled(6.0f)));
						ImGui::PushStyleVar(ImGuiStyleVar_ChildRounding, theme.metrics.Scaled(6.0f));
						if (ImGui::BeginChild("##cardCode", ImVec2(0.0f, 0.0f), ImGuiChildFlags_AutoResizeY | ImGuiChildFlags_AlwaysUseWindowPadding))
						{
							if (codeFont != nullptr)
								ImGui::PushFont(codeFont);
							for (std::size_t line = 0; line < card.code.size(); ++line)
							{
								ImGui::TextDisabled("%4d", card.line + static_cast<int>(line));
								ImGui::SameLine();
								ImGui::TextUnformatted(card.code[line].c_str());
							}
							if (codeFont != nullptr)
								ImGui::PopFont();
						}
						ImGui::EndChild();
						ImGui::PopStyleVar(2);
						ImGui::PopStyleColor();
					}
					// Tests and findings with nothing in them say so on one line, above the lists: that they are missing is the news.
					bool statusShown = false;
					for (const AnswerCardSection& section : card.sections)
					{
						if (!section.rows.empty() || (section.id != "tests" && section.id != "findings"))
							continue;
						if (statusShown)
							ImGui::SameLine(0.0f, theme.metrics.Space(4));
						const bool tests = section.id == "tests";
						TextColoredWrapped(ToVec4(theme.Get(tests ? Token::Warning : Token::Success)), "%s", tests ? ICON_FA_FLASK "  no test reaches it"
							: ICON_FA_CHECK "  no findings");
						statusShown = true;
					}
					ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(ImGui::GetStyle().ItemSpacing.x, theme.metrics.Scaled(3.0f)));
					for (std::size_t sectionIndex = 0; sectionIndex < card.sections.size(); ++sectionIndex)
					{
						const AnswerCardSection& section = card.sections[sectionIndex];
						const int total = static_cast<int>(section.rows.size()) + section.more;
						if (section.rows.empty())
							continue;
						GroupSeparator(theme, true);
						const std::string heading = section.title + "  " + std::to_string(total) + "##section" + std::to_string(sectionIndex);
						if (!ImGui::TreeNodeEx(heading.c_str(), (section.open ? ImGuiTreeNodeFlags_DefaultOpen : 0) | ImGuiTreeNodeFlags_SpanAvailWidth))
							continue;
						for (std::size_t rowIndex = 0; rowIndex < section.rows.size(); ++rowIndex)
						{
							const AnswerCardRow& row = section.rows[rowIndex];
							ImGui::PushID(static_cast<int>(rowIndex));
							if (!row.key.empty())
							{
								if (Link(theme, "##row", FitToWidth(row.label, ImGui::GetContentRegionAvail().x * 0.6f, codeFont).c_str(), codeFont) && openKey)
									openKey(row.key);
								if (ImGui::IsItemHovered())
									ImGui::SetTooltip("%s", row.label.c_str());
							}
							else
								ImGui::TextUnformatted(row.label.c_str());
							if (row.confidence >= 0.0)
							{
								// How sure the index is of the call: plain when sure, amber when it guessed.
								ImGui::SameLine(0.0f, theme.metrics.Space(2));
								const Token tone = row.confidence >= 0.8 ? Token::Success : row.confidence >= 0.5 ? Token::Warning : Token::TextMuted;
								ImGui::TextColored(ToVec4(theme.Get(tone)), "%d%%", static_cast<int>(row.confidence * 100.0 + 0.5));
								if (ImGui::IsItemHovered())
									ImGui::SetTooltip("How sure the index is that this call goes here.");
							}
							if (!row.detail.empty())
							{
								ImGui::SameLine(0.0f, theme.metrics.Space(2));
								const std::string detail = FitToWidth(row.detail, ImGui::GetContentRegionAvail().x - theme.metrics.Scaled(8.0f));
								ImGui::TextDisabled("%s", detail.c_str());
								if (detail != row.detail && ImGui::IsItemHovered())
									ImGui::SetTooltip("%s", row.detail.c_str());
							}
							ImGui::PopID();
						}
						if (section.more > 0)
							ImGui::TextDisabled("and %d more on its page", section.more);
						ImGui::TreePop();
					}
					ImGui::PopStyleVar();
					// At its top or bottom the body hands the wheel to the chat, so scrolling never sticks on a card.
					const float wheel = ImGui::GetIO().MouseWheel;
					ImGuiWindow* body = ImGui::GetCurrentWindow();
					if (wheel != 0.0f && ImGui::IsWindowHovered() && body->ParentWindow != nullptr
						&& ((wheel > 0.0f && body->Scroll.y <= 0.0f) || (wheel < 0.0f && body->Scroll.y >= body->ScrollMax.y)))
					{
						ImGuiWindow* chatWindow = body->ParentWindow;
						while (chatWindow->ParentWindow != nullptr && (chatWindow->Flags & ImGuiWindowFlags_ChildWindow) != 0 && chatWindow->ScrollMax.y <= 0.0f)
							chatWindow = chatWindow->ParentWindow;
						ImGui::SetScrollY(chatWindow, chatWindow->Scroll.y - wheel * 5.0f * ImGui::GetTextLineHeightWithSpacing());
					}
				}
				ImGui::EndChild();
			}

			// What to do with it: open the whole page, put it in every brief, pin its file to this chat.
			if (card.layer != "choices")
			{
				GroupSeparator(theme);
				if (PrimaryButton(theme, ICON_FA_BOOK_OPEN "  Open in Atlas##cardOpen") && openKey && !card.key.empty())
					openKey(card.key);
				ImGui::SameLine();
				WorkState& work = WorkState::Instance();
				const bool inContext = work.HasContextCard(card.key);
				if (SecondaryButton(theme, inContext ? ICON_FA_CHECK "  In context##cardContext" : ICON_FA_LAYER_GROUP "  Add to context##cardContext"))
				{
					if (inContext)
						work.RemoveContextCardFor(card.key);
					else
						work.AddContextCard(card.title, AnswerCardMarkdown(card), card.key);
				}
				if (ImGui::IsItemHovered())
					ImGui::SetTooltip(inContext ? "In every brief as context. Click to take it out." : "Add this card to every brief as context.");
				if (!card.key.empty())
				{
					// Small: signature, place, purpose, top callers and callees. Large adds the code around them.
					ImGui::SameLine();
					const AgentCopyRequest request = AgentCopyForCard(card.key);
					CopyToAgentButton(theme, ("##cardAgent" + std::to_string(index)).c_str(), request.cacheId, [request] { return request.arguments; });
				}
				ImGui::SameLine();
				if (SecondaryButton(theme, ICON_FA_COPY "  Copy text##cardCopyText"))
					ImGui::SetClipboardText(AnswerCardMarkdown(card).c_str());
				if (ImGui::IsItemHovered())
					ImGui::SetTooltip("Copy this answer as text (Markdown) to paste anywhere.");
				if (!card.relPath.empty())
				{
					ImGui::SameLine();
					if (SecondaryButton(theme, ICON_FA_THUMBTACK "  Pin##cardPin"))
						PinFile(card.relPath);
					if (ImGui::IsItemHovered())
						ImGui::SetTooltip("Pin %s to this chat: the next questions start from it.", card.relPath.c_str());
				}
			}
		}
		if (wrap)
			EndSectionCard();
		ImGui::EndChild();
		ImGui::PopID();
	}

	// The other code an answer is about, as compact Atlas cards under it: name, kind, file:line, one fact from the index and how many
	// callers and callees it has. Drawn from the list the worker built (null while it is still working); a click on the name or on
	// Open in Atlas opens the page in the current session, Copy to agent is the shared button with the same packet as the Atlas page.
	void GUI_RedSquirrelChat::DrawAtlasMiniCards(const RedSquirrelTheme& theme, size_t index)
	{
		const auto found = answerCards.find(index);
		if (found == answerCards.end() || !found->second.cards || found->second.cards->empty())
			return;
		const std::vector<AtlasMiniCard>& cards = *found->second.cards;
		ImGui::PushID(static_cast<int>(index) + 95000);
		ImGui::Spacing();
		TextColoredWrapped(ToVec4(theme.Get(Token::TextMuted)), ICON_FA_BOOK_OPEN "  In the Atlas");
		const float width = (std::min)(ImGui::GetContentRegionAvail().x, theme.metrics.Scaled(760.0f));
		for (std::size_t cardIndex = 0; cardIndex < cards.size(); ++cardIndex)
		{
			const AtlasMiniCard& card = cards[cardIndex];
			ImGui::PushID(static_cast<int>(cardIndex));
			if (BeginFlatCard(theme, "##miniCard", width))
			{
				if (Link(theme, "##miniOpen", FitToWidth(card.title, width * 0.6f, codeFont).c_str(), codeFont) && openKey)
					openKey(card.key);
				if (ImGui::IsItemHovered())
					ImGui::SetTooltip("Open %s in the Atlas", card.title.c_str());
				ImGui::SameLine(0.0f, theme.metrics.Space(2));
				StateChip(theme, card.kind.c_str(), ChipState::Info);
				if (!card.where.empty())
					TextDisabledWrapped("%s", card.where.c_str());
				if (!card.fact.empty())
					ImGui::TextWrapped("%s", card.fact.c_str());
				if (card.callers >= 0 && card.callees >= 0)
					TextDisabledWrapped("%d %s \xC2\xB7 %d %s", card.callers, card.callers == 1 ? "caller" : "callers", card.callees, card.callees == 1 ? "callee" : "callees");
				if (SecondaryButton(theme, ICON_FA_BOOK_OPEN "  Open in Atlas##miniAtlas") && openKey)
					openKey(card.key);
				ImGui::SameLine();
				const AgentCopyRequest request = AgentCopyForCard(card.key);
				CopyToAgentButton(theme, "##miniAgent", request.cacheId, [request] { return request.arguments; });
			}
			EndFlatCard();
			ImGui::PopID();
		}
		ImGui::PopID();
	}
}

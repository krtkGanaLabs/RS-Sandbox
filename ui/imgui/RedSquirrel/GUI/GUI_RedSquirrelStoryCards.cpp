#include "GUI_RedSquirrelStoryCards.h"

#include <algorithm>
#include <chrono>

#include "GUI_RedSquirrelThemeRuntime.h"
#include "GUI_RedSquirrelBlocks.h"
#include "GUI_RedSquirrelWidgets.h"
#include "IconsFontAwesome7.h"
#include "RedSquirrelCapabilities.h"
#include "RedSquirrelQuickModel.h"
#include "RedSquirrelTaskHub.h"
#include "imgui.h"
#include "imgui_internal.h"

namespace redsquirrel
{
	namespace
	{
		Token StateTone(const std::string& state)
		{
			if (state == "seen")
				return Token::Success;
			if (state == "partly")
				return Token::Warning;
			if (state == "not seen")
				return Token::Error;
			return Token::Info;   // a person's call
		}

		const char* StateIcon(const std::string& state)
		{
			if (state == "seen")
				return ICON_FA_CIRCLE_CHECK;
			if (state == "partly")
				return ICON_FA_CIRCLE_HALF_STROKE;
			if (state == "not seen")
				return ICON_FA_CIRCLE_XMARK;
			return ICON_FA_USER;
		}

		int ResizeString(ImGuiInputTextCallbackData* data)
		{
			if (data->EventFlag == ImGuiInputTextFlags_CallbackResize)
			{
				auto* text = static_cast<std::string*>(data->UserData);
				text->resize(static_cast<std::size_t>(data->BufTextLen));
				data->Buf = text->data();
			}
			return 0;
		}

		const Json& ArrayOf(const Json& object, const char* key)
		{
			static const Json none = Json::array();
			return (object.is_object() && object.contains(key) && object.at(key).is_array() ? object.at(key) : none);
		}

		// Evidence is a symbol (Class::Method), a file (has a '/' or an extension) or a test; each opens where it lives.
		void EvidenceLink(const RedSquirrelTheme& theme, const std::string& evidence, const StoryCheckLinks& links, int index)
		{
			ImGui::PushID(index);
			const bool isFile = evidence.find('/') != std::string::npos ||
				(evidence.find('.') != std::string::npos && evidence.find("::") == std::string::npos);
			PillStyle style = TintedPill(theme, isFile ? Token::Info : Token::SynFunction, 0.12f);
			style.tag = true;   // the graph's node look
			style.outline = true;
			style.surface = Token::Surface1;
			if (DrawPill(theme, (std::string(isFile ? ICON_FA_FILE_CODE "  " : ICON_FA_CODE "  ") + evidence).c_str(), style))
			{
				if (isFile && links.openFile)
					links.openFile(evidence);
				else if (!isFile && links.openSymbol)
					links.openSymbol(evidence);
			}
			ImGui::PopID();
		}

		void ChipRow(const RedSquirrelTheme& theme, const Json& items, const StoryCheckLinks& links, int idBase)
		{
			int index = 0;
			for (const Json& item : items)
			{
				const std::string text = item.is_string() ? item.get<std::string>() : item.dump();
				if (index > 0)
					ImGui::SameLine();
				if (ImGui::GetContentRegionAvail().x < ImGui::CalcTextSize(text.c_str()).x + theme.metrics.Scaled(48.0f))
					ImGui::NewLine();
				EvidenceLink(theme, text, links, idBase + index++);
			}
		}
	}

	std::string StoryChipText(int story, const std::string& title, std::size_t maxTitle)
	{
		if (story <= 0)
			return {};
		std::string shortTitle = title.size() > maxTitle ? title.substr(0, maxTitle) + "..." : title;
		return ("#" + std::to_string(story) + (shortTitle.empty() ? std::string() : " · " + shortTitle));
	}

	void DrawStoryCheckCard(const RedSquirrelTheme& theme, const Json& check, const StoryCheckLinks& links, const std::function<void()>& onDraft)
	{
		if (BeginSectionCard(theme, "##storyCheck", "Story check"))
		{
			if (!check.is_object())
			{
				EmptyState(theme, ICON_FA_LIST_CHECK, "Checking the branch against its story...");
				EndSectionCard();
				return;
			}
			if (check.contains("error"))
			{
				EmptyState(theme, ICON_FA_TRIANGLE_EXCLAMATION, check.value("error", std::string()).c_str());
				EndSectionCard();
				return;
			}
			const int story = check.value("story", 0);
			const std::string title = check.value("title", std::string());
			// The story on one line with the draft button at its right; the title is cut to the room left.
			const char* draftLabel = ICON_FA_PEN_TO_SQUARE "  Draft PR description";
			const float draftWidth = onDraft ? ImGui::CalcTextSize(draftLabel).x + theme.metrics.Space(3) * 2.0f : 0.0f;
			const float room = ImGui::GetContentRegionAvail().x - draftWidth - theme.metrics.Scaled(12.0f);
			const float perLetter = (std::max)(ImGui::CalcTextSize("a").x, 1.0f);
			ImGui::AlignTextToFramePadding();
			ImGui::TextColored(ToVec4(theme.Get(Token::Info)), "%s", StoryChipText(story, title, static_cast<std::size_t>((std::max)(room / perLetter - 8.0f, 12.0f))).c_str());
			if (ImGui::IsItemHovered() && !title.empty())
				ImGui::SetTooltip("%s", title.c_str());
			if (onDraft)
			{
				ImGui::SameLine(ImGui::GetContentRegionMax().x - draftWidth);
				PillStyle draftStyle = TintedPill(theme, Token::Accent, 0.14f);
				draftStyle.outline = true;
				draftStyle.surface = Token::Surface1;
				if (DrawPill(theme, draftLabel, draftStyle))
					onDraft();
				if (ImGui::IsItemHovered())
					ImGui::SetTooltip("A title and description from the change and the story, without a model. Edit it, then copy it.");
			}

			// The tally first, so the card says at a glance how far the branch is.
			int counts[4] = { 0, 0, 0, 0 };
			for (const Json& criterion : ArrayOf(check, "criteria"))
			{
				const std::string state = criterion.value("state", std::string());
				++counts[state == "seen" ? 0 : state == "partly" ? 1 : state == "not seen" ? 2 : 3];
			}
			TextDisabledWrapped("%d seen · %d partly · %d not seen · %d a person's call · evidence, not proof", counts[0], counts[1], counts[2], counts[3]);
			ImGui::Spacing();

			// Every state chip one width, so the requirements start in one column and their evidence sits under them.
			float chipWidth = 0.0f;
			for (const char* state : { "seen", "partly", "not seen", "a person's call" })
				chipWidth = (std::max)(chipWidth, ImGui::CalcTextSize((std::string(StateIcon(state)) + "  " + state).c_str()).x);
			chipWidth += theme.metrics.Space(3) * 2.0f;
			const float column = chipWidth + ImGui::GetStyle().ItemSpacing.x;
			int index = 0;
			for (const Json& criterion : ArrayOf(check, "criteria"))
			{
				const std::string state = criterion.value("state", std::string());
				ImGui::PushID(index++);
				PillStyle chip = TintedPill(theme, StateTone(state), 0.18f);
				chip.outline = true;
				chip.surface = Token::Surface1;
				chip.hoverLift = 0.0f;
				DrawPill(theme, (std::string(StateIcon(state)) + "  " + state + "##state").c_str(), chip, chipWidth);
				ImGui::SameLine();
				ImGui::AlignTextToFramePadding();
				ImGui::PushTextWrapPos(0.0f);
				ImGui::TextUnformatted(criterion.value("text", std::string()).c_str());   // the story's words, as written
				ImGui::PopTextWrapPos();
				ImGui::Indent(column);
				if (const std::string from = criterion.value("from", std::string()); !from.empty() && from != "acceptance")
					TextDisabledWrapped("from %s", from.c_str());
				const Json& evidence = ArrayOf(criterion, "evidence");
				if (!evidence.empty())
					ChipRow(theme, evidence, links, 1000 * index);
				ImGui::Unindent(column);
				ImGui::Spacing();
				ImGui::PopID();
			}
			if (ArrayOf(check, "criteria").empty())
				TextDisabledWrapped("The story has no acceptance criteria or scope bullets to check.");

			if (const Json& untouched = ArrayOf(check, "namedNotChanged"); !untouched.empty())
			{
				ImGui::Separator();
				TextColoredWrapped(ToVec4(theme.Get(Token::Warning)), ICON_FA_TRIANGLE_EXCLAMATION "  Named in the story, not changed here");
				ChipRow(theme, untouched, links, 50000);
			}
			if (const Json& tests = ArrayOf(check, "testsReaching"); !tests.empty())
			{
				ImGui::Separator();
				TextDisabledWrapped(ICON_FA_FLASK "  Tests that reach the change");
				ChipRow(theme, tests, links, 60000);
			}
		}
		EndSectionCard();
	}

	void GUI_RedSquirrelPullRequestDraft::Open(const Json& draft)
	{
		open = true;
		title = draft.value("title", std::string());
		body = draft.value("body", std::string());
		facts = draft.value("facts", std::string());
		instructions = draft.value("instructions", std::string());
		const int number = draft.value("story", 0);
		story = number > 0 ? "#" + std::to_string(number) : draft.value("storyNote", std::string());
		note.clear();
	}

	void GUI_RedSquirrelPullRequestDraft::Draw(const RedSquirrelTheme& theme, const std::shared_ptr<const QuickModel>& quick, bool connected)
	{
		if (!open)
		{
			if (rewording)   // the card was closed while a rewording ran: cancel it and drop its answer
			{
				TaskHub::Instance().Cancel(rewordTask);
				rewording.reset();
				rewordTask = 0;
			}
			return;
		}
		// A finished rewording replaces the body; the person still reads and copies it.
		bool rewordReady = false;
		std::optional<std::string> answer;
		if (rewording)
		{
			std::lock_guard<std::mutex> lock(rewording->mutex);
			if (rewording->ready)
			{
				rewordReady = true;
				answer = std::move(rewording->answer);
			}
		}
		if (rewordReady)
		{
			rewording.reset();
			rewordTask = 0;
			if (answer && !answer->empty())
			{
				body = *answer;
				note = "Reworded by the quick model; read it before you use it.";
			}
			else
				note = "The quick model gave nothing back; the draft is unchanged.";
		}
		const ImGuiViewport* viewport = ImGui::GetMainViewport();
		ImGui::SetNextWindowPos(ImVec2(viewport->WorkPos.x + viewport->WorkSize.x * 0.5f, viewport->WorkPos.y + viewport->WorkSize.y * 0.5f), ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
		ImGui::SetNextWindowSize(ImVec2(theme.metrics.Scaled(680.0f), theme.metrics.Scaled(540.0f)), ImGuiCond_Appearing);
		const bool shown = BeginFloatingWindow(theme, ICON_FA_PEN_TO_SQUARE "  Pull request description###RedSquirrel/PrDraft", &open,
			ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoDocking);
		ImGui::BringWindowToDisplayFront(ImGui::GetCurrentWindow());   // over the connected PR overlay, which keeps itself in front
		if (shown)
		{
			TextDisabledWrapped("Written from the branch and %s without a model. Edit it, then copy it into Azure DevOps.",
				story.empty() ? "no story" : ("story " + story).c_str());
			ImGui::TextUnformatted("Title");
			ImGui::SetNextItemWidth(-1.0f);
			ImGui::InputText("##prTitle", title.data(), title.capacity() + 1, ImGuiInputTextFlags_CallbackResize, ResizeString, &title);
			ImGui::TextUnformatted("Description");
			const float buttons = ImGui::GetFrameHeightWithSpacing() * 1.3f;
			ImGui::InputTextMultiline("##prBody", body.data(), body.capacity() + 1, ImVec2(-1.0f, (std::max)(ImGui::GetContentRegionAvail().y - buttons, theme.metrics.Scaled(120.0f))),
				ImGuiInputTextFlags_CallbackResize, ResizeString, &body);
			if (ImGui::Button(ICON_FA_COPY "  Copy title and description"))
			{
				ImGui::SetClipboardText((title + "\n\n" + body).c_str());
				note = "Copied.";
			}
			ImGui::SameLine();
			const bool busy = (rewording != nullptr);
			const bool canReword = connected && quick != nullptr && !busy && !facts.empty();
			ImGui::BeginDisabled(!canReword);
			if (ImGui::Button(busy ? ICON_FA_SPINNER "  Rewording..." : ICON_FA_WAND_MAGIC_SPARKLES "  Reword with the quick model"))
			{
				std::shared_ptr<const QuickModel> model = quick;
				const auto slot = std::make_shared<RewordSlot>();
				rewording = slot;
				rewordTask = TaskHub::Instance().Submit("Reword pull request", TaskKind::Model,
					[slot, model, instructions = instructions, facts = facts](TaskContext& context)
					{
						std::optional<std::string> reworded = model->Ask(instructions, facts, 600);
						if (context.Cancelled())
							return;
						std::lock_guard<std::mutex> lock(slot->mutex);
						slot->answer = std::move(reworded);
						slot->ready = true;
					});
			}
			ImGui::EndDisabled();
			if (!canReword && !busy && ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
				ImGui::SetTooltip("%s", !connected ? RedSquirrelCapabilities::Check(Feature::PrDraftModel).reason
					: quick == nullptr ? "No quick model is set (Settings > Models)." : "Nothing to reword.");
			ImGui::SameLine();
			if (ImGui::Button("Close"))
				open = false;
			if (!note.empty())
			{
				ImGui::SameLine();
				TextDisabledWrapped("%s", note.c_str());
			}
		}
		ImGui::End();
	}
}

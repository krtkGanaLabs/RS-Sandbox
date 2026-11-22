// The texts a model wrote into the Atlas: the question that starts it, the cards that show them, and the small calls
// that keep a file's text current. Nothing here draws a place no text was written for.
#include "GUI_RedSquirrelAtlas.h"

#include <cctype>
#include "RedSquirrelAtlasCommands.h"

#include <algorithm>
#include <ctime>

#include "GUI_RedSquirrelMarkdown.h"
#include "GUI_RedSquirrelThemeRuntime.h"
#include "GUI_RedSquirrelWidgets.h"
#include "IconsFontAwesome7.h"
#include "imgui.h"

namespace redsquirrel
{
	namespace
	{
		int Span(AtlasSlotSize size)
		{
			return (size == AtlasSlotSize::Wide ? 12 : size == AtlasSlotSize::Small ? 4 : 6);
		}

		std::string WrittenWhen(std::int64_t seconds)
		{
			const std::time_t when = static_cast<std::time_t>(seconds);
			std::tm local{};
#ifdef _WIN32
			localtime_s(&local, &when);
#else
			localtime_r(&when, &local);
#endif
			char text[32];
			std::strftime(text, sizeof(text), "%d %b %H:%M", &local);
			return text;
		}

		std::string Plain(const std::string& markdown)
		{
			std::string plain;
			for (const char letter : markdown)
				if (letter != '`')
					plain += letter;
			return plain;
		}
	}

	namespace
	{
		// "claude-opus" reads as "Opus", "claude-sonnet-4" as "Sonnet 4": the model, not its vendor's key.
		std::string ModelName(const std::string& model)
		{
			std::string name = model.rfind("claude-", 0) == 0 ? model.substr(7) : model;
			std::replace(name.begin(), name.end(), '-', ' ');
			if (!name.empty())
				name[0] = static_cast<char>(std::toupper(static_cast<unsigned char>(name[0])));
			return name;
		}

		// Where to start has a flag in green, what to keep in mind an eye in amber, every other text the model's wand.
		std::pair<const char*, Token> WrittenLook(const std::string& title)
		{
			if (title == "Where to start")
				return { ICON_FA_FLAG, Token::Success };
			if (title == "Keep in mind")
				return { ICON_FA_EYE, Token::Warning };
			return { ICON_FA_WAND_MAGIC_SPARKLES, Token::Accent };
		}
	}

	bool GUI_RedSquirrelAtlas::DrawLead(const RedSquirrelTheme& theme)
	{
		return (DrawLeadText(theme, written.Get("overview")));
	}

	bool GUI_RedSquirrelAtlas::DrawFileLead(const RedSquirrelTheme& theme, const std::string& relPath)
	{
		if (written.Asked())
			AskWriting(relPath);   // one small call when missing or stale; none when current
		return (DrawLeadText(theme, written.Get("file:" + relPath)));
	}

	bool GUI_RedSquirrelAtlas::DrawLeadText(const RedSquirrelTheme& theme, const AtlasWritten* text)
	{
		if (text == nullptr || text->text.empty())
			return false;
		// A slightly larger body under an accent bar, who wrote it in small words after it.
		const ImVec2 top = ImGui::GetCursorScreenPos();
		const float bar = theme.metrics.Scaled(3.0f);
		const float indent = theme.metrics.Space(3);
		ImGui::Indent(indent);
		const float width = ImGui::GetContentRegionAvail().x;
		PushTextRole(theme, TextRole::Section);   // the lead reads a step above the body
		DrawMarkdown(theme, ParseMarkdown(text->text), width, codeFont);
		PopTextRole();
		ImGui::PushStyleColor(ImGuiCol_Text, ToVec4(theme.Get(Token::TextMuted)));
		ImGui::TextUnformatted((std::string(ICON_FA_WAND_MAGIC_SPARKLES "  ") + ModelName(text->model) + " \xC2\xB7 " + WrittenWhen(text->writtenAt)).c_str());
		ImGui::PopStyleColor();
		ImGui::Unindent(indent);
		const float bottom = ImGui::GetItemRectMax().y;
		ImGui::GetWindowDrawList()->AddRectFilled(top, ImVec2(top.x + bar, bottom), ToU32(theme.Get(Token::Accent)), bar * 0.5f);
		ImGui::Spacing();
		return true;
	}

	bool GUI_RedSquirrelAtlas::CanWrite()
	{
		return (bridge.Session().WriterProvider() != nullptr);
	}

	void GUI_RedSquirrelAtlas::LoadWritten()
	{
		written.Load(AtlasWrittenFile(repoId));
		// The repository's shared texts (an agent's, through atlas_write) fill the places the person has none for.
		if (bridge.Session().IsOpen())
		{
			AtlasWrittenStore shared;
			shared.Load(SharedAtlasFile(bridge.Session().Root()));
			written.AddMissing(shared);
		}
		writeRequested.clear();
		writing = 0;
		questionDismissed = false;
	}

	void GUI_RedSquirrelAtlas::AskWriting(const std::string& scope)
	{
		if (repoId.empty() || !CanWrite() || !writeRequested.insert(scope).second)
			return;   // once per scope and session: a second open costs nothing
		++writing;
		bridge.WriteAtlas(repoId, scope);
	}

	void GUI_RedSquirrelAtlas::OnWritten(const Event& event)
	{
		writing = (std::max)(0, writing - 1);
		if (!event.ok)
		{
			writeError = event.error;
			return;
		}
		written.FromJson(event.payload);
		writeError = event.payload.value("error", "");
	}

	// Cards in rows of 12 columns, like a page grid: Wide takes the row, Half six, Small four. A row's cards share one
	// height; a Wide card stops growing at a height and scrolls with the wheel under it.
	void GUI_RedSquirrelAtlas::DrawWritten(const RedSquirrelTheme& theme, const std::vector<std::pair<std::string, int>>& wanted)
	{
		struct Card { const AtlasWritten* text; int span; };
		std::vector<Card> cards;
		for (const auto& [id, span] : wanted)
			if (const AtlasWritten* text = written.Get(id); text != nullptr && !text->text.empty())
				cards.push_back({ text, span > 0 ? span : Span(text->size) });
		if (cards.empty())
			return;

		// Like a page grid's breakpoints: a narrow panel stacks every card, a middle one puts small cards two to a row.
		const float avail = ImGui::GetContentRegionAvail().x;
		for (Card& card : cards)
			card.span = avail < theme.metrics.Scaled(560.0f) ? 12 : (card.span == 4 && avail < theme.metrics.Scaled(820.0f) ? 6 : card.span);
		const float gap = theme.metrics.Space(3);
		const float padX = theme.metrics.Scaled(16.0f);
		const float padY = theme.metrics.Scaled(12.0f);
		const float full = ImGui::GetContentRegionAvail().x;
		const float column = (full + gap) / 12.0f;
		const float header = ImGui::GetTextLineHeightWithSpacing() + theme.metrics.Space(1);
		const float cap = theme.metrics.Scaled(200.0f);   // a Wide card stops here and scrolls
		std::size_t first = 0;
		while (first < cards.size())
		{
			// One row: as many cards as fit in 12 columns.
			std::size_t last = first;
			int used = 0;
			while (last < cards.size() && used + cards[last].span <= 12)
				used += cards[last++].span;
			if (last == first)
				++last;
			// A row's height: what its cards drew last frame (kept in the window's storage), else an estimate.
			ImGuiStorage* storage = ImGui::GetStateStorage();
			float height = 0.0f;
			for (std::size_t index = first; index < last; ++index)
			{
				const float width = column * cards[index].span - gap - padX * 2.0f;
				const float estimate = ImGui::CalcTextSize(Plain(cards[index].text->text).c_str(), nullptr, false, width).y * 1.25f
					+ ImGui::GetTextLineHeight();
				const float measured = storage->GetFloat(ImGui::GetID(cards[index].text), 0.0f);
				height = (std::max)(height, measured > 0.0f ? measured : estimate);
			}
			height = (std::min)(height, cap) + header + padY * 2.0f;
			std::vector<std::pair<ImGuiID, float>> bodyHeights;
			for (std::size_t index = first; index < last; ++index)
			{
				const Card& card = cards[index];
				if (index > first)
					ImGui::SameLine(0.0f, gap);
				const ImGuiID key = ImGui::GetID(card.text);   // in the row's window, where the next frame looks it up
				ImGui::PushID(card.text);
				ImGui::PushStyleColor(ImGuiCol_ChildBg, ToVec4(theme.Get(Token::Surface1)));
				ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(padX, padY));
				ImGui::PushStyleVar(ImGuiStyleVar_ChildRounding, theme.metrics.Scaled(card.span == 4 ? 14.0f : 10.0f));
				const float width = column * card.span - gap;
				if (ImGui::BeginChild("##written", ImVec2(width, height), ImGuiChildFlags_Borders | ImGuiChildFlags_AlwaysUseWindowPadding,
					ImGuiWindowFlags_NoScrollbar))
				{
					// Heading on the left, who wrote it and when on the right, muted: the reader knows a model wrote it.
					// Its own colour and icon: a bar down the left, the icon before the heading.
					const auto [icon, tone] = WrittenLook(card.text->title);
					ImGui::GetWindowDrawList()->AddRectFilled(ImGui::GetWindowPos(), ImVec2(ImGui::GetWindowPos().x + theme.metrics.Scaled(3.0f),
						ImGui::GetWindowPos().y + ImGui::GetWindowSize().y), ToU32(theme.Get(tone)), theme.metrics.Scaled(10.0f), ImDrawFlags_RoundCornersLeft);
					ImGui::PushStyleColor(ImGuiCol_Text, ToVec4(theme.Get(tone)));
					ImGui::TextUnformatted(icon);
					ImGui::PopStyleColor();
					ImGui::SameLine();
					const std::string meta = ModelName(card.text->model) + " \xC2\xB7 " + WrittenWhen(card.text->writtenAt);
					if (ImGui::IsItemHovered())
						ImGui::SetTooltip("Written by %s", meta.c_str());
					ImGui::SameLine();
					ImGui::TextUnformatted(card.text->title.c_str());
					// Who wrote it and when, at the right when the heading leaves room; on the icon's tooltip always.
					const float metaWidth = ImGui::CalcTextSize(meta.c_str()).x;
					const float right = ImGui::GetWindowPos().x + ImGui::GetWindowContentRegionMax().x;
					if (right - ImGui::GetItemRectMax().x > metaWidth + theme.metrics.Scaled(20.0f))
					{
						ImGui::SameLine(ImGui::GetWindowContentRegionMax().x - metaWidth);
						ImGui::TextDisabled("%s", meta.c_str());
					}
					ImGui::Dummy(ImVec2(0.0f, theme.metrics.Space(1)));
					if (ImGui::BeginChild("##body", ImVec2(0.0f, 0.0f), ImGuiChildFlags_None, ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoBackground))
					{
						DrawMarkdown(theme, ParseMarkdown(card.text->text), ImGui::GetContentRegionAvail().x, codeFont);
						const float drawn = ImGui::GetCursorPosY() + header + padY * 2.0f + theme.metrics.Space(1);
						// Kept in the row's window, under the same id the row reads: the next frame fits it exactly.
						bodyHeights.emplace_back(key, (std::min)(drawn, cap + header + padY * 2.0f) - header - padY * 2.0f);
					}
					ImGui::EndChild();
				}
				ImGui::EndChild();
				ImGui::PopStyleVar(2);
				ImGui::PopStyleColor();
				ImGui::PopID();
			}
			for (const auto& [key, value] : bodyHeights)
				storage->SetFloat(key, value);
			ImGui::Dummy(ImVec2(0.0f, gap * 0.5f));
			first = last;
		}
	}

	// Asked once a repository is indexed and a model is connected: one call writes the whole Atlas. "Not now" asks
	// again at the next start; the overview keeps a link to start it meanwhile.
	void GUI_RedSquirrelAtlas::DrawWritingQuestion(const RedSquirrelTheme& theme)
	{
		if (written.Asked() || questionDismissed || writing > 0 || !CanWrite())
			return;
		const AtlasPage* overview = Page(Key("overview", ""));
		if (overview == nullptr || !overview->error.empty() || overview->sections.empty())
			return;   // not indexed yet: nothing to write about
		const std::string model = bridge.Session().WriterProvider()->Settings().name;
		if (!ImGui::IsPopupOpen("Set up the Atlas"))
			ImGui::OpenPopup("Set up the Atlas");
		const ImVec2 centre = ImGui::GetMainViewport()->GetCenter();
		ImGui::SetNextWindowPos(centre, ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
		ImGui::SetNextWindowSize(ImVec2(theme.metrics.Scaled(460.0f), 0.0f));
		if (ImGui::BeginPopupModal("Set up the Atlas", nullptr, ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings))
		{
			if (ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows) && !ImGui::IsAnyItemActive() && ImGui::IsKeyPressed(ImGuiKey_Escape, false))
			{
				questionDismissed = true;   // Esc is Not now; without this the question would open again next frame
				ImGui::CloseCurrentPopup();
			}
			ImGui::PushTextWrapPos(0.0f);
			TitleText(theme, (ICON_FA_WAND_MAGIC_SPARKLES "  Write the Atlas with " + model + "?").c_str());
			ImGui::Spacing();
			ImGui::TextUnformatted("One call writes a summary of this repository, where to start, what to keep in mind, and one line for each main part.");
			ImGui::Spacing();
			TextDisabledWrapped("Later, a file you open gets one small call only when its text is missing or its code changed. "
				"Places with no text stay hidden, and every text says which model wrote it and when.");
			ImGui::PopTextWrapPos();
			ImGui::Spacing();
			ImGui::Spacing();
			ImGui::PushStyleColor(ImGuiCol_Button, ToVec4(theme.Get(Token::Accent)));
			if (MotionButton(ICON_FA_WAND_MAGIC_SPARKLES "  Write the Atlas"))
			{
				AskWriting("repository");
				ImGui::CloseCurrentPopup();
			}
			ImGui::SetItemDefaultFocus();   // Enter writes: the accent button is the default
			ImGui::PopStyleColor();
			ImGui::SameLine();
			if (MotionButton("Not now"))
			{
				questionDismissed = true;
				ImGui::CloseCurrentPopup();
			}
			ImGui::EndPopup();
		}
	}

	// The overview's written cards, or a link to start writing when the question was put off.
	void GUI_RedSquirrelAtlas::DrawOverviewWriting(const RedSquirrelTheme& theme)
	{
		if (written.Asked())
			AskWriting("repository");   // corrects what the index changed since; no call when all is current
		if (writing > 0 && written.Empty())
			TextDisabledWrapped(ICON_FA_WAND_MAGIC_SPARKLES "  Writing the Atlas...");
		else if (!written.Asked() && questionDismissed && CanWrite() && Link(theme, "##writeAtlas", ICON_FA_WAND_MAGIC_SPARKLES "  Write the Atlas with the model"))
			AskWriting("repository");
		if (!writeError.empty() && written.Empty())
			TextColoredWrapped(ToVec4(theme.Get(Token::Warning)), "%s", writeError.c_str());
		ImGui::Spacing();
		DrawWritten(theme, { { "overview.start", 6 }, { "overview.watch", 6 } });   // the overview itself leads the page
	}

	const std::string* GUI_RedSquirrelAtlas::PartLine(const std::string& module) const
	{
		const AtlasWritten* text = written.Get("part:" + module);
		return (text == nullptr || text->text.empty() ? nullptr : &text->text);
	}
}

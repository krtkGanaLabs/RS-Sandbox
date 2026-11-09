#include "GUI_RedSquirrelHomeScreen.h"

#include <algorithm>
#include <ctime>

#include "GUI_RedSquirrelThemeRuntime.h"
#include "GUI_RedSquirrelWidgets.h"
#include "IconsFontAwesome7.h"
#include "RedSquirrelWorkState.h"
#include "imgui.h"
#include "imgui_internal.h"   // BringWindowToDisplayFront: Home stays over the panels

namespace redsquirrel
{
	namespace
	{
		const char* Greeting()
		{
			const std::time_t now = std::time(nullptr);
			std::tm local{};
#ifdef _WIN32
			localtime_s(&local, &now);
#else
			localtime_r(&now, &local);
#endif
			return (local.tm_hour < 5 ? "Working late" : local.tm_hour < 12 ? "Good morning" : local.tm_hour < 18 ? "Good afternoon" : "Good evening");
		}

		// A row of small buttons, centred as a group.
		void CentreNext(float width)
		{
			const float room = ImGui::GetContentRegionAvail().x;
			if (room > width)
				ImGui::SetCursorPosX(ImGui::GetCursorPosX() + (room - width) * 0.5f);
		}
	}

	void GUI_RedSquirrelHomeScreen::Draw(const RedSquirrelTheme& theme, const std::vector<HomeRepository>& repositories, const HomeActions& actions,
		MascotMood mood, bool* open)
	{
		const ImGuiWindowFlags flags = ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoDocking | ImGuiWindowFlags_NoSavedSettings
			| ImGuiWindowFlags_NoBringToFrontOnFocus;
		ImGui::PushStyleColor(ImGuiCol_WindowBg, ToVec4(theme.Get(Token::Surface0)));
		const bool visible = ImGui::Begin("Home###RedSquirrel/Home", open, flags);
		ImGui::PopStyleColor();
		// Over the panels, under popups: one open from the header (the camera, View) stays on top of Home.
		if (!ImGui::IsPopupOpen("", ImGuiPopupFlags_AnyPopupId))
			ImGui::BringWindowToDisplayFront(ImGui::GetCurrentWindow());
		if (!visible)
		{
			ImGui::End();
			return;
		}
		const double now = ImGui::GetTime();
		mascot.SetMood(mood, now);
		const float pageWidth = ImGui::GetContentRegionAvail().x;
		const float cardWidth = (std::min)(pageWidth - theme.metrics.Scaled(32.0f), theme.metrics.Scaled(760.0f));
		const float left = (pageWidth - cardWidth) * 0.5f;

		// The squirrel in the middle, large, with its light and the phase above it.
		const float figure = (std::min)(theme.metrics.Scaled(190.0f), ImGui::GetContentRegionAvail().y * 0.3f);
		ImGui::Dummy(ImVec2(0.0f, theme.metrics.Scaled(46.0f)));
		const ImVec2 figureAt(ImGui::GetCursorScreenPos().x + (pageWidth - figure) * 0.5f, ImGui::GetCursorScreenPos().y);
		mascot.Draw(ImGui::GetWindowDrawList(), figureAt, figure, theme, now, mood != MascotMood::Idle);
		ImGui::Dummy(ImVec2(pageWidth, figure + theme.metrics.Scaled(10.0f)));

		const char* hello = Greeting();
		CentreNext(ImGui::CalcTextSize(hello).x * 1.3f);
		TitleText(theme, hello);
		const char* line = "Find something, pick a repository, or carry on where you left off.";
		CentreNext(ImGui::CalcTextSize(line).x);
		TextDisabledWrapped("%s", line);
		ImGui::Dummy(ImVec2(0.0f, theme.metrics.Scaled(14.0f)));

		// The card: search first, then the repositories, then what was open last.
		ImGui::SetCursorPosX(ImGui::GetCursorPosX() + left);
		if (BeginFlatCard(theme, "##homeCard", cardWidth))
		{
			ImGui::SetNextItemWidth(-1.0f);
			ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(theme.metrics.Scaled(12.0f), theme.metrics.Scaled(9.0f)));
			const bool entered = ImGui::InputTextWithHint("##homeFind", ICON_FA_MAGNIFYING_GLASS "  Find a class, function or file", query.data(), query.size(),
				ImGuiInputTextFlags_EnterReturnsTrue);
			ImGui::PopStyleVar();
			if (entered && query[0] != '\0' && actions.find)
			{
				actions.find(query.data());
				query[0] = '\0';
			}
			ImGui::Spacing();

			SectionTitle(theme, "Repositories");
			for (const HomeRepository& repository : repositories)
			{
				ImGui::PushID(repository.id.c_str());
				if (NavRow(theme, "##repo", repository.current ? ICON_FA_FOLDER_OPEN : ICON_FA_FOLDER, repository.name.c_str(), repository.detail.c_str(),
					repository.current) && actions.openRepository)
					actions.openRepository(repository.id);
				ImGui::PopID();
			}
			if (NavRow(theme, "##addRepo", ICON_FA_PLUS, "Open a repository...", nullptr, false) && actions.addRepository)
				actions.addRepository();
			ImGui::Spacing();

			// Where to go: the places, as one row of buttons.
			SectionTitle(theme, "Go to");
			struct Place { const char* label; int place; };
			static const Place kPlaces[] = { { ICON_FA_MAP "  Atlas", 0 }, { ICON_FA_CODE_PULL_REQUEST "  Review a branch", 1 }, { ICON_FA_BRAIN "  Memory", 2 },
				{ ICON_FA_DIAGRAM_PROJECT "  Flows", -1 } };
			if (actions.startChat)
			{
				if (ImGui::Button(ICON_FA_COMMENTS "  Ask in the chat"))
					actions.startChat();
				ImGui::SameLine();
			}
			for (const Place& place : kPlaces)
			{
				if (ImGui::Button(place.label))
				{
					if (place.place >= 0 && actions.openPlace)
						actions.openPlace(place.place);
					else if (place.place < 0 && actions.openFlows)
						actions.openFlows();
				}
				ImGui::SameLine();
			}
			ImGui::NewLine();

			const std::vector<RecentItem> recent = WorkState::Instance().Recent({}, 4);
			if (!recent.empty())
			{
				ImGui::Spacing();
				SectionTitle(theme, "Continue where you left off");
				std::vector<GridCard> cards;
				for (const RecentItem& item : recent)
					cards.push_back({ item.title, item.kind, item.detail, "", item.kind == "review" ? Token::Accent : Token::Border, {} });
				for (std::size_t index = 0; index < cards.size(); ++index)
					cards[index].fade = AgeFade(index, cards.size());   // newest strongest, oldest faintest
				const int picked = CardGrid(theme, "##homeRecent", cards, 200.0f);
				if (picked >= 0 && actions.openKey)
					actions.openKey(recent[static_cast<std::size_t>(picked)].key);
			}
		}
		EndFlatCard();
		ImGui::End();
	}
}

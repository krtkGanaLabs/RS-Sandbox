#include "GUI_RedSquirrelGuideMe.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <utility>

#include "GUI_RedSquirrelBlocks.h"
#include "GUI_RedSquirrelIcons.h"
#include "GUI_RedSquirrelThemeRuntime.h"
#include "GUI_RedSquirrelWidgets.h"
#include "IconsFontAwesome7.h"
#include "RedSquirrelPaths.h"
#include "RedSquirrelUserData.h"
#include "imgui.h"
#include "imgui_internal.h"

namespace redsquirrel
{
	namespace
	{
		using Json = nlohmann::json;

		struct Highlight
		{
			std::string words;   // lower case, as a person reads the control
			Rgba colour{};
			bool pulse = true;
			std::string branch;          // the branch row the step is about; empty: the selected row
			bool insideGuide = false;   // the drawer's own buttons are never the target
		};

		Highlight& Mark()
		{
			static Highlight mark;
			return mark;
		}

		// "<icon>  Run checks##id" -> "run checks": no icon bytes, no id, lower case.
		std::string PlainWords(const char* label)
		{
			std::string text(label != nullptr ? label : "");
			if (const std::size_t hidden = text.find("##"); hidden != std::string::npos)
				text.erase(hidden);
			std::string words;
			for (unsigned char letter : text)
				if (letter < 0x80)
					words += static_cast<char>(std::tolower(letter));
				else if (!words.empty() && words.back() != ' ')
					words += ' ';   // an icon in the middle is a gap
			const std::size_t first = words.find_first_not_of(' ');
			const std::size_t last = words.find_last_not_of(' ');
			return (first == std::string::npos ? std::string() : words.substr(first, last - first + 1));
		}

		const char* Plural(std::size_t count, const char* one, const char* many)
		{
			return (count == 1 ? one : many);
		}
	}

	void SetGuideHighlight(const std::string& label, const Rgba& colour, bool pulse)
	{
		Highlight& mark = Mark();
		mark.words = PlainWords(label.c_str());
		mark.colour = colour;
		mark.pulse = pulse;
	}

	void GuideMarkBranchRow(const std::string& branch, bool selected)
	{
		const Highlight& mark = Mark();
		if (mark.words.empty() || mark.insideGuide)
			return;
		if (mark.branch.empty() ? !selected : mark.branch != branch)
			return;
		GuideMarkItem(kGuideBranchRowLabel);
	}

	void GuideMarkItem(const char* label)
	{
		const Highlight& mark = Mark();
		if (mark.words.empty() || mark.insideGuide || label == nullptr)
			return;
		if (PlainWords(label).find(mark.words) == std::string::npos)
			return;
		// A soft double outline around the item just drawn; it never takes a click.
		const ImVec2 min = ImGui::GetItemRectMin();
		const ImVec2 max = ImGui::GetItemRectMax();
		const float strength = mark.pulse ? 0.6f + 0.25f * std::sin(static_cast<float>(ImGui::GetTime()) * 3.0f) : 0.7f;
		Rgba inner = mark.colour;
		inner.alpha = strength;
		Rgba outer = mark.colour;
		outer.alpha = strength * 0.35f;
		ImDrawList* draw = ImGui::GetWindowDrawList();
		draw->AddRect(ImVec2(min.x - 3.0f, min.y - 3.0f), ImVec2(max.x + 3.0f, max.y + 3.0f), ToU32(inner), 8.0f, 0, 2.0f);
		draw->AddRect(ImVec2(min.x - 6.0f, min.y - 6.0f), ImVec2(max.x + 6.0f, max.y + 6.0f), ToU32(outer), 11.0f, 0, 3.0f);
	}

	GUI_RedSquirrelGuideMe::GUI_RedSquirrelGuideMe() : guide(UserDataStore::Instance())
	{
		LoadDefault();
	}

	void GUI_RedSquirrelGuideMe::SetRepository(const std::string& repoId)
	{
		if (repoId.empty())
			return;   // none known for a moment (the list is loading): the route in front stays
		const bool wasActive = guide.Active();
		guide.SetRepository(repoId);
		if (wasActive && !guide.Active())
			open = false;   // the route in front belonged to the repository that was left
	}

	void GUI_RedSquirrelGuideMe::LoadDefault()
	{
		const std::filesystem::path folder = GuideRoutesFolder();
		loadedFrom = ToUtf8(folder);
		guide.SetRoutes(LoadGuideRoutes(folder));
	}

	void GUI_RedSquirrelGuideMe::Reload(const std::string& folder)
	{
		if (folder.empty())
		{
			LoadDefault();
			return;
		}
		const std::filesystem::path path = ResolveGuideFolder(folder);
		loadedFrom = ToUtf8(path);
		guide.SetRoutes(LoadGuideRoutes(path));
	}

	bool GUI_RedSquirrelGuideMe::Start(const std::string& routeId)
	{
		if (!guide.Start(routeId))
			return false;
		open = true;
		return true;
	}

	void GUI_RedSquirrelGuideMe::Leave()
	{
		guide.Leave();
		open = false;
	}

	void GUI_RedSquirrelGuideMe::Close()
	{
		guide.Close();
		open = false;
	}

	bool GUI_RedSquirrelGuideMe::Skip(std::string* why)
	{
		return guide.Skip(why);
	}

	void GUI_RedSquirrelGuideMe::Restart(const std::string& routeId)
	{
		guide.Restart(routeId);
		open = true;
	}

	void GUI_RedSquirrelGuideMe::DemoWorld()
	{
		// The walk starts clean: the shipped routes and no progress for this repository (the app's own store, never the repository).
		guide.ResetRepository();
		LoadDefault();
		open = false;
	}

	std::vector<GUI_RedSquirrelGuideMe::Resumable> GUI_RedSquirrelGuideMe::Resumables() const
	{
		std::vector<Resumable> left;
		for (const GuideRoute& route : guide.Routes())
		{
			const GuideRouteProgress progress = guide.ProgressOf(route.id);
			if (progress.started && !progress.finished)
				left.push_back({ route.id, route.title, guide.ProgressText(route.id) });
		}
		return left;
	}

	Json GUI_RedSquirrelGuideMe::StateJson() const
	{
		Json state = { { "guideme_open", open ? "yes" : "no" }, { "guideme_route", guide.Active() ? guide.ActiveRouteId() : std::string("none") },
			{ "guideme_problems", guide.ProblemFiles() }, { "guideme_network", "no" }, { "guideme_wrote_repo", "no" } };
		if (const GuideRoute* route = guide.ActiveRoute())
		{
			const std::string current = guide.CurrentStepId();
			state["guideme_step"] = current.empty() ? std::string("done") : current;
			state["guideme_progress"] = guide.ProgressText(route->id);
			for (const GuideStep& step : route->steps)
				state["guideme_step_state." + step.id] = GuideStepStateName(guide.StateOf(step.id));
		}
		else
		{
			state["guideme_step"] = "none";
			state["guideme_progress"] = "none";
		}
		return state;
	}

	void GUI_RedSquirrelGuideMe::Frame(const RedSquirrelTheme& theme)
	{
		for (const GuideEvent& event : GuideEventBus::Instance().Take())
		{
			if (const auto found = event.data.find("branch"); found != event.data.end() && !found->second.empty())
				targetBranch = found->second;
			guide.Emit(event);
		}
		UpdateHighlight(theme);
		Mark().branch = targetBranch;
	}

	void GUI_RedSquirrelGuideMe::UpdateHighlight(const RedSquirrelTheme& theme)
	{
		std::string label;
		if (const GuideRoute* route = guide.ActiveRoute(); route != nullptr && open)
			if (const std::string current = guide.CurrentStepId(); !current.empty())
				for (const GuideStep& step : route->steps)
					if (step.id == current)
						label = step.highlight;
		SetGuideHighlight(label, theme.Get(Token::Accent), !theme.metrics.reduceMotion);
	}

	// Through the registered action, as a click does for every other button; without one (hosted, a test) straight to the model.
	void GUI_RedSquirrelGuideMe::Act(const char* action, const std::string& route)
	{
		const std::string name = action;
		Json arguments = Json::object();
		if (!route.empty())
			arguments["route"] = route;
		if (uiCall && uiCall("guideme." + name, arguments))
			return;
		if (name == "start")
			Start(route);
		else if (name == "restart")
			Restart(route);
		else if (name == "leave")
			Leave();
		else if (name == "close")
			Close();
		else if (name == "skip")
			Skip();
	}

	void GUI_RedSquirrelGuideMe::GoThere(const GuideStep& step)
	{
		if (!uiCall)
			return;
		uiCall("place.open", { { "place", step.place } });
		if (step.place == "git" && !step.page.empty())
			uiCall("git.page", { { "page", step.page } });
	}

	void GUI_RedSquirrelGuideMe::Draw(const RedSquirrelTheme& theme)
	{
		if (!open)
			return;
		const ImGuiViewport* viewport = ImGui::GetMainViewport();
		const float width = DrawerWidth(theme);
		// The main window reserved this strip as a right side bar, so the work area ends where the drawer begins.
		ImGui::SetNextWindowPos(ImVec2(viewport->Pos.x + viewport->Size.x - width, viewport->WorkPos.y), ImGuiCond_Always);
		ImGui::SetNextWindowSize(ImVec2(width, viewport->WorkSize.y), ImGuiCond_Always);
		ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(theme.metrics.Scaled(16.0f), theme.metrics.Scaled(14.0f)));
		ImGui::PushStyleColor(ImGuiCol_WindowBg, ToVec4(theme.Get(Token::Surface1)));
		const ImGuiWindowFlags flags = ImGuiWindowFlags_NoDocking | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoCollapse
			| ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoTitleBar;
		const bool shown = ImGui::Begin("Guide me###RedSquirrel/GuideMe", nullptr, flags);
		ImGui::PopStyleVar();
		ImGui::PopStyleColor();
		if (shown)
		{
			const StyleScope style(theme);
			Mark().insideGuide = true;   // this panel's own buttons never get the step's outline
			// Over the places every frame, so a click on the panel never lands on the page below it.
			if (!ImGui::IsPopupOpen("", ImGuiPopupFlags_AnyPopupId))
				ImGui::BringWindowToDisplayFront(ImGui::GetCurrentWindow());
			const ImVec2 edge = ImGui::GetWindowPos();
			ImGui::GetWindowDrawList()->AddLine(edge, ImVec2(edge.x, edge.y + ImGui::GetWindowHeight()), ToU32(theme.Get(Token::Border)));
			TitleText(theme, "Guide me");
			ImGui::SameLine(ImGui::GetContentRegionMax().x - ImGui::GetFrameHeight());
			if (IconOnlyButton(ICON_FA_XMARK "##closeGuideMe", ImVec2(ImGui::GetFrameHeight(), ImGui::GetFrameHeight())))
			{
				if (guide.Active() && !guide.Finished())
					Act("leave");
				else if (guide.Active())
					Act("close");
				else
					open = false;
			}
			if (ImGui::IsItemHovered())
				ImGui::SetTooltip("Close the panel. Your progress stays.");
			ImGui::Spacing();
			if (!guide.Active())
				DrawPicker(theme);
			else if (guide.Finished())
				DrawSummary(theme);
			else
				DrawRoute(theme);
			Mark().insideGuide = false;
		}
		ImGui::End();
	}

	void GUI_RedSquirrelGuideMe::DrawPicker(const RedSquirrelTheme& theme)
	{
		TextDisabledWrapped("Pick a goal. Each step ticks itself when you do the real thing in the app; nothing is done for you.");
		ImGui::Spacing();
		if (guide.Routes().empty())
			EmptyState(theme, ICON_FA_ROUTE, "No routes were loaded: they are files in data/guideme/routes.");
		for (const GuideRoute& route : guide.Routes())
		{
			const GuideRouteProgress progress = guide.ProgressOf(route.id);
			ImGui::PushID(route.id.c_str());
			if (SecondaryButton(theme, (route.title + "##route").c_str()))
				Act("start", route.id);
			if (!route.goal.empty())
				TextColoredWrapped(ToVec4(theme.Get(Token::TextMuted)), "%s", route.goal.c_str());
			if (progress.finished)
			{
				StateChip(theme, "Done", ChipState::Ok, icons::Ok);
				ImGui::SameLine();
				ImGui::TextUnformatted(guide.ProgressText(route.id).c_str());
				ImGui::SameLine();
				if (ImGui::SmallButton("Start again##again"))
					Act("restart", route.id);
			}
			else if (progress.started)
			{
				ImGui::TextUnformatted((guide.ProgressText(route.id)).c_str());
				ImGui::SameLine();
				if (ImGui::SmallButton("Resume##resume"))
					Act("start", route.id);
			}
			else
				TextColoredWrapped(ToVec4(theme.Get(Token::TextMuted)), "%d %s", progress.total, Plural(static_cast<std::size_t>(progress.total), "step", "steps"));
			ImGui::PopID();
			GroupSeparator(theme, true);
		}
		if (!guide.Problems().empty())
		{
			ImGui::Spacing();
			SectionLabel(theme, "Problems");
			TextColoredWrapped(ToVec4(theme.Get(Token::TextSecondary)), "%d route %s not loaded. The others work.", guide.ProblemFiles(),
				Plural(static_cast<std::size_t>(guide.ProblemFiles()), "file was", "files were"));
			for (const GuideProblem& problem : guide.Problems())
				TextColoredWrapped(ToVec4(theme.Get(Token::Error)), "%s", problem.Text().c_str());
		}
	}

	void GUI_RedSquirrelGuideMe::DrawRoute(const RedSquirrelTheme& theme)
	{
		const GuideRoute* route = guide.ActiveRoute();
		if (route == nullptr)
			return;
		const std::string current = guide.CurrentStepId();
		std::size_t at = 0;
		for (std::size_t index = 0; index < route->steps.size(); ++index)
			if (route->steps[index].id == current)
				at = index;
		const GuideStep& step = route->steps[at];
		TextColoredWrapped(ToVec4(theme.Get(Token::TextSecondary)), "%s", route->title.c_str());
		ImGui::TextUnformatted(("Step " + std::to_string(at + 1) + " of " + std::to_string(route->steps.size())).c_str());
		if (const std::string note = guide.RestartNote(); !note.empty())
			TextColoredWrapped(ToVec4(theme.Get(Token::Warning)), "%s", note.c_str());
		GroupSeparator(theme);

		TitleText(theme, step.title.c_str());
		std::string where = step.place;
		if (!where.empty())
			where[0] = static_cast<char>(std::toupper(static_cast<unsigned char>(where[0])));
		TextColoredWrapped(ToVec4(theme.Get(Token::TextMuted)), "In %s%s%s", where.c_str(), step.page.empty() ? "" : ", page ", step.page.c_str());
		if (!step.highlight.empty())
			TextColoredWrapped(ToVec4(theme.Get(Token::TextMuted)), "Look for: %s", step.highlight.c_str());
		ImGui::Spacing();
		SectionLabel(theme, "Why");
		TextColoredWrapped(ToVec4(theme.Get(Token::Text)), "%s", step.why.c_str());
		ImGui::Spacing();
		if (SecondaryButton(theme, "Go there##guideGo"))
			GoThere(step);
		ImGui::SameLine();
		if (step.required)
			TextColoredWrapped(ToVec4(theme.Get(Token::TextMuted)), "Required");
		else if (SecondaryButton(theme, "Skip##guideSkip"))
			Act("skip");
		ImGui::SameLine();
		if (SecondaryButton(theme, "Leave##guideLeave"))
			Act("leave");
		GroupSeparator(theme);

		SectionLabel(theme, "The route");
		for (std::size_t index = 0; index < route->steps.size(); ++index)
		{
			const GuideStep& other = route->steps[index];
			const GuideStepState state = guide.StateOf(other.id);
			const char* icon = state == GuideStepState::Done ? ICON_FA_CIRCLE_CHECK : state == GuideStepState::Skipped ? ICON_FA_FORWARD
				: (other.id == current ? ICON_FA_ARROW_RIGHT : ICON_FA_CIRCLE);
			const Token tone = state == GuideStepState::Done ? Token::Success : other.id == current ? Token::Accent : Token::TextMuted;
			ImGui::PushStyleColor(ImGuiCol_Text, ToVec4(theme.Get(tone)));
			ImGui::TextUnformatted(icon);
			ImGui::PopStyleColor();
			ImGui::SameLine();
			TextColoredWrapped(ToVec4(theme.Get(other.id == current ? Token::Text : Token::TextSecondary)), "%s%s", other.title.c_str(),
				state == GuideStepState::Skipped ? " (skipped)" : "");
			if (state == GuideStepState::Done)
				if (const std::string note = guide.NoteOf(other.id); !note.empty())
					TextColoredWrapped(ToVec4(theme.Get(Token::TextMuted)), "      %s", note.c_str());
		}
	}

	void GUI_RedSquirrelGuideMe::DrawSummary(const RedSquirrelTheme& theme)
	{
		const GuideRoute* route = guide.ActiveRoute();
		if (route == nullptr)
			return;
		TitleText(theme, "Summary");
		TextColoredWrapped(ToVec4(theme.Get(Token::TextSecondary)), "%s", route->title.c_str());
		ImGui::TextUnformatted(guide.ProgressText(route->id).c_str());
		GroupSeparator(theme);
		SectionLabel(theme, "Done");
		bool any = false;
		for (const GuideStep& step : route->steps)
			if (guide.StateOf(step.id) == GuideStepState::Done)
			{
				any = true;
				ImGui::PushStyleColor(ImGuiCol_Text, ToVec4(theme.Get(Token::Success)));
				ImGui::TextUnformatted(ICON_FA_CIRCLE_CHECK);
				ImGui::PopStyleColor();
				ImGui::SameLine();
				TextColoredWrapped(ToVec4(theme.Get(Token::Text)), "%s", step.title.c_str());
				if (const std::string note = guide.NoteOf(step.id); !note.empty())
					TextColoredWrapped(ToVec4(theme.Get(Token::TextMuted)), "      %s", note.c_str());
			}
		if (!any)
			TextDisabledWrapped("Nothing was done: every step was skipped.");
		std::vector<std::string> skipped;
		for (const GuideStep& step : route->steps)
			if (guide.StateOf(step.id) == GuideStepState::Skipped)
				skipped.push_back(step.title);
		if (!skipped.empty())
		{
			ImGui::Spacing();
			SectionLabel(theme, "Skipped");
			for (const std::string& title : skipped)
			{
				ImGui::PushStyleColor(ImGuiCol_Text, ToVec4(theme.Get(Token::TextMuted)));
				ImGui::TextUnformatted(ICON_FA_FORWARD);
				ImGui::PopStyleColor();
				ImGui::SameLine();
				TextColoredWrapped(ToVec4(theme.Get(Token::TextSecondary)), "%s", title.c_str());
			}
		}
		GroupSeparator(theme);
		TextDisabledWrapped("This is only a record. Nothing was pushed or written to the repository.");
		ImGui::Spacing();
		if (PrimaryButton(theme, "Close##guideClose"))
			Act("close");
		ImGui::SameLine();
		if (SecondaryButton(theme, "Start again##guideAgain"))
			Act("restart", route->id);
	}
}

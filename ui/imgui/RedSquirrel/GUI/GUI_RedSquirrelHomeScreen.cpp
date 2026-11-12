#include "GUI_RedSquirrelHomeScreen.h"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cmath>
#include <ctime>
#include <map>

#include "GUI_RedSquirrelThemeRuntime.h"
#include "GUI_RedSquirrelWidgets.h"
#include "IconsFontAwesome7.h"
#include "RedSquirrelCapabilities.h"
#include "RedSquirrelAtlas.h"
#include "RedSquirrelColor.h"
#include "RedSquirrelGitWorkspace.h"
#include "RedSquirrelProcess.h"
#include "RedSquirrelUserData.h"
#include "RedSquirrelUtf8.h"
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

		std::string Fit(const std::string& text, float room)
		{
			return Utf8Fit(text, room, [](const std::string& part) { return (ImGui::CalcTextSize(part.c_str()).x); });
		}

		std::string Trimmed(std::string text)
		{
			while (!text.empty() && (text.back() == '\n' || text.back() == '\r' || text.back() == ' '))
				text.pop_back();
			return text;
		}

		// What a page key reads as in a list: "file:src/a.cpp" -> "a.cpp", "symbol:ns::Name" -> "ns::Name".
		std::string KeyTitle(const std::string& key)
		{
			const std::size_t colon = key.find(':');
			std::string name = colon == std::string::npos ? key : key.substr(colon + 1);
			name = name.substr(0, name.find('@'));
			if (key.rfind("file:", 0) == 0 && name.find('/') != std::string::npos)
				name = name.substr(name.rfind('/') + 1);
			if (name.empty() && colon != std::string::npos && colon > 0)
			{
				name = key.substr(0, colon);   // "overview:" reads "Overview"
				name[0] = static_cast<char>(std::toupper(static_cast<unsigned char>(name[0])));
			}
			return (name.empty() ? key : name);
		}

		const char* KeyIcon(const std::string& key)
		{
			return (key.rfind("file:", 0) == 0 ? ICON_FA_FILE_CODE : key.rfind("symbol:", 0) == 0 ? ICON_FA_CUBE : key.rfind("module:", 0) == 0 ? ICON_FA_FOLDER
				: key.rfind("chat:", 0) == 0 ? ICON_FA_COMMENTS : key.rfind("review:", 0) == 0 ? ICON_FA_CODE_PULL_REQUEST : ICON_FA_BOOK_OPEN);
		}

		// A row of a card that opens something: an icon, the words and a muted detail at the right.
		bool OpenRow(const RedSquirrelTheme& theme, const std::string& id, const char* icon, const std::string& label, const std::string& detail)
		{
			const float width = ImGui::GetContentRegionAvail().x;
			const std::string detailFit = Fit(detail, width * 0.4f);
			const float detailWidth = detailFit.empty() ? 0.0f : ImGui::CalcTextSize(detailFit.c_str()).x + theme.metrics.Scaled(12.0f);
			const std::string text = Fit(std::string(icon) + "  " + label, width - detailWidth - theme.metrics.Scaled(8.0f));
			const bool clicked = ImGui::Selectable((text + "##" + id).c_str(), false, ImGuiSelectableFlags_None, ImVec2(width, 0.0f));
			if (!detailFit.empty())
				ImGui::GetWindowDrawList()->AddText(ImVec2(ImGui::GetItemRectMax().x - ImGui::CalcTextSize(detailFit.c_str()).x, ImGui::GetItemRectMin().y),
					ToU32(theme.Get(Token::TextMuted)), detailFit.c_str());
			return clicked;
		}

		// The title of a card, with an optional action at its right.
		bool CardHead(const RedSquirrelTheme& theme, const char* title, const char* action)
		{
			ImGui::AlignTextToFramePadding();
			ImGui::TextUnformatted(title);
			if (action == nullptr)
				return false;
			const float width = ImGui::CalcTextSize(action, nullptr, true).x + ImGui::GetStyle().FramePadding.x * 2.0f;
			ImGui::SameLine((std::max)(ImGui::GetCursorPosX(), ImGui::GetContentRegionMax().x - width));
			return ChipButton(theme, action);
		}
	}

	HomeChanges ReadHomeChanges(const std::filesystem::path& root, const std::string& seenHash)
	{
		HomeChanges changes;
		const GitWorkspace git(root);
		if (!git.IsRepository())
		{
			changes.error = "This folder is not a git clone.";
			return changes;
		}
		for (const char* candidate : { "origin/HEAD", "origin/main", "origin/master", "main", "master", "develop" })
		{
			const ProcessResult found = RunProcess("git", { "-c", "core.pager=", "rev-parse", "--verify", "--quiet", std::string(candidate) + "^{commit}" },
				root, {}, std::chrono::seconds(20));
			if (found.Succeeded() && !Trimmed(found.output).empty())
			{
				changes.base = candidate;
				changes.baseHash = Trimmed(found.output);
				break;
			}
		}
		if (changes.base.empty())
		{
			changes.error = "No base branch found (origin/main, origin/master, main, master or develop).";
			return changes;
		}
		if (seenHash.empty())
		{
			changes.firstVisit = true;
			return changes;
		}
		if (seenHash == changes.baseHash)
			return changes;
		const PrGitRange range = ReadGitRange(root, seenHash + ".." + changes.base);
		if (!range.error.empty())
		{
			changes.error = range.error;
			return changes;
		}
		changes.commits = range.commits;
		std::map<std::string, int> modules;
		for (const std::string& path : range.paths)
			++modules[AtlasModuleOf(path)];
		for (const auto& [module, files] : modules)
			changes.modules.emplace_back(module, files);
		std::sort(changes.modules.begin(), changes.modules.end(), [](const auto& left, const auto& right)
			{ return (left.second != right.second ? left.second > right.second : left.first < right.first); });
		return changes;
	}

	// Once per repository and app run: the base branch's commits since the hash kept at the last visit, then the
	// newest hash is kept for the next one. The git reading runs on a worker; the page shows "reading" meanwhile.
	void GUI_RedSquirrelHomeScreen::ReadChanges(const HomeData& data)
	{
		if (data.repositoryId.empty() || data.root.empty())
			return;
		if (changesFor != data.repositoryId && !reading.valid())
		{
			changesFor = data.repositoryId;
			changes.reset();
			const nlohmann::json seen = UserDataStore::Instance().At("sessions", { "repositories", data.repositoryId, "baseSeen" });
			const std::string seenHash = seen.is_object() ? seen.value("hash", "") : std::string();
			const std::filesystem::path root = data.root;
			reading = std::async(std::launch::async, [root, seenHash] { return ReadHomeChanges(root, seenHash); });
		}
		if (reading.valid() && reading.wait_for(std::chrono::seconds(0)) == std::future_status::ready)
		{
			changes = reading.get();
			if (changes->error.empty() && !changes->baseHash.empty() && changesFor == data.repositoryId)
				UserDataStore::Instance().SetAt("sessions", { "repositories", changesFor, "baseSeen" },
					nlohmann::json{ { "base", changes->base }, { "hash", changes->baseHash } });
			if (changesFor != data.repositoryId)
				changesFor.clear();   // another repository was opened meanwhile: read again for it
		}
	}

	void GUI_RedSquirrelHomeScreen::DrawRepositories(const RedSquirrelTheme& theme, const HomeData& data, const HomeActions& actions, float width)
	{
		// The title on the left, Open a folder pinned at its right, on one row.
		const ImVec2 rowStart = ImGui::GetCursorPos();
		const char* openLabel = ICON_FA_FOLDER_PLUS "  Open a folder##homeOpenFolder";
		const float openWidth = ImGui::CalcTextSize(openLabel, nullptr, true).x + ImGui::GetStyle().FramePadding.x * 2.0f;
		ImGui::SetCursorPos(ImVec2(rowStart.x + width - openWidth, rowStart.y));
		if (ChipButton(theme, openLabel) && actions.addRepository)
			actions.addRepository();
		const float rowBottom = ImGui::GetCursorPosY();
		ImGui::SetCursorPos(rowStart);
		ImGui::AlignTextToFramePadding();
		ImGui::TextUnformatted("Repositories");
		ImGui::SetCursorPosY((std::max)(ImGui::GetCursorPosY(), rowBottom));
		if (data.repositories.empty())
		{
			TextDisabledWrapped("No repository yet: open the folder of a C++ repository. RedSquirrel indexes it on this PC; nothing leaves it.");
			return;
		}
		// One card per repository: its name, the branch (the open one) or when it was indexed, and the index's state.
		const float gap = theme.metrics.Scaled(12.0f);
		const int columns = (std::max)(1, static_cast<int>(std::floor((width + gap) / (theme.metrics.Scaled(260.0f) + gap))));
		const float cardWidth = (width - gap * static_cast<float>(columns - 1)) / static_cast<float>(columns);
		const float pad = theme.metrics.Scaled(14.0f);
		const float line = ImGui::GetTextLineHeight();
		const float cardHeight = pad * 2.0f + line * 3.0f + theme.metrics.Scaled(12.0f);
		ImDrawList* draw = ImGui::GetWindowDrawList();
		for (std::size_t index = 0; index < data.repositories.size(); ++index)
		{
			const HomeRepository& repository = data.repositories[index];
			if (index % static_cast<std::size_t>(columns) != 0)
				ImGui::SameLine(0.0f, gap);
			const ImVec2 min = ImGui::GetCursorScreenPos();
			const ImVec2 max(min.x + cardWidth, min.y + cardHeight);
			ImGui::PushID(repository.id.c_str());
			const bool clicked = ImGui::InvisibleButton((repository.name + "##repo").c_str(), ImVec2(cardWidth, cardHeight));
			const bool hovered = ImGui::IsItemHovered();
			ImGui::PopID();
			if (clicked && actions.openRepository)
				actions.openRepository(repository.id);
			const float rounding = theme.metrics.Scaled(10.0f);
			draw->AddRectFilled(min, max, ToU32(Mix(theme.Get(Token::Surface1), theme.Get(Token::Surface2), hovered ? 0.5f : 0.0f)), rounding);
			draw->AddRect(min, max, ToU32(theme.Get(repository.current ? Token::Accent : Token::Border)), rounding, 0, repository.current ? 2.0f : 1.0f);
			const float room = cardWidth - pad * 2.0f;
			float y = min.y + pad;
			draw->AddText(ImVec2(min.x + pad, y), ToU32(theme.Get(Token::Text)),
				Fit(std::string(repository.current ? ICON_FA_FOLDER_OPEN "  " : ICON_FA_FOLDER "  ") + repository.name, room).c_str());
			y += line + theme.metrics.Scaled(6.0f);
			const std::string second = !repository.branch.empty() ? std::string(ICON_FA_CODE_BRANCH "  ") + repository.branch : repository.detail;
			draw->AddText(ImVec2(min.x + pad, y), ToU32(theme.Get(Token::TextSecondary)), Fit(second, room).c_str());
			y += line + theme.metrics.Scaled(6.0f);
			if (repository.indexing)
			{
				// The index at work: what it does and a bar (a moving one in the steps without a count).
				const float barHeight = theme.metrics.Scaled(4.0f);
				const float barY = max.y - pad - barHeight;
				draw->AddRectFilled(ImVec2(min.x + pad, barY), ImVec2(min.x + pad + room, barY + barHeight), ToU32(theme.Get(Token::Surface2)), barHeight);
				const float fraction = repository.progress >= 0.0f ? (std::min)(repository.progress, 1.0f) : 0.3f;
				const float offset = repository.progress >= 0.0f ? 0.0f : std::fmod(static_cast<float>(ImGui::GetTime()) * 0.6f, 1.0f) * room * 0.7f;
				draw->AddRectFilled(ImVec2(min.x + pad + offset, barY), ImVec2(min.x + pad + offset + room * fraction, barY + barHeight), ToU32(theme.Get(Token::Accent)), barHeight);
				draw->AddText(ImVec2(min.x + pad, y - theme.metrics.Scaled(4.0f)), ToU32(theme.Get(Token::Accent)), Fit(repository.indexState, room).c_str());
			}
			else
			{
				const Token tone = repository.indexFailed ? Token::Error : repository.current ? Token::Success : Token::TextMuted;
				draw->AddText(ImVec2(min.x + pad, y), ToU32(theme.Get(tone)), Fit(std::string(ICON_FA_CIRCLE "  ") + repository.indexState, room).c_str());
			}
		}
	}

	void GUI_RedSquirrelHomeScreen::DrawContinue(const RedSquirrelTheme& theme, const HomeData& data, const HomeActions& actions, float width)
	{
		if (BeginFlatCard(theme, "##homeContinueCard", width))
		{
			const HomeContinue& resume = data.resume;
			if (CardHead(theme, ICON_FA_ARROW_RIGHT "  Continue", resume.sessionId.empty() ? nullptr : "Continue in Code##homeContinue") && actions.resumeSession)
				actions.resumeSession(resume.sessionId);
			if (!resume.sessionId.empty())
			{
				// The session, as the header chip shows it: its colour, its name and what it is.
				const ImVec2 at = ImGui::GetCursorScreenPos();
				const float dot = theme.metrics.Scaled(4.0f);
				ImGui::GetWindowDrawList()->AddCircleFilled(ImVec2(at.x + dot, at.y + ImGui::GetTextLineHeight() * 0.5f), dot, ToU32(resume.colour));
				ImGui::Dummy(ImVec2(dot * 2.0f, ImGui::GetTextLineHeight()));
				ImGui::SameLine();
				ImGui::TextUnformatted(resume.sessionName.c_str());
				if (!resume.sessionDetail.empty())
				{
					ImGui::SameLine();
					ImGui::TextColored(ToVec4(theme.Get(Token::TextMuted)), "%s", resume.sessionDetail.c_str());
				}
			}
			if (resume.tabs.empty() && resume.recent.empty())
				TextDisabledWrapped("Nothing open yet: the pages you open in Code are kept per session and come back here.");
			if (!resume.tabs.empty())
			{
				ImGui::TextColored(ToVec4(theme.Get(Token::TextMuted)), "Open tabs");
				for (std::size_t index = 0; index < resume.tabs.size() && index < 6; ++index)
					if (OpenRow(theme, "homeTab" + std::to_string(index), KeyIcon(resume.tabs[index]), KeyTitle(resume.tabs[index]), "") && actions.openKey)
						actions.openKey(resume.tabs[index]);
				if (resume.tabs.size() > 6)
					TextDisabledWrapped("and %zu more", resume.tabs.size() - 6);
			}
			if (!resume.recent.empty())
			{
				ImGui::TextColored(ToVec4(theme.Get(Token::TextMuted)), "Last opened");
				for (std::size_t index = 0; index < resume.recent.size() && index < 4; ++index)
				{
					const RecentItem& item = resume.recent[index];
					if (OpenRow(theme, "homeRecent" + std::to_string(index), KeyIcon(item.key), item.title, item.kind) && actions.openKey)
						actions.openKey(item.key);
				}
			}
		}
		EndFlatCard();
	}

	void GUI_RedSquirrelHomeScreen::DrawChanges(const RedSquirrelTheme& theme, const HomeData& data, const HomeActions& actions, float width)
	{
		if (BeginFlatCard(theme, "##homeChangesCard", width))
		{
			CardHead(theme, ICON_FA_CODE_BRANCH "  Changed since you were here", nullptr);
			const ImVec4 muted = ToVec4(theme.Get(Token::TextMuted));
			if (data.repositoryId.empty())
				TextDisabledWrapped("Open a repository to see what came in.");
			else if (!changes)
				TextColoredWrapped(muted, "Reading git...");
			else if (!changes->error.empty())
				TextColoredWrapped(muted, "%s", changes->error.c_str());
			else if (changes->firstVisit)
				TextColoredWrapped(muted, "First visit on %s: from the next one, the commits that land on it show here, with the modules they touch.",
					changes->base.c_str());
			else if (changes->commits.empty())
				TextColoredWrapped(muted, "Nothing new on %s since your last visit.", changes->base.c_str());
			else
			{
				ImGui::Text("%zu new %s on %s", changes->commits.size(), changes->commits.size() == 1 ? "commit" : "commits", changes->base.c_str());
				const float room = ImGui::GetContentRegionAvail().x;
				// The newest first, a few of them.
				for (std::size_t shown = 0; shown < changes->commits.size() && shown < 5; ++shown)
				{
					const PrCommit& commit = changes->commits[changes->commits.size() - 1 - shown];
					const std::string hash = commit.hash.substr(0, 7);
					ImGui::TextColored(muted, "%s", hash.c_str());
					ImGui::SameLine();
					ImGui::TextUnformatted(Fit(commit.subject, room - ImGui::CalcTextSize(hash.c_str()).x - theme.metrics.Scaled(12.0f)).c_str());
				}
				if (changes->commits.size() > 5)
					TextColoredWrapped(muted, "and %zu older", changes->commits.size() - 5);
				if (!changes->modules.empty())
				{
					ImGui::Spacing();
					ImGui::TextColored(muted, "Touched modules");
					for (std::size_t index = 0; index < changes->modules.size() && index < 8; ++index)
					{
						const auto& [module, files] = changes->modules[index];
						const std::string label = module + "  " + std::to_string(files) + "##homeModule" + std::to_string(index);
						if (index > 0 && ImGui::GetItemRectMax().x + ImGui::CalcTextSize(label.c_str(), nullptr, true).x + theme.metrics.Scaled(30.0f)
							< ImGui::GetWindowPos().x + ImGui::GetContentRegionMax().x)
							ImGui::SameLine();
						if (ChipButton(theme, label.c_str()) && actions.openKey)
							actions.openKey("module:" + module);
					}
				}
			}
		}
		EndFlatCard();
	}

	void GUI_RedSquirrelHomeScreen::DrawWork(const RedSquirrelTheme& theme, const HomeData& data, const HomeActions& actions, float width)
	{
		if (BeginFlatCard(theme, "##homeWorkCard", width))
		{
			CardHead(theme, ICON_FA_CODE_PULL_REQUEST "  Your work", nullptr);
			const float half = (ImGui::GetContentRegionAvail().x - ImGui::GetStyle().ItemSpacing.x) * 0.5f;
			const auto stat = [&](const char* id, int count, const char* what, const char* view, const char* button)
			{
				ImGui::BeginGroup();
				ImGui::PushID(id);
				TitleText(theme, std::to_string(count).c_str());
				ImGui::TextColored(ToVec4(theme.Get(Token::TextMuted)), "%s", what);
				if (ChipButton(theme, button) && actions.run)
					actions.run("pr.view", { { "view", view } });
				ImGui::PopID();
				ImGui::EndGroup();
			};
			stat("mine", data.myPullRequests, "my pull requests", "mine", ICON_FA_ARROW_RIGHT "  My PRs##homeMine");
			ImGui::SameLine(ImGui::GetCursorStartPos().x + half + ImGui::GetStyle().ItemSpacing.x);
			stat("reviews", data.reviews, "waiting for my review", "reviews", ICON_FA_ARROW_RIGHT "  Reviews##homeReviews");
			if (data.myPullRequests == 0 && data.reviews == 0)
				TextDisabledWrapped("No pull requests known here: they come from the Azure DevOps sync (Settings › Connections) and your local branches.");
		}
		EndFlatCard();
	}

	void GUI_RedSquirrelHomeScreen::DrawChecks(const RedSquirrelTheme& theme, const HomeData& data, const HomeActions& actions, float width)
	{
		if (BeginFlatCard(theme, "##homeChecksCard", width))
		{
			const bool open = CardHead(theme, ICON_FA_FLASK "  Checks", "Open Tests##homeTests");
			if (open && actions.run)
			{
				actions.run("place.open", { { "place", "tests" } });
				actions.run("tests.tab", { { "tab", "static" } });
			}
			const HomeChecks& checks = data.checks;
			if (!checks.run)
				TextDisabledWrapped("No static run yet: run the checks in Tests to see the findings and what is new against the baseline here.");
			else
			{
				TitleText(theme, (std::to_string(checks.findings) + (checks.findings == 1 ? " finding" : " findings")).c_str());
				ImGui::TextColored(ToVec4(theme.Get(Token::TextMuted)), "%s \xC2\xB7 %s", checks.scope.c_str(), checks.started.c_str());
				if (!checks.baseline)
					TextDisabledWrapped("No baseline for this branch: save one in Tests to see what is new.");
				else
					TextColoredWrapped(ToVec4(theme.Get(checks.added > 0 ? Token::Warning : Token::Success)), "%zu new, %zu fixed against the baseline",
						checks.added, checks.fixed);
			}
		}
		EndFlatCard();
	}

	void GUI_RedSquirrelHomeScreen::DrawFlows(const RedSquirrelTheme& theme, const HomeData& data, const HomeActions& actions, float width)
	{
		const ImVec2 rowStart = ImGui::GetCursorPos();
		const char* allLabel = ICON_FA_DIAGRAM_PROJECT "  All flows##homeAllFlows";
		const float allWidth = ImGui::CalcTextSize(allLabel, nullptr, true).x + ImGui::GetStyle().FramePadding.x * 2.0f;
		ImGui::SetCursorPos(ImVec2(rowStart.x + width - allWidth, rowStart.y));
		if (ChipButton(theme, allLabel) && actions.run)
			actions.run("place.open", { { "place", "flows" } });
		const float rowBottom = ImGui::GetCursorPosY();
		ImGui::SetCursorPos(rowStart);
		ImGui::AlignTextToFramePadding();
		ImGui::TextUnformatted(ICON_FA_DIAGRAM_PROJECT "  Flows");
		ImGui::SetCursorPosY((std::max)(ImGui::GetCursorPosY(), rowBottom));
		// A card opens its preview in Flows: its steps, Dry run, Run and the rating.
		const auto preview = [&](const FlowCardInfo& card)
		{
			if (!actions.run)
				return;
			if (card.key.rfind("preset:", 0) == 0)
				actions.run("flowlib.preview", { { "preset", card.key.substr(7) } });
			else
				actions.run("flowlib.preview", { { "flow", card.key.substr(5) } });
		};
		const ImVec4 muted = ToVec4(theme.Get(Token::TextMuted));
		ImGui::TextColored(muted, "Recent runs");
		if (data.recentFlows.empty())
			TextDisabledWrapped("No flow run here yet.");
		else if (const int picked = FlowCardGrid(theme, "##homeRecentFlows", data.recentFlows, 250.0f, ""); picked >= 0)
			preview(data.recentFlows[static_cast<std::size_t>(picked)]);
		ImGui::Spacing();
		ImGui::TextColored(muted, "Beta presets to try");
		if (data.suggestedFlows.empty())
			TextDisabledWrapped("Every preset that runs here was tried. The library has the rest.");
		else if (const int picked = FlowCardGrid(theme, "##homeSuggestedFlows", data.suggestedFlows, 250.0f, ""); picked >= 0)
			preview(data.suggestedFlows[static_cast<std::size_t>(picked)]);
	}

	void GUI_RedSquirrelHomeScreen::Draw(const RedSquirrelTheme& theme, const HomeData& data, const HomeActions& actions, bool* open)
	{
		const ImGuiWindowFlags flags = ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoDocking | ImGuiWindowFlags_NoSavedSettings
			| ImGuiWindowFlags_NoBringToFrontOnFocus;
		ImGui::PushStyleColor(ImGuiCol_WindowBg, ToVec4(theme.Get(Token::Surface0)));
		ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(theme.metrics.Scaled(36.0f), theme.metrics.Scaled(24.0f)));
		const bool visible = ImGui::Begin("Home###RedSquirrel/Home", open, flags);
		ImGui::PopStyleVar();
		ImGui::PopStyleColor();
		// Over the panels, under popups: one open from the header (the camera, View) stays on top of Home.
		if (!ImGui::IsPopupOpen("", ImGuiPopupFlags_AnyPopupId))
			ImGui::BringWindowToDisplayFront(ImGui::GetCurrentWindow());
		if (!visible)
		{
			ImGui::End();
			return;
		}
		ReadChanges(data);
		const float width = (std::min)(ImGui::GetContentRegionAvail().x, theme.metrics.Scaled(1280.0f));
		const float left = (ImGui::GetContentRegionAvail().x - width) * 0.5f;
		if (left > 0.0f)
			ImGui::Indent(left);
		const float gap = theme.metrics.Scaled(16.0f);
		const float third = (width - gap * 2.0f) / 3.0f;

		// The head: where you are, and the quick actions at the right.
		const auto current = std::find_if(data.repositories.begin(), data.repositories.end(), [](const HomeRepository& repository) { return repository.current; });
		ImGui::TextColored(ToVec4(theme.Get(Token::TextMuted)), "%s", Greeting());
		const float titleTop = ImGui::GetCursorPosY();
		TitleText(theme, current == data.repositories.end() ? "RedSquirrel"
			: (current->name + (current->branch.empty() ? std::string() : " \xC2\xB7 " + current->branch)).c_str());
		const char* const quick[] = { ICON_FA_MAGNIFYING_GLASS "  Search##homeSearch", ICON_FA_COMMENTS "  Ask a question##homeAsk",
			ICON_FA_CODE_BRANCH "  Update branch##homeUpdate" };
		float quickWidth = 0.0f;
		for (const char* label : quick)
			quickWidth += ImGui::CalcTextSize(label, nullptr, true).x + ImGui::GetStyle().FramePadding.x * 2.0f + ImGui::GetStyle().ItemSpacing.x;
		ImGui::SameLine(ImGui::GetCursorStartPos().x + (std::max)(left, 0.0f) + width - quickWidth + ImGui::GetStyle().ItemSpacing.x);
		ImGui::SetCursorPosY(titleTop);
		if (ImGui::Button(quick[0]))
			focusFind = true;
		ImGui::SameLine();
		ImGui::PushStyleColor(ImGuiCol_Button, ToVec4(theme.Get(Token::Accent)));
		ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ToVec4(Mix(theme.Get(Token::Accent), theme.Get(Token::Text), 0.15f)));
		ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(1.0f, 1.0f, 1.0f, 1.0f));
		const bool ask = ImGui::Button(quick[1]);
		ImGui::PopStyleColor(3);
		if (ask)
			quickNote = actions.run && actions.run("place.open", { { "place", "ask" } }) ? std::string() : "Ask is not available here.";
		ImGui::SameLine();
		if (ImGui::Button(quick[2]))
			quickNote = actions.run && actions.run("place.open", { { "place", "git" } }) ? std::string()
				: "Update branch opens the Git place, which is not in this build yet.";
		if (ImGui::IsItemHovered())
			ImGui::SetTooltip("Fetch and bring the branch up to date in the Git place");
		if (!quickNote.empty())
			TextColoredWrapped(ToVec4(theme.Get(Token::Warning)), "%s", quickNote.c_str());

		// The jump bar: a class, function or file name opens in the Atlas.
		ImGui::Dummy(ImVec2(0.0f, theme.metrics.Scaled(4.0f)));
		if (std::exchange(focusFind, false))
			ImGui::SetKeyboardFocusHere();
		ImGui::SetNextItemWidth(width);
		ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(theme.metrics.Scaled(12.0f), theme.metrics.Scaled(9.0f)));
		const bool entered = ImGui::InputTextWithHint("##homeFind", ICON_FA_MAGNIFYING_GLASS "  Jump to a class, function or file", query.data(), query.size(),
			ImGuiInputTextFlags_EnterReturnsTrue);
		ImGui::PopStyleVar();
		if (entered && query[0] != '\0' && actions.find)
		{
			actions.find(query.data());
			query[0] = '\0';
		}
		ImGui::Dummy(ImVec2(0.0f, theme.metrics.Scaled(4.0f)));

		// How RedSquirrel runs: what Offline means (the header chip opens the same words), or what Connected uses.
		if (BeginFlatCard(theme, "##homeModeCard", width))
		{
			const bool offline = RedSquirrelCapabilities::Mode() == ModelMode::Offline;
			ImGui::TextUnformatted(offline ? ICON_FA_PLUG_CIRCLE_XMARK "  How RedSquirrel runs" : ICON_FA_PLUG "  How RedSquirrel runs");
			TextColoredWrapped(ToVec4(theme.Get(Token::TextSecondary)), "%s", offline ? kOfflineExplained
				: "Connected: the chat and flows use the models in Settings \xE2\x80\xBA Models; the index and git still do the reading here.");
		}
		EndFlatCard();
		ImGui::Dummy(ImVec2(0.0f, theme.metrics.Scaled(8.0f)));

		// Three columns: where you left off, what came in, and your work over the checks.
		DrawRepositories(theme, data, actions, width);
		ImGui::Dummy(ImVec2(0.0f, gap * 0.5f));
		DrawContinue(theme, data, actions, third);
		ImGui::SameLine(0.0f, gap);
		DrawChanges(theme, data, actions, third);
		ImGui::SameLine(0.0f, gap);
		ImGui::BeginGroup();
		DrawWork(theme, data, actions, third);
		DrawChecks(theme, data, actions, third);
		ImGui::EndGroup();
		ImGui::Dummy(ImVec2(0.0f, gap * 0.5f));
		DrawFlows(theme, data, actions, width);
		ImGui::Dummy(ImVec2(0.0f, theme.metrics.Scaled(24.0f)));
		if (left > 0.0f)
			ImGui::Unindent(left);
		ImGui::End();
	}
}

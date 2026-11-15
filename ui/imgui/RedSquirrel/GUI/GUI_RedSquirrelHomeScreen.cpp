#include "GUI_RedSquirrelHomeScreen.h"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cmath>
#include <ctime>
#include <map>
#include <string>

#include "GUI_RedSquirrelBlocks.h"
#include "GUI_RedSquirrelIcons.h"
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
#include "nlohmann/json.hpp"
#include "imgui_internal.h"   // BringWindowToDisplayFront: Home stays over the panels

namespace redsquirrel
{
	namespace
	{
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

		// Grey bars where a card's data is still being read: the card never shows half-filled text.
		void Skeleton(const RedSquirrelTheme& theme, int bars)
		{
			static const float fractions[] = { 0.9f, 0.65f, 0.8f, 0.5f, 0.7f };
			const float width = ImGui::GetContentRegionAvail().x;
			const float barHeight = ImGui::GetTextLineHeight() * 0.6f;
			const Rgba grey = Mix(theme.Get(Token::Surface2), theme.Get(Token::Text), 0.12f);
			for (int bar = 0; bar < bars; ++bar)
			{
				const ImVec2 at = ImGui::GetCursorScreenPos();
				ImGui::GetWindowDrawList()->AddRectFilled(at, ImVec2(at.x + width * fractions[bar % 5], at.y + barHeight), ToU32(grey), barHeight * 0.5f);
				ImGui::Dummy(ImVec2(width, ImGui::GetTextLineHeight() + theme.metrics.Scaled(4.0f)));
			}
		}

		int SumFiles(const AtlasPage& page, bool testsOnly)
		{
			int total = 0;
			for (const AtlasModuleTile& tile : page.moduleMap)
				if (!testsOnly || tile.role == "tests")
					total += tile.files;
			return total;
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

	static void DrawRepositoryCards(const RedSquirrelTheme& theme, const HomeData& data, const HomeActions& actions);

	void GUI_RedSquirrelHomeScreen::DrawRepositories(const RedSquirrelTheme& theme, const HomeData& data, const HomeActions& actions, float width)
	{
		(void)width;
		if (BeginSectionCard(theme, "##homeReposCard", "Repositories",
			{ data.repositories.empty() ? HeaderChip{ "None", ChipState::Neutral } : HeaderChip{ std::to_string(data.repositories.size()), ChipState::Info } },
			icons::Folder))
		{
			DrawRepositoryCards(theme, data, actions);
			if (!data.repositories.empty())
				GroupSeparator(theme);
			if (SecondaryButton(theme, ICON_FA_FOLDER_PLUS "  Open a folder##homeOpenFolder") && actions.addRepository)
				actions.addRepository();
		}
		EndSectionCard();
	}

	// One card per repository: its name, the branch (the open one) or when it was indexed, and the index's state.
	static void DrawRepositoryCards(const RedSquirrelTheme& theme, const HomeData& data, const HomeActions& actions)
	{
		if (data.repositories.empty())
		{
			EmptyState(theme, ICON_FA_FOLDER_OPEN, "No repository yet: open the folder of a C++ repository. RedSquirrel indexes it on this PC; nothing leaves it.");
			return;
		}
		const float width = ImGui::GetContentRegionAvail().x;
		const float gap = theme.metrics.Scaled(12.0f);
		const int columns = (std::max)(1, static_cast<int>(std::floor((width + gap) / (theme.metrics.Scaled(260.0f) + gap))));
		const float cardWidth = (width - gap * static_cast<float>(columns - 1)) / static_cast<float>(columns);
		const float pad = theme.metrics.Scaled(12.0f);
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
			const float rounding = theme.metrics.Scaled(8.0f);
			draw->AddRectFilled(min, max, ToU32(Mix(theme.Get(Token::Surface1), theme.Get(Token::Text), hovered ? 0.06f : 0.0f)), rounding);
			// A 2 px border sits on whole pixels (half a pixel in from the card's edge), or its top edge comes out dotted.
			const float inset = repository.current ? 0.5f : 0.0f;
			draw->AddRect(ImVec2(min.x + inset, min.y + inset), ImVec2(max.x - inset, max.y - inset), ToU32(theme.Get(repository.current ? Token::Accent : Token::Border)),
				rounding, 0, repository.current ? 2.0f : 1.0f);
			const float room = cardWidth - pad * 2.0f;
			float y = min.y + pad;
			DrawLoggedText(draw, ImVec2(min.x + pad, y), ToU32(theme.Get(Token::Text)),
				Fit(std::string(repository.current ? ICON_FA_FOLDER_OPEN "  " : ICON_FA_FOLDER "  ") + repository.name, room).c_str());
			y += line + theme.metrics.Scaled(6.0f);
			const std::string second = !repository.branch.empty() ? std::string(ICON_FA_CODE_BRANCH "  ") + repository.branch : repository.detail;
			DrawLoggedText(draw, ImVec2(min.x + pad, y), ToU32(theme.Get(Token::TextSecondary)), Fit(second, room).c_str());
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
				DrawLoggedText(draw, ImVec2(min.x + pad, y - theme.metrics.Scaled(4.0f)), ToU32(theme.Get(Token::Accent)), Fit(std::string(icons::Running) + "  " + repository.indexState, room).c_str());
			}
			else
			{
				const Token tone = repository.indexFailed ? Token::Error : repository.current ? Token::Success : Token::TextMuted;
				DrawLoggedText(draw, ImVec2(min.x + pad, y), ToU32(theme.Get(tone)), Fit(std::string(repository.indexFailed ? icons::Failed : icons::Ok) + "  " + repository.indexState, room).c_str());
			}
		}
	}

	void GUI_RedSquirrelHomeScreen::DrawContinue(const RedSquirrelTheme& theme, const HomeData& data, const HomeActions& actions, float width)
	{
		(void)width;
		const HomeContinue& resume = data.resume;
		if (BeginSectionCard(theme, "##homeContinueCard", "Continue", {}, icons::History))
		{
			if (!resume.sessionId.empty())
			{
				// The session, as the header chip shows it: its colour, its name and what it is.
				KeyLabel(theme, "Session");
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
				EmptyState(theme, ICON_FA_ARROW_RIGHT, "Nothing open yet: the pages you open in Code are kept per session and come back here.");
			if (!resume.tabs.empty())
			{
				GroupSeparator(theme);
				SectionLabel(theme, "Open tabs");
				for (std::size_t index = 0; index < resume.tabs.size() && index < 3; ++index)
					if (OpenRow(theme, "homeTab" + std::to_string(index), KeyIcon(resume.tabs[index]), KeyTitle(resume.tabs[index]), "") && actions.openKey)
						actions.openKey(resume.tabs[index]);
				if (resume.tabs.size() > 3)
					TextDisabledWrapped("and %zu more", resume.tabs.size() - 3);
			}
			if (!resume.recent.empty())
			{
				GroupSeparator(theme);
				SectionLabel(theme, "Last opened");
				for (std::size_t index = 0; index < resume.recent.size() && index < 3; ++index)
				{
					const RecentItem& item = resume.recent[index];
					if (OpenRow(theme, "homeRecent" + std::to_string(index), KeyIcon(item.key), item.title, item.kind) && actions.openKey)
						actions.openKey(item.key);
				}
			}
			if (!resume.sessionId.empty())
			{
				GroupSeparator(theme);
				if (PrimaryButton(theme, "Continue in Code##homeContinue") && actions.resumeSession)
					actions.resumeSession(resume.sessionId);
			}
		}
		EndSectionCard();
	}

	void GUI_RedSquirrelHomeScreen::DrawChanges(const RedSquirrelTheme& theme, const HomeData& data, const HomeActions& actions, float width)
	{
		(void)width;
		std::vector<HeaderChip> chips;
		if (changes && changes->error.empty() && !changes->firstVisit && !changes->commits.empty())
			chips.push_back({ std::to_string(changes->commits.size()) + (changes->commits.size() == 1 ? " new commit" : " new commits"), ChipState::Info });
		if (BeginSectionCard(theme, "##homeChangesCard", "Changed since you were here", chips, icons::Behind))
		{
			if (data.repositoryId.empty())
				EmptyState(theme, ICON_FA_CODE_BRANCH, "Open a repository to see what came in.");
			else if (!changes)
				EmptyState(theme, ICON_FA_CODE_BRANCH, "Reading git...");
			else if (!changes->error.empty())
				EmptyState(theme, ICON_FA_TRIANGLE_EXCLAMATION, changes->error.c_str());
			else if (changes->firstVisit)
				EmptyState(theme, ICON_FA_CODE_BRANCH, ("First visit on " + changes->base + ": from the next one, the commits that land on it show here, with the modules they touch.").c_str());
			else if (changes->commits.empty())
				EmptyState(theme, ICON_FA_CHECK, ("Nothing new on " + changes->base + " since your last visit.").c_str());
			else
			{
				KeyValue(theme, "Branch", changes->base);
				GroupSeparator(theme);
				SectionLabel(theme, "Newest commits");
				// The newest first, a few of them.
				for (std::size_t shown = 0; shown < changes->commits.size() && shown < 3; ++shown)
				{
					const PrCommit& commit = changes->commits[changes->commits.size() - 1 - shown];
					KeyValue(theme, commit.hash.substr(0, 7).c_str(), commit.subject);
				}
				if (changes->commits.size() > 3)
					TextDisabledWrapped("and %zu older", changes->commits.size() - 3);
				if (!changes->modules.empty())
				{
					GroupSeparator(theme);
					SectionLabel(theme, "Touched modules");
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
		EndSectionCard();
	}

	void GUI_RedSquirrelHomeScreen::DrawWork(const RedSquirrelTheme& theme, const HomeData& data, const HomeActions& actions, float width)
	{
		(void)width;
		if (BeginSectionCard(theme, "##homeWorkCard", "Your work", {}, icons::Me))
		{
			const auto stat = [&](const char* label, int count, const char* what, const char* view, const char* button)
			{
				KeyLabel(theme, label);
				ImGui::AlignTextToFramePadding();
				ImGui::Text("%d %s", count, what);
				ImGui::SameLine();
				if (SecondaryButton(theme, button) && actions.run)
				{
					// Built as an object on purpose: PR > Home with Mine (or Reviews) selected, the same call the rail makes.
					nlohmann::json arguments = nlohmann::json::object();
					arguments["view"] = std::string(view);
					actions.run("pr.view", arguments);
				}
			};
			stat("Mine", data.myPullRequests, data.myPullRequests == 1 ? "pull request" : "pull requests", "mine", ICON_FA_ARROW_RIGHT "  My PRs##homeMine");
			stat("To review", data.reviews, "waiting", "reviews", ICON_FA_ARROW_RIGHT "  Reviews##homeReviews");
			if (data.myPullRequests == 0 && data.reviews == 0)
			{
				GroupSeparator(theme);
				EmptyState(theme, ICON_FA_CODE_PULL_REQUEST, "No pull requests known here: they come from the Azure DevOps sync (Settings \xE2\x80\xBA Connections) and your local branches.");
			}
		}
		EndSectionCard();
	}

	void GUI_RedSquirrelHomeScreen::DrawChecks(const RedSquirrelTheme& theme, const HomeData& data, const HomeActions& actions, float width)
	{
		(void)width;
		const HomeChecks& checks = data.checks;
		std::vector<HeaderChip> chips;
		if (checks.run)
			chips.push_back({ std::to_string(checks.findings) + (checks.findings == 1 ? " finding" : " findings"), checks.findings == 0 ? ChipState::Ok : ChipState::Warn });
		if (BeginSectionCard(theme, "##homeChecksCard", "Checks", chips, icons::Checks))
		{
			if (!checks.run)
				EmptyState(theme, ICON_FA_FLASK, "No static run yet: run the checks in Tests to see the findings and what is new against the baseline here.");
			else
			{
				KeyValue(theme, "Scope", checks.scope);
				KeyValue(theme, "Started", checks.started);
				if (!checks.baseline)
				{
					KeyValue(theme, "Baseline", "None for this branch: save one in Tests to see what is new.");
				}
				else
				{
					KeyLabel(theme, "Baseline");
					StateChip(theme, (std::to_string(checks.added) + " new").c_str(), checks.added > 0 ? ChipState::Warn : ChipState::Ok);
					ImGui::SameLine();
					StateChip(theme, (std::to_string(checks.fixed) + " fixed").c_str(), checks.fixed > 0 ? ChipState::Ok : ChipState::Neutral);
					ImGui::NewLine();
				}
			}
			GroupSeparator(theme);
			if (SecondaryButton(theme, "Open Tests##homeTests") && actions.run)
			{
				actions.run("place.open", { { "place", "tests" } });
				actions.run("tests.tab", { { "tab", "static" } });
			}
		}
		EndSectionCard();
	}

	void GUI_RedSquirrelHomeScreen::DrawFlows(const RedSquirrelTheme& theme, const HomeData& data, const HomeActions& actions, float width)
	{
		(void)width;
		if (BeginSectionCard(theme, "##homeFlowsCard", "Flows", {}, icons::Run))
		{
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
			SectionLabel(theme, "Recent runs");
			if (data.recentFlows.empty())
				EmptyState(theme, ICON_FA_DIAGRAM_PROJECT, "No flow run here yet.");
			else if (const int picked = FlowCardGrid(theme, "##homeRecentFlows", data.recentFlows, 250.0f, ""); picked >= 0)
				preview(data.recentFlows[static_cast<std::size_t>(picked)]);
			GroupSeparator(theme);
			SectionLabel(theme, "Beta presets to try");
			if (data.suggestedFlows.empty())
				EmptyState(theme, ICON_FA_CHECK, "Every preset that runs here was tried. The library has the rest.");
			else if (const int picked = FlowCardGrid(theme, "##homeSuggestedFlows", data.suggestedFlows, 250.0f, ""); picked >= 0)
				preview(data.suggestedFlows[static_cast<std::size_t>(picked)]);
			GroupSeparator(theme);
			if (SecondaryButton(theme, ICON_FA_DIAGRAM_PROJECT "  All flows##homeAllFlows") && actions.run)
				actions.run("place.open", { { "place", "flows" } });
		}
		EndSectionCard();
	}

	void GUI_RedSquirrelHomeScreen::DrawHeader(const RedSquirrelTheme& theme, const HomeData& data, const HomeActions& actions, float width)
	{
		const auto current = std::find_if(data.repositories.begin(), data.repositories.end(), [](const HomeRepository& repository) { return repository.current; });
		const std::string name = current == data.repositories.end() ? std::string("RedSquirrel") : current->name;
		std::string line;
		const auto add = [&line](const std::string& part)
		{
			line += (line.empty() ? std::string() : std::string(" \xC2\xB7 ")) + part;
		};
		if (!data.indexedAt.empty())
			add("indexed " + data.indexedAt);
		if (current != data.repositories.end() && !current->branch.empty())
			add("branch " + current->branch + (data.branchSha.empty() ? std::string() : " @ " + data.branchSha));
		if (line.empty())
			line = "Open a repository to index it on this PC.";

		const float badge = theme.metrics.Scaled(40.0f);
		const ImVec2 origin = ImGui::GetCursorScreenPos();
		const Rgba& accent = theme.Get(Token::Accent);
		ImDrawList* draw = ImGui::GetWindowDrawList();
		draw->AddCircleFilled(ImVec2(origin.x + badge * 0.5f, origin.y + badge * 0.5f), badge * 0.5f, ToU32(Mix(theme.Get(Token::Surface0), accent, 0.18f)));
		const ImVec2 iconSize = ImGui::CalcTextSize(ICON_FA_FOLDER_OPEN);
		DrawLoggedText(draw, ImVec2(origin.x + (badge - iconSize.x) * 0.5f, origin.y + (badge - iconSize.y) * 0.5f), ToU32(accent), ICON_FA_FOLDER_OPEN);
		ImGui::SetCursorScreenPos(ImVec2(origin.x + badge + theme.metrics.Space(3), origin.y - theme.metrics.Scaled(2.0f)));
		ImGui::BeginGroup();
		TitleText(theme, name.c_str());
		ImGui::TextColored(ToVec4(theme.Get(Token::TextMuted)), "%s", line.c_str());
		ImGui::EndGroup();
		const float bottom = (std::max)(ImGui::GetCursorScreenPos().y, origin.y + badge);

		// Search and the primary Open Atlas at the right of the row.
		const float framePad = ImGui::GetStyle().FramePadding.x * 2.0f;
		const float openWidth = ImGui::CalcTextSize(ICON_FA_DIAGRAM_PROJECT "  Open Atlas").x + framePad;
		const float searchWidth = ImGui::CalcTextSize(ICON_FA_MAGNIFYING_GLASS "  Search").x + framePad;
		const float spacing = ImGui::GetStyle().ItemSpacing.x;
		ImGui::SetCursorScreenPos(ImVec2(origin.x + (std::max)(badge, width - openWidth - searchWidth - spacing), origin.y + (badge - ImGui::GetFrameHeight()) * 0.5f));
		if (SecondaryButton(theme, ICON_FA_MAGNIFYING_GLASS "  Search##homeSearch"))
			focusFind = true;
		ImGui::SameLine();
		if (PrimaryButton(theme, ICON_FA_DIAGRAM_PROJECT "  Open Atlas##homeOpenAtlas") && actions.openAtlas)
			actions.openAtlas();
		ImGui::SetCursorScreenPos(ImVec2(origin.x, bottom + theme.metrics.Space(3)));
	}

	// Four tiles: Files, Symbols, Tests (from the overview) and Your work (the open branch's own commits).
	void GUI_RedSquirrelHomeScreen::DrawStatTiles(const RedSquirrelTheme& theme, const HomeData& data, float width)
	{
		struct Tile { const char* label; std::string value; std::string note; bool ready; };
		const bool overviewReady = data.overview != nullptr;
		const std::vector<Tile> tiles = {
			{ "Files", overviewReady ? std::to_string(SumFiles(*data.overview, false)) : std::string(), "with code", overviewReady },
			// Every symbol the index holds; the classes are the small second line.
			{ "Symbols", overviewReady ? std::to_string(data.overview->symbols) : std::string(),
				overviewReady ? std::to_string([&] { int total = 0; for (const AtlasModuleTile& tile : data.overview->moduleMap) total += tile.classes; return total; }()) + " classes" : std::string(),
				overviewReady },
			{ "Tests", overviewReady ? std::to_string(SumFiles(*data.overview, true)) : std::string(), "files in test parts", overviewReady },
			{ "Your work", data.ownCommits >= 0 ? std::to_string(data.ownCommits) : std::string(), "commits on this branch", data.ownCommits >= 0 },
		};
		const float gap = theme.metrics.Scaled(12.0f);
		const float tileWidth = std::floor((width - gap * 3.0f) / 4.0f);
		const float pad = theme.metrics.Scaled(12.0f);
		const float height = pad * 2.0f + ImGui::GetTextLineHeight() * 3.8f + theme.metrics.Scaled(8.0f);
		const ImVec2 origin = ImGui::GetCursorScreenPos();
		ImDrawList* draw = ImGui::GetWindowDrawList();
		const Rgba grey = Mix(theme.Get(Token::Surface1), theme.Get(Token::Text), 0.12f);
		for (std::size_t index = 0; index < tiles.size(); ++index)
		{
			const Tile& tile = tiles[index];
			const ImVec2 min(origin.x + (tileWidth + gap) * static_cast<float>(index), origin.y);
			const ImVec2 max(min.x + tileWidth, min.y + height);
			draw->AddRectFilled(min, max, ToU32(theme.Get(Token::Surface1)), theme.metrics.Scaled(8.0f));
			draw->AddRect(min, max, ToU32(theme.Get(Token::Border)), theme.metrics.Scaled(8.0f));
			// Text items (not AddText) so a click script can read the labels.
			ImGui::SetCursorScreenPos(ImVec2(min.x + pad, min.y + pad));
			ImGui::PushStyleColor(ImGuiCol_Text, ToVec4(theme.Get(Token::TextMuted)));
			ImGui::TextUnformatted(tile.label);
			ImGui::PopStyleColor();
			const float valueY = min.y + pad + ImGui::GetTextLineHeight() + theme.metrics.Scaled(4.0f);
			if (!tile.ready)
			{
				const float barHeight = ImGui::GetTextLineHeight() * 0.9f;
				draw->AddRectFilled(ImVec2(min.x + pad, valueY + 2.0f), ImVec2(min.x + pad + tileWidth * 0.4f, valueY + 2.0f + barHeight), ToU32(grey), barHeight * 0.5f);
				continue;
			}
			ImGui::SetCursorScreenPos(ImVec2(min.x + pad, valueY));
			TitleText(theme, tile.value.c_str());
			// The note sits below the number, one theme step down.
			ImGui::SetCursorScreenPos(ImVec2(min.x + pad, ImGui::GetCursorScreenPos().y + theme.metrics.Space(1)));
			ImGui::PushStyleColor(ImGuiCol_Text, ToVec4(theme.Get(Token::TextMuted)));
			ImGui::TextUnformatted(Fit(tile.note, tileWidth - pad * 2.0f).c_str());
			ImGui::PopStyleColor();
		}
		ImGui::SetCursorScreenPos(ImVec2(origin.x, origin.y + height));
		ImGui::Dummy(ImVec2(width, theme.metrics.Space(1)));
		DrawLanguageMix(theme, data, width);
		ImGui::Dummy(ImVec2(width, theme.metrics.Space(2)));
	}

	// Share of files by extension group: a thin stacked bar and a legend line under it.
	void GUI_RedSquirrelHomeScreen::DrawLanguageMix(const RedSquirrelTheme& theme, const HomeData& data, float width)
	{
		if (data.overview == nullptr || data.overview->languageMix.empty())
			return;
		int totalFiles = 0;
		for (const auto& [group, files] : data.overview->languageMix)
			totalFiles += files;
		if (totalFiles <= 0)
			return;
		const Token palette[] = { Token::Accent, Token::Info, Token::Success, Token::Warning, Token::SynType };
		const float barHeight = theme.metrics.Scaled(6.0f);
		const ImVec2 origin = ImGui::GetCursorScreenPos();
		ImDrawList* draw = ImGui::GetWindowDrawList();
		float left = origin.x;
		std::string legend;
		std::size_t colorIndex = 0;
		for (const auto& [group, files] : data.overview->languageMix)
		{
			const float share = static_cast<float>(files) / static_cast<float>(totalFiles);
			const Rgba color = (group == "other") ? theme.Get(Token::TextMuted) : theme.Get(palette[colorIndex++ % 5]);
			const float right = (std::min)(origin.x + width, left + share * width);
			if (right > left)
				draw->AddRectFilled(ImVec2(left, origin.y), ImVec2(right, origin.y + barHeight), ToU32(color));
			left = right;
			const int percent = static_cast<int>(std::lround(share * 100.0f));
			legend += (legend.empty() ? "" : " \xC2\xB7 ") + group + " " + (percent == 0 ? std::string("<1") : std::to_string(percent)) + "%";
		}
		ImGui::Dummy(ImVec2(width, barHeight + theme.metrics.Space(1)));
		ImGui::PushStyleColor(ImGuiCol_Text, ToVec4(theme.Get(Token::TextMuted)));
		ImGui::TextUnformatted(Fit(legend, width).c_str());
		ImGui::PopStyleColor();
	}

	// The parts by layer, top layer first and the base last: one labelled row of chips per layer (a layer uses the ones below it).
	// Folded, a few layers show with two lines of chips each and "+N more" for the rest; "Show all" opens everything.
	// The details are in the tooltips. A click on a chip opens the part.
	void GUI_RedSquirrelHomeScreen::DrawConnections(const RedSquirrelTheme& theme, const HomeData& data, const HomeActions& actions)
	{
		if (BeginSectionCard(theme, "##homeConnectCard", "How the parts connect", {}, icons::Parts))
		{
			if (data.overview == nullptr)
				Skeleton(theme, 5);
			else if (data.overview->layers.empty())
				EmptyState(theme, ICON_FA_DIAGRAM_PROJECT, "No dependency picture yet: it appears once the index has read the includes.");
			else
			{
				const std::vector<AtlasLayer>& layers = data.overview->layers;
				constexpr std::size_t FoldedLayers = 4;
				constexpr int FoldedLines = 2;
				const Metrics& metrics = theme.metrics;
				ImGuiStorage* storage = ImGui::GetStateStorage();
				const ImGuiID expandedId = ImGui::GetID("##homeConnectExpanded");
				const bool expanded = storage->GetBool(expandedId, false);
				std::size_t totalParts = 0;
				for (const AtlasLayer& layer : layers)
					totalParts += layer.modules.size();
				// Folded: the top layers and the base; the layers between are behind "Show all".
				std::vector<std::size_t> shown;
				for (std::size_t row = 0; row < layers.size(); ++row)
					if (expanded || layers.size() <= FoldedLayers || row + 1 < FoldedLayers || row + 1 == layers.size())
						shown.push_back(row);
				const auto layerName = [&](std::size_t row)
				{
					if (!layers[row].label.empty())
						return layers[row].label;
					if (row == 0 && layers.size() > 1)
						return std::string("Top layer");
					if (row + 1 == layers.size() && layers.size() > 1)
						return std::string("Base");
					return "Layer " + std::to_string(row + 1);
				};
				const float chipPad = metrics.Scaled(20.0f);
				const float gap = metrics.Space(1);
				const auto chipWidth = [&](const std::string& text) { return (ImGui::CalcTextSize(text.c_str()).x + chipPad); };
				bool anyHidden = false;
				ImGui::PushStyleVar(ImGuiStyleVar_CellPadding, ImVec2(metrics.Space(2), metrics.Space(1)));
				if (ImGui::BeginTable("##homeLayers", 2, ImGuiTableFlags_SizingFixedFit | ImGuiTableFlags_NoSavedSettings))
				{
					ImGui::TableSetupColumn("##layer", ImGuiTableColumnFlags_WidthFixed, metrics.Scaled(84.0f));
					ImGui::TableSetupColumn("##parts", ImGuiTableColumnFlags_WidthStretch);
					for (const std::size_t row : shown)
					{
						ImGui::PushID(static_cast<int>(row));
						ImGui::TableNextRow();
						ImGui::TableSetColumnIndex(0);
						ImGui::AlignTextToFramePadding();
						ImGui::PushStyleColor(ImGuiCol_Text, ToVec4(theme.Get(Token::TextMuted)));
						ImGui::TextUnformatted(layerName(row).c_str());
						ImGui::PopStyleColor();
						if (ImGui::IsItemHovered())
							ImGui::SetTooltip("%zu parts. A layer uses the layers below it.", layers[row].modules.size());
						ImGui::TableSetColumnIndex(1);
						const std::vector<std::string>& modules = layers[row].modules;
						const float available = ImGui::GetContentRegionAvail().x;
						const int maxLines = expanded ? 1000 : FoldedLines;
						const float moreWidth = chipWidth("+" + std::to_string(modules.size()) + " more");
						int line = 1;
						float used = 0.0f;
						std::size_t hidden = 0;
						for (std::size_t index = 0; index < modules.size(); ++index)
						{
							const std::string& module = modules[index];
							const float width = chipWidth(module);
							const std::size_t after = modules.size() - index - 1;
							const float needed = used + (used > 0.0f ? gap : 0.0f) + width;
							bool wrap = (used > 0.0f && needed > available);
							int atLine = line + (wrap ? 1 : 0);
							// On the last folded line the "+N more" chip needs its room too.
							const bool crowded = (!expanded && atLine == maxLines && after > 0
								&& (wrap ? width : needed) + gap + moreWidth > available);
							if (atLine > maxLines || crowded)
							{
								hidden = modules.size() - index;
								break;
							}
							if (wrap)
							{
								line = atLine;
								used = 0.0f;
							}
							else if (used > 0.0f)
							{
								ImGui::SameLine(0.0f, gap);
							}
							if (ChipButton(theme, (module + "##homeLayer" + std::to_string(row) + "_" + std::to_string(index)).c_str(), width) && actions.openKey)
								actions.openKey("module:" + module);
							used = (used > 0.0f ? used + gap : 0.0f) + width;
							if (ImGui::IsItemHovered())
							{
								const auto tile = std::find_if(data.overview->moduleMap.begin(), data.overview->moduleMap.end(),
									[&](const AtlasModuleTile& candidate) { return (candidate.module == module); });
								if (tile != data.overview->moduleMap.end())
									ImGui::SetTooltip("%s: %d files, %d classes, %d recent changes", module.c_str(), tile->files, tile->classes, tile->changes);
								else
									ImGui::SetTooltip("%s", module.c_str());
							}
						}
						if (hidden > 0)
						{
							anyHidden = true;
							ImGui::SameLine(0.0f, gap);
							const std::string more = "+" + std::to_string(hidden) + " more";
							if (ChipButton(theme, (more + "##homeLayerMore" + std::to_string(row)).c_str(), chipWidth(more)))
								storage->SetBool(expandedId, true);
							if (ImGui::IsItemHovered())
								ImGui::SetTooltip("%zu more parts in this layer. Show all opens every layer.", hidden);
						}
						ImGui::PopID();
					}
					ImGui::EndTable();
				}
				ImGui::PopStyleVar();
				const bool canFold = (expanded || anyHidden || layers.size() > FoldedLayers);
				if (canFold || actions.openAtlas)
				{
					bool sameLine = false;
					if (canFold)
					{
						const std::string toggle = expanded ? std::string("Show less") : "Show all (" + std::to_string(totalParts) + ")";
						if (ChipButton(theme, (toggle + "##homeConnectToggle").c_str(), chipWidth(toggle)))
							storage->SetBool(expandedId, !expanded);
						sameLine = true;
					}
					if (actions.openAtlas)
					{
						if (sameLine)
							ImGui::SameLine(0.0f, metrics.Space(2));
						if (ChipButton(theme, ICON_FA_DIAGRAM_PROJECT "  See in Atlas##homeConnectAtlas"))
							actions.openAtlas();
					}
				}
				TextDisabledWrapped("Top layer first; each layer uses the ones below it. Hover for details, click a part to open it.");
			}
		}
		EndSectionCard();
	}

	void GUI_RedSquirrelHomeScreen::DrawRecentAndHotspots(const RedSquirrelTheme& theme, const HomeData& data, const HomeActions& actions)
	{
		if (BeginSectionCard(theme, "##homeRecentCard", "Recently changed", {}, icons::Commit))
		{
			if (data.overview == nullptr)
			{
				Skeleton(theme, 4);
				GroupSeparator(theme);
				SectionLabel(theme, "Hotspots");
				Skeleton(theme, 4);
			}
			else
			{
				const AtlasHistory& history = data.overview->history;
				if (history.recent.empty())
					EmptyState(theme, ICON_FA_CODE_COMMIT, "No git history here.");
				for (std::size_t index = 0; index < history.recent.size() && index < 4; ++index)
				{
					const AtlasCommit& commit = history.recent[index];
					std::string firstFile;
					for (const std::string& file : commit.files)
						if (file.find('.') != std::string::npos)
						{
							firstFile = file;
							break;
						}
					if (OpenRow(theme, "homeCommit" + std::to_string(index), icons::Commit, commit.subject, commit.when) && !firstFile.empty() && actions.openKey)
						actions.openKey("file:" + firstFile);
				}
				GroupSeparator(theme);
				SectionLabel(theme, "Hotspots");
				int shown = 0;
				for (std::size_t hotIndex = 0; hotIndex < history.hotFiles.size(); ++hotIndex)
				{
					const auto& [path, changes] = history.hotFiles[hotIndex];
					if (path.find('.') == std::string::npos || changes < 2)
						continue;
					const int lines = hotIndex < history.hotLines.size() ? history.hotLines[hotIndex] : 0;
					if (shown >= 4)
						break;
					const std::string fileName = path.find_last_of('/') == std::string::npos ? path : path.substr(path.find_last_of('/') + 1);
					if (OpenRow(theme, "homeHot" + std::to_string(shown), icons::Hotspot, fileName, std::to_string(changes) + (changes == 1 ? " commit" : " commits") + " \xC2\xB7 " + std::to_string(lines) + (lines == 1 ? " line" : " lines")) && actions.openKey)
						actions.openKey("file:" + path);
					++shown;
				}
				if (shown == 0)
					TextDisabledWrapped(history.commits == 0 ? "No git history here, so nothing to weigh." : "No file changed often lately.");
			}
		}
		EndSectionCard();
	}

	void GUI_RedSquirrelHomeScreen::DrawMainParts(const RedSquirrelTheme& theme, const HomeData& data, const HomeActions& actions)
	{
		if (BeginSectionCard(theme, "##homePartsCard", "Main parts", {}, icons::Folder))
		{
			if (data.overview == nullptr)
				Skeleton(theme, 5);
			else if (data.overview->sections.empty() || data.overview->sections.front().rows.empty())
				EmptyState(theme, ICON_FA_CUBES, "No parts yet: they come from the index.");
			else
			{
				const std::vector<AtlasRow>& rows = data.overview->sections.front().rows;
				for (std::size_t index = 0; index < rows.size() && index < 8; ++index)
					if (OpenRow(theme, "homePart" + std::to_string(index), icons::Folder, rows[index].label, rows[index].meta) && actions.openKey)
						actions.openKey("module:" + rows[index].name);
			}
		}
		EndSectionCard();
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

		// The head: the repository, then the stat tiles and the two cards of the start page.
		DrawHeader(theme, data, actions, width);
		DrawStatTiles(theme, data, width);
		BeginCardColumns(theme, "##homeOverview");
		NextCardCell();
		DrawConnections(theme, data, actions);
		NextCardCell();
		DrawRecentAndHotspots(theme, data, actions);
		EndCardColumns();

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

		// The first row: the repositories and how RedSquirrel runs (what Offline means, or what Connected uses).
		const bool offline = RedSquirrelCapabilities::Mode() == ModelMode::Offline;
		BeginCardColumns(theme, "##homeTop");
		NextCardCell();
		DrawRepositories(theme, data, actions, width);
		NextCardCell();
		if (BeginSectionCard(theme, "##homeModeCard", "How RedSquirrel runs", {}, icons::Note))
		{
			// A long text: the Note icon leads it, the words wrap beside it.
			ImGui::PushStyleColor(ImGuiCol_Text, ToVec4(theme.Get(Token::TextMuted)));
			ImGui::TextUnformatted(icons::Note);
			ImGui::PopStyleColor();
			ImGui::SameLine(0.0f, theme.metrics.Space(2));
			TextColoredWrapped(ToVec4(theme.Get(Token::TextSecondary)), "%s", offline ? kOfflineExplained
				: "Connected: the chat and flows use the models in Settings \xE2\x80\xBA Models; the index and git still do the reading here.");
		}
		EndSectionCard();
		EndCardColumns();

		// Three columns, so the page fits one screen: where you left off, what came in with your work and the checks, and the flows.
		ImGui::PushStyleVar(ImGuiStyleVar_CellPadding, ImVec2(theme.metrics.Space(2), theme.metrics.Space(2)));
		if (ImGui::BeginTable("##homeCols", 3, ImGuiTableFlags_SizingStretchSame))
		{
			ImGui::TableNextColumn();
			DrawMainParts(theme, data, actions);
			DrawContinue(theme, data, actions, third);
			ImGui::TableNextColumn();
			DrawChanges(theme, data, actions, third);
			DrawWork(theme, data, actions, third);
			DrawChecks(theme, data, actions, third);
			ImGui::TableNextColumn();
			DrawFlows(theme, data, actions, third);
			ImGui::EndTable();
		}
		ImGui::PopStyleVar();
		ImGui::Dummy(ImVec2(0.0f, theme.metrics.Scaled(24.0f)));
		if (left > 0.0f)
			ImGui::Unindent(left);
		ImGui::End();
	}
}

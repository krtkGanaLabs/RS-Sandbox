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
#include "RedSquirrelTaskHub.h"
#include "RedSquirrelUserData.h"
#include "RedSquirrelUtf8.h"
#include "imgui.h"
#include "nlohmann/json.hpp"
#include "imgui_internal.h"   // BringWindowToDisplayFront: Home stays over the panels

namespace redsquirrel
{
	namespace
	{
		int homeLoadingFrame = -10;   // the last frame in which Home drew a card that still waits for the Atlas overview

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
			homeLoadingFrame = ImGui::GetFrameCount();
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
			const bool clicked = MotionSelectable((text + "##" + id).c_str(), false, ImGuiSelectableFlags_None, ImVec2(width, 0.0f));
			// A shortened row says all of itself on hover.
			if (ImGui::IsItemHovered() && text != std::string(icon) + "  " + label)
				ImGui::SetTooltip("%s%s%s", label.c_str(), detail.empty() ? "" : "\n", detail.c_str());
			if (!detailFit.empty())
				ImGui::GetWindowDrawList()->AddText(ImVec2(ImGui::GetItemRectMax().x - ImGui::CalcTextSize(detailFit.c_str()).x, ImGui::GetItemRectMin().y),
					ToU32(theme.Get(Token::TextMuted)), detailFit.c_str());
			return clicked;
		}
	}

	HomeChanges ReadHomeChanges(const std::filesystem::path& root, const std::string& seenHash)
	{
		HomeChanges changes;
		std::error_code folderError;
		if (!std::filesystem::is_directory(root, folderError))
		{
			changes.error = "This repository's folder is not there any more. Locate it or remove it in the Files side bar.";
			return changes;
		}
		const GitWorkspace git(root);
		if (!git.IsRepository())
		{
			changes.error = "This folder is not a git clone. Open a repository to see its changes.";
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
		if (changesFor != data.repositoryId && !reading)
		{
			changesFor = data.repositoryId;
			changes.reset();
			const nlohmann::json seen = UserDataStore::Instance().At("sessions", { "repositories", data.repositoryId, "baseSeen" });
			const std::string seenHash = seen.is_object() ? seen.value("hash", "") : std::string();
			const std::filesystem::path root = data.root;
			const auto slot = std::make_shared<ChangesSlot>();
			reading = slot;
			SubmitOptions options;
			options.key = "home.changes:" + data.repositoryId;
			const TaskId submitted = TaskHub::Instance().Submit("Home changes", TaskKind::Git, [slot, root, seenHash](TaskContext&)
				{
					HomeChanges read = ReadHomeChanges(root, seenHash);
					std::lock_guard<std::mutex> lock(slot->mutex);
					slot->result = std::move(read);
				}, options);
			std::lock_guard<std::mutex> lock(slot->mutex);
			slot->task = submitted;
		}
		std::optional<HomeChanges> finished;
		if (reading)
		{
			std::lock_guard<std::mutex> lock(reading->mutex);
			finished = std::move(reading->result);
			reading->result.reset();
		}
		if (finished)
		{
			reading.reset();
			changes = std::move(finished);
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
		const float gap = theme.metrics.Space(3);
		const int columns = (std::max)(1, static_cast<int>(std::floor((width + gap) / (theme.metrics.Scaled(260.0f) + gap))));
		const float cardWidth = (width - gap * static_cast<float>(columns - 1)) / static_cast<float>(columns);
		const float pad = theme.metrics.Space(3);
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
			if (hovered)
				ImGui::SetTooltip("%s\n%s\n%s", repository.name.c_str(), repository.branch.empty() ? repository.detail.c_str() : ("branch " + repository.branch).c_str(),
					repository.indexState.c_str());
			ImGui::PopID();
			if (clicked && actions.openRepository)
				actions.openRepository(repository.id);
			const float rounding = theme.metrics.Scaled(8.0f);
			draw->AddRectFilled(min, max, ToU32(Mix(theme.Get(Token::Surface1), theme.Get(Token::Text), hovered ? 0.06f : 0.0f)), rounding);
			// A 2 px border sits on whole pixels (half a pixel in from the card's edge), or its top edge comes out dotted.
			const bool heavy = repository.current && !theme.Crisp();   // crisp: the open repository keeps a thin accent line
			const float inset = heavy ? 0.5f : 0.0f;
			draw->AddRect(ImVec2(min.x + inset, min.y + inset), ImVec2(max.x - inset, max.y - inset), ToU32(theme.Get(repository.current ? Token::Accent : Token::Border)),
				rounding, 0, heavy ? 2.0f : 1.0f);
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
				if (ImGui::IsItemHovered())
					ImGui::SetTooltip("Make this session active and open its pages in Code.");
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
			// The card keeps the height of its usual content (the branch, three commits, the touched modules) while git
			// is read and after, so the cards under it do not move when the answer comes.
			BeginSteadyHeight("##homeChangesSteady");
			const float steady = ImGui::GetTextLineHeightWithSpacing() * 7.0f + ImGui::GetFrameHeightWithSpacing();
			// One sentence in the reserved room sits in its middle: a calm empty state, not a gap under a line of text.
			const auto calm = [&](const char* icon, const char* sentence)
			{
				const float lead = (steady - theme.metrics.Scaled(32.0f)) * 0.5f - ImGui::GetStyle().ItemSpacing.y;
				if (lead > 0.0f)
					ImGui::Dummy(ImVec2(0.0f, lead));
				EmptyState(theme, icon, sentence);
			};
			if (data.repositoryId.empty())
				calm(ICON_FA_CODE_BRANCH, "Open a repository to see what came in.");
			else if (!changes)
			{
				WaitingSpec waiting;
				waiting.key = "homeChangesWait";
				waiting.what = "Reading git";
				waiting.lines = 4;
				if (reading)
				{
					std::lock_guard<std::mutex> lock(reading->mutex);
					waiting.task = reading->task;
				}
				if (WaitingBlock(theme, waiting))
				{
					// A queued read is cancelled first: a new one with the same key would otherwise be dropped as the queued one's twin.
					if (waiting.task != 0)
						TaskHub::Instance().Cancel(waiting.task);
					reading.reset();
					changesFor.clear();   // ReadChanges starts the read again in this frame's next call
				}
			}
			else if (!changes->error.empty())
				calm(ICON_FA_TRIANGLE_EXCLAMATION, changes->error.c_str());
			else if (changes->firstVisit)
				calm(ICON_FA_CODE_BRANCH, ("First visit on " + changes->base + ": from the next one, the commits that land on it show here, with the modules they touch.").c_str());
			else if (changes->commits.empty())
				calm(ICON_FA_CHECK, ("Nothing new on " + changes->base + " since your last visit.").c_str());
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
			EndSteadyHeight(steady);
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
				if (ImGui::IsItemHovered())
					ImGui::SetTooltip("Open the PR place on %s.", std::string(view) == "mine" ? "your pull requests" : "the pull requests waiting for your review");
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

	void GUI_RedSquirrelHomeScreen::DrawAgentWork(const RedSquirrelTheme& theme, const HomeData& data, const HomeActions& actions)
	{
		if (data.agentWaiting <= 0 && !data.agentHasJobs)
			return;   // no job at all: no card
		if (BeginSectionCard(theme, "##homeAgentWork", "Agent work", {}, icons::Note))
		{
			ImGui::AlignTextToFramePadding();
			if (data.agentWaiting > 0)
				ImGui::Text("%d %s waiting", data.agentWaiting, data.agentWaiting == 1 ? "commit" : "commits");
			else
				ImGui::TextUnformatted("All agent commits are reviewed");   // the job and its branch stay one click away
			if (data.agentWaiting > 0 && !data.agentBranch.empty())
			{
				ImGui::SameLine();
				TextDisabledWrapped("on %s", data.agentBranch.c_str());
			}
			ImGui::SameLine();
			if (PrimaryButton(theme, "Review") && actions.openAgentWork)
				actions.openAgentWork();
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
			if (ImGui::IsItemHovered())
				ImGui::SetTooltip("Open Tests on the static checks.");
		}
		EndSectionCard();
	}

	// The Morning report: the newest Nightly check, until Dismiss. Only drawn when there is one.
	void GUI_RedSquirrelHomeScreen::DrawNightly(const RedSquirrelTheme& theme, const HomeData& data, const HomeActions& actions)
	{
		const HomeNightly& card = data.nightly;
		if (!card.show)
			return;
		if (BeginSectionCard(theme, "##homeNightlyCard", "Morning report", {}, ICON_FA_MOON))
		{
			StateChip(theme, card.overall.c_str(), card.overall == "Passed" ? ChipState::Ok : card.overall == "Failed" ? ChipState::Bad : ChipState::Warn);
			if (card.failed > 0)
			{
				ImGui::SameLine();
				StateChip(theme, (std::to_string(card.failed) + " failed").c_str(), ChipState::Bad);
			}
			if (card.flaky > 0)
			{
				ImGui::SameLine();
				StateChip(theme, (std::to_string(card.flaky) + " flaky").c_str(), ChipState::Warn);
			}
			ImGui::SameLine();
			TextDisabledWrapped("%s", card.started.c_str());
			for (const std::string& name : card.failedNames)
				IconLabel(theme, ICON_FA_TRIANGLE_EXCLAMATION, Token::Error, name.c_str());
			for (const std::string& name : card.flakyNames)
				IconLabel(theme, ICON_FA_TRIANGLE_EXCLAMATION, Token::Warning, (name + " (flaky)").c_str());
			if (card.failed == 0 && card.flaky == 0 && card.overall == "Passed")
				TextDisabledWrapped("Every suite passed.");
			if (card.overall == "Stopped by you")
				TextDisabledWrapped("The run was cut short; the report says what ran before that.");
			if (card.caughtUp)
				TextDisabledWrapped("Caught up: the night was missed while the app was closed, so it ran once at start.");
			if (card.running)
				TextDisabledWrapped("A newer run is on.");
			GroupSeparator(theme);
			if (SecondaryButton(theme, "Open report##homeNightlyOpen") && actions.run)
				actions.run("nightly.open_report", {});
			ImGui::SameLine();
			if (SecondaryButton(theme, "Dismiss##homeNightlyDismiss") && actions.run)
				actions.run("nightly.dismiss", {});
		}
		EndSectionCard();
	}

	void GUI_RedSquirrelHomeScreen::DrawFlows(const RedSquirrelTheme& theme, const HomeData& data, const HomeActions& actions, float width)
	{
		(void)width;
		if (BeginSectionCard(theme, "##homeFlowsCard", "Playbooks", {}, icons::Run))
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
				EmptyState(theme, ICON_FA_DIAGRAM_PROJECT, "No playbook run here yet.");
			else if (const int picked = FlowCardGrid(theme, "##homeRecentFlows", data.recentFlows, 250.0f, ""); picked >= 0)
				preview(data.recentFlows[static_cast<std::size_t>(picked)]);
			GroupSeparator(theme);
			SectionLabel(theme, "Beta presets to try");
			if (data.suggestedFlows.empty())
				EmptyState(theme, ICON_FA_CHECK, "Every preset that runs here was tried. The library has the rest.");
			else if (const int picked = FlowCardGrid(theme, "##homeSuggestedFlows", data.suggestedFlows, 250.0f, ""); picked >= 0)
				preview(data.suggestedFlows[static_cast<std::size_t>(picked)]);
			GroupSeparator(theme);
			if (SecondaryButton(theme, ICON_FA_DIAGRAM_PROJECT "  All playbooks##homeAllFlows") && actions.run)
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
		// The branch first (what you are on), then when the index was made; an open repository without an index says so.
		if (current != data.repositories.end() && !current->branch.empty())
			add("branch " + current->branch + (data.branchSha.empty() ? std::string() : " @ " + data.branchSha));
		if (!data.indexedAt.empty())
			add("indexed " + data.indexedAt);
		else if (current != data.repositories.end() && !current->indexing)
			add("not indexed yet");
		if (line.empty())
			line = "Open a repository to index it on this PC.";

		const float badge = theme.metrics.Scaled(40.0f);
		const ImVec2 origin = ImGui::GetCursorScreenPos();
		const Rgba& accent = theme.Get(Token::Accent);
		ImDrawList* draw = ImGui::GetWindowDrawList();
		draw->AddCircleFilled(ImVec2(origin.x + badge * 0.5f, origin.y + badge * 0.5f), badge * 0.5f, ToU32(Mix(theme.Get(Token::Surface0), accent, 0.18f)));
		const ImVec2 iconSize = ImGui::CalcTextSize(ICON_FA_FOLDER_OPEN);
		DrawLoggedText(draw, ImVec2(origin.x + (badge - iconSize.x) * 0.5f, origin.y + (badge - iconSize.y) * 0.5f), ToU32(accent), ICON_FA_FOLDER_OPEN);
		// The buttons sit at the right of the row; the words on the left stop before them (fitted, so nothing runs under a button).
		const float framePad = ImGui::GetStyle().FramePadding.x * 2.0f;
		const float openWidth = ImGui::CalcTextSize(ICON_FA_DIAGRAM_PROJECT "  Open Atlas").x + framePad;
		const float searchWidth = ImGui::CalcTextSize(ICON_FA_MAGNIFYING_GLASS "  Search").x + framePad;
		const float guideWidth = ImGui::CalcTextSize(ICON_FA_ROUTE "  Guide me").x + framePad;
		const float spacing = ImGui::GetStyle().ItemSpacing.x;
		// The two other next steps (your branch, the checks) join the row when it has room for them beside the words.
		const float branchWidth = ImGui::CalcTextSize(ICON_FA_CODE_BRANCH "  My branch").x + framePad;
		const float checksWidth = ImGui::CalcTextSize(ICON_FA_FLASK "  Run checks").x + framePad;
		const float basicLeft = origin.x + (std::max)(badge, width - openWidth - searchWidth - guideWidth - spacing * 2.0f);
		const float moreWidth = branchWidth + checksWidth + spacing * 2.0f;
		const bool showMore = (basicLeft - moreWidth - (origin.x + badge + theme.metrics.Space(3)) >= theme.metrics.Scaled(320.0f));
		const float buttonsLeft = showMore ? basicLeft - moreWidth : basicLeft;
		const float textLeft = origin.x + badge + theme.metrics.Space(3);
		ImGui::SetCursorScreenPos(ImVec2(textLeft, origin.y - theme.metrics.Scaled(2.0f)));
		ImGui::BeginGroup();
		TitleText(theme, name.c_str());
		ImGui::TextColored(ToVec4(theme.Get(Token::TextMuted)), "%s", Fit(line, (std::max)(0.0f, buttonsLeft - textLeft - theme.metrics.Space(3))).c_str());
		ImGui::EndGroup();
		const float bottom = (std::max)(ImGui::GetCursorScreenPos().y, origin.y + badge);

		ImGui::SetCursorScreenPos(ImVec2(buttonsLeft, origin.y + (badge - ImGui::GetFrameHeight()) * 0.5f));
		if (showMore)
		{
			if (SecondaryButton(theme, ICON_FA_CODE_BRANCH "  My branch##homeMyBranch") && actions.run)
				actions.run("pr.view", nlohmann::json{ { "view", "home" } });
			if (ImGui::IsItemHovered())
				ImGui::SetTooltip("Open the PR place on your branch: its commits against the base, the packet, the review and the checks.");
			ImGui::SameLine();
			if (SecondaryButton(theme, ICON_FA_FLASK "  Run checks##homeRunChecks") && actions.run)
			{
				actions.run("place.open", { { "place", "tests" } });
				actions.run("tests.tab", { { "tab", "static" } });
			}
			if (ImGui::IsItemHovered())
				ImGui::SetTooltip("Open Tests on the static checks: run them there to see the findings and what is new against the baseline.");
			ImGui::SameLine();
		}
		if (SecondaryButton(theme, ICON_FA_ROUTE "  Guide me##homeGuide") && actions.run)
			actions.run("guideme.open", nlohmann::json::object());
		if (ImGui::IsItemHovered())
			ImGui::SetTooltip("A short route through the app, step by step. It ticks each step as you do it.");
		ImGui::SameLine();
		if (SecondaryButton(theme, ICON_FA_MAGNIFYING_GLASS "  Search##homeSearch"))
			focusFind = true;
		if (ImGui::IsItemHovered())
			ImGui::SetTooltip("Jump to a class, function or file by name (the box under the cards).");
		ImGui::SameLine();
		if (PrimaryButton(theme, ICON_FA_DIAGRAM_PROJECT "  Open Atlas##homeOpenAtlas") && actions.openAtlas)
			actions.openAtlas();
		if (ImGui::IsItemHovered())
			ImGui::SetTooltip("Open the Atlas: the parts, classes and files of this repository and how they connect.");
		ImGui::SetCursorScreenPos(ImVec2(origin.x, bottom + theme.metrics.Space(3)));
	}

	// Routes left half way: the title, how far, and Resume. Only drawn when there is one.
	void GUI_RedSquirrelHomeScreen::DrawGuide(const RedSquirrelTheme& theme, const HomeData& data, const HomeActions& actions)
	{
		if (data.guide.empty())
			return;
		if (BeginSectionCard(theme, "##homeGuideCard", "Guide me", {}, ICON_FA_ROUTE))
		{
			for (const HomeGuideRoute& route : data.guide)
			{
				ImGui::PushID(route.id.c_str());
				ImGui::AlignTextToFramePadding();
				ImGui::TextUnformatted(route.title.c_str());
				ImGui::SameLine();
				ImGui::TextColored(ToVec4(theme.Get(Token::TextMuted)), "%s", route.progress.c_str());
				ImGui::SameLine();
				if (SecondaryButton(theme, "Resume##homeGuideResume") && actions.run)
					actions.run("guideme.start", nlohmann::json{ { "route", route.id } });
				ImGui::PopID();
			}
		}
		EndSectionCard();
		ImGui::Dummy(ImVec2(0.0f, theme.metrics.Space(2)));
	}

	// Four tiles: Files, Symbols, Tests (from the overview) and Your work (the open branch's own commits).
	void GUI_RedSquirrelHomeScreen::DrawStatTiles(const RedSquirrelTheme& theme, const HomeData& data, float width)
	{
		struct Tile { const char* label; std::string value; std::string note; bool ready; };
		const bool overviewReady = data.overview != nullptr;
		if (!overviewReady)
			homeLoadingFrame = ImGui::GetFrameCount();
		// A count of nothing is left out: "0 classes" under the symbols says less than the empty line.
		int classesInAll = 0;
		if (overviewReady)
			for (const AtlasModuleTile& tile : data.overview->moduleMap)
				classesInAll += tile.classes;
		const std::vector<Tile> tiles = {
			{ "Files", overviewReady ? std::to_string(SumFiles(*data.overview, false)) : std::string(),
				overviewReady && SumFiles(*data.overview, false) == 0 ? "none indexed yet: open Atlas" : overviewReady && SumFiles(*data.overview, false) == 1 ? "file with code" : "with code", overviewReady },
			// Every symbol the index holds; the classes are the small second line.
			{ "Symbols", overviewReady ? std::to_string(data.overview->symbols) : std::string(),
				classesInAll > 0 ? std::to_string(classesInAll) + (classesInAll == 1 ? " class" : " classes")
					: (overviewReady && data.overview->symbols == 0 ? std::string("none indexed yet") : std::string()),
				overviewReady },
			{ "Tests", overviewReady ? std::to_string(SumFiles(*data.overview, true)) : std::string(),
				overviewReady && SumFiles(*data.overview, true) == 0 ? "no test files found" : overviewReady && SumFiles(*data.overview, true) == 1 ? "file in test parts" : "files in test parts", overviewReady },
			{ "Your work", data.ownCommits >= 0 ? std::to_string(data.ownCommits) : std::string(),
				data.ownCommits == 0 ? "none beyond the base yet" : data.ownCommits == 1 ? "commit on this branch" : "commits on this branch", data.ownCommits >= 0 },
		};
		const float gap = theme.metrics.Space(3);
		const float tileWidth = std::floor((width - gap * 3.0f) / 4.0f);
		const float pad = theme.metrics.Space(3);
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
			if (!theme.Crisp())   // the crisp look's tiles are flat, like its cards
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

	// The parts by layer as stacked bands, the top layer first and the base last, with a small arrow between them (a layer uses the ones below it).
	// Each band has its own accent tint, the layer name and part count on the left and the biggest parts as pills; a "+N" pill opens the rest.
	// Folded, the pills stay on one line and a few layers show ("+k layers" stands for the middle ones); "Show all" lists every part wrapped.
	// The details are in the tooltips. A click on a pill opens the part.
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
				constexpr std::size_t FoldedPills = 3;
				const Metrics& metrics = theme.metrics;
				ImGuiStorage* storage = ImGui::GetStateStorage();
				const ImGuiID expandedId = ImGui::GetID("##homeConnectExpanded");
				const bool expanded = storage->GetBool(expandedId, false);
				std::size_t totalParts = 0;
				for (const AtlasLayer& layer : layers)
					totalParts += layer.modules.size();
				// Folded: the top layers and the base; the layers between become one "+k layers" band.
				const bool collapseMiddle = (!expanded && layers.size() > FoldedLayers);
				const std::size_t keepTop = 2;
				const auto layerName = [&](std::size_t row)
				{
					if (!layers[row].label.empty())
						return layers[row].label;
					if (row == 0 && layers.size() > 1)
						return std::string("Programs");
					if (row + 1 == layers.size() && layers.size() > 1)
						return std::string("Base");
					return "Layer " + std::to_string(row + 1);
				};
				// Warm at the top to cool at the base.
				const Token palette[] = { Token::Accent, Token::Warning, Token::Success, Token::Info, Token::SynType };
				const auto layerColor = [&](std::size_t row)
				{
					const std::size_t slot = (layers.size() <= 1) ? 0 : (row * 4 + (layers.size() - 1) / 2) / (layers.size() - 1);
					return theme.Get(palette[(std::min)(slot, static_cast<std::size_t>(4))]);
				};
				const auto fileCount = [&](const std::string& module)
				{
					const auto tile = std::find_if(data.overview->moduleMap.begin(), data.overview->moduleMap.end(),
						[&](const AtlasModuleTile& candidate) { return (candidate.module == module); });
					return (tile == data.overview->moduleMap.end() ? -1 : tile->files);
				};

				ImDrawList* draw = ImGui::GetWindowDrawList();
				ImFont* font = ImGui::GetFont();
				const float smallSize = metrics.Scaled(metrics.fontSmall);
				const float lineHeight = ImGui::GetTextLineHeight();
				const float width = ImGui::GetContentRegionAvail().x;
				const float pad = metrics.Space(2);
				const float gap = metrics.Space(2);          // between bands
				const float pillGap = metrics.Space(1) + metrics.Scaled(2.0f);   // 6 px
				const float pillHeight = lineHeight + metrics.Scaled(6.0f);
				const float pillPad = metrics.Space(2);
				const float edge = metrics.Scaled(4.0f);
				const float connector = metrics.Space(3);
				const float nameWidth = (std::min)(metrics.Scaled(96.0f), (std::max)(metrics.Scaled(56.0f), std::floor(width * 0.2f)));
				const float nameBlock = lineHeight + smallSize + metrics.Scaled(2.0f);
				const float bandMinHeight = nameBlock + pad * 2.0f;
				const Rgba surface = theme.Get(Token::Surface1);
				const Rgba muted = theme.Get(Token::TextMuted);
				const Rgba textColor = theme.Get(Token::Text);

				struct Pill { std::string module; int files; float width; };
				const auto arrowDown = [&](float centreX, float top)
				{
					const ImU32 color = ToU32(muted);
					const float half = metrics.Scaled(4.0f);
					const float bottom = top + connector - metrics.Scaled(2.0f);
					draw->AddLine(ImVec2(centreX, top + metrics.Scaled(1.0f)), ImVec2(centreX, bottom), color, 1.5f);
					draw->AddLine(ImVec2(centreX - half, bottom - half), ImVec2(centreX, bottom), color, 1.5f);
					draw->AddLine(ImVec2(centreX + half, bottom - half), ImVec2(centreX, bottom), color, 1.5f);
				};
				const auto bandBackground = [&](ImVec2 min, ImVec2 max, const Rgba& accent)
				{
					const float radius = metrics.radiusButton * metrics.scale;
					draw->AddRectFilled(min, max, ToU32(Mix(surface, accent, 0.10f)), radius);
					draw->AddRectFilled(min, ImVec2(min.x + edge, max.y), ToU32(accent), radius, ImDrawFlags_RoundCornersLeft);
				};
				const auto toggleExpanded = [&]() { storage->SetBool(expandedId, !expanded); };

				std::size_t row = 0;
				bool drewBand = false;
				bool anyHidden = false;
				while (row < layers.size())
				{
					const bool middle = (collapseMiddle && row == keepTop);
					if (drewBand)
					{
						const ImVec2 at = ImGui::GetCursorScreenPos();
						arrowDown(at.x + width * 0.5f, at.y);
						ImGui::Dummy(ImVec2(width, connector));
					}
					drewBand = true;
					ImGui::PushID(static_cast<int>(row));
					const ImVec2 min = ImGui::GetCursorScreenPos();
					if (middle)
					{
						const std::size_t skipped = layers.size() - keepTop - 1;
						const ImVec2 max(min.x + width, min.y + lineHeight + pad * 2.0f);
						draw->AddRectFilled(min, max, ToU32(Mix(surface, muted, 0.08f)), metrics.radiusButton * metrics.scale);
						const std::string text = "+" + std::to_string(skipped) + (skipped == 1 ? " layer" : " layers");
						const ImVec2 size = ImGui::CalcTextSize(text.c_str());
						DrawLoggedText(draw, ImVec2(min.x + (width - size.x) * 0.5f, min.y + pad), ToU32(muted), text.c_str());
						if (ImGui::InvisibleButton("##homeLayerSkipped", ImVec2(width, max.y - min.y)))
							toggleExpanded();
						if (ImGui::IsItemHovered())
							ImGui::SetTooltip("%zu %s between. Show all opens every layer.", skipped, skipped == 1 ? "layer" : "layers");
						ImGui::PopID();
						row = layers.size() - 1;
						continue;
					}

					const Rgba accent = layerColor(row);
					const std::vector<std::string>& modules = layers[row].modules;
					std::vector<Pill> pills;
					for (const std::string& module : modules)
					{
						const int files = fileCount(module);
						const std::string count = (files >= 0 ? std::to_string(files) : std::string());
						const float nameRoom = metrics.Scaled(200.0f);
						pills.push_back({ module, files, pillPad * 2.0f + lineHeight + metrics.Space(1)
							+ (std::min)(ImGui::CalcTextSize(module.c_str()).x, nameRoom)
							+ (count.empty() ? 0.0f : metrics.Space(1) + ImGui::CalcTextSize(count.c_str()).x) });
					}
					std::stable_sort(pills.begin(), pills.end(), [](const Pill& left, const Pill& right) { return (left.files > right.files); });
					const float pillsLeft = min.x + edge + pad + nameWidth + pad;
					const float pillsRight = min.x + width - pad;
					const float pillsRoom = (std::max)(0.0f, pillsRight - pillsLeft);
					const auto moreWidth = [&](std::size_t hidden) { return (pillPad * 2.0f + ImGui::CalcTextSize(("+" + std::to_string(hidden)).c_str()).x); };

					// Which pills go where: folded, one line (up to three, fewer when they do not fit, then "+N"); open, every pill wrapped.
					std::size_t shownCount = pills.size();
					std::vector<std::size_t> lineStarts{ 0 };
					if (!expanded)
					{
						shownCount = (std::min)(FoldedPills, pills.size());
						while (shownCount > 0)
						{
							float needed = 0.0f;
							for (std::size_t index = 0; index < shownCount; ++index)
								needed += pills[index].width + (index > 0 ? pillGap : 0.0f);
							if (shownCount < pills.size())
								needed += pillGap + moreWidth(pills.size() - shownCount);
							if (needed <= pillsRoom)
								break;
							--shownCount;
						}
					}
					else
					{
						float used = 0.0f;
						for (std::size_t index = 0; index < pills.size(); ++index)
						{
							if (used > 0.0f && used + pillGap + pills[index].width > pillsRoom)
							{
								lineStarts.push_back(index);
								used = 0.0f;
							}
							used += (used > 0.0f ? pillGap : 0.0f) + pills[index].width;
						}
					}
					const std::size_t lines = lineStarts.size();
					const float pillsHeight = static_cast<float>(lines) * pillHeight + static_cast<float>(lines - 1) * pillGap;
					const float height = (std::max)(bandMinHeight, pillsHeight + pad * 2.0f);
					const ImVec2 max(min.x + width, min.y + height);
					bandBackground(min, max, accent);

					// The layer name and the part count in the left column, centred when the band is only one line tall.
					const float nameTop = min.y + (height - nameBlock) * 0.5f;
					DrawFittedText(draw, ImVec2(min.x + edge + pad, nameTop), ImVec2(min.x + edge + pad + nameWidth, nameTop + lineHeight), layerName(row), ToU32(accent), FittedStyle{ .bold = true });
					const std::string countText = std::to_string(modules.size()) + (modules.size() == 1 ? " part" : " parts");
					DrawFittedText(draw, ImVec2(min.x + edge + pad, nameTop + lineHeight + metrics.Scaled(2.0f)), ImVec2(min.x + edge + pad + nameWidth, nameTop + nameBlock), countText, ToU32(muted),
						FittedStyle{ .size = smallSize });
					ImGui::SetCursorScreenPos(min);
					ImGui::InvisibleButton("##homeLayerBand", ImVec2(nameWidth + edge + pad, height));
					if (ImGui::IsItemHovered())
					{
						const char* uses = (layers.size() < 2) ? "" : (row == 0) ? " It uses the layers below." : (row + 1 == layers.size()) ? " The layers above use it." : " It uses the layers below and the layers above use it.";
						ImGui::SetTooltip("%zu %s.%s", modules.size(), modules.size() == 1 ? "part" : "parts", uses);
					}

					const float firstTop = min.y + (height - pillsHeight) * 0.5f;
					const auto drawPill = [&](ImVec2 at, float pillWidth, const char* id, const std::string& icon, const std::string& label, const std::string& count, bool dim) -> bool
					{
						ImGui::SetCursorScreenPos(at);
						const bool clicked = ImGui::InvisibleButton(id, ImVec2(pillWidth, pillHeight));
						const bool hovered = ImGui::IsItemHovered();
						const ImVec2 to(at.x + pillWidth, at.y + pillHeight);
						draw->AddRectFilled(at, to, ToU32(Mix(surface, accent, hovered ? 0.36f : 0.22f)), pillHeight * 0.5f);
						const float textY = at.y + (pillHeight - lineHeight) * 0.5f;
						float left = at.x + pillPad;
						if (!icon.empty())
						{
							DrawLoggedText(draw, ImVec2(left, textY), ToU32(accent), icon.c_str());
							left += lineHeight + metrics.Space(1);
						}
						const float countWidth = count.empty() ? 0.0f : ImGui::CalcTextSize(count.c_str()).x + metrics.Space(1);
						const std::string shown = FitToWidth(label, (std::max)(0.0f, at.x + pillWidth - pillPad - left - countWidth));
						DrawLoggedText(draw, ImVec2(left, textY), ToU32(dim ? muted : textColor), shown.c_str());
						if (!count.empty())
							DrawLoggedText(draw, ImVec2(at.x + pillWidth - pillPad - countWidth + metrics.Space(1), textY), ToU32(muted), count.c_str());
						return clicked;
					};

					for (std::size_t line = 0; line < lines; ++line)
					{
						const std::size_t begin = lineStarts[line];
						const std::size_t end = (line + 1 < lines) ? lineStarts[line + 1] : shownCount;
						float left = pillsLeft;
						const float top = firstTop + static_cast<float>(line) * (pillHeight + pillGap);
						for (std::size_t index = begin; index < end; ++index)
						{
							const Pill& pill = pills[index];
							const std::string id = "##homeLayer" + std::to_string(row) + "_" + std::to_string(index);
							const std::string count = (pill.files >= 0 ? std::to_string(pill.files) : std::string());
							if (drawPill(ImVec2(left, top), pill.width, id.c_str(), ICON_FA_FOLDER, pill.module, count, false) && actions.openKey)
								actions.openKey("module:" + pill.module);
							if (ImGui::IsItemHovered())
							{
								const auto tile = std::find_if(data.overview->moduleMap.begin(), data.overview->moduleMap.end(),
									[&](const AtlasModuleTile& candidate) { return (candidate.module == pill.module); });
								if (tile != data.overview->moduleMap.end())
									ImGui::SetTooltip("%s\n%d %s, %d %s, %d recent %s\n%s", pill.module.c_str(), tile->files, tile->files == 1 ? "file" : "files",
										tile->classes, tile->classes == 1 ? "class" : "classes", tile->changes, tile->changes == 1 ? "change" : "changes",
										(layers.size() < 2) ? "" : (row == 0) ? "Uses the layers below." : (row + 1 == layers.size()) ? "Used by the layers above." : "Uses the layers below; used by the layers above.");
								else
									ImGui::SetTooltip("%s", pill.module.c_str());
							}
							left += pill.width + pillGap;
						}
					}
					if (!expanded && shownCount < pills.size())
					{
						const std::size_t hidden = pills.size() - shownCount;
						anyHidden = true;
						float left = pillsLeft;
						for (std::size_t index = 0; index < shownCount; ++index)
							left += pills[index].width + pillGap;
						const std::string more = "+" + std::to_string(hidden);
						if (drawPill(ImVec2(left, firstTop), moreWidth(hidden), "##homeLayerMore", std::string(), more, std::string(), true))
							storage->SetBool(expandedId, true);
						if (ImGui::IsItemHovered())
							ImGui::SetTooltip("%zu more parts in this layer. Show all opens every layer.", hidden);
					}
					ImGui::SetCursorScreenPos(ImVec2(min.x, max.y));
					ImGui::Dummy(ImVec2(width, 0.0f));
					ImGui::PopID();
					++row;
				}

				ImGui::Dummy(ImVec2(width, metrics.Space(1)));
				const float chipPad = metrics.Scaled(20.0f);
				const bool canFold = (expanded || anyHidden || layers.size() > FoldedLayers);
				bool sameLine = false;
				if (canFold)
				{
					const std::string toggle = expanded ? std::string("Show less") : "Show all (" + std::to_string(totalParts) + ")";
					if (ChipButton(theme, (toggle + "##homeConnectToggle").c_str(), ImGui::CalcTextSize(toggle.c_str()).x + chipPad))
						toggleExpanded();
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
					if (OpenRow(theme, "homeHot" + std::to_string(shown), icons::Hotspot, fileName, std::to_string(changes) + (changes == 1 ? " commit" : " commits")
						+ (lines > 0 ? " \xC2\xB7 " + std::to_string(lines) + (lines == 1 ? " line" : " lines") : std::string())) && actions.openKey)
						actions.openKey("file:" + path);
					++shown;
				}
				if (shown == 0)
					EmptyState(theme, ICON_FA_CODE_BRANCH, history.commits == 0 ? "No git history here, so nothing to weigh. Open a repository with commits." : "No file changed often lately.");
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
		const float gap = theme.metrics.Space(4);
		const float third = (width - gap * 2.0f) / 3.0f;

		// The head: the repository, then the stat tiles and the two cards of the start page.
		DrawHeader(theme, data, actions, width);
		DrawNightly(theme, data, actions);
		DrawAgentWork(theme, data, actions);
		DrawGuide(theme, data, actions);
		DrawStatTiles(theme, data, width);
		BeginCardColumns(theme, "##homeOverview");
		NextCardCell();
		DrawConnections(theme, data, actions);
		NextCardCell();
		DrawRecentAndHotspots(theme, data, actions);
		EndCardColumns();

		// The jump bar: a class, function or file name opens in the Atlas.
		ImGui::Dummy(ImVec2(0.0f, theme.metrics.Space(1)));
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
		ImGui::Dummy(ImVec2(0.0f, theme.metrics.Space(1)));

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
				: "Connected: the chat and playbooks use the models in Settings \xE2\x80\xBA Models; the index and git still do the reading here.");
		}
		EndSectionCard();
		EndCardColumns();

		// Three columns, so the page fits one screen: where you left off, what came in with your work and the checks, and the flows.
		ImGui::PushStyleVar(ImGuiStyleVar_CellPadding, ImVec2(theme.metrics.Space(2), theme.metrics.Space(2)));
		if (ImGui::BeginTable("##homeCols", 3, ImGuiTableFlags_SizingStretchSame))
		{
			ImGui::TableNextColumn();
			DrawContinue(theme, data, actions, third);   // where you left off comes first, then the map of the parts
			DrawMainParts(theme, data, actions);
			ImGui::TableNextColumn();
			DrawChanges(theme, data, actions, third);
			DrawWork(theme, data, actions, third);
			DrawChecks(theme, data, actions, third);
			ImGui::TableNextColumn();
			DrawFlows(theme, data, actions, third);
			ImGui::EndTable();
		}
		ImGui::PopStyleVar();
		ImGui::Dummy(ImVec2(0.0f, theme.metrics.Space(5)));
		if (left > 0.0f)
			ImGui::Unindent(left);
		ImGui::End();
	}

	bool HomeCardsLoading()
	{
		return (homeLoadingFrame >= ImGui::GetFrameCount() - 1);
	}
}

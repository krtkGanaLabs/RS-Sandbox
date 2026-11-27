#include "GUI_RedSquirrelReviewPanel.h"
#include "GUI_RedSquirrelAgentCard.h"
#include "GUI_RedSquirrelAgentCopy.h"

#include <algorithm>
#include <cstdio>
#include <chrono>
#include <cstdlib>
#include <ctime>
#include <mutex>
#include <set>
#include <sstream>
#include <thread>

#include "GUI_RedSquirrelBlocks.h"
#include "GUI_RedSquirrelMarkdown.h"
#include "RedSquirrelMarkdown.h"
#include "GUI_RedSquirrelThemeRuntime.h"
#include "GUI_RedSquirrelWidgets.h"
#include "GUI_RedSquirrelIcons.h"
#include "IconsFontAwesome7.h"
#include "RedSquirrelBenchNodes.h"   // kTestBenchNotInBuild
#include "RedSquirrelCapabilities.h"
#include "RedSquirrelFocus.h"
#include "RedSquirrelFocusHub.h"
#include "RedSquirrelProcess.h"
#include "RedSquirrelPaths.h"
#include "RedSquirrelPrContext.h"
#include "RedSquirrelReportFiles.h"
#include "RedSquirrelUserData.h"
#include "RedSquirrelSlowScope.h"
#include "RedSquirrelTaskHub.h"
#include "imgui.h"

namespace redsquirrel
{
	// The array under a key, by reference: value("x", Json::array()) deep-copies the whole array every call, per frame.
	static const Json& ArrayOf(const Json& object, const char* key)
	{
		static const Json none = Json::array();
		return (object.contains(key) && object.at(key).is_array() ? object.at(key) : none);
	}

	// A small icon in a tone drawn as its own text, then the cursor stays on the line for the label that follows.
	static void LeadIcon(const RedSquirrelTheme& theme, const char* icon, Token tone)
	{
		ImGui::PushStyleColor(ImGuiCol_Text, ToVec4(theme.Get(tone)));
		ImGui::TextUnformatted(icon);
		ImGui::PopStyleColor();
		ImGui::SameLine(0.0f, theme.metrics.Space(2));
	}

	// A muted one-line note (empty list, reading...) with its icon.
	static void MutedNote(const RedSquirrelTheme& theme, const char* icon, const char* text)
	{
		ImGui::PushStyleColor(ImGuiCol_Text, ToVec4(theme.Get(Token::TextMuted)));
		IconLabel(theme, icon, Token::TextMuted, text);
		ImGui::PopStyleColor();
	}

	namespace
	{
		std::string LocalTime(const char* format)
		{
			const std::time_t now = std::time(nullptr);
			std::tm local{};
#ifdef _WIN32
			localtime_s(&local, &now);
#else
			localtime_r(&now, &local);
#endif
			char text[32];
			std::strftime(text, sizeof(text), format, &local);
			return text;
		}
	}

	std::vector<std::string> GUI_RedSquirrelReviewPanel::ChangedFiles(const std::string& branch) const
	{
		std::vector<std::string> files;
		if (const auto found = reviews.find(branch); found != reviews.end())
			for (const Json& file : ArrayOf(found->second.report, "files"))
				files.push_back(file.value("path", std::string()));
		return files;
	}

	void GUI_RedSquirrelReviewPanel::DrawHome(const RedSquirrelTheme& theme, const GitSnapshot& snapshot)
	{
		const SlowScope slow("pr home");
		if (!ImGui::BeginChild("##prHome", ImVec2(0.0f, 0.0f), ImGuiChildFlags_AlwaysUseWindowPadding))
		{
			ImGui::EndChild();
			return;
		}
		// The numbers first, each a way in; then two lists side by side: what waits for your review, and your own work.
		const std::vector<SessionSeed> seeds = adoViews.SessionSeeds();
		std::vector<const SessionSeed*> toReview;
		std::vector<const SessionSeed*> mine;
		std::set<std::string> withPr;
		for (const SessionSeed& seed : seeds)
		{
			if (seed.reviewer)
				toReview.push_back(&seed);
			if (seed.mine)
				mine.push_back(&seed);
			withPr.insert(seed.branch);
		}
		// Local branches with work on them and no pull request yet: the current one first.
		std::vector<const GitBranch*> ready;
		for (const GitBranch& local : snapshot.local)
			if (local.name != snapshot.base && withPr.count(local.name) == 0)
				ready.push_back(&local);
		std::stable_sort(ready.begin(), ready.end(), [](const GitBranch* left, const GitBranch* right) { return left->current && !right->current; });

		const float width = ImGui::GetContentRegionAvail().x;
		PageHeader(theme, ICON_FA_CODE_PULL_REQUEST, "Pull requests", "What waits for your review, your own work, and the branches that could become a pull request.");
		{
			// Where the pull requests come from: the recorded demo, the last sync (amber when its last pass failed), or nothing yet.
			std::string syncError;
			const GUI_RedSquirrelAdoViews::Source from = adoViews.PullRequestSource(nullptr, &syncError);
			const std::string source = from == GUI_RedSquirrelAdoViews::Source::Demo ? "Recorded data"
				: from == GUI_RedSquirrelAdoViews::Source::Sync ? (syncError.empty() ? "Azure DevOps" : "Azure DevOps \xC2\xB7 last sync failed")
				: "Azure DevOps \xC2\xB7 offline";
			const ChipState state = from == GUI_RedSquirrelAdoViews::Source::Demo ? ChipState::Info
				: from == GUI_RedSquirrelAdoViews::Source::Sync ? (syncError.empty() ? ChipState::Ok : ChipState::Warn) : ChipState::Neutral;
			StateChip(theme, source.c_str(), state);
			if (ImGui::IsItemHovered())
				ImGui::SetTooltip("%s", from == GUI_RedSquirrelAdoViews::Source::Demo ? "Recorded sample data, not your server."
					: from == GUI_RedSquirrelAdoViews::Source::Sync ? (syncError.empty() ? "Read from Azure DevOps with your Windows sign-in; read only."
						: ("The last read stopped: " + syncError).c_str())
					: "No copy of Azure DevOps yet: it is not read while offline or until the first sync.");
		}
		ImGui::Dummy(ImVec2(0.0f, theme.metrics.Space(2)));

		struct Tile { int value; const char* label; const char* icon; std::string note; Token tone; int view; };
		std::string mineNote;
		if (!mine.empty())
			mineNote = "!" + std::to_string(mine.front()->pullRequest) + " \xC2\xB7 " + mine.front()->title;
		std::string readyNote;
		if (!ready.empty())
			readyNote = ready.front()->name + (ready.front()->ahead > 0 ? " \xC2\xB7 " + std::to_string(ready.front()->ahead) + (ready.front()->ahead == 1 ? " commit ahead" : " commits ahead") : std::string());
		const Tile tiles[] = {
			{ static_cast<int>(toReview.size()), "Waiting for your review", icons::ToReview, toReview.empty() ? std::string("nothing waits") : std::string(), toReview.empty() ? Token::TextMuted : Token::Accent, 2 },
			{ static_cast<int>(mine.size()), "Yours, open", icons::PullRequest, mineNote, Token::Text, 1 },
			{ static_cast<int>(ready.size()), "Branches ready to become a PR", icons::Branch, readyNote, Token::Text, 0 },
			{ static_cast<int>(reviews.size()), "Reviews built", icons::Checks, reviews.empty() ? std::string("none this session") : std::string(), Token::Info, 2 },
		};
		const float gap = theme.metrics.Space(3);
		const float tileWidth = (std::max)(1.0f, (width - gap * 3.0f) / 4.0f);
		const float big = RoleSize(theme, TextRole::Display);
		const float pad = theme.metrics.Space(4);
		const float tileHeight = pad * 2.0f + ImGui::GetTextLineHeight() * 2.0f + big + theme.metrics.Scaled(10.0f);
		const float rounding = theme.metrics.Scaled(theme.metrics.radiusMedium);
		for (int index = 0; index < 4; ++index)
		{
			const Tile& tile = tiles[index];
			if (index > 0)
				ImGui::SameLine(0.0f, gap);
			const ImVec2 at = ImGui::GetCursorScreenPos();
			ImGui::PushID(index);
			if (ImGui::InvisibleButton((std::string(tile.label) + "##tile").c_str(), ImVec2(tileWidth, tileHeight)) && tile.view != 0)
				prView = tile.view;
			ImGui::PopID();
			const bool hovered = ImGui::IsItemHovered() && tile.view != 0;
			if (hovered)
				ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
			ImDrawList* list = ImGui::GetWindowDrawList();
			list->AddRectFilled(at, ImVec2(at.x + tileWidth, at.y + tileHeight), ToU32(theme.Get(hovered ? Token::Surface2 : Token::Surface1)), rounding);
			list->AddRect(at, ImVec2(at.x + tileWidth, at.y + tileHeight), ToU32(theme.Get(Token::Border)), rounding);
			const float right = at.x + tileWidth - pad;
			const float iconWidth = ImGui::CalcTextSize(tile.icon).x + theme.metrics.Space(2);
			DrawLoggedText(list, ImVec2(at.x + pad, at.y + pad), ToU32(theme.Get(Token::Accent)), tile.icon);
			DrawFittedText(list, ImVec2(at.x + pad + iconWidth, at.y + pad), ImVec2(right, at.y + pad + ImGui::GetTextLineHeight()), tile.label, ToU32(theme.Get(Token::TextSecondary)));
			const std::string number = std::to_string(tile.value);
			const ImVec2 numberAt(at.x + pad, at.y + pad + ImGui::GetTextLineHeight() + theme.metrics.Scaled(6.0f));
			FittedStyle numberStyle;
			numberStyle.size = big;
			numberStyle.bold = true;
			DrawFittedText(list, numberAt, ImVec2(right, numberAt.y + big + 2.0f), number,
				ToU32(theme.Get(tile.value == 0 && tile.tone != Token::Text ? Token::TextMuted : tile.tone)), numberStyle);
			if (!tile.note.empty())
				DrawFittedText(list, ImVec2(at.x + pad, numberAt.y + big + theme.metrics.Space(1)), ImVec2(right, at.y + tileHeight - 2.0f), tile.note,
					ToU32(theme.Get(Token::TextMuted)));
		}
		ImGui::Dummy(ImVec2(0.0f, theme.metrics.Space(2)));

		// One card, three sections. A row: the branch (or "!<id> <title>"), a state chip, the commits count; a click opens its PR page.
		std::vector<std::pair<std::string, int>> ownRows;
		const bool ownReady = PollOwnCommits(snapshot, ownRows);
		const auto commitsOf = [&ownRows](const std::string& branch) {
			for (const auto& row : ownRows)
				if (row.first == branch)
					return row.second;
			return 0;
		};
		const auto prRow = [&](const std::string& label, const std::string& branch, int pullRequest, const char* chip, ChipState chipState, int commits)
		{
			ImGui::PushID((branch + "#" + std::to_string(pullRequest)).c_str());
			LeadIcon(theme, pullRequest > 0 ? icons::PullRequest : icons::Branch, Token::TextMuted);
			if (MotionSelectable(label.c_str(), false, ImGuiSelectableFlags_None, ImVec2(0.0f, 0.0f)))
			{
				OpenMine(branch, pullRequest);
				prView = 1;
			}
			ImGui::SameLine();
			const std::string chipText = chip;
			const char* chipIcon = chipText == "checked out" ? icons::Ok : chipText == "PR active" ? icons::PullRequest
				: chipText == "to review" ? icons::ToReview : icons::Local;
			StateChip(theme, chip, chipState, chipIcon);
			if (commits > 0)
			{
				ImGui::SameLine();
				ImGui::TextColored(ToVec4(theme.Get(Token::TextMuted)), commits == 1 ? "%d commit" : "%d commits", commits);
			}
			ImGui::PopID();
		};
		const auto needsConnection = [&]()
		{
			MutedNote(theme, icons::Connection, "Needs the Azure DevOps connection");
			if (GUI_RedSquirrelAdoViews::DemoAvailable() && SecondaryButton(theme, ICON_FA_CIRCLE_INFO "  Try with recorded data"))
			{
				ShowAdoDemo(false);
				prView = 2;
			}
			if (openGit)
			{
				if (GUI_RedSquirrelAdoViews::DemoAvailable())
					ImGui::SameLine();
				if (SecondaryButton(theme, ICON_FA_CODE_BRANCH "  Connections##prHomeConnections"))
					openGit(0);
			}
		};

		if (BeginSectionCard(theme, "##homePullRequests", "Pull requests",
			{ HeaderChip{ std::to_string(mine.size() + toReview.size()) + " open", mine.empty() && toReview.empty() ? ChipState::Neutral : ChipState::Info } }, icons::PullRequest))
		{
			LeadIcon(theme, icons::Me, Token::TextMuted);
			SectionLabel(theme, "Mine");
			std::set<std::string> listed;
			for (const SessionSeed* seed : mine)
				listed.insert(seed->branch);
			bool anyMine = false;
			// The checked-out branch first, whether or not it has a pull request.
			const auto mineSeed = [&](const std::string& branch) -> const SessionSeed* {
				for (const SessionSeed* seed : mine)
					if (seed->branch == branch)
						return seed;
				return nullptr;
			};
			const auto drawMine = [&](const std::string& branch, bool checkedOut)
			{
				const SessionSeed* seed = mineSeed(branch);
				const int commits = commitsOf(branch);
				if (seed != nullptr)
					prRow("!" + std::to_string(seed->pullRequest) + " " + seed->title, seed->branch, seed->pullRequest, checkedOut ? "checked out" : "PR active",
						checkedOut ? ChipState::Ok : ChipState::Info, commits);
				else
					prRow(branch, branch, 0, checkedOut ? "checked out" : "local", checkedOut ? ChipState::Ok : ChipState::Neutral, commits);
				if (checkedOut && seed == nullptr && openGit)
				{
					// When master moved underneath (a squashed pull request): replay the branch onto it, in the Git place.
					ImGui::PushID("homeUpdate");
					if (SecondaryButton(theme, "Update branch##homeUpdate"))
						openGit(1);
					ImGui::PopID();
				}
				anyMine = true;
			};
			const bool onBranch = !snapshot.branch.empty() && snapshot.branch != snapshot.base;
			if (onBranch && (commitsOf(snapshot.branch) > 0 || mineSeed(snapshot.branch) != nullptr))
			{
				drawMine(snapshot.branch, true);
				listed.insert(snapshot.branch);
			}
			for (const SessionSeed* seed : mine)
				if (seed->branch != snapshot.branch)
					drawMine(seed->branch, false);
			for (const auto& row : ownRows)
				if (row.first != snapshot.base && listed.count(row.first) == 0)
				{
					drawMine(row.first, false);
					listed.insert(row.first);
				}
			// The local branches arrive after the pull request cards: grey bars hold their place so the groups below do not jump down.
			if (!ownReady)
			{
				std::vector<std::string> readyParts;
				if (!seeds.empty())
					readyParts.push_back("Pull requests from Azure DevOps");
				if (anyMine)
					readyParts.push_back("The branch you are on");
				DrawOwnCommitsWait(theme, anyMine ? 1 : 2, readyParts);
			}
			else if (!anyMine)
				MutedNote(theme, icons::Branch, "No branch of your own with commits yet: make one and commit.");

			GroupSeparator(theme);
			LeadIcon(theme, icons::Me, Token::TextMuted);
			SectionLabel(theme, "Assigned to me");
			if (seeds.empty())
				needsConnection();
			else if (toReview.empty())
				MutedNote(theme, icons::ToReview, "Nothing waits for your review.");
			for (const SessionSeed* seed : toReview)
				prRow("!" + std::to_string(seed->pullRequest) + " " + seed->title, seed->branch, seed->pullRequest, "to review", ChipState::Info, commitsOf(seed->branch));

			GroupSeparator(theme);
			LeadIcon(theme, icons::Team, Token::TextMuted);
			SectionLabel(theme, "Others");
			int others = 0;
			if (seeds.empty())
				MutedNote(theme, icons::Connection, "Needs the Azure DevOps connection");
			for (const SessionSeed& seed : seeds)
				if (!seed.mine && !seed.reviewer)
				{
					prRow("!" + std::to_string(seed.pullRequest) + " " + seed.title, seed.branch, seed.pullRequest, "PR active", ChipState::Neutral, commitsOf(seed.branch));
					++others;
				}
			if (!seeds.empty() && others == 0)
				MutedNote(theme, icons::PullRequest, "No other open pull requests.");
		}
		EndSectionCard();
		ImGui::EndChild();
	}

	// The local branches with commits of their own against the base, counted on a worker (the UI thread never runs git).
	struct GUI_RedSquirrelReviewPanel::OwnCommits
	{
		std::mutex mutex;
		std::vector<std::pair<std::string, int>> rows;   // newest first
		bool ready = false;
		bool running = false;
		TaskId task = 0;   // the read on the hub: its age, its place in the queue, and what Retry cancels
		std::string signature;
		std::chrono::steady_clock::time_point started{};
		std::chrono::steady_clock::duration lastTook{};   // how long the last read took: a slow repository is read less often
	};

	// The focus on show: the branch's own commits, or why there are none.
	void GUI_RedSquirrelReviewPanel::DrawFocusBlock(const RedSquirrelTheme& theme, const char* list, const std::string& branch)
	{
		(void)list;
		const FocusData focus = RedSquirrelFocusHub::Instance().Snapshot();
		if (focus.kind == FocusKind::Repo || focus.branch != branch)
		{
			TextDisabledWrapped(ICON_FA_SPINNER "  Reading %s...", branch.c_str());
			return;
		}
		if (focus.commits.empty())
		{
			LeadIcon(theme, icons::Note, Token::TextMuted);
			TextDisabledWrapped("No commits of its own on this branch yet (compared with %s @ %s).", focus.base.c_str(), focus.baseSha.c_str());
			return;
		}
		const int total = static_cast<int>(focus.commits.size());
		const int shownCount = (std::min)(total, 2);   // the page below keeps its room: the newest two, the rest on the Review page
		TextDisabledWrapped(total == 1 ? "%d commit of its own (compared with %s @ %s)%s" : "%d commits of its own (compared with %s @ %s)%s", total, focus.base.c_str(), focus.baseSha.c_str(), total > shownCount ? ", newest first" : "");
		for (int index = 0; index < shownCount; ++index)
		{
			LeadIcon(theme, icons::Commit, Token::TextMuted);
			ImGui::TextColored(ToVec4(theme.Get(Token::Text)), "%s  %s", focus.commits[static_cast<std::size_t>(index)].sha.c_str(), focus.commits[static_cast<std::size_t>(index)].subject.c_str());
		}
	}

	bool GUI_RedSquirrelReviewPanel::PollOwnCommits(const GitSnapshot& snapshot, std::vector<std::pair<std::string, int>>& rows)
	{
		if (!ownCommits)
			ownCommits = std::make_shared<OwnCommits>();
		std::string signature = snapshot.branch;
		for (const GitBranch& candidate : snapshot.local)
			signature += "|" + candidate.name;
		bool launch = false;
		bool firstRead = false;
		std::set<std::string> names;
		{
			std::lock_guard<std::mutex> lock(ownCommits->mutex);
			const auto refreshAfter = (std::max)(std::chrono::steady_clock::duration(std::chrono::seconds(60)), ownCommits->lastTook * 4);
			const bool stale = ownCommits->ready && std::chrono::steady_clock::now() - ownCommits->started > refreshAfter;
			if (!ownCommits->running && !repoRootFolder.empty() && (ownCommits->signature != signature || stale))
			{
				ownCommits->running = true;
				ownCommits->signature = signature;
				ownCommits->started = std::chrono::steady_clock::now();
				launch = true;
				firstRead = !ownCommits->ready;
				for (const GitBranch& candidate : snapshot.local)
					names.insert(candidate.name);
			}
		}
		if (launch)
		{
			SubmitOptions options;
			options.key = "pr.owncommits:" + repoRootFolder.generic_string();
			options.lane = firstRead ? TaskLane::Interactive : TaskLane::Normal;   // the page waits for the first read; a refresh does not
			const TaskId submitted = TaskHub::Instance().Submit("Own commits per branch", TaskKind::Git, [state = ownCommits, root = repoRootFolder, names](TaskContext&)
				{
					const auto readStarted = std::chrono::steady_clock::now();
					const ProcessEnvironment environment = { { "LC_ALL", "C" } };
					std::string base = ResolveFocusBase(root, "master");
					if (base.empty())
						base = ResolveFocusBase(root, "main");
					std::vector<std::pair<std::string, int>> rows;
					bool counted = false;
					if (!base.empty())
					{
						// One git call for every branch (newest first): "<branch> <ahead> <behind>" against the base (git 2.41 or newer).
						const ProcessResult aheadBehind = RunProcess("git", { "for-each-ref", "--sort=-committerdate", "--format=%(refname:short) %(ahead-behind:" + base + ")", "refs/heads" }, root, {}, std::chrono::seconds(30), environment);
						if (aheadBehind.Succeeded())
						{
							counted = true;
							std::istringstream lines(aheadBehind.output);
							std::string entry;
							while (std::getline(lines, entry))
							{
								if (!entry.empty() && entry.back() == '\r')
									entry.pop_back();
								const std::size_t behindAt = entry.rfind(' ');
								const std::size_t aheadAt = (behindAt == std::string::npos || behindAt == 0) ? std::string::npos : entry.rfind(' ', behindAt - 1);
								if (aheadAt == std::string::npos)
									continue;
								const std::string branchName = entry.substr(0, aheadAt);
								const int ahead = std::atoi(entry.substr(aheadAt + 1, behindAt - aheadAt - 1).c_str());
								if (ahead > 0 && names.count(branchName) != 0)
									rows.emplace_back(branchName, ahead);
							}
						}
					}
					if (!base.empty() && !counted)
					{
						// Older git: one rev-list per branch, for the newest branches only and within a time budget, so a big
						// repository with many branches still shows its list in seconds.
						constexpr std::size_t maxBranches = 20;
						const auto budget = std::chrono::seconds(10);
						std::size_t asked = 0;
						const ProcessResult order = RunProcess("git", { "for-each-ref", "--sort=-committerdate", "--format=%(refname:short)", "refs/heads" }, root, {}, std::chrono::seconds(30), environment);
						std::string line;
						for (std::size_t at = 0; at <= order.output.size(); ++at)
						{
							if (at < order.output.size() && order.output[at] != '\n')
							{
								if (order.output[at] != '\r')
									line += order.output[at];
								continue;
							}
							if (!line.empty() && names.count(line) != 0 && asked < maxBranches && std::chrono::steady_clock::now() - readStarted < budget)
							{
								++asked;
								const ProcessResult counted = RunProcess("git", { "rev-list", "--count", base + ".." + line }, root, {}, std::chrono::seconds(10), environment);
								const int count = counted.Succeeded() ? std::atoi(counted.output.c_str()) : 0;
								if (count > 0)
									rows.emplace_back(line, count);
							}
							line.clear();
						}
					}
					std::lock_guard<std::mutex> lock(state->mutex);
					state->rows = std::move(rows);
					state->ready = true;
					state->running = false;
					state->started = std::chrono::steady_clock::now();
					state->lastTook = state->started - readStarted;
				}, options);
			std::lock_guard<std::mutex> lock(ownCommits->mutex);
			ownCommits->task = submitted;
		}
		std::lock_guard<std::mutex> lock(ownCommits->mutex);
		rows = ownCommits->rows;
		return ownCommits->ready;
	}

	void GUI_RedSquirrelReviewPanel::DrawOwnCommitsWait(const RedSquirrelTheme& theme, int lines, const std::vector<std::string>& ready)
	{
		TaskId task = 0;
		if (ownCommits)
		{
			std::lock_guard<std::mutex> lock(ownCommits->mutex);
			task = ownCommits->task;
		}
		WaitingSpec spec;
		spec.key = "ownBranchesWait";
		spec.what = "Reading your branches";
		spec.task = task;
		spec.lines = lines;
		spec.ready = ready;
		if (WaitingBlock(theme, spec))
		{
			// A queued read is cancelled first: a new one with the same key would otherwise be dropped as the queued one's twin.
			if (task != 0)
				TaskHub::Instance().Cancel(task);
			ownCommits.reset();   // the next frame counts again
		}
	}

	bool GUI_RedSquirrelReviewPanel::PageLoaded() const
	{
		if (!ownCommits)
			return false;
		{
			std::lock_guard<std::mutex> lock(ownCommits->mutex);
			if (!ownCommits->ready)
				return false;
		}
		if (openMine.empty())
			return true;
		const FocusData focus = RedSquirrelFocusHub::Instance().Snapshot();
		return (focus.kind != FocusKind::Repo && focus.branch == openMine);
	}

	void GUI_RedSquirrelReviewPanel::DrawMineList(const RedSquirrelTheme& theme, const GitSnapshot& snapshot)
	{
		PageHeader(theme, ICON_FA_BOX_OPEN, "My PRs", "The branches you work on: the checked-out one first. Open one for its commits and its packet.");
		std::vector<std::pair<std::string, int>> rows;
		const bool ready = PollOwnCommits(snapshot, rows);
		const auto drawRow = [&](const std::string& name, int commits, bool checkedOut)
		{
			ImGui::PushID(name.c_str());
			LeadIcon(theme, icons::Branch, Token::TextMuted);
			if (MotionSelectable(name.c_str(), false, ImGuiSelectableFlags_None, ImVec2(0.0f, 0.0f)))
				OpenMine(name);
			if (checkedOut)
			{
				ImGui::SameLine();
				ImGui::TextColored(ToVec4(theme.Get(Token::Accent)), "checked out");
			}
			if (const int pullRequest = adoViews.PullRequestIdFor(name); pullRequest > 0)
			{
				ImGui::SameLine();
				ImGui::TextColored(ToVec4(theme.Get(Token::Info)), "PR !%d", pullRequest);
			}
			if (commits > 0)
			{
				ImGui::SameLine();
				ImGui::TextColored(ToVec4(theme.Get(Token::TextMuted)), commits == 1 ? "%d commit" : "%d commits", commits);
			}
			ImGui::PopID();
		};
		bool any = false;
		if (!snapshot.branch.empty() && snapshot.branch != snapshot.base)
		{
			int commits = 0;
			for (const auto& row : rows)
				if (row.first == snapshot.branch)
					commits = row.second;
			drawRow(snapshot.branch, commits, true);
			any = true;
		}
		for (const auto& row : rows)
			if (row.first != snapshot.branch && row.first != snapshot.base)
			{
				drawRow(row.first, row.second, false);
				any = true;
			}
		// A lone branch opens by itself, but only once the list has been on show for a moment: a click on its row (a
		// person's or a script's) must find the row, not a page that already replaced the list.
		const auto now = std::chrono::steady_clock::now();
		if (ready && any && mineListShownSince == std::chrono::steady_clock::time_point())
			mineListShownSince = now;
		if (ready && !mineAutoOpened && any && now - mineListShownSince > std::chrono::milliseconds(2500))
		{
			mineAutoOpened = true;
			std::vector<std::string> names;
			if (!snapshot.branch.empty() && snapshot.branch != snapshot.base)
				names.push_back(snapshot.branch);
			for (const auto& row : rows)
				if (row.first != snapshot.branch && row.first != snapshot.base)
					names.push_back(row.first);
			if (names.size() == 1)
			{
				OpenMine(names.front());
				pageHistory.pop_back();
			}
		}
		if (!any && ready)
			MutedNote(theme, icons::Branch, "No branch of your own with commits yet: make one and commit.");
		else if (!any)
			DrawOwnCommitsWait(theme, 3, {});
	}

	void GUI_RedSquirrelReviewPanel::DrawForMe(const RedSquirrelTheme& theme, const GitSnapshot& snapshot)
	{
		const SlowScope slow("pr my prs");
		if (!ImGui::BeginChild("##prForMe", ImVec2(0.0f, 0.0f)))
		{
			ImGui::EndChild();
			return;
		}
		if (openMine.empty())
		{
			DrawMineList(theme, snapshot);
			ImGui::EndChild();
			return;
		}
		{
			std::lock_guard<std::mutex> lock(exportState->mutex);
			if (exportState->fresh)
			{
				exportNotice = exportState->notice;
				exportState->fresh = false;
			}
		}
		const std::string branch = openMine;
		TextDisabledWrapped("PR \xE2\x80\xBA My PRs \xE2\x80\xBA %s", branch.c_str());
		const FocusData focus = RedSquirrelFocusHub::Instance().Snapshot();
		const bool focusReady = focus.kind != FocusKind::Repo && focus.branch == branch;
		const auto found = reviews.find(branch);
		const std::string agentNotes = [&] { const SlowScope slowNotes("pr my prs: notes"); return NotesMarkdown(branch); }();
		// The Agent card is docked at the right of the page: the page up to its end sits in the column on its left.
		bool agentDocked = false;
		if (found != reviews.end())
		{
			const SlowScope slowCopy("pr my prs: agent card");
			const std::size_t changedFiles = ArrayOf(found->second.report, "files").size();
			AgentCardOptions agentCard = AgentCardPage("pr", "pr|" + branch + "|" + found->second.when + "|" + std::to_string(std::hash<std::string>{}(agentNotes)),
				[branch, agentNotes] { return Json{ { "kind", "pr" }, { "key", branch }, { "notes", agentNotes } }; });
			agentCard.uiCall = uiCall;
			agentCard.saveName = "pr-" + branch;
			agentCard.chips = { std::to_string(changedFiles) + (changedFiles == 1 ? " file" : " files") };
			agentDocked = BeginAgentCardDock(theme, "##myPrAgent", agentCard);
		}
		PageHeader(theme, ICON_FA_BOX_OPEN, "My PRs", (branch + ": a curated packet about your change, built without a model. Pick a playbook; its prompts wrap the packet when you copy it.").c_str());

		// Overview: what the change is for and how big it is.
		if (BeginSectionCard(theme, "##prOverview", "Overview", {}, icons::Note))
		{
			const SlowScope slowOverview("pr my prs: overview");
			if (!focusReady)
				TextDisabledWrapped(ICON_FA_SPINNER "  Reading %s...", branch.c_str());
			else
			{
				const PrData pullRequest = adoViews.PrDataFor(branch);
				const std::string story = adoViews.StoryLabel(branch, 70);
				if (!story.empty())
					ImGui::TextColored(ToVec4(theme.Get(Token::Text)), "Story  %s", story.c_str());
				else if (focus.workItemId > 0)
					ImGui::TextColored(ToVec4(theme.Get(Token::Text)), "Story  %d", focus.workItemId);
				ImGui::TextColored(ToVec4(theme.Get(Token::Text)), "%s \xE2\x86\x92 %s @ %s", branch.c_str(), focus.base.c_str(), focus.baseSha.c_str());
				const std::size_t fileCount = found != reviews.end() ? ArrayOf(found->second.report, "files").size() : focus.files.size();
				ImGui::TextColored(ToVec4(theme.Get(Token::TextMuted)), "%zu %s \xC2\xB7 %zu %s", focus.commits.size(), (focus.commits.size() == 1 ? "commit" : "commits"), fileCount, (fileCount == 1 ? "file" : "files"));
				if (pullRequest.known)
				{
					ImGui::TextColored(ToVec4(theme.Get(Token::Info)), "!%d  %s", pullRequest.id, pullRequest.title.c_str());
					if (!pullRequest.description.empty())
					{
						LeadIcon(theme, icons::Note, Token::TextMuted);
						TextDisabledWrapped("%s", pullRequest.description.c_str());
					}
				}
				if (focus.commits.empty())
				{
					LeadIcon(theme, icons::Note, Token::TextMuted);
					TextDisabledWrapped("No commits of its own on this branch yet (compared with %s @ %s).", focus.base.c_str(), focus.baseSha.c_str());
				}
			}
		}
		EndSectionCard();

		// Files touched: one card per file; a click opens its side-by-side diff below it, a second click closes it.
		if (BeginSectionCard(theme, "##prFiles", "Files touched", {}, icons::File))
		{
			const SlowScope slowFiles("pr my prs: files");
			if (found == reviews.end())
			{
				if (building == branch)
					EmptyState(theme, ICON_FA_SPINNER, "Building the packet: diff, both sides, callers...");
				else if (focusReady && focus.commits.empty())
					MutedNote(theme, icons::File, "No files: nothing changed yet.");
				else if (PrimaryButton(theme, ICON_FA_BOX_OPEN "  Build my packet"))
					Review(branch);
			}
			else
			{
				const Json& files = ArrayOf(found->second.report, "files");
				for (const Json& file : files)
				{
					const std::string path = file.value("path", std::string());
					const bool open = openDiffFile == path;
					ImGui::PushID(path.c_str());
					LeadIcon(theme, icons::File, Token::TextMuted);
					if (MotionSelectable(path.c_str(), open, ImGuiSelectableFlags_None, ImVec2(0.0f, 0.0f)))
						openDiffFile = open ? std::string() : path;
					ImGui::SameLine();
					ImGui::TextColored(ToVec4(theme.Get(Token::Success)), "+%d", file.value("added", 0));
					ImGui::SameLine();
					ImGui::TextColored(ToVec4(theme.Get(Token::Error)), "\xE2\x88\x92%d", file.value("removed", 0));
					ImGui::SameLine();
					ImGui::TextColored(ToVec4(theme.Get(Token::TextMuted)), "%zu changed functions", ArrayOf(file, "functions").size());
					if (open)
						DrawSideBySide(theme, file.value("patch", std::string()), theme.metrics.Scaled(320.0f));
					ImGui::PopID();
				}
				if (files.empty())
					MutedNote(theme, icons::File, "No files changed.");
			}
		}
		EndSectionCard();

		if (BeginSectionCard(theme, "##prCommits", "Commits", { HeaderChip{ std::to_string(focusReady ? focus.commits.size() : 0) + ((focusReady && focus.commits.size() == 1) ? " commit" : " commits"), ChipState::Neutral } }, icons::Commit))
		{
			if (!focusReady || focus.commits.empty())
				MutedNote(theme, focusReady ? icons::Commit : icons::Running, focusReady ? "No commits of its own." : "Reading...");
			else
				for (const FocusCommit& commit : focus.commits)
				{
					LeadIcon(theme, icons::Commit, Token::TextMuted);
					ImGui::TextColored(ToVec4(theme.Get(Token::Text)), "%s  %s", commit.sha.c_str(), commit.subject.c_str());
				}
		}
		EndSectionCard();

		if (found == reviews.end())
		{
			ImGui::EndChild();
			return;
		}
		// Packet: the Packet and Checks pages, the packet's flows and its export; Copy to agent closes the page.
		if (BeginSectionCard(theme, "##prPacket", "Packet", {}, icons::Checks))
		{
			static const char* const pages[] = { ICON_FA_BOX_OPEN "  Packet", ICON_FA_LIST_CHECK "  Checks" };
			int pickedPage = myPrPage;
			if (SegmentedControl(theme, "##myPrPage", pages, 2, &pickedPage, theme.metrics.Scaled(280.0f)) && pickedPage != myPrPage)
				ChooseVia(uiCall, "pr.view", { { "view", "mine" }, { "page", pickedPage == 1 ? "checks" : "packet" } }, [&] { myPrPage = pickedPage; });
		}
		EndSectionCard();
		if (myPrPage == 1)
		{
			// The checks on the lines this change touched; the copy wraps what is left in the flow's prompts.
			LeadIcon(theme, icons::Tip, Token::Info);
			TextDisabledWrapped("Copy wraps the findings in the prompts of the packet.");
			const SlowScope slowChecks("pr my prs: checks page");
			prChecks.Draw(theme, branch, found->second.report, &packetHeader, &packetFooter);
		}
		else
		{
			// Kept under Tests > Reports, where it opens again read-only and can be imported on another PC.
			{
				const SlowScope slowStudio("pr my prs: packet studio");
				mineStudio.Draw(theme, branch, 0);
			}
			if (BeginSectionCard(theme, "##packetExport", "Export", {}, icons::Backup))
			{
				if (SecondaryButton(theme, ICON_FA_FILE_EXPORT "  Export packet (JSON)"))
					ExportPacket(branch, snapshot.base, true);
				ImGui::SameLine();
				if (SecondaryButton(theme, ICON_FA_FILE_EXPORT "  Export packet (Markdown)"))
					ExportPacket(branch, snapshot.base, false);
				if (!exportNotice.empty())
					TextDisabledWrapped("%s", exportNotice.c_str());
			}
			EndSectionCard();
		}
		ImGui::Dummy(ImVec2(0.0f, theme.metrics.Space(2)));
		ImGui::Dummy(ImVec2(0.0f, theme.metrics.Space(4)));
		if (agentDocked)
			EndAgentCardDock(theme);
		ImGui::EndChild();
	}

	namespace
	{
		const char* const kSections[] = { "Summary", "Changed functions", "To look at", "Who it reaches" };

		// The four sections of a saved packet, from the built review (no index, so the export needs no wait).
		std::string SectionMarkdown(const Json& report, const std::string& branch, int section)
		{
			const Json& files = ArrayOf(report, "files");
			std::string text;
			if (section == 0)
			{
				int added = 0;
				int removed = 0;
				for (const Json& file : files)
				{
					added += file.value("added", 0);
					removed += file.value("removed", 0);
				}
				text += "Branch `" + branch + "` against `" + report.value("base", std::string("the base")) + "`: " + std::to_string(files.size()) + (files.size() == 1 ? " file, +" : " files, +")
					+ std::to_string(added) + " −" + std::to_string(removed) + ".\n\n";
				for (const Json& subject : ArrayOf(report, "commits"))
					if (subject.is_string())
						text += "- " + subject.get<std::string>() + "\n";
				text += "\n";
			}
			else if (section == 1)
			{
				int count = 0;
				for (const Json& file : files)
					for (const Json& function : ArrayOf(file, "functions"))
					{
						text += "- `" + function.value("name", std::string()) + "` in " + file.value("path", std::string()) + ":" + std::to_string(function.value("start", 0))
							+ "-" + std::to_string(function.value("end", 0)) + (function.value("signature_changed", false) ? " (signature changed)" : "") + "\n";
						++count;
					}
				if (count == 0)
					text += "No indexed function is touched.\n";
				text += "\n";
			}
			else if (section == 2)
			{
				const Json& checks = ArrayOf(report, "checks");
				for (const Json& check : checks)
					text += "- " + check.value("text", std::string()) + "\n";
				if (checks.empty())
					text += "Nothing the checks know of.\n";
				text += "\n";
			}
			else
			{
				int count = 0;
				for (const Json& file : files)
					for (const Json& function : ArrayOf(file, "functions"))
					{
						const Json& callers = ArrayOf(function, "callers");
						if (callers.empty())
							continue;
						std::string names;
						for (const Json& caller : callers)
						{
							const std::string name = caller.is_string() ? caller.get<std::string>() : caller.value("name", std::string());
							names += (names.empty() ? "" : ", ") + std::string("`") + name + "`";
							if (++count > 60)
								break;
						}
						text += "- `" + function.value("name", std::string()) + "` is called by " + names + "\n";
					}
				if (count == 0)
					text += "No callers outside the change in the index.\n";
				text += "\n";
			}
			return text;
		}
	}

	void GUI_RedSquirrelReviewPanel::ExportPacket(const std::string& branch, const std::string& base, bool asJson)
	{
		const std::filesystem::path folder = reportsFolder ? reportsFolder() : DefaultDataFolder() / "Reports" / "unnamed";
		const auto found = reviews.find(branch);
		if (found == reviews.end())
		{
			exportNotice = "The review of this branch is not built yet. Run the review first, then export.";
			return;
		}
		// The saved packet keeps the review's four sections (readable without the index) under the prompts of the flow on show.
		const PrFlow& flow = mineStudio.Flow().name.empty() ? BuiltInPrFlows().front() : mineStudio.Flow();
		std::vector<std::pair<std::string, std::string>> sections;
		for (int section = 0; section < 4; ++section)
			sections.emplace_back(kSections[section], SectionMarkdown(found->second.report, branch, section));
		Json packet = PacketDocument(branch, base, flow.name, flow.header, sections, flow.footer, LocalTime("%Y-%m-%d %H:%M"));
		if (mineStudio.HasPacket())
		{
			const Json studioExport = mineStudio.ExportJson(branch, base, LocalTime("%Y-%m-%d %H:%M"));
			for (const char* key : { "depth", "contents", "notIncluded", "nameOnly" })
				if (studioExport.contains(key))
					packet[key] = studioExport[key];
			packet["version"] = 2;
		}
		const std::filesystem::path file = folder / ("packet-" + LocalTime("%Y%m%d-%H%M%S") + (asJson ? ".json" : ".md"));
		// Writing the file and listing the folder again (every report in it is read) happen on a task, never in the frame of the click.
		exportNotice = "Saving " + ToUtf8(file.filename()) + " ...";
		const std::shared_ptr<ExportState> state = exportState;
		TaskHub::Instance().Submit("Save packet " + ToUtf8(file.filename()), TaskKind::Export,
			[state, packet = std::move(packet), file, folder, asJson](TaskContext&)
			{
				std::string writeError;
				std::string notice;
				if (WriteFileAtomic(file, asJson ? packet.dump(1) : PacketMarkdownText(packet), writeError, false))
				{
					WriteReportIndex(folder, ToUtf8(folder.filename()));
					notice = "Saved " + ToUtf8(file);
				}
				else
					notice = writeError;
				std::lock_guard<std::mutex> lock(state->mutex);
				state->notice = notice;
				state->fresh = true;
			},
			SubmitOptions{ TaskLane::Normal, std::string(), 0.0 });
	}

	void GUI_RedSquirrelReviewPanel::DrawPrWidgets(const RedSquirrelTheme& theme, const Json& report)
	{
		// Two small widgets above the review: the flow files this change edits, and the latest TestBench run for its commit.
		std::vector<std::pair<std::string, std::vector<FlowNodeChange>>> flowFiles;
		for (const Json& file : ArrayOf(report, "files"))
		{
			const std::string path = file.value("path", std::string());
			const std::string patch = file.value("patch", std::string());
			if (IsFlowXml(path, patch))
				flowFiles.emplace_back(path, FlowNodeChanges(patch));
		}
		BeginCardColumns(theme, "##prWidgetCards");
		NextCardCell();
		if (BeginSectionCard(theme, "##prFlowChanges", "Playbook files in this change",
			{ flowFiles.empty() ? HeaderChip{ "None", ChipState::Neutral } : HeaderChip{ std::to_string(flowFiles.size()), ChipState::Info } }, icons::Folder))
		{
			if (flowFiles.empty())
				EmptyState(theme, ICON_FA_DIAGRAM_PROJECT, "No playbook XML file is changed.");
			for (const auto& [path, changes] : flowFiles)
			{
				int added = 0;
				int removed = 0;
				for (const FlowNodeChange& change : changes)
					(change.added ? added : removed) += 1;
				IconLabel(theme, icons::File, Token::TextMuted, path.c_str());
				TextDisabledWrapped("%d %s added, %d removed", added, (added == 1 ? "node" : "nodes"), removed);
				for (const FlowNodeChange& change : changes)
				{
					const std::string kind = change.type.rfind("Node", 0) == 0 ? change.type.substr(4) : change.type;
					const std::string line = std::string(change.added ? "+ " : "- ") + kind + (change.name.empty() ? "" : "  " + change.name)
						+ (change.risky ? (kind == "Script" ? "  (runs a script)" : "  (runs a command)") : "");
					ImGui::TextColored(ToVec4(theme.Get(change.risky ? Token::Warning : change.added ? Token::Success : Token::TextMuted)), "%s", line.c_str());
				}
			}
		}
		EndSectionCard();
		NextCardCell();
		const Json run = report.value("windowsCheck", Json());
		const std::string runStatus = run.is_object() ? run.value("status", std::string("unknown")) : std::string();
		if (BeginSectionCard(theme, "##prBenchRun", "TestBench for this commit",
			{ !run.is_object() ? HeaderChip{ "No run", ChipState::Neutral } : HeaderChip{ runStatus, runStatus == "passed" ? ChipState::Ok : ChipState::Bad, runStatus == "passed" ? icons::Ok : icons::Failed } }, icons::Test))
		{
			if (!run.is_object())
			{
				char none[256];
#ifdef REDSQUIRREL_WITH_TESTBENCH
				std::snprintf(none, sizeof(none), "No TestBench run for commit %s yet (suite windows-check). It shows here once one has run.", report.value("head", std::string("this")).c_str());
#else
				std::snprintf(none, sizeof(none), "%s.", kTestBenchNotInBuild);
#endif
				EmptyState(theme, ICON_FA_FLASK, none);
			}
			else
			{
				KeyValue(theme, "Suite", run.value("suite", std::string("windows-check")));
				KeyValue(theme, "Commit", run.value("commit", std::string()), codeFont);
				int failingShown = 0;
				for (const Json& test : ArrayOf(run, "tests"))
					if (test.value("status", std::string()) != "passed" && failingShown++ < 5)
						TextDisabledWrapped("%s: %s", test.value("name", std::string()).c_str(), test.value("reason", test.value("status", std::string())).c_str());
			}
		}
		EndSectionCard();
		EndCardColumns();
		ImGui::Dummy(ImVec2(0.0f, theme.metrics.Space(2)));
	}
}

#include "GUI_RedSquirrelGitPlace.h"
#include "GUI_RedSquirrelAgentCard.h"
#include "GUI_RedSquirrelAgentCopy.h"
#include "GUI_RedSquirrelBlocks.h"
#include "GUI_RedSquirrelCitation.h"
#include "GUI_RedSquirrelGuideMe.h"
#include "GUI_RedSquirrelIcons.h"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cctype>
#include <cstring>
#include <thread>
#include <utility>

#include "RedSquirrelAgentCopyTargets.h"
#include "RedSquirrelFocus.h"
#include "RedSquirrelFocusHub.h"
#include "RedSquirrelPaths.h"
#include "RedSquirrelProcess.h"
#include "RedSquirrelRules.h"
#include "RedSquirrelUserData.h"

#include "GUI_RedSquirrelThemeRuntime.h"
#include "GUI_RedSquirrelWidgets.h"
#include "IconsFontAwesome7.h"
#include "imgui.h"
#include "imgui_internal.h"

namespace redsquirrel
{
	namespace
	{
		// Copy to agent inside a list row: no vertical frame padding, so the row keeps the height of its text line.
		void RowCopyToAgent(const RedSquirrelTheme& theme, const char* id, const AgentCopyRequest& request)
		{
			const ImVec2 padding = ImGui::GetStyle().FramePadding;
			ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(padding.x * 0.5f, 0.0f));
			CopyToAgentButton(theme, id, request.cacheId, [request] { return request.arguments; }, true);
			ImGui::PopStyleVar();
		}
	}

	namespace
	{
		bool TaskActive(TaskId id)
		{
			TaskInfo info;
			return (id != 0 && TaskHub::Instance().Find(id, info) && !IsFinished(info.state));
		}

		// {ahead, behind} of every local branch against the base (origin/master when it exists), read on the worker.
		void ReadDivergence(const std::filesystem::path& folder, std::map<std::string, std::pair<int, int>>& result, std::string& baseName)
		{
			result.clear();
			baseName = ResolveFocusBase(folder, "master");
			if (baseName.empty())
				baseName = ResolveFocusBase(folder, "main");
			if (baseName.empty())
				return;
			// One call for all branches (git 2.41 and newer; older ones show no numbers).
			const ProcessResult run = RunProcess("git", { "-c", "core.pager=", "for-each-ref", "--format=%(refname:short)%1f%(ahead-behind:" + baseName + ")", "refs/heads" },
				folder, std::string(), std::chrono::seconds(30), { { "LC_ALL", "C" }, { "LANGUAGE", "C" } });
			if (!run.Succeeded())
				return;
			std::size_t start = 0;
			while (start < run.output.size())
			{
				std::size_t end = run.output.find('\n', start);
				if (end == std::string::npos)
					end = run.output.size();
				const std::string line = run.output.substr(start, end - start);
				start = end + 1;
				const std::size_t split = line.find('\x1f');
				int ahead = 0;
				int behind = 0;
				if (split != std::string::npos && std::sscanf(line.c_str() + split + 1, "%d %d", &ahead, &behind) == 2)
					result[line.substr(0, split)] = { ahead, behind };
			}
		}

		std::string BaseLabel(const BaseCandidate& candidate)
		{
			return (candidate.name + "  \xC2\xB7  " + candidate.why + ", " + std::to_string(candidate.commits) + (candidate.commits == 1 ? " commit" : " commits"));
		}

		Token SeverityTone(const std::string& severity)
		{
			return (severity == "error" ? Token::Error : severity == "warning" ? Token::Warning : Token::Info);
		}

		// One line for the top of Overview: where the checked-out branch stands against its server branch, what is not committed, and the next safe step.
		std::string StandingLine(const GitOverview& overview)
		{
			if (overview.branch.empty())
				return "Detached HEAD: check out a branch before changing anything. Nothing here pushes.";
			std::string line = overview.branch + ": ";
			if (overview.upstream.empty())
				line += "not on the server yet";
			else if (overview.ahead == 0 && overview.behind == 0)
				line += "level with " + overview.upstream;
			else
				line += std::to_string(overview.ahead) + " ahead, " + std::to_string(overview.behind) + " behind " + overview.upstream;
			line += overview.dirty.empty() ? ", nothing uncommitted. " : ", " + std::to_string(overview.dirty.size()) + " uncommitted. ";
			if (!overview.dirty.empty())
				line += "Next: commit or stash your changes before updating.";
			else if (overview.lastFetch.empty() && !overview.remotes.empty())
				line += "Next: Fetch to see what the server has.";
			else if (overview.behind > 0)
				line += "Next: Update branch brings the new commits in; a backup is made first.";
			else if (overview.ahead > 0)
				line += "Next: your commits are local only; RedSquirrel never pushes, so push from your own git or tool.";
			else
				line += "Nothing to do.";
			return line;
		}

		// "3 months ago", "2 years ago": a branch nobody touched for a long time.
		bool IsStale(const GitBranchRow& row)
		{
			return (row.when.find("month") != std::string::npos || row.when.find("year") != std::string::npos);
		}

		// Every commit of a local branch is already on the base (nothing ahead): safe to leave out of the way. The base branch itself is not "merged".
		bool IsMerged(const GitBranchRow& row, const std::map<std::string, std::pair<int, int>>& divergence, const std::string& baseName)
		{
			if (row.remote || row.current || row.backup)
				return false;
			const auto found = divergence.find(row.name);
			if (found == divergence.end() || found->second.first != 0)
				return false;
			if (baseName == row.name)
				return false;
			const std::string tail = "/" + row.name;
			return !(baseName.size() > tail.size() && baseName.compare(baseName.size() - tail.size(), tail.size(), tail) == 0);
		}

		bool ContainsNoCase(const std::string& text, const char* needle)
		{
			const std::string wanted(needle);
			if (wanted.empty())
				return true;
			return (std::search(text.begin(), text.end(), wanted.begin(), wanted.end(),
				[](unsigned char left, unsigned char right) { return std::tolower(left) == std::tolower(right); }) != text.end());
		}

		// What to do about a git read that failed, from what the error says.
		std::string NextStepFor(const std::string& error)
		{
			std::string lower;
			for (const char letter : error)
				lower += static_cast<char>(std::tolower(static_cast<unsigned char>(letter)));
			if (lower.find("not a git repository") != std::string::npos)
				return "Next: open the repository's top folder (the one that holds .git), or pick another repository on Home.";
			if (lower.find("timed out") != std::string::npos || lower.find("timeout") != std::string::npos)
				return "Next: git took too long (a big repository or a slow disk). Press Fetch or Refresh at the top to read again.";
			if (lower.find("not a branch name") != std::string::npos || lower.find("unknown revision") != std::string::npos || lower.find("bad revision") != std::string::npos)
				return "Next: the base is not in this repository any more. Pick another base on Overview.";
			return "Next: press Fetch or Refresh at the top to read again; if it repeats, run git status in a terminal to see why.";
		}

		bool LooksLikeHash(const std::string& text)
		{
			return (text.size() >= 4 && text.size() <= 40 && std::all_of(text.begin(), text.end(), [](unsigned char letter) { return std::isxdigit(letter) != 0; }));
		}

		// A line of a commit as a diff: added lines green, removed red, hunk headers and file headers in their own tones.
		Token LineTone(const std::string& line)
		{
			if (line.rfind("+++", 0) == 0 || line.rfind("---", 0) == 0 || line.rfind("diff --git", 0) == 0)
				return Token::TextSecondary;
			if (line.rfind("@@", 0) == 0)
				return Token::Info;
			if (!line.empty() && line[0] == '+')
				return Token::Success;
			if (!line.empty() && line[0] == '-')
				return Token::Error;
			return Token::Text;
		}
	}

	const std::vector<std::string>& GUI_RedSquirrelGitPlace::PageNames()
	{
		static const std::vector<std::string> names = { "overview", "update", "commits", "history", "branches" };
		return names;
	}

	const std::vector<std::string>& GUI_RedSquirrelGitPlace::PageChoices()
	{
		// "changes" is the PR & commit page under the name Guide me and the people using it call it.
		static const std::vector<std::string> names = { "overview", "update", "commits", "history", "branches", "changes" };
		return names;
	}

	GUI_RedSquirrelGitPlace::~GUI_RedSquirrelGitPlace()
	{
		// The jobs keep their own copy of the shared state; wait briefly so quitting does not cut a git command short.
		for (int waited = 0; waited < 300 && std::any_of(launched.begin(), launched.end(), [](TaskId id) { return TaskActive(id); }); ++waited)
			std::this_thread::sleep_for(std::chrono::milliseconds(10));
	}

	void GUI_RedSquirrelGitPlace::SetRepository(const std::filesystem::path& folder)
	{
		replay.SetRoot(folder);
		if (folder == root)
			return;
		root = folder;
		// One state per repository (A, B, then A again finds A's), so a read still running for one is never doubled.
		std::shared_ptr<Shared>& kept = sharedByRoot[folder];
		if (!kept)
			kept = std::make_shared<Shared>();
		shared = kept;
		historyFor.clear();
		confirmDelete.clear();
		announcedBase.clear();
		wantedCommit.clear();    // a commit of the other repository would be read here and fail
		loadingCommit.clear();
	}

	void GUI_RedSquirrelGitPlace::SetBranch(const std::string& name)
	{
		if (name == branch)
			return;
		branch = name;
		std::lock_guard<std::mutex> lock(shared->mutex);
		shared->data.loaded = false;   // read again: the upstream, the base and the history follow the branch
	}

	GUI_RedSquirrelGitPlace::Data GUI_RedSquirrelGitPlace::Snapshot() const
	{
		std::lock_guard<std::mutex> lock(shared->mutex);
		return shared->data;
	}

	std::string GUI_RedSquirrelGitPlace::Launch(const std::string& title, Work work, const std::string& key, bool write, const std::string& exclusive,
		const std::string& kind)
	{
		if (root.empty())
			return std::string();
		RequestQueue<Work>::Result result;
		{
			std::lock_guard<std::mutex> lock(shared->mutex);
			RequestQueue<Work>::Request request;
			request.title = title;
			request.kind = kind.empty() ? (key.empty() ? title : key) : kind;
			request.write = write;
			request.exclusive = exclusive;
			request.key = key;
			request.work = std::move(work);
			result = shared->queue.Offer(std::move(request));
		}
		if (result.verdict == RequestQueue<Work>::Verdict::Refused)
		{
			refusal = result.reason;
			refusalAt = ImGui::GetCurrentContext() != nullptr ? ImGui::GetTime() : 0.0;
			return result.reason;
		}
		StartNext();
		return std::string();
	}

	void GUI_RedSquirrelGitPlace::StartNext()
	{
		if (root.empty())
			return;
		RequestQueue<Work>::Request request;
		{
			std::lock_guard<std::mutex> lock(shared->mutex);
			if (shared->queue.Empty())
				return;
			if (!shared->data.busy.empty() && TaskActive(shared->task))
				return;   // the running task finishes first; the next frame starts this one
			shared->queue.Take(request);
			shared->data.busy = request.title;
			if (request.exclusive.rfind("fetch:", 0) == 0)
				shared->data.fetching = true;
		}
		Start(std::move(request));
	}

	void GUI_RedSquirrelGitPlace::Start(RequestQueue<Work>::Request request)
	{
		const std::string title = request.title;
		const std::string key = request.key;
		const Work work = request.work;
		std::shared_ptr<Shared> state = shared;
		const std::filesystem::path folder = root;
		const TaskId id = TaskHub::Instance().Submit("Git · " + title, TaskKind::Git, [state, folder, work](TaskContext& context)
		{
			Data local;
			{
				std::lock_guard<std::mutex> lock(state->mutex);
				local = state->data;
			}
			const std::string hashAtStart = local.commitHash;
			const std::string textAtStart = local.commitText;
			work(folder, local, context);
			if (!local.noticeOk)
				context.Fail(local.notice);
			local.busy.clear();
			local.loaded = true;
			std::lock_guard<std::mutex> lock(state->mutex);
			local.revision = state->data.revision + 1;
			if (local.commitHash == hashAtStart && local.commitText == textAtStart)
			{
				local.commitHash = state->data.commitHash;   // this task did not touch the commit: keep what a newer one stored
				local.commitText = state->data.commitText;
			}
			state->data = std::move(local);
			state->queue.Idle();
		},
		SubmitOptions{ TaskLane::Interactive, key, 60.0 });
		launched.erase(std::remove_if(launched.begin(), launched.end(), [](TaskId old) { return !TaskActive(old); }), launched.end());
		launched.push_back(id);
		std::lock_guard<std::mutex> lock(shared->mutex);
		shared->task = id;
	}

	void GUI_RedSquirrelGitPlace::Refresh()
	{
		Launch("read", [](const std::filesystem::path& folder, Data& data, TaskContext&)
		{
			data.overview = ReadGitOverview(folder);
			data.bases = FindBaseCandidates(folder);
			if (std::none_of(data.bases.begin(), data.bases.end(), [&data](const BaseCandidate& candidate) { return candidate.name == data.base; }))
				data.base = PickBase(data.bases);
			data.branches = ReadGitBranches(folder, data.branchesError);
			ReadDivergence(folder, data.divergence, data.divergenceBase);
			data.notice.clear();
			data.noticeOk = true;
		}, "git.status:" + ToUtf8(root), false, std::string(), "read");
		historyFor.clear();   // and the history again once this read is in
	}

	bool GUI_RedSquirrelGitPlace::HistoryRead(const Data& data) const
	{
		const std::string key = data.base + "|" + historyText + "|" + (firstParent ? "1" : "0") + (noMerges ? "1" : "0");
		if (!data.loaded || key != historyFor || data.busy == "history")
			return false;
		std::lock_guard<std::mutex> lock(shared->mutex);
		const auto& waiting = shared->queue.Waiting();
		return (std::none_of(waiting.begin(), waiting.end(), [](const RequestQueue<Work>::Request& request) { return request.title == "history"; }));
	}

	void GUI_RedSquirrelGitPlace::LoadHistory()
	{
		const Data data = Snapshot();
		GitHistoryFilter filter;
		filter.text = historyText;
		filter.firstParent = firstParent;
		filter.noMerges = noMerges;
		historyFor = data.base + "|" + filter.text + "|" + (firstParent ? "1" : "0") + (noMerges ? "1" : "0");
		Launch("history", [filter](const std::filesystem::path& folder, Data& state, TaskContext&)
		{
			state.historyError.clear();
			state.history = ReadGitHistory(folder, state.base, filter, state.historyError);
		}, "git.log:" + ToUtf8(root), false, std::string(), "history");
	}

	std::string GUI_RedSquirrelGitPlace::SetBase(const std::string& name)
	{
		std::lock_guard<std::mutex> lock(shared->mutex);
		const auto found = std::find_if(shared->data.bases.begin(), shared->data.bases.end(), [&name](const BaseCandidate& candidate) { return candidate.name == name; });
		if (found == shared->data.bases.end())
			return ("Not one of the bases found: " + name);
		shared->data.base = name;
		++shared->data.revision;
		return std::string();
	}

	std::string GUI_RedSquirrelGitPlace::Base() const
	{
		std::lock_guard<std::mutex> lock(shared->mutex);
		return shared->data.base;
	}

	void GUI_RedSquirrelGitPlace::SetHistoryText(const std::string& text)
	{
		std::strncpy(historyText, text.c_str(), sizeof(historyText) - 1);
		historyText[sizeof(historyText) - 1] = '\0';
	}

	std::string GUI_RedSquirrelGitPlace::ShowCommit(const std::string& hash)
	{
		std::string full;
		{
			std::lock_guard<std::mutex> lock(shared->mutex);
			for (const GitLogEntry& entry : shared->data.history)
				if (!hash.empty() && entry.hash.rfind(hash, 0) == 0)
					full = entry.hash;
		}
		if (full.empty() && LooksLikeHash(hash))
			full = hash;   // a commit of the focus branch: that list is not the history read against the base
		if (full.empty())
			return ("Not a commit of the history on show: " + hash);
		wantedCommit = full;   // the draw loop loads it as soon as no other read is running, so a click during a read is not lost
		PumpCommit();
		return std::string();
	}

	void GUI_RedSquirrelGitPlace::PumpCommit()
	{
		if (wantedCommit.empty() || root.empty())
			return;
		{
			std::lock_guard<std::mutex> lock(shared->mutex);
			if (shared->data.commitHash == wantedCommit || (!shared->data.busy.empty() && TaskActive(shared->task)))
				return;
		}
		if (loadingCommit == wantedCommit && TaskActive(shared->task))
			return;
		const std::string full = wantedCommit;
		loadingCommit = full;
		Launch("commit " + full.substr(0, 7), [full](const std::filesystem::path& folder, Data& data, TaskContext&)
		{
			std::string error;
			data.commitHash = full;
			data.commitText = ReadGitCommit(folder, full, error);
			if (!error.empty())
				data.commitText = error;
		}, std::string(), false, std::string(), "commit");
	}

	std::string GUI_RedSquirrelGitPlace::AskDelete(const std::string& name)
	{
		const Data data = Snapshot();
		const auto found = std::find_if(data.branches.begin(), data.branches.end(), [&name](const GitBranchRow& row) { return row.name == name; });
		if (found == data.branches.end() || !found->backup)
			return ("Only a local backup/ branch can be deleted here: " + name);
		confirmDelete = name;
		return std::string();
	}

	std::string GUI_RedSquirrelGitPlace::ConfirmDelete(const std::string& name)
	{
		if (const std::string problem = AskDelete(name); !problem.empty())
			return problem;
		confirmDelete.clear();
		return Launch("delete " + name, [name](const std::filesystem::path& folder, Data& data, TaskContext&)
		{
			const std::string problem = DeleteBackupBranch(folder, name);
			data.noticeOk = problem.empty();
			data.notice = problem.empty() ? "Deleted the local branch " + name + " (nothing on the server changed)" : problem;
			data.overview = ReadGitOverview(folder);
			data.branches = ReadGitBranches(folder, data.branchesError);
			ReadDivergence(folder, data.divergence, data.divergenceBase);
		}, std::string(), true, "delete:" + name);
	}

	std::string GUI_RedSquirrelGitPlace::Fetch(const std::string& wanted)
	{
		const Data data = Snapshot();
		std::string remote = wanted;
		if (remote.empty())
			remote = data.overview.remotes.empty() ? std::string("origin") : data.overview.remotes.front().name;
		if (std::none_of(data.overview.remotes.begin(), data.overview.remotes.end(), [&remote](const GitRemoteInfo& info) { return info.name == remote; }))
			return ("No remote called " + remote);
		if (root.empty())
			return std::string();
		// A fetch can take many seconds on a big repository. It runs as its own task, not through the request queue, so the reads of
		// the place (the page's data) are never queued behind it; the "fetching..." chip shows it and the page keeps its data.
		{
			std::lock_guard<std::mutex> lock(shared->mutex);
			if (shared->data.fetching)
			{
				refusal = "fetch " + remote + " is already running";
				refusalAt = ImGui::GetCurrentContext() != nullptr ? ImGui::GetTime() : 0.0;
				return refusal;
			}
			shared->data.fetching = true;
		}
		std::shared_ptr<Shared> state = shared;
		const std::filesystem::path folder = root;
		const TaskId id = TaskHub::Instance().Submit("Git · fetch " + remote, TaskKind::Git, [state, folder, remote](TaskContext& context)
		{
			const GitFetchResult fetched = FetchRemote(folder, remote, [&context] { return context.Cancelled(); });
			// What a fetch moves is read again here, outside the lock; only these parts of the shared data are replaced below.
			GitOverview overview = ReadGitOverview(folder);
			std::vector<BaseCandidate> bases = FindBaseCandidates(folder);
			std::string branchesError;
			std::vector<GitBranchRow> branches = ReadGitBranches(folder, branchesError);
			std::map<std::string, std::pair<int, int>> divergence;
			std::string divergenceBase;
			ReadDivergence(folder, divergence, divergenceBase);
			const bool noticeOk = (fetched.ok || fetched.cancelled);
			const std::string notice = fetched.cancelled ? "The fetch was stopped" : fetched.ok ? "Fetched " + remote : "Fetch: " + fetched.message + ". Your branches and files are untouched; fix the cause and press Fetch again.";
			if (!noticeOk)
				context.Fail(notice);
			std::lock_guard<std::mutex> lock(state->mutex);
			Data& data = state->data;
			data.fetching = false;
			data.fetchOutput = fetched.output;
			data.noticeOk = noticeOk;
			data.notice = notice;
			data.overview = std::move(overview);
			data.bases = std::move(bases);
			data.branches = std::move(branches);
			data.branchesError = std::move(branchesError);
			data.divergence = std::move(divergence);
			data.divergenceBase = std::move(divergenceBase);
			data.revision += 1;
			state->fetchTask = 0;
		},
		SubmitOptions{ TaskLane::Normal, std::string(), 60.0 });
		launched.erase(std::remove_if(launched.begin(), launched.end(), [](TaskId old) { return !TaskActive(old); }), launched.end());
		launched.push_back(id);
		std::lock_guard<std::mutex> lock(shared->mutex);
		if (shared->data.fetching)   // not already finished
			shared->fetchTask = id;
		return std::string();
	}

	std::string GUI_RedSquirrelGitPlace::CheckFocusBranch()
	{
		const FocusData focus = RedSquirrelFocusHub::Instance().Snapshot();
		if (focus.kind == FocusKind::Repo || focus.branch.empty())
			return "Pick a branch first";
		if (focus.base.empty())
			return "The branch has no base to compare with";
		const std::string branchName = focus.branch;
		const std::string baseName = focus.base;
		return Launch("checks " + branchName, [branchName, baseName](const std::filesystem::path& folder, Data& state, TaskContext& context)
		{
			CheckOutcome outcome;
			outcome.branch = branchName;
			outcome.base = baseName;
			const RuleSet ruleSet = LoadRules(folder, UserDataFolder());
			const PrGitRange read = ReadGitRange(folder, baseName + ".." + branchName);
			if (context.Cancelled())
				return;
			if (!read.error.empty())
				outcome.error = read.error;
			else
			{
				outcome.notes = ruleSet.notes;
				outcome.notes.insert(outcome.notes.end(), read.notes.begin(), read.notes.end());
				// No pull request data here (the PR place has the Azure DevOps copy): pr-description says it was not checked.
				const std::vector<StaticFinding> findings = CheckPullRequest({}, read.commits, read.diff, ruleSet, read.branch, 3, &outcome.notes, &read.paths);
				outcome.commits = static_cast<int>(read.commits.size());
				for (const std::string& id : PrChecksUpTo(ruleSet))
				{
					const Rule* rule = ruleSet.Find(id);
					if (rule == nullptr)
						continue;
					CheckRuleRow row;
					row.id = id;
					row.title = rule->title.empty() ? id : rule->title;
					row.severity = rule->severity;
					row.citation = rule->citation;
					for (const StaticFinding& finding : findings)
						if (finding.check == id)
						{
							row.failed = true;
							if (row.messages.size() < 5)
								row.messages.push_back(finding.message);
						}
					outcome.rules.push_back(std::move(row));
				}
			}
			outcome.ran = true;
			state.checkOutcome = std::move(outcome);
		}, std::string(), false, std::string(), "checks");
	}

	void GUI_RedSquirrelGitPlace::StopFetch()
	{
		TaskId taskToCancel = 0;
		{
			std::lock_guard<std::mutex> lock(shared->mutex);
			if (shared->data.fetching)
				taskToCancel = shared->fetchTask;
		}
		if (taskToCancel != 0)
			TaskHub::Instance().Cancel(taskToCancel);
	}

	std::string GUI_RedSquirrelGitPlace::SyncAdo()
	{
		if (!syncAdo)
			return "Azure DevOps is not available here";
		if (!syncAdo())
			return "Azure DevOps is not connected: set it up in Settings › Connections";
		adoNotice = "Syncing with Azure DevOps";
		return std::string();
	}

	void GUI_RedSquirrelGitPlace::DrawConnections(const RedSquirrelTheme& theme, const Data& data)
	{
		// Git: each remote's address without what signs in, the last fetch and a fetch through the person's own git.
		SectionLabel(theme, "Git remotes");
		if (data.overview.remotes.empty())
			IconLabel(theme, icons::Local, Token::TextMuted, "No remote: this repository is only on this PC.");
		for (const GitRemoteInfo& remote : data.overview.remotes)
		{
			IconLabel(theme, icons::Remote, Token::TextMuted, "");
			ImGui::SameLine();
			KeyValue(theme, remote.name.c_str(), remote.url, codeFont);
		}
		TextDisabledWrapped("Fetch (at the top) brings only the server's branches; it signs in through your own git and credential manager.");
		GroupSeparator(theme);
		// Azure DevOps: as Settings > Connections has it; the token is never shown.
		SectionLabel(theme, "Azure DevOps");
		const AdoInfo ado = adoStatus ? adoStatus() : AdoInfo();
		StateChip(theme, ado.available && ado.connected ? "Connected" : "Not connected", ado.available && ado.connected ? ChipState::Ok : ChipState::Warn, icons::Connection);
		if (!ado.available)
			TextDisabledWrapped("%s", ado.found ? (ado.tokenSet ? "Azure DevOps repository found; no reader is built into this app, so pull requests and the board stay empty."
					: "Azure DevOps repository found; add a token in Settings › Connections.")
				: ado.onPrem ? "Azure DevOps Server (on-premises) repository found; reading it is not supported yet."
				: "Not connected: this repository's remote is not on Azure DevOps. Pull requests and the board stay empty.");
		else
		{
			KeyValue(theme, "Where", ado.where);
			TextDisabledWrapped("Sign-in: %s. Last sync: %s.", ado.tokenSet ? "Windows sign-in and a token (set)" : "Windows sign-in",
				ado.lastSync.empty() ? "never" : ado.lastSync.c_str());
			if (!ado.error.empty())
				TextColoredWrapped(ToVec4(theme.Get(Token::Error)), "%s", ado.error.c_str());
		}
		if (PrimaryButton(theme, ICON_FA_GEAR "  Set up connection##gitConnections"))
			ChooseVia(uiCall, "git.connections.settings", nlohmann::json::object(), [&] { OpenConnections(); });
		ImGui::SameLine();
		if (ado.syncing)
			ImGui::TextDisabled(ICON_FA_SPINNER "  Syncing...");
		else if (SecondaryButton(theme, ICON_FA_ROTATE "  Sync now##adoSync"))
			ChooseVia(uiCall, "git.ado.sync", nlohmann::json::object(), [&] { adoNotice = SyncAdo(); });
		if (!adoNotice.empty())
			TextDisabledWrapped("%s", adoNotice.c_str());
	}

	nlohmann::json GUI_RedSquirrelGitPlace::StateJson() const
	{
		const Data data = Snapshot();
		nlohmann::json state = { { "page", PageNames()[static_cast<std::size_t>((std::clamp)(page, 0, 4))] }, { "branch", data.overview.branch },
			{ "upstream", data.overview.upstream }, { "ahead", data.overview.ahead }, { "behind", data.overview.behind }, { "base", data.base },
			{ "bases", data.bases.size() }, { "dirty", data.overview.dirty.size() }, { "backups", data.overview.backups.size() },
			{ "history", data.history.size() }, { "commit", data.commitHash.substr(0, std::min<std::size_t>(7, data.commitHash.size())) },
			{ "branches", data.branches.size() }, { "confirm_delete", confirmDelete }, { "running", data.busy }, { "notice", data.notice },
			{ "remotes", data.overview.remotes.size() }, { "last_fetch", data.overview.lastFetch }, { "fetching", data.fetching },
			{ "checks", { { "ran", data.checkOutcome.ran }, { "branch", data.checkOutcome.branch }, { "rules", data.checkOutcome.rules.size() },
				{ "failed", std::count_if(data.checkOutcome.rules.begin(), data.checkOutcome.rules.end(), [](const CheckRuleRow& row) { return row.failed; }) } } } };
		state["loaded"] = data.loaded ? "yes" : "no";                  // the overview read is in
		state["history_loaded"] = HistoryRead(data) ? "yes" : "no";    // the history on show is read for the base and filter set
		const AdoInfo ado = adoStatus ? adoStatus() : AdoInfo();
		state["ado"] = { { "available", ado.available }, { "connected", ado.connected }, { "last_sync", ado.lastSync } };
		if (page == 1)
			state["replay"] = replay.StateJson();
		return state;
	}

	void GUI_RedSquirrelGitPlace::DrawBaseChoice(const RedSquirrelTheme& theme, const Data& data)
	{
		if (data.bases.empty())
		{
			TextDisabledWrapped("No upstream, origin/HEAD, main, master or develop here: PR & commit takes a typed range instead (e.g. trunk..HEAD).");
			return;
		}
		// Up to four candidates fit as a segmented control; more go into a dropdown.
		int chosen = 0;
		std::vector<std::string> names;
		for (std::size_t index = 0; index < data.bases.size(); ++index)
		{
			names.push_back(data.bases[index].name);
			if (data.bases[index].name == data.base)
				chosen = static_cast<int>(index);
		}
		if (names.size() <= 4)
		{
			std::vector<const char*> labels;
			for (const std::string& name : names)
				labels.push_back(name.c_str());
			int picked = chosen;
			if (SegmentedControl(theme, "##gitBase", labels.data(), static_cast<int>(labels.size()), &picked, ImGui::GetContentRegionAvail().x) && picked != chosen)
				ChooseVia(uiCall, "git.base", { { "name", names[static_cast<std::size_t>(picked)] } }, [&] { SetBase(names[static_cast<std::size_t>(picked)]); });
		}
		else
		{
			ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x);
			if (ImGui::BeginCombo("##gitBase", BaseLabel(data.bases[static_cast<std::size_t>(chosen)]).c_str()))
			{
				for (const BaseCandidate& candidate : data.bases)
					if (MotionSelectable((BaseLabel(candidate) + "##" + candidate.name).c_str(), candidate.name == data.base))
						ChooseVia(uiCall, "git.base", { { "name", candidate.name } }, [&] { SetBase(candidate.name); });
				ImGui::EndCombo();
			}
		}
		const BaseCandidate& current = data.bases[static_cast<std::size_t>(chosen)];
		ImGui::Spacing();
		KeyValue(theme, "Found from", current.why);
		KeyValue(theme, "Merge-base", current.mergeBase.substr(0, 7), codeFont);
	}

	void GUI_RedSquirrelGitPlace::DrawChecks(const RedSquirrelTheme& theme, const Data& data)
	{
		const CheckOutcome& outcome = data.checkOutcome;
		const int failed = static_cast<int>(std::count_if(outcome.rules.begin(), outcome.rules.end(), [](const CheckRuleRow& row) { return row.failed; }));
		HeaderChip chip = !outcome.error.empty() ? HeaderChip{ "Not read", ChipState::Bad }
			: outcome.rules.empty() ? HeaderChip{ "No rules", ChipState::Neutral }
			: failed == 0 ? HeaderChip{ "All passed", ChipState::Ok }
			: HeaderChip{ std::to_string(failed) + " of " + std::to_string(outcome.rules.size()) + " failed", ChipState::Bad };
		if (BeginSectionCard(theme, "##gitChecks", "Checks", { chip }, icons::Checks))
		{
			if (!outcome.error.empty())
				TextColoredWrapped(ToVec4(theme.Get(Token::Error)), "%s", outcome.error.c_str());
			else
				TextDisabledWrapped(outcome.commits == 1 ? "Pull request rules on %s..%s (%d commit)." : "Pull request rules on %s..%s (%d commits).", outcome.base.c_str(), outcome.branch.c_str(), outcome.commits);
			for (const CheckRuleRow& row : outcome.rules)
			{
				ImGui::PushID(row.id.c_str());
				ImGui::TextColored(ToVec4(theme.Get(row.failed ? SeverityTone(row.severity) : Token::Success)), row.failed ? ICON_FA_XMARK : ICON_FA_CHECK);
				ImGui::SameLine();
				ImGui::PushTextWrapPos(0.0f);
				ImGui::TextUnformatted(row.title.c_str());
				ImGui::PopTextWrapPos();
				ImGui::Indent(theme.metrics.Scaled(20.0f));
				for (const std::string& message : row.messages)
					TextDisabledWrapped("%s", message.c_str());
				if (!row.citation.Empty())
					CitationLink(theme, row.citation, "rule");
				ImGui::Unindent(theme.metrics.Scaled(20.0f));
				ImGui::PopID();
			}
			for (const std::string& note : outcome.notes)
				TextDisabledWrapped(ICON_FA_CIRCLE_INFO "  %s", note.c_str());
			ImGui::Dummy(ImVec2(0.0f, 1.0f));
		}
		EndSectionCard();
	}

	void GUI_RedSquirrelGitPlace::DrawRecentBranches(const RedSquirrelTheme& theme, const Data& data, const FocusData& focus)
	{
		// The newest local branches (git lists them by date); a click focuses one, All branches opens the full page.
		if (staleFor != data.revision)
			CountStaleBranches(data);
		std::vector<const GitBranchRow*> rows;
		for (const GitBranchRow& row : data.branches)
			if (!row.remote && row.current)
				rows.push_back(&row);   // pinned on top, whatever its date
		for (const GitBranchRow& row : data.branches)
			if (!row.remote && !row.current && rows.size() < 8)
				rows.push_back(&row);
		if (BeginSectionCard(theme, "##gitRecentBranches", "Branches", { HeaderChip{ std::to_string(rows.size()), ChipState::Info }, HeaderChip{ std::to_string(staleCount) + " stale", ChipState::Neutral } }, icons::Branch))
		{
			if (rows.empty())
				EmptyState(theme, icons::Branch, "No local branches.");
			for (std::size_t index = 0; index < rows.size(); ++index)
			{
				const GitBranchRow& row = *rows[index];
				const bool focused = focus.kind != FocusKind::Repo && focus.branch == row.name;
				ImGui::PushID(row.name.c_str());
				if (index > 0)
					ImGui::Separator();
				IconLabel(theme, icons::Branch, Token::TextMuted, "");
				ImGui::SameLine();
				if (MotionSelectable(row.name.c_str(), focused))
					RedSquirrelFocusHub::Instance().SelectBranch(row.name);
				if (ImGui::IsItemHovered())
				{
					// The list can be minutes old: read ahead/behind fresh for the tooltip.
					std::string error;
					const std::vector<GitBranchRow> fresh = ReadGitBranches(root, error);
					const auto match = std::find_if(fresh.begin(), fresh.end(), [&row](const GitBranchRow& candidate) { return (candidate.name == row.name); });
					ImGui::SetTooltip("%s %s", row.name.c_str(), (match != fresh.end() ? match->track : row.track).c_str());
				}
				GuideMarkBranchRow(row.name, focused);
				if (row.current)
				{
					ImGui::SameLine();
					StateChip(theme, "checked out", ChipState::Info, icons::Ok);
				}
				if (IsMerged(row, data.divergence, data.divergenceBase))
				{
					ImGui::SameLine();
					StateChip(theme, "merged", ChipState::Neutral, icons::Ok);
				}
				else if (IsStale(row) && !row.current)
				{
					ImGui::SameLine();
					StateChip(theme, "stale", ChipState::Neutral, icons::History);
				}
				ImGui::PopID();
			}
			ImGui::Spacing();
			if (ImGui::SmallButton("All branches \xE2\x80\xBA##gitAllBranches"))
				ChooseVia(uiCall, "git.page", { { "page", "branches" } }, [&] { page = 4; });
		}
		EndSectionCard();
	}

	void GUI_RedSquirrelGitPlace::CountStaleBranches(const Data& data)
	{
		staleFor = data.revision;
		const std::vector<GitBranchRow> branches = data.branches;
		TaskHub::Instance().Submit("Git · stale branches", TaskKind::Git, [this, branches](TaskContext&)
		{
			int count = 0;
			for (const GitBranchRow& row : branches)
				if (!row.remote && !row.current && IsStale(row))
					++count;
			staleCount = count;
		});
	}

	void GUI_RedSquirrelGitPlace::DrawOverview(const RedSquirrelTheme& theme, const Data& data)
	{
		const GitOverview& overview = data.overview;
		const FocusData focus = RedSquirrelFocusHub::Instance().Snapshot();
		PageHeader(theme, ICON_FA_CODE_BRANCH, "Git", "Your branch, its base and connections. RedSquirrel reads git and never pushes.");
		if (!overview.error.empty())
		{
			TextColoredWrapped(ToVec4(theme.Get(Token::Error)), "%s", overview.error.c_str());
			TextDisabledWrapped("%s", NextStepFor(overview.error).c_str());
			return;
		}
		if (overview.repository)
			TextDisabledWrapped("%s", StandingLine(overview).c_str());
		BeginCardColumns(theme, "##gitCards");
		NextCardCell();
		if (BeginSectionCard(theme, "##gitRepository", "Branch",
			{ overview.dirty.empty() ? HeaderChip{ "Clean", ChipState::Ok, icons::Ok } : HeaderChip{ std::to_string(overview.dirty.size()) + " not committed", ChipState::Warn, icons::Uncommitted } },
			icons::Branch))
		{
			KeyValue(theme, "Repository", overview.top, codeFont);
			if (focus.kind != FocusKind::Repo)
			{
				KeyValue(theme, "Branch", focus.branch, codeFont);
				KeyValue(theme, "Commit", focus.branchSha, codeFont);
				KeyValue(theme, "Base", focus.base + " @ " + focus.baseSha, codeFont);
				KeyValue(theme, "Commits", std::to_string(focus.commits.size()) + " since the base");
				ImGui::Spacing();
				if (data.busy.rfind("checks", 0) == 0)
					ImGui::TextDisabled(ICON_FA_SPINNER "  Checking...");
				else if (PrimaryButton(theme, ICON_FA_LIST_CHECK "  Check this branch##gitCheck"))
					ChooseVia(uiCall, "git.checks.run", nlohmann::json::object(), [&] { CheckFocusBranch(); });
				ImGui::Spacing();   // the next row (Upstream) does not touch the button
			}
			else
			{
				KeyValue(theme, "Branch", overview.branch.empty() ? "Detached" : overview.branch, codeFont);
				KeyValue(theme, "Commit", overview.head, codeFont);
			}
			if (overview.upstream.empty())
				KeyValue(theme, "Upstream", "No upstream: the branch is not on the server yet.");
			else
			{
				KeyLabel(theme, "Upstream");
				StateChip(theme, (std::to_string(overview.ahead) + " ahead").c_str(), overview.ahead == 0 ? ChipState::Ok : ChipState::Info, icons::Ahead);
				ImGui::SameLine();
				StateChip(theme, (std::to_string(overview.behind) + " behind").c_str(), overview.behind == 0 ? ChipState::Ok : ChipState::Warn, icons::Behind);
				ImGui::NewLine();
			}
			if (!overview.dirty.empty())
			{
				GroupSeparator(theme);
				SectionLabel(theme, "Not committed");
				if (codeFont != nullptr)
					ImGui::PushFont(codeFont);
				for (std::size_t index = 0; index < overview.dirty.size() && index < 40; ++index)
					ImGui::TextUnformatted(overview.dirty[index].c_str());
				if (codeFont != nullptr)
					ImGui::PopFont();
				if (overview.dirty.size() > 40)
					ImGui::TextDisabled("and %zu more", overview.dirty.size() - 40);
			}
		}
		EndSectionCard();
		if (focus.kind != FocusKind::Repo && data.checkOutcome.ran && data.checkOutcome.branch == focus.branch)
		{
			NextCardCell();
			DrawChecks(theme, data);
		}
		NextCardCell();
		DrawRecentBranches(theme, data, focus);
		NextCardCell();
		int baseCommits = -1;
		for (const BaseCandidate& candidate : data.bases)
			if (candidate.name == data.base)
				baseCommits = candidate.commits;
		std::vector<HeaderChip> baseChips;
		if (baseCommits >= 0 || focus.kind != FocusKind::Repo)
		{
			const int chipCommits = (focus.kind != FocusKind::Repo ? static_cast<int>(focus.commits.size()) : baseCommits);
			baseChips.push_back({ std::to_string(chipCommits) + (chipCommits == 1 ? " commit" : " commits"), ChipState::Info });
		}
		if (BeginSectionCard(theme, "##gitBaseCard", "Base", baseChips, icons::Compare))
		{
			if (focus.kind != FocusKind::Repo)
				KeyValue(theme, "Focus base", focus.base + " @ " + focus.baseSha, codeFont);
			else
				DrawBaseChoice(theme, data);
			TextDisabledWrapped("History and PR & commit compare with it. Without a server the local main or master is used.");
		}
		EndSectionCard();
		NextCardCell();
		if (BeginSectionCard(theme, "##gitBackups", "Backup branches",
			{ overview.backups.empty() ? HeaderChip{ "None", ChipState::Neutral } : HeaderChip{ std::to_string(overview.backups.size()), ChipState::Info } }, icons::Backup))
		{
			if (overview.backups.empty())
				EmptyState(theme, icons::Backup, "None. Update branch makes one before it changes anything.");
			for (const std::string& backup : overview.backups)
			{
				IconLabel(theme, icons::Backup, Token::Warning, "");
				ImGui::SameLine();
				KeyValue(theme, "Backup", backup, codeFont);
			}
			if (!overview.backups.empty() && SecondaryButton(theme, "Show in Branches"))
				ChooseVia(uiCall, "git.page", { { "page", "branches" } }, [&] { page = 4; });
		}
		EndSectionCard();
		NextCardCell();
		if (BeginSectionCard(theme, "##gitConnections", "Connections", {}, icons::Connection))
			DrawConnections(theme, data);
		EndSectionCard();
		EndCardColumns();
	}

	void GUI_RedSquirrelGitPlace::DrawCommit(const RedSquirrelTheme& theme, const Data& data)
	{
		const std::string title = data.commitHash.empty() ? std::string("Commit") : "Commit " + data.commitHash.substr(0, 7);
		if (!BeginSectionCard(theme, "##gitCommitCard", title.c_str(), {}, icons::Commit))
		{
			EndSectionCard();
			return;
		}
		if (data.commitHash.empty())
		{
			EmptyState(theme, icons::History, "Pick a commit to see what it changed.");
			EndSectionCard();
			return;
		}
		if (SecondaryButton(theme, ICON_FA_COPY " Copy hash"))
			ImGui::SetClipboardText(data.commitHash.c_str());
		ImGui::SameLine();
		ImGui::AlignTextToFramePadding();
		ImGui::PushStyleColor(ImGuiCol_Text, ToVec4(theme.Get(Token::TextMuted)));
		ImGui::TextUnformatted(data.commitHash.substr(0, 12).c_str());
		ImGui::PopStyleColor();
		{
			// The Agent card as one row of the commit header: the message and the patch of each file; Small cuts a long patch, Large keeps more.
			const AgentCopyRequest request = AgentCopyForCommit(data.commitHash);
			AgentCardOptions agentCard = AgentCardPage("git", request.cacheId, [request] { return request.arguments; });
			agentCard.layout = AgentCardLayout::Row;
			agentCard.uiCall = uiCall;
			agentCard.saveName = "commit-" + data.commitHash.substr(0, 12);
			AgentCard(theme, "##commitAgent", agentCard);
		}
		GroupSeparator(theme);
		if (codeFont != nullptr)
			ImGui::PushFont(codeFont);
		const char* text = data.commitText.c_str();
		const char* end = text + data.commitText.size();
		int shown = 0;
		while (text < end && shown < 4000)
		{
			const char* lineEnd = static_cast<const char*>(std::memchr(text, '\n', static_cast<std::size_t>(end - text)));
			if (lineEnd == nullptr)
				lineEnd = end;
			const std::string line(text, lineEnd);
			const Token tone = LineTone(line);
			if (theme.Crisp() && (tone == Token::Success || tone == Token::Error || tone == Token::Info))
			{
				// The crisp look tints the whole line, so an added and a removed line differ by more than the colour of their letters.
				const ImVec2 at = ImGui::GetCursorScreenPos();
				const Rgba tint = tone == Token::Success ? theme.Get(Token::DiffAdd) : tone == Token::Error ? theme.Get(Token::DiffRemove)
					: Mix(theme.Get(Token::Surface1), theme.Get(Token::Info), 0.14f);
				ImGui::GetWindowDrawList()->AddRectFilled(ImVec2(at.x - theme.metrics.Space(1), at.y),
					ImVec2(at.x + ImGui::GetContentRegionAvail().x, at.y + ImGui::GetTextLineHeightWithSpacing()), ToU32(tint));
			}
			ImGui::PushStyleColor(ImGuiCol_Text, ToVec4(theme.Get(tone)));
			ImGui::TextUnformatted(line.empty() ? " " : line.c_str());
			ImGui::PopStyleColor();
			text = lineEnd + 1;
			++shown;
		}
		if (codeFont != nullptr)
			ImGui::PopFont();
		EndSectionCard();
	}

	void GUI_RedSquirrelGitPlace::DrawHistory(const RedSquirrelTheme& theme, const Data& data)
	{
		PageHeader(theme, ICON_FA_CLOCK_ROTATE_LEFT, "History", "Commits since the base. Pick one for its diff.");
		const FocusData focus = RedSquirrelFocusHub::Instance().Snapshot();
		const bool focused = focus.kind != FocusKind::Repo;
		const std::string baseName = focused ? focus.base : data.base;
		const float listWidth = (std::max)(theme.metrics.Scaled(360.0f), ImGui::GetContentRegionAvail().x * 0.5f);
		BeginSplitPane(theme, "##gitHistorySplit", listWidth);
		{
			// One toolbar row: what the list covers (the raw range in the tooltip), the filter, and the two options as toggle chips.
			{
				const Metrics& metrics = theme.metrics;
				const std::string range = (baseName.empty() ? std::string("(no base)") : baseName) + ".." + (focused ? focus.branch : std::string("HEAD"));
				const std::string since = baseName.empty() ? std::string("No base") : "Since " + baseName;
				const float gap = metrics.Space(2);
				const float chipPad = metrics.Scaled(26.0f);
				const char* const firstParentLabel = ICON_FA_CODE_BRANCH "  First parent";
				const char* const noMergesLabel = ICON_FA_CODE_MERGE "  No merges";
				const float chipsWidth = ImGui::CalcTextSize(firstParentLabel).x + ImGui::CalcTextSize(noMergesLabel).x + chipPad * 2.0f + gap;
				const float sinceWidth = ImGui::CalcTextSize(since.c_str()).x;
				// Narrow list: the range label takes its own line, so the filter keeps a usable width.
				const bool labelAbove = (ImGui::GetContentRegionAvail().x < sinceWidth + chipsWidth + metrics.Scaled(180.0f) + gap * 2.0f);
				ImGui::AlignTextToFramePadding();
				ImGui::PushStyleColor(ImGuiCol_Text, ToVec4(theme.Get(Token::TextMuted)));
				ImGui::TextUnformatted(since.c_str());
				ImGui::PopStyleColor();
				if (ImGui::IsItemHovered())
					ImGui::SetTooltip("%s", range.c_str());
				if (!labelAbove)
					ImGui::SameLine(0.0f, gap);
				ImGui::SetNextItemWidth((std::max)(metrics.Scaled(80.0f), ImGui::GetContentRegionAvail().x - chipsWidth - gap));
				ImGui::InputTextWithHint("##historyFilter", ICON_FA_MAGNIFYING_GLASS "  Filter", historyText, sizeof(historyText));
				const auto toggle = [&](const char* label, const char* id, bool& value)
				{
					PillStyle style = value ? TintedPill(theme, Token::Accent, 0.22f) : TintedPill(theme, Token::TextSecondary, 0.0f);
					style.plainText = !value;
					style.outline = value;
					if (DrawPill(theme, (std::string(label) + id).c_str(), style, ImGui::CalcTextSize(label).x + chipPad))
						value = !value;
				};
				ImGui::SameLine(0.0f, gap);
				toggle(firstParentLabel, "##historyFirstParent", firstParent);
				ImGui::SameLine(0.0f, gap);
				toggle(noMergesLabel, "##historyNoMerges", noMerges);
			}
			if (!data.historyError.empty())
			{
				TextColoredWrapped(ToVec4(theme.Get(Token::Error)), "%s", data.historyError.c_str());
				TextDisabledWrapped("%s", NextStepFor(data.historyError).c_str());
			}
			else if (!focused && !HistoryRead(data))
			{
				// Not read yet (or read again for a new filter): say so, instead of "No commits match" for a moment.
				// After 20 s the block says what git is busy with and offers Retry (the same history read, asked for again).
				WaitingSpec waiting;
				waiting.key = "gitHistoryWait";
				waiting.what = "Reading the history";
				waiting.lines = 4;
				if (!data.busy.empty())
				{
					waiting.reason = (data.busy == "history" ? std::string("Git still reading the history") : "Git is busy: " + data.busy);
					std::lock_guard<std::mutex> lock(shared->mutex);
					waiting.task = shared->task;
				}
				if (WaitingBlock(theme, waiting))
					historyFor.clear();   // the page asks for the history again in its next frame (once git is free)
			}
			else if (focused ? focus.commits.empty() : data.history.empty())
				EmptyState(theme, icons::History, baseName.empty() ? "No base: pick one on Overview." : "No commits of this branch match.");
			GroupSeparator(theme);
			char count[32];
			std::snprintf(count, sizeof(count), "%zu", focused ? focus.commits.size() : data.history.size());
			if (BeginSectionCard(theme, "##gitCommitsCard", "Commits",
					{ HeaderChip{ count, (focused ? focus.commits.empty() : data.history.empty()) ? ChipState::Neutral : ChipState::Info } }, icons::History))
			{
				std::vector<GitLogEntry> entries = data.history;
				if (focused)
				{
					entries.clear();
					for (const FocusCommit& commit : focus.commits)
					{
						GitLogEntry entry;
						entry.hash = commit.sha;
						entry.shortHash = commit.sha;
						entry.subject = commit.subject;
						entries.push_back(entry);
					}
				}
				// Compact rows: the subject is cut with an ellipsis before two fixed right columns, a short age and the author (only when
				// it is not the author of the row above); the full subject, hash, author and date are in the hover.
				const long long nowSeconds = std::chrono::duration_cast<std::chrono::seconds>(std::chrono::system_clock::now().time_since_epoch()).count();
				const float spacing = ImGui::GetStyle().ItemSpacing.x;
				const float copyWidth = ImGui::GetTextLineHeight() * 1.6f + spacing;   // the row-height Copy to agent sits at the right end
				const float ageColumn = ImGui::CalcTextSize("00 mo ago").x;
				const float authorColumn = (std::min)(theme.metrics.Scaled(110.0f), ImGui::GetContentRegionAvail().x * 0.22f);
				// More than 200 rows: only the rows in view are drawn (ClippedRows). Up to 200, every row as before.
				const auto drawCommitRow = [&](std::size_t index)
				{
					const GitLogEntry& entry = entries[index];
					ImGui::PushID(entry.hash.c_str());
					IconLabel(theme, entry.merge ? icons::Merge : icons::Commit, Token::TextMuted, "");
					ImGui::SameLine();
					const bool picked = !entry.hash.empty() && (wantedCommit.empty() ? data.commitHash : wantedCommit).rfind(entry.hash, 0) == 0;
					const float rowStart = ImGui::GetCursorPosX();
					const float subjectWidth = (std::max)(theme.metrics.Scaled(60.0f),
						ImGui::GetContentRegionAvail().x - copyWidth - ageColumn - authorColumn - spacing * 3.0f);
					const std::string shownSubject = FitToWidth(entry.subject, subjectWidth - ImGui::GetStyle().FramePadding.x * 2.0f);
					if (MotionSelectable((shownSubject + "##commit").c_str(), picked, 0, ImVec2(subjectWidth, 0.0f)))
						ChooseVia(uiCall, "git.history.show", { { "commit", entry.hash } }, [&] { ShowCommit(entry.hash); });
					if (ImGui::IsItemHovered() && !entry.hash.empty())
					{
						std::string detail = entry.subject + "\n" + entry.hash;
						if (!entry.author.empty() || !entry.date.empty())
							detail += "\n" + entry.author + (entry.author.empty() || entry.date.empty() ? "" : "  \xC2\xB7  ") + entry.date + (entry.merge ? "  \xC2\xB7  merge" : "");
						ImGui::SetTooltip("%s", detail.c_str());
					}
					const std::string age = entry.when > 0 ? ShortAge(entry.when, nowSeconds) : entry.date;
					ImGui::SameLine(rowStart + subjectWidth + spacing);
					ImGui::TextDisabled("%s", age.c_str());
					ImGui::SameLine(rowStart + subjectWidth + spacing * 2.0f + ageColumn);
					// The author only where it differs from the row above: read from that row, not carried along, so it is
					// right for the first row in view too.
					const bool sameAuthor = (index > 0 && entries[index - 1].author == entry.author);
					ImGui::TextDisabled("%s", sameAuthor ? "" : FitToWidth(entry.author, authorColumn).c_str());
					if (!sameAuthor && ImGui::IsItemHovered())
						ImGui::SetTooltip("%s", entry.author.c_str());
					if (!entry.hash.empty())
					{
						ImGui::SameLine(rowStart + subjectWidth + spacing * 3.0f + ageColumn + authorColumn);
						const AgentCopyRequest request = AgentCopyForCommit(entry.hash);
						RowCopyToAgent(theme, "##rowAgent", request);
					}
					ImGui::PopID();
				};
				ClippedRows(entries.size(), drawCommitRow);
				ImGui::Dummy(ImVec2(0.0f, 1.0f));   // an empty card still grows its parent
			}
			EndSectionCard();
		}
		SplitPaneNext(theme);
		DrawCommit(theme, data);
		EndSplitPane();
	}

	void GUI_RedSquirrelGitPlace::DrawFocusCommits(const RedSquirrelTheme& theme, const FocusData& focus)
	{
		if (focus.kind == FocusKind::Repo)
		{
			EmptyState(theme, icons::Branch, "Pick a branch to see its commits.");
			return;
		}
		char count[32];
		std::snprintf(count, sizeof(count), "%zu", focus.commits.size());
		if (BeginSectionCard(theme, "##gitFocusCommits", ("Commits of " + focus.branch).c_str(),
				{ HeaderChip{ count, focus.commits.empty() ? ChipState::Neutral : ChipState::Info } }, icons::History))
		{
			if (focus.commits.empty())
				TextDisabledWrapped("No commits of its own on this branch yet (compared with %s @ %s).", focus.base.c_str(), focus.baseSha.c_str());
			for (const FocusCommit& commit : focus.commits)
			{
				IconLabel(theme, icons::Commit, Token::TextMuted, "");
				ImGui::SameLine();
				ImGui::TextDisabled("%s", commit.sha.c_str());
				ImGui::SameLine();
				{
					// Cut with an ellipsis before the Copy to agent button, so a long subject does not push the card wider.
					const float room = ImGui::GetContentRegionAvail().x - ImGui::GetTextLineHeight() * 1.6f - ImGui::GetStyle().ItemSpacing.x * 2.0f;
					ImGui::TextUnformatted(FitToWidth(commit.subject, (std::max)(theme.metrics.Scaled(60.0f), room)).c_str());
					if (ImGui::IsItemHovered())
						ImGui::SetTooltip("%s\n%s", commit.subject.c_str(), commit.sha.c_str());
				}
				ImGui::SameLine();
				ImGui::PushID(commit.sha.c_str());
				const AgentCopyRequest request = AgentCopyForCommit(commit.sha);
				RowCopyToAgent(theme, "##focusRowAgent", request);
				ImGui::PopID();
			}
			ImGui::Dummy(ImVec2(0.0f, 1.0f));
		}
		EndSectionCard();
	}

	void GUI_RedSquirrelGitPlace::DrawBranches(const RedSquirrelTheme& theme, const Data& data)
	{
		PageHeader(theme, ICON_FA_CODE_BRANCH, "Branches", "Pick a branch to focus it: every page then follows it. Only a local backup/ branch can be deleted here, "
			"after a confirm; a remote branch never is, and nothing is pushed.");
		if (!data.branchesError.empty())
		{
			TextColoredWrapped(ToVec4(theme.Get(Token::Error)), "%s", data.branchesError.c_str());
			TextDisabledWrapped("%s", NextStepFor(data.branchesError).c_str());
		}
		const FocusData focus = RedSquirrelFocusHub::Instance().Snapshot();
		const std::string base = data.divergenceBase.empty() ? std::string("origin/master") : data.divergenceBase;
		BeginSplitPane(theme, "##gitBranchSplit", (std::max)(theme.metrics.Scaled(560.0f), ImGui::GetContentRegionAvail().x * 0.6f));
		ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x);
		ImGui::InputTextWithHint("##branchFilter", ICON_FA_MAGNIFYING_GLASS "  Filter branches", branchFilter, sizeof(branchFilter));
		const bool filtering = (branchFilter[0] != '\0');
		for (const bool remote : { false, true })
		{
			// The checked-out branch first, then the rest.
			std::vector<const GitBranchRow*> rows;
			for (const GitBranchRow& row : data.branches)
				if (row.remote == remote && row.current && ContainsNoCase(row.name, branchFilter))
					rows.push_back(&row);
			const std::ptrdiff_t others = static_cast<std::ptrdiff_t>(rows.size());
			for (const GitBranchRow& row : data.branches)
				if (row.remote == remote && !row.current && ContainsNoCase(row.name, branchFilter))
					rows.push_back(&row);
			// By name, so a branch is always where you look for it (git's order is by date, and equal dates shuffle).
			std::stable_sort(rows.begin() + others, rows.end(),
				[](const GitBranchRow* left, const GitBranchRow* right) { return left->name < right->name; });
			const bool card = BeginSectionCard(theme, remote ? "##gitRemoteCard" : "##gitLocalCard", remote ? "Remote" : "Local",
				{ HeaderChip{ std::to_string(rows.size()), ChipState::Info } }, remote ? icons::Remote : icons::Local);
			if (!card || !ImGui::BeginTable(remote ? "##gitRemote" : "##gitLocal", 4, ImGuiTableFlags_RowBg | ImGuiTableFlags_SizingStretchProp | ImGuiTableFlags_BordersInnerH))
			{
				EndSectionCard();
				continue;
			}
			ImGui::TableSetupColumn("Branch", ImGuiTableColumnFlags_WidthStretch, 4.0f);
			ImGui::TableSetupColumn(remote ? "" : ("vs " + base).c_str(), ImGuiTableColumnFlags_WidthStretch, 2.0f);
			ImGui::TableSetupColumn("Commit", ImGuiTableColumnFlags_WidthStretch, 1.0f);
			ImGui::TableSetupColumn("Last change", ImGuiTableColumnFlags_WidthStretch, 1.4f);
			ImGui::TableHeadersRow();
			// More than 200 rows: only the rows in view are drawn (ClippedRows). Up to 200, every row as before.
			const auto drawBranchRow = [&](std::size_t index)
			{
				const GitBranchRow* rowPointer = rows[index];
				const GitBranchRow& row = *rowPointer;
				const bool focused = focus.kind != FocusKind::Repo && focus.branch == row.name;
				ImGui::PushID(row.name.c_str());
				ImGui::TableNextRow();
				if (row.backup)
					ImGui::TableSetBgColor(ImGuiTableBgTarget_RowBg0, ToU32(Mix(theme.Get(Token::Surface1), theme.Get(Token::Warning), 0.16f)));
				ImGui::TableNextColumn();
				IconLabel(theme, row.backup ? icons::Backup : icons::Branch, row.backup ? Token::Warning : Token::TextMuted, "");
				ImGui::SameLine();
				if (MotionSelectable(row.name.c_str(), focused, ImGuiSelectableFlags_SpanAllColumns | ImGuiSelectableFlags_AllowOverlap))
					RedSquirrelFocusHub::Instance().SelectBranch(row.name);
				GuideMarkBranchRow(row.name, focused);
				if (row.current)
				{
					ImGui::SameLine();
					StateChip(theme, "checked out", ChipState::Info, icons::Ok);
				}
				if (row.backup)
				{
					ImGui::SameLine();
					StateChip(theme, "backup", ChipState::Warn, icons::Backup);
				}
				if (IsMerged(row, data.divergence, data.divergenceBase))
				{
					ImGui::SameLine();
					StateChip(theme, "merged", ChipState::Neutral, icons::Ok);
					if (ImGui::IsItemHovered())
						ImGui::SetTooltip("Every commit of this branch is already on %s.", data.divergenceBase.c_str());
				}
				if (IsStale(row) && !row.current)
				{
					ImGui::SameLine();
					StateChip(theme, "stale", ChipState::Neutral, icons::History);
					if (ImGui::IsItemHovered())
						ImGui::SetTooltip("Last change %s.", row.when.c_str());
				}
				ImGui::TableNextColumn();
				const auto divergence = data.divergence.find(row.name);
				if (!remote && divergence != data.divergence.end())
					ImGui::TextDisabled("%d ahead, %d behind", divergence->second.first, divergence->second.second);
				ImGui::TableNextColumn();
				if (codeFont != nullptr)
					ImGui::PushFont(codeFont);
				ImGui::TextUnformatted(row.commit.c_str());
				if (codeFont != nullptr)
					ImGui::PopFont();
				ImGui::TableNextColumn();
				ImGui::TextDisabled("%s", row.when.c_str());
				if (!remote)
				{
					// The pull request prompt of this branch, as on the PR pages.
					ImGui::SameLine();
					const AgentCopyRequest request = AgentCopyForBranch(row.name);
					RowCopyToAgent(theme, "##branchAgent", request);
				}
				if (row.backup && !row.current)
				{
					ImGui::SameLine();
					if (confirmDelete != row.name)
					{
						if (SecondaryButton(theme, ICON_FA_TRASH " Delete"))
							ChooseVia(uiCall, "git.branch.delete", { { "name", row.name } }, [&] { AskDelete(row.name); });
					}
					else
					{
						TextColoredWrapped(ToVec4(theme.Get(Token::Warning)), "Delete the local branch %s at %s? %s", row.name.c_str(), row.commit.c_str(),
							row.unique > 0 ? (std::to_string(row.unique) + (row.unique == 1 ? " commit is" : " commits are") + " on no other branch: after this only the reflog has "
								+ (row.unique == 1 ? "it." : "them.")).c_str() : row.unique == 0 ? "Every commit of it is on another branch too." : "");
						if (PrimaryButton(theme, "Confirm delete"))
							ChooseVia(uiCall, "git.branch.delete", { { "name", row.name }, { "confirm", "yes" } }, [&] { ConfirmDelete(row.name); });
						ImGui::SameLine();
						if (SecondaryButton(theme, "Keep it"))
							confirmDelete.clear();
					}
				}
				ImGui::PopID();
			};
			ClippedRows(rows.size(), drawBranchRow);
			ImGui::EndTable();
			if (rows.empty() && filtering)
				ImGui::TextDisabled("No %s branch matches \"%s\".", remote ? "remote" : "local", branchFilter);
			EndSectionCard();
			ImGui::Dummy(ImVec2(0.0f, theme.metrics.Space(2)));
		}
		SplitPaneNext(theme);
		DrawFocusCommits(theme, focus);
		EndSplitPane();
	}

	void GUI_RedSquirrelGitPlace::Draw(const RedSquirrelTheme& theme)
	{
		Data data = Snapshot();
		{
			// A read cancelled in Activity before it ran never reports back: the place is free again.
			std::lock_guard<std::mutex> lock(shared->mutex);
			if (!shared->data.busy.empty() && !TaskActive(shared->task))
			{
				shared->data.busy.clear();
				shared->queue.Idle();
			}
		}
		StartNext();
		if (!root.empty() && focusOpenedFor != root)
		{
			// The hub follows the repository this place shows, also when it was chosen without an Open event.
			focusOpenedFor = root;
			if (RedSquirrelFocusHub::Instance().Snapshot().repoRoot.lexically_normal() != root.lexically_normal())
				RedSquirrelFocusHub::Instance().OpenRepository(root);
		}
		if (!root.empty() && !data.loaded && data.busy.empty())
		{
			Refresh();
			data = Snapshot();
		}
		if (data.loaded && data.base != announcedBase)
		{
			announcedBase = data.base;
			if (baseChanged)
				baseChanged(data.base);
		}
		PumpCommit();
		if (page == 3 && data.loaded && data.busy.empty())
		{
			const std::string key = data.base + "|" + historyText + "|" + (firstParent ? "1" : "0") + (noMerges ? "1" : "0");
			if (key != historyFor)
				LoadHistory();
		}

		{
			// Guide me: opening the place, or moving to another page of it, is the event "git.page.opened" (the PR & commit page is "changes").
			static const char* const eventPages[] = { "overview", "update", "changes", "history", "branches" };
			const int frame = ImGui::GetFrameCount();
			if (page != announcedPage || frame > lastDrawFrame + 1)
				GuideEventBus::Instance().Emit("git.page.opened", { { "page", eventPages[(std::clamp)(page, 0, 4)] } });
			announcedPage = page;
			lastDrawFrame = frame;
		}
		// Over the whole work area right of the rail, like Tests: a page of its own, not a tab in a dock node.
		const ImGuiViewport* viewport = ImGui::GetMainViewport();
		ImGui::SetNextWindowPos(viewport->WorkPos, ImGuiCond_Always);
		ImGui::SetNextWindowSize(viewport->WorkSize, ImGuiCond_Always);
		ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(theme.metrics.Scaled(20.0f), theme.metrics.Scaled(12.0f)));
		const ImGuiWindowFlags flags = ImGuiWindowFlags_NoDocking | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoCollapse
			| ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoBringToFrontOnFocus;
		const bool shownNow = ImGui::Begin(ICON_FA_CODE_BRANCH "  Git###RedSquirrel/Git", nullptr, flags);
		ImGui::PopStyleVar();
		if (std::exchange(focusNext, false) || !ImGui::IsPopupOpen("", ImGuiPopupFlags_AnyPopupId))
			ImGui::BringWindowToDisplayFront(ImGui::GetCurrentWindow());
		if (!shownNow)
		{
			ImGui::End();
			return;
		}
		{
			const StyleScope style(theme);   // popped before End: the window's style stack must match at End
			ImGui::Dummy(ImVec2(0.0f, theme.metrics.Space(1)));
			// PR & commit (page 2) is no tab: Overview checks the focus branch. The tabs are the other four pages.
			static const char* const pages[] = { ICON_FA_HOUSE "  Overview", ICON_FA_CODE_MERGE "  Update branch", ICON_FA_CLOCK_ROTATE_LEFT "  History",
				ICON_FA_CODE_BRANCH "  Branches" };
			static const int pageOfTab[] = { 0, 1, 3, 4 };
			int tab = 0;
			for (int index = 0; index < 4; ++index)
				if (pageOfTab[index] == page)
					tab = index;
			int pickedTab = tab;
			if (SegmentedControl(theme, "##gitPage", pages, 4, &pickedTab, theme.metrics.Scaled(640.0f)) && pickedTab != tab)
			{
				const int pickedPage = pageOfTab[(std::clamp)(pickedTab, 0, 3)];
				ChooseVia(uiCall, "git.page", { { "page", PageNames()[static_cast<std::size_t>(pickedPage)] } }, [&] { page = pickedPage; });
			}
			// The one fetch control of the app, with its status on the same line: last fetched, running, or failed. Without a remote
			// there is nothing to fetch, so the button only reads the repository again.
			ImGui::SameLine();
			if (data.fetching)
			{
				if (SecondaryButton(theme, ICON_FA_STOP "  Stop##gitFetch"))
					StopFetch();
				ImGui::SameLine();
				ImGui::SetCursorPosY(ImGui::GetCursorPosY() + (ImGui::GetFrameHeight() - theme.metrics.Scaled(20.0f)) * 0.5f);   // the chip is lower than a button: centre it on the button's line
				StateChip(theme, "fetching...", ChipState::Info, icons::Sync);
			}
			else
			{
				const bool hasRemote = !data.overview.remotes.empty();
				if (SecondaryButton(theme, hasRemote ? ICON_FA_ROTATE "  Fetch##gitFetch" : ICON_FA_ROTATE "  Refresh##gitFetch"))
				{
					if (hasRemote)
						ChooseVia(uiCall, "git.fetch", nlohmann::json::object(), [&] { Fetch(); });
					else
						Refresh();
				}
				if (ImGui::IsItemHovered())
					ImGui::SetTooltip("%s", hasRemote ? "Downloads the server's branches; your files and branches stay as they are." : "Reads the repository again.");
				if (hasRemote)
				{
					ImGui::SameLine();
					ImGui::SetCursorPosY(ImGui::GetCursorPosY() + (ImGui::GetFrameHeight() - theme.metrics.Scaled(20.0f)) * 0.5f);
					const bool failed = !data.noticeOk && data.notice.rfind("Fetch: ", 0) == 0;
					const bool fetched = !data.overview.lastFetch.empty();
					StateChip(theme, failed ? "fetch failed" : fetched ? ("fetched " + data.overview.lastFetch).c_str() : "never fetched",
						failed ? ChipState::Warn : fetched ? ChipState::Ok : ChipState::Neutral, icons::Sync);
					if (ImGui::IsItemHovered())
					{
						if (failed)
							ImGui::SetTooltip("%s\nNothing on this PC changed. Offline? Check the network or VPN. Sign-in? Run git fetch once in a terminal so your credential manager signs in.", data.notice.c_str());
						else if (fetched)
							ImGui::SetTooltip("The last fetch ended %s (from .git/FETCH_HEAD). Fetch again to see newer server commits.", data.overview.lastFetch.c_str());
						else
							ImGui::SetTooltip("This repository was never fetched here: the server's branches shown may be old.");
					}
				}
			}
			if (!data.busy.empty())
			{
				ImGui::SameLine();
				ImGui::AlignTextToFramePadding();   // on the line of the buttons, not above them
				const ImVec4 mutedBusy = ToVec4(theme.Get(Token::TextMuted));
				FittedText(std::string(ICON_FA_SPINNER "  Reading: ") + data.busy, ImGui::GetContentRegionAvail().x, &mutedBusy);
			}
			{
				std::string waiting;
				std::size_t waitingCount = 0;
				{
					std::lock_guard<std::mutex> lock(shared->mutex);
					waitingCount = shared->queue.Size();
					if (waitingCount > 0)
						waiting = shared->queue.Waiting().front().title;
				}
				if (waitingCount > 0)
				{
					ImGui::SameLine();
					if (waitingCount == 1)
						ImGui::TextDisabled(ICON_FA_HOURGLASS_HALF "  Waiting for %s: %s", data.busy.empty() ? "a free slot" : data.busy.c_str(), waiting.c_str());
					else
						ImGui::TextDisabled(ICON_FA_HOURGLASS_HALF "  Waiting for %s: %s and %d more", data.busy.empty() ? "a free slot" : data.busy.c_str(), waiting.c_str(), static_cast<int>(waitingCount) - 1);
				}
				if (!refusal.empty() && ImGui::GetTime() - refusalAt < 8.0)
					TextColoredWrapped(ToVec4(theme.Get(Token::Error)), "%s", refusal.c_str());
			}
			if (!data.notice.empty())
				TextColoredWrapped(ToVec4(theme.Get(data.noticeOk ? Token::Success : Token::Error)), "%s", data.notice.c_str());
			ImGui::Dummy(ImVec2(0.0f, theme.metrics.Space(2)));
			if (root.empty())
				TextDisabledWrapped("Open a repository to see its git.");
			else if (page == 2)
			{
				// The team's pull request rules on the branch's commits; the engine, its runs and exports belong to the Tests place.
				if (drawCommitChecks)
					drawCommitChecks(theme);
			}
			else if (ImGui::BeginChild("##gitPageBody", ImVec2(0.0f, 0.0f)))
			{
				if (page == 0)
					DrawOverview(theme, data);
				else if (page == 1)
				{
					if (branch.empty() && !replay.Busy())
					{
						PageHeader(theme, ICON_FA_ROTATE, "Update branch", "Replays your commits onto the latest main branch when it moved underneath your branch.");
						EmptyState(theme, icons::Branch, "Check out your own branch: Update branch replays its commits onto the latest main branch when that moved underneath it.");
					}
					else
					{
						// What will happen, before the steps below: how far the branch is from the base, read from the divergence of the Branches page.
						const auto spread = data.divergence.find(branch);
						if (spread != data.divergence.end() && !data.divergenceBase.empty() && !replay.Busy())
						{
							const int own = spread->second.first;
							const int incoming = spread->second.second;
							if (incoming == 0)
								TextDisabledWrapped("Nothing to bring in: %s has no commit that %s lacks.", data.divergenceBase.c_str(), branch.c_str());
							else
								TextDisabledWrapped("Would bring in %d %s of %s and replay your %d %s on top; a backup branch is made first. Fetch first to see the server's latest.",
									incoming, incoming == 1 ? "commit" : "commits", data.divergenceBase.c_str(), own, own == 1 ? "commit" : "commits");
						}
						replay.Draw(theme, branch);
					}
				}
				else if (page == 3)
					DrawHistory(theme, data);
				else
					DrawBranches(theme, data);
				ImGui::Dummy(ImVec2(0.0f, theme.metrics.Space(4)));
				ImGui::EndChild();
			}
			else
				ImGui::EndChild();
		}
		ImGui::End();
	}
}

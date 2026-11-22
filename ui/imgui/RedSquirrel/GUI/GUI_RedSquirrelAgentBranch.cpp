#include "GUI_RedSquirrelAgentBranch.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <cctype>
#include <chrono>
#include <map>
#include <memory>
#include <mutex>
#include <set>
#include <utility>
#include <vector>

#include "GUI_RedSquirrelAgentSend.h"
#include "GUI_RedSquirrelBlocks.h"
#include "GUI_RedSquirrelWidgets.h"
#include "IconsFontAwesome7.h"
#include "RedSquirrelAgentBranch.h"
#include "RedSquirrelPaths.h"
#include "RedSquirrelTaskHub.h"
#include "imgui.h"

namespace redsquirrel
{
	namespace
	{
		// One job as the UI holds it. Everything but `busy` is guarded by Store::lock; git never runs under the lock.
		struct JobSlot
		{
			AgentJobRecord record;
			std::shared_ptr<JobCore> core;
			std::vector<AgentTaskStep> steps;   // the scripted plan (the Task executor of this build)
			std::vector<std::string> stepTitles;
			AgentBranchFacts facts;
			AgentUserState userBefore;
			bool userUnchanged = true;
			bool underAppData = false;
			bool insideRepo = false;
			std::map<std::string, std::string> patches;   // sha -> git show, read when a card's Diff is opened
			std::set<std::string> patchAsked;
			std::string notice;
			bool noticeError = false;
			bool hasConflict = false;
			AgentRewriteOutcome conflict;
			std::size_t conflictFor = 0;
			AgentBranchDriver driver;   // the Jobs place drives the steps; the confirm card calls it
			std::atomic<bool> busy{ false };
		};

		struct Store
		{
			std::mutex lock;
			std::mutex saveLock;
			std::vector<std::shared_ptr<JobSlot>> jobs;   // oldest first
			std::size_t selected = 0;
			std::filesystem::path repoRoot;
			std::filesystem::path dataFolder;
			std::function<void()> openGit;
			std::function<bool(const std::string&)> isLive;   // a job of this process still works (never marked stopped at load)
			std::string refusal;
			std::string loadedFor;
		};

		Store& Shared()
		{
			static Store store;
			return store;
		}

		struct OpResult
		{
			std::string notice;
			bool error = false;
			bool hasConflict = false;
			AgentRewriteOutcome conflict;
			std::size_t conflictFor = 0;
		};

		std::int64_t Now()
		{
			return std::chrono::duration_cast<std::chrono::seconds>(std::chrono::system_clock::now().time_since_epoch()).count();
		}

		SubmitOptions BackgroundLane()
		{
			SubmitOptions options;
			options.lane = TaskLane::Background;
			return options;
		}

		// A read the person waits for (the diff of a commit they opened): ahead of index runs and housekeeping.
		SubmitOptions InteractiveLane()
		{
			SubmitOptions options;
			options.lane = TaskLane::Interactive;
			return options;
		}

		void SaveAsync(const std::shared_ptr<JobSlot>& slot)
		{
			TaskHub::Instance().Submit("Agent job record", TaskKind::Git, [slot](TaskContext&)
				{
					Store& store = Shared();
					AgentJobRecord latest;
					std::filesystem::path data;
					{
						std::lock_guard<std::mutex> guard(store.lock);
						latest = slot->record;
						data = store.dataFolder;
					}
					std::string error;
					std::lock_guard<std::mutex> saving(store.saveLock);
					AgentSaveRecord(data, latest, error);   // the next change saves again; a failure shows nowhere else, the review stays in memory
				}, BackgroundLane());
		}

		// What a git call leaves behind: the record, the branch facts, whether the person's folder is as it was.
		void Finish(const std::shared_ptr<JobSlot>& slot, AgentJobRecord& work, const OpResult& result)
		{
			const AgentBranchFacts facts = AgentReadFacts(work);
			const AgentUserState now = AgentReadUserState(FromUtf8(work.repoRoot));
			{
				std::lock_guard<std::mutex> guard(Shared().lock);
				slot->record = work;
				slot->facts = facts;
				slot->userUnchanged = (!slot->userBefore.Valid() || now == slot->userBefore);
				slot->notice = result.notice;
				slot->noticeError = result.error;
				slot->hasConflict = result.hasConflict;
				slot->conflict = result.conflict;
				slot->conflictFor = result.conflictFor;
			}
			SaveAsync(slot);
			slot->busy = false;
		}

		// A review change that needs git: on the Background lane, one at a time per job.
		void SubmitOp(const std::shared_ptr<JobSlot>& slot, const char* title, std::function<OpResult(AgentJobRecord&)> op)
		{
			if (slot->busy.exchange(true))
				return;
			TaskHub::Instance().Submit(title, TaskKind::Git, [slot, op](TaskContext&)
				{
					AgentJobRecord work;
					{
						std::lock_guard<std::mutex> guard(Shared().lock);
						work = slot->record;
					}
					const OpResult result = op(work);
					Finish(slot, work, result);
				}, BackgroundLane());
		}

		std::shared_ptr<JobSlot> SlotNamed(const std::string& name)
		{
			Store& store = Shared();
			std::lock_guard<std::mutex> guard(store.lock);
			for (const std::shared_ptr<JobSlot>& slot : store.jobs)
				if (slot->record.Name() == name)
					return slot;
			return nullptr;
		}

		std::shared_ptr<JobSlot> Selected()
		{
			Store& store = Shared();
			std::lock_guard<std::mutex> guard(store.lock);
			if (store.jobs.empty())
				return nullptr;
			return store.jobs[(std::min)(store.selected, store.jobs.size() - 1)];
		}

		std::string ShortSha(const std::string& sha)
		{
			return sha.substr(0, 7);
		}

		std::string Plural(int count, const char* one, const char* many)
		{
			return std::to_string(count) + " " + (count == 1 ? one : many);
		}

		// The editor of a commit message: opens focused with the old subject all selected. A click in the field must not turn
		// "typing replaces it" into "typing appends to it", so the first plain insertion into the untouched text replaces the text.
		struct Editor
		{
			int card = -1;
			std::array<char, 512> text{};
			std::string old;
			bool pristine = false;
			bool focus = false;
		};

		Editor& TheEditor()
		{
			static Editor editor;
			return editor;
		}

		int EditCallback(ImGuiInputTextCallbackData* data)
		{
			Editor& editor = TheEditor();
			if (!editor.pristine || data->EventFlag != ImGuiInputTextFlags_CallbackEdit)
				return 0;
			const std::string now(data->Buf, static_cast<std::size_t>(data->BufTextLen));
			if (now.size() > editor.old.size())
			{
				const std::size_t inserted = now.size() - editor.old.size();
				const std::size_t cursor = static_cast<std::size_t>(data->CursorPos);
				if (cursor >= inserted && now.substr(0, cursor - inserted) + now.substr(cursor) == editor.old)
				{
					const std::string typed = now.substr(cursor - inserted, inserted);
					data->DeleteChars(0, data->BufTextLen);
					data->InsertChars(0, typed.c_str());
					data->CursorPos = data->SelectionStart = data->SelectionEnd = data->BufTextLen;
				}
			}
			editor.pristine = false;
			return 0;
		}

		void DrawDiffText(const RedSquirrelTheme& theme, const std::string& patch)
		{
			std::size_t start = 0;
			int lines = 0;
			while (start < patch.size() && lines < 400)
			{
				std::size_t end = patch.find('\n', start);
				if (end == std::string::npos)
					end = patch.size();
				const std::string line = patch.substr(start, end - start);
				const char first = line.empty() ? ' ' : line[0];
				Token tone = Token::TextSecondary;
				if (first == '+' && line.rfind("+++", 0) != 0)
					tone = Token::Success;
				else if (first == '-' && line.rfind("---", 0) != 0)
					tone = Token::Error;
				else if (first == '@')
					tone = Token::Info;
				ImGui::PushStyleColor(ImGuiCol_Text, ToVec4(theme.Get(tone)));
				ImGui::TextUnformatted(line.c_str());
				ImGui::PopStyleColor();
				start = end + 1;
				++lines;
			}
			if (start < patch.size())
				TextDisabledWrapped("The diff goes on; open the Diff page for all of it.");
		}
	}

	void AgentBranchSetRepository(const std::filesystem::path& repoRoot)
	{
		Store& store = Shared();
		const std::string key = ToUtf8(repoRoot);
		{
			std::lock_guard<std::mutex> guard(store.lock);
			if (key == store.loadedFor)
				return;
			store.loadedFor = key;
			store.repoRoot = repoRoot;
			store.dataFolder = DefaultDataFolder();
			store.jobs.clear();
			store.selected = 0;
		}
		if (repoRoot.empty())
			return;
		// The records of this repository, oldest first; the worktrees whose folder is gone are pruned (the records stay for the history).
		TaskHub::Instance().Submit("Agent branches", TaskKind::Git, [key](TaskContext&)
			{
				Store& inner = Shared();
				std::filesystem::path data;
				{
					std::lock_guard<std::mutex> guard(inner.lock);
					data = inner.dataFolder;
				}
				std::vector<AgentJobRecord> records = AgentLoadRecords(data, FromUtf8(key));
				std::vector<std::shared_ptr<JobSlot>> slots;
				for (AgentJobRecord& record : records)
				{
					AgentPruneRecord(record);
					auto slot = std::make_shared<JobSlot>();
					slot->facts = AgentReadFacts(record);
					slot->core = std::make_shared<JobCore>("job-" + record.id, "local", record.packetContentId, AgentJobKind::Task, nullptr);
					slot->record = std::move(record);
					slots.push_back(std::move(slot));
				}
				std::lock_guard<std::mutex> guard(inner.lock);
				if (inner.loadedFor != key)
					return;   // another repository was opened meanwhile
				// A job started while this was reading stays last.
				slots.insert(slots.end(), inner.jobs.begin(), inner.jobs.end());
				inner.jobs = std::move(slots);
				inner.selected = inner.jobs.empty() ? 0 : inner.jobs.size() - 1;
			}, BackgroundLane());
	}

	AgentBranchTask AgentBranchCreateTask(const std::string& repositoryName, const std::string& branch, const std::string& title, int commits, const AgentPacket* packetOverride, const std::string& startFrom)
	{
		Store& store = Shared();
		AgentBranchTask made;
		if (commits < 1 || commits > 12)
		{
			made.error = "commits must be between 1 and 12";
			return made;
		}
		std::filesystem::path repoRoot;
		{
			std::lock_guard<std::mutex> guard(store.lock);
			repoRoot = store.repoRoot;
		}
		if (repoRoot.empty())
		{
			made.error = "Open a repository first";
			return made;
		}
		const AgentPacket packet = (packetOverride != nullptr ? *packetOverride : AgentMakeTaskPacket(repositoryName, branch, title, "Scripted task: " + std::to_string(commits) + " small commits.", commits));
		auto slot = std::make_shared<JobSlot>();
		slot->record.slug = AgentSlug(title);
		slot->record.id = AgentNewId(packet.contentId + branch + title);
		slot->record.packetContentId = packet.contentId;
		slot->record.title = title;
		slot->record.startFrom = startFrom;
		slot->record.repoRoot = ToUtf8(repoRoot);
		slot->record.totalSteps = commits;
		slot->record.startedAt = Now();
		slot->record.branch = "agent/" + slot->record.Name();
		slot->steps = AgentStubSteps(commits, slot->record.Name());
		slot->core = std::make_shared<JobCore>("job-" + slot->record.id, "local", packet.contentId, AgentJobKind::Task, nullptr);
		made.name = slot->record.Name();
		made.branch = slot->record.branch;
		made.repoRoot = repoRoot;
		made.repoKey = AgentRepoKey(repoRoot);
		made.packetId = packet.contentId;
		{
			std::lock_guard<std::mutex> guard(store.lock);
			store.jobs.push_back(slot);
			store.selected = store.jobs.size() - 1;
		}
		AgentSendShowJob(JobHandle(slot->core), packet);   // the Send to job view reads the same events
		return made;
	}

	void AgentBranchSetDriver(const std::string& name, AgentBranchDriver driver)
	{
		if (const std::shared_ptr<JobSlot> slot = SlotNamed(name))
		{
			std::lock_guard<std::mutex> guard(Shared().lock);
			slot->driver = std::move(driver);
		}
	}

	std::string AgentBranchCommitStep(const std::string& name, bool finishAtLast, std::string& summary)
	{
		const std::shared_ptr<JobSlot> slot = SlotNamed(name);
		if (!slot)
			return "The job is not there";
		Store& store = Shared();
		slot->busy = true;
		AgentJobRecord work;
		AgentTaskStep step;
		std::filesystem::path data;
		bool first = false;
		{
			std::lock_guard<std::mutex> guard(store.lock);
			work = slot->record;
			data = store.dataFolder;
			first = work.worktree.empty();
			if (static_cast<std::size_t>(work.step) < slot->steps.size())
				step = slot->steps[static_cast<std::size_t>(work.step)];
		}
		if (first)
		{
			// The person's folder as it is before the first change: the walk compares with this after every call.
			const AgentUserState before = AgentReadUserState(FromUtf8(work.repoRoot));
			std::lock_guard<std::mutex> guard(store.lock);
			slot->userBefore = before;
		}
		work.status = "Running";
		const AgentOutcome outcome = AgentRunStep(work, data, step, *slot->core, finishAtLast);
		OpResult result;
		result.error = !outcome.ok;
		result.notice = outcome.problem;
		if (outcome.ok && !work.worktree.empty())
		{
			std::lock_guard<std::mutex> guard(store.lock);
			slot->underAppData = AgentIsInside(data, FromUtf8(work.worktree));
			slot->insideRepo = AgentIsInside(FromUtf8(work.repoRoot), FromUtf8(work.worktree));
			slot->stepTitles.push_back(step.title);
		}
		if (outcome.ok && !work.commits.empty())
			summary = work.commits.back().subject;
		Finish(slot, work, result);
		return (outcome.ok ? std::string() : outcome.problem);
	}

	AgentBranchToolsRoot AgentBranchToolsPrepare(const std::string& name)
	{
		AgentBranchToolsRoot root;
		const std::shared_ptr<JobSlot> slot = SlotNamed(name);
		if (!slot)
		{
			root.error = "The job is not there";
			return root;
		}
		Store& store = Shared();
		slot->busy = true;
		AgentJobRecord work;
		std::filesystem::path data;
		{
			std::lock_guard<std::mutex> guard(store.lock);
			work = slot->record;
			data = store.dataFolder;
		}
		const AgentUserState before = AgentReadUserState(FromUtf8(work.repoRoot));   // the walk compares with this after every call
		{
			std::lock_guard<std::mutex> guard(store.lock);
			slot->userBefore = before;
		}
		OpResult result;
		if (work.worktree.empty())
		{
			const AgentOutcome made = AgentCreateWorktree(data, work);
			if (!made.ok)
			{
				work.status = "Failed";
				work.error = made.problem;
				result.error = true;
				result.notice = made.problem;
				root.error = made.problem;
			}
		}
		if (root.error.empty())
		{
			work.status = "Running";
			std::lock_guard<std::mutex> guard(store.lock);
			slot->underAppData = AgentIsInside(data, FromUtf8(work.worktree));
			slot->insideRepo = AgentIsInside(FromUtf8(work.repoRoot), FromUtf8(work.worktree));
			root.worktree = FromUtf8(work.worktree);
			root.repoRoot = FromUtf8(work.repoRoot);
			root.baseCommit = work.baseCommit;
		}
		Finish(slot, work, result);
		return root;
	}

	std::string AgentBranchToolsCommit(const std::string& name, const std::string& subject, const std::string& body, const std::vector<std::string>& paths, std::string& commitId,
		const std::string& testsRun, const std::string& testsResult)
	{
		const std::shared_ptr<JobSlot> slot = SlotNamed(name);
		if (!slot)
			return "The job is not there";
		Store& store = Shared();
		slot->busy = true;
		AgentJobRecord work;
		{
			std::lock_guard<std::mutex> guard(store.lock);
			work = slot->record;
		}
		AgentCommitSpec spec;
		spec.subject = subject;
		spec.body = body;
		spec.why = "Written by the job's tools";
		spec.testsRun = testsRun;
		spec.testsResult = (testsRun.empty() ? std::string("not run") : (testsResult.empty() ? std::string("passed") : testsResult));
		const AgentOutcome made = AgentCommitWritten(work, spec, paths);
		OpResult result;
		result.error = !made.ok;
		result.notice = made.problem;
		if (made.ok && !work.commits.empty())
			commitId = work.commits.back().sha.substr(0, 7);
		Finish(slot, work, result);
		return (made.ok ? std::string() : made.problem);
	}

	void AgentBranchToolsStep(const std::string& name, int done)
	{
		if (const std::shared_ptr<JobSlot> slot = SlotNamed(name))
		{
			std::lock_guard<std::mutex> guard(Shared().lock);
			slot->record.step = done;
		}
	}

	void AgentBranchEndJob(const std::string& name, const std::string& status, const std::string& error)
	{
		if (const std::shared_ptr<JobSlot> slot = SlotNamed(name))
		{
			{
				std::lock_guard<std::mutex> guard(Shared().lock);
				AgentFinishJob(slot->record, *slot->core, status, error);
			}
			SaveAsync(slot);
		}
	}

	void AgentBranchSelectJob(const std::string& name)
	{
		Store& store = Shared();
		std::lock_guard<std::mutex> guard(store.lock);
		for (std::size_t index = 0; index < store.jobs.size(); ++index)
			if (store.jobs[index]->record.Name() == name)
			{
				store.selected = index;
				return;
			}
	}

	int AgentBranchJobCommits(const std::string& name)
	{
		if (const std::shared_ptr<JobSlot> slot = SlotNamed(name))
		{
			std::lock_guard<std::mutex> guard(Shared().lock);
			return static_cast<int>(slot->record.commits.size());
		}
		return -1;
	}

	AgentBranchJobDetail AgentBranchDetailOf(const std::string& name)
	{
		AgentBranchJobDetail detail;
		if (const std::shared_ptr<JobSlot> slot = SlotNamed(name))
		{
			std::lock_guard<std::mutex> guard(Shared().lock);
			detail.found = true;
			for (const AgentCommitRecord& commit : slot->record.commits)
			{
				if (commit.review == AgentReview::Skipped)
					continue;
				++detail.commits;
				for (const std::string& file : commit.files)
				{
					std::string lower = file;
					std::transform(lower.begin(), lower.end(), lower.begin(), [](unsigned char letter) { return static_cast<char>(std::tolower(letter)); });
					if (lower.find("test") != std::string::npos)
						detail.hasTestFile = true;
				}
			}
		}
		return detail;
	}

	bool AgentBranchAnyBranch()
	{
		Store& store = Shared();
		std::lock_guard<std::mutex> guard(store.lock);
		for (const std::shared_ptr<JobSlot>& slot : store.jobs)
			if (!slot->record.worktree.empty() && !slot->record.worktreeRemoved)
				return true;
		return false;
	}

	void AgentBranchSetLiveCheck(std::function<bool(const std::string&)> isLive)
	{
		Store& store = Shared();
		std::lock_guard<std::mutex> guard(store.lock);
		store.isLive = std::move(isLive);
	}

	void AgentBranchShowRefusal(const std::string& text)
	{
		Store& store = Shared();
		std::lock_guard<std::mutex> guard(store.lock);
		store.refusal = text;
	}

	std::filesystem::path AgentBranchRepository()
	{
		Store& store = Shared();
		std::lock_guard<std::mutex> guard(store.lock);
		return store.repoRoot;
	}

	void AgentBranchReload()
	{
		Store& store = Shared();
		std::filesystem::path root;
		{
			std::lock_guard<std::mutex> guard(store.lock);
			root = store.repoRoot;
			store.loadedFor.clear();
		}
		if (!root.empty())
			AgentBranchSetRepository(root);
	}

	bool AgentBranchHasJobs()
	{
		Store& store = Shared();
		std::lock_guard<std::mutex> guard(store.lock);
		return !store.jobs.empty();
	}

	int AgentBranchWaiting()
	{
		Store& store = Shared();
		std::lock_guard<std::mutex> guard(store.lock);
		int waiting = 0;
		for (const std::shared_ptr<JobSlot>& slot : store.jobs)
			waiting += slot->record.Waiting();
		return waiting;
	}

	std::string AgentBranchWaitingName()
	{
		Store& store = Shared();
		std::lock_guard<std::mutex> guard(store.lock);
		for (const std::shared_ptr<JobSlot>& slot : store.jobs)
			if (slot->record.Waiting() > 0)
				return slot->record.branch;
		return std::string();
	}

	void AgentBranchSelectWaiting()
	{
		Store& store = Shared();
		std::lock_guard<std::mutex> guard(store.lock);
		for (std::size_t index = 0; index < store.jobs.size(); ++index)
			if (store.jobs[index]->record.Waiting() > 0)
			{
				store.selected = index;
				return;
			}
	}

	void AgentBranchSetOpenGit(std::function<void()> open)
	{
		Store& store = Shared();
		std::lock_guard<std::mutex> guard(store.lock);
		store.openGit = std::move(open);
	}

	void AgentBranchOpenGit()
	{
		std::function<void()> open;
		{
			Store& store = Shared();
			std::lock_guard<std::mutex> guard(store.lock);
			open = store.openGit;
		}
		if (open)
			open();
	}

	void AgentBranchSetPlan(const std::string& name, std::vector<AgentTaskStep> steps)
	{
		if (const std::shared_ptr<JobSlot> slot = SlotNamed(name))
		{
			std::lock_guard<std::mutex> guard(Shared().lock);
			slot->record.totalSteps = static_cast<int>(steps.size());
			slot->steps = std::move(steps);
		}
	}

	AgentBranchMergeTarget AgentBranchMergeTargetOf(const std::string& name)
	{
		AgentBranchMergeTarget target;
		if (const std::shared_ptr<JobSlot> slot = SlotNamed(name))
		{
			std::lock_guard<std::mutex> guard(Shared().lock);
			target.found = !slot->record.worktree.empty();
			target.worktree = FromUtf8(slot->record.worktree);
			target.repoRoot = FromUtf8(slot->record.repoRoot);
			target.agentBranch = slot->record.branch;
			target.job = slot->record.Name();
		}
		return target;
	}

	void AgentBranchDraw(const RedSquirrelTheme& theme, bool showOthers)
	{
		Store& store = Shared();
		{
			std::string refusal;
			{
				std::lock_guard<std::mutex> guard(store.lock);
				refusal = store.refusal;
			}
			if (!refusal.empty())
				TextColoredWrapped(ToVec4(theme.Get(Token::Warning)), "%s", refusal.c_str());
		}
		const std::shared_ptr<JobSlot> slot = Selected();
		if (!slot)
		{
			EmptyState(theme, ICON_FA_CODE_BRANCH, "No agent job yet. A Task job makes its own branch and worktree on its first change; nothing is created before that.");
			return;
		}
		// A copy of what the frame needs; git never runs here.
		AgentJobRecord record;
		AgentBranchFacts facts;
		std::string notice;
		bool noticeError = false;
		bool busy = false;
		bool hasConflict = false;
		AgentRewriteOutcome conflict;
		std::string stepTitle;
		std::vector<std::pair<std::string, std::string>> others;   // other jobs: branch, status
		std::size_t selectedIndex = 0;
		AgentBranchDriver driver;
		{
			std::lock_guard<std::mutex> guard(store.lock);
			driver = slot->driver;
			record = slot->record;
			facts = slot->facts;
			notice = slot->notice;
			noticeError = slot->noticeError;
			busy = slot->busy.load();
			hasConflict = slot->hasConflict;
			conflict = slot->conflict;
			stepTitle = (slot->stepTitles.empty() ? std::string() : slot->stepTitles.back());
			selectedIndex = (std::min)(store.selected, store.jobs.size() - 1);
			for (const std::shared_ptr<JobSlot>& other : store.jobs)
				others.push_back({ other->record.branch, other->record.status });
		}
		const bool worktreeThere = facts.worktreeExists;

		// ---- the branch and its worktree ----
		ImGui::AlignTextToFramePadding();
		ImGui::Text("Agent branch");
		ImGui::SameLine();
		FittedText(record.branch, (std::max)(theme.metrics.Scaled(160.0f), ImGui::GetContentRegionAvail().x * 0.5f));   // a long branch name leaves room for the status chip, full name in a tooltip
		ImGui::SameLine();
		StateChip(theme, record.status.c_str(), record.status == "Done" ? ChipState::Ok : record.status == "Failed" ? ChipState::Bad : record.status == "Stopped" ? ChipState::Neutral : ChipState::Info);
		if (!record.worktree.empty())
		{
			const ImVec4 dim = ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled);
			if (worktreeThere)
				FittedText("Worktree " + record.worktree, ImGui::GetContentRegionAvail().x, &dim);   // a deep path is cut with its tooltip
			else
				TextDisabledWrapped("Worktree removed (%s); the branch and its commits stay", record.worktree.c_str());
		}
		else if (record.status == "Running")
			TextDisabledWrapped("Worktree made with the first change");
		TextDisabledWrapped("Started from %s at %s. Your branch, your folder and your index are not touched; nothing is merged or pushed.",
			record.baseBranch.empty() ? "your branch" : record.baseBranch.c_str(), record.baseCommit.empty() ? "its tip" : ShortSha(record.baseCommit).c_str());
		if (!notice.empty())
			TextColoredWrapped(ToVec4(theme.Get(noticeError ? Token::Warning : Token::Info)), "%s", notice.c_str());
		if (record.status == "Failed" && !record.error.empty() && record.error != notice)
			TextColoredWrapped(ToVec4(theme.Get(Token::Warning)), "%s", record.error.c_str());

		// ---- the confirm card between steps ----
		AgentConfirmPhase phase = AgentConfirmPhase::None;   // the job's own state when a driver tells it; the record's status otherwise
		if (!record.Finished())
		{
			if (driver.phase)
				phase = driver.phase();
			else if (record.status == "Waiting for you")
				phase = AgentConfirmPhase::Paused;
			else if (record.status == "Running")
				phase = AgentConfirmPhase::Running;
		}
		if (phase == AgentConfirmPhase::Running)
		{
			ImGui::Spacing();
			if (record.step >= record.totalSteps)
				TextDisabledWrapped(ICON_FA_SPINNER "  Finishing...");
			else
				TextDisabledWrapped(ICON_FA_SPINNER "  Running step %d of %d...", record.step + 1, record.totalSteps);
		}
		else if (phase == AgentConfirmPhase::Paused)
		{
			ImGui::Spacing();
			if (ImGui::BeginChild("##agentConfirm", ImVec2(0.0f, 0.0f), ImGuiChildFlags_Borders | ImGuiChildFlags_AutoResizeY))
			{
				ImGui::Text("Step %d of %d done", record.step, record.totalSteps);
				if (!record.commits.empty())
				{
					const AgentCommitRecord& last = record.commits.back();
					TextDisabledWrapped("%s%s%s  (commit %d%s%s)", stepTitle.c_str(), stepTitle.empty() ? "" : ": ", last.subject.c_str(), static_cast<int>(record.commits.size()),
						last.testsRun.empty() ? "" : "; tests: ", last.testsRun.c_str());
				}
				ImGui::BeginDisabled(busy);
				if (MotionButton("Continue") && driver.proceed)
					driver.proceed();
				if (driver.proceedAuto)
				{
					ImGui::SameLine();
					if (MotionButton("Continue in auto mode"))
						driver.proceedAuto();
				}
				ImGui::SameLine();
				if (MotionButton("Stop here") && driver.stop)
					driver.stop();
				ImGui::EndDisabled();
				TextDisabledWrapped("The job waits here for you. Review the commits below while it waits.");
			}
			ImGui::EndChild();
		}

		// ---- the summary once everything is decided ----
		const int accepted = record.Count(AgentReview::Accepted) + record.Count(AgentReview::Edited);
		const int skipped = record.Count(AgentReview::Skipped);
		if (record.Finished() && !record.commits.empty() && record.Count(AgentReview::Unreviewed) == 0)
		{
			ImGui::Spacing();
			ImGui::Text("%s accepted, %d skipped", Plural(accepted, "commit", "commits").c_str(), skipped);
		}
		else if (!record.commits.empty())
		{
			ImGui::Spacing();
			TextDisabledWrapped("%d of %d commits not reviewed yet", record.Count(AgentReview::Unreviewed), static_cast<int>(record.commits.size()));
		}

		// ---- the review card of a finished job: one card for all its undecided commits (docs/plans/automode.md) ----
		const int undecided = record.Count(AgentReview::Unreviewed);
		if (record.Finished() && undecided > 0)
		{
			ImGui::Spacing();
			if (ImGui::BeginChild("##agentReviewAll", ImVec2(0.0f, 0.0f), ImGuiChildFlags_Borders | ImGuiChildFlags_AutoResizeY))
			{
				ImGui::Text("%s waiting", Plural(undecided, "commit", "commits").c_str());
				for (std::size_t card = 0; card < record.commits.size(); ++card)
				{
					const AgentCommitRecord& commit = record.commits[card];
					const char* state = (commit.review == AgentReview::Unreviewed ? "waiting" : commit.review == AgentReview::Skipped ? "skipped" : commit.review == AgentReview::Edited ? "edited" : "accepted");
					TextDisabledWrapped("#%d  %s  (%s)", static_cast<int>(card + 1), commit.subject.c_str(), state);
				}
				const int acceptable = AgentAcceptAllCount(record);
				ImGui::BeginDisabled(busy || acceptable == 0);
				if (MotionButton("Accept all"))
				{
					{
						std::lock_guard<std::mutex> guard(store.lock);
						AgentAcceptAll(slot->record);
					}
					SaveAsync(slot);
				}
				ImGui::EndDisabled();
				if (acceptable < undecided)
					TextDisabledWrapped("%d with failed tests need their own Accept anyway.", undecided - acceptable);
				TextDisabledWrapped("Skip and Edit message are on the commit cards below. Reviewing can wait: Home keeps saying how many commits are waiting.");
			}
			ImGui::EndChild();
		}

		// ---- merge it yourself ----
		ImGui::Spacing();
		if (facts.branchExists && record.Live() > 0)
		{
			ImGui::Text("Branch %s is ready. Merge it yourself.", record.branch.c_str());
			TextDisabledWrapped("RedSquirrel never merges and never pushes. Run the command in your repository, on %s, or look at the branch in the Git place first.",
				record.baseBranch.empty() ? "your branch" : record.baseBranch.c_str());
			if (MotionButton("Copy merge command"))
			{
				const std::string command = AgentMergeCommand(record);
				ImGui::SetClipboardText(command.c_str());
				std::lock_guard<std::mutex> guard(store.lock);
				slot->notice = "Copied: " + command + " (run it in your repository, on " + (record.baseBranch.empty() ? std::string("your branch") : record.baseBranch) + ")";
				slot->noticeError = false;
			}
			ImGui::SameLine();
			if (MotionButton("Open in Git place"))
			{
				std::function<void()> open;
				{
					std::lock_guard<std::mutex> guard(store.lock);
					open = store.openGit;
				}
				if (open)
					open();
			}
		}
		else if (record.branchDeleted)
			TextDisabledWrapped("The branch %s was deleted.", record.branch.c_str());

		// ---- discard and delete ----
		ImGui::Spacing();
		ImGui::BeginDisabled(busy || !worktreeThere);
		const bool askDiscard = MotionButton("Discard job");
		ImGui::EndDisabled();
		ImGui::SameLine();
		ImGui::BeginDisabled(busy || !facts.branchExists || worktreeThere);
		const bool askDelete = MotionButton("Delete branch");
		ImGui::EndDisabled();
		if (askDiscard)
			ImGui::OpenPopup("Discard job?##agentDiscard");
		if (askDelete)
			ImGui::OpenPopup("Delete branch?##agentDelete");
		const ImGuiViewport* viewport = ImGui::GetMainViewport();
		ImGui::SetNextWindowPos(ImVec2(viewport->GetCenter()), ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
		ImGui::SetNextWindowSizeConstraints(ImVec2(theme.metrics.Scaled(480.0f), 0.0f), ImVec2(theme.metrics.Scaled(640.0f), 600.0f));
		if (ImGui::BeginPopupModal("Discard job?##agentDiscard", nullptr, ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoSavedSettings))
		{
			if (ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows) && !ImGui::IsAnyItemActive() && ImGui::IsKeyPressed(ImGuiKey_Escape, false))
				ImGui::CloseCurrentPopup();   // Esc cancels, but never while a text input or drag is active
			ImGui::TextWrapped("This removes the worktree folder %s. Work in it that is not committed is lost.", record.worktree.c_str());
			ImGui::TextWrapped("The branch %s and its %d %s stay; Delete branch is a separate step.", record.branch.c_str(), record.Live(), (record.Live() == 1 ? "commit" : "commits"));
			if (MotionButton("Discard job and remove worktree"))
			{
				const std::shared_ptr<JobCore> core = slot->core;
				SubmitOp(slot, "Agent discard job", [core](AgentJobRecord& work)
					{
						OpResult result;
						AgentStopJob(work, *core);
						const AgentOutcome outcome = AgentDiscardWorktree(work);
						result.error = !outcome.ok;
						result.notice = outcome.ok ? "The worktree was removed. The branch " + work.branch + " and its commits stay." : outcome.problem;
						return result;
					});
				ImGui::CloseCurrentPopup();
			}
			ImGui::SameLine();
			if (PrimaryButton(theme, "Keep the worktree"))   // the safe choice is the default: Enter keeps
				ImGui::CloseCurrentPopup();
			ImGui::SetItemDefaultFocus();
			ImGui::EndPopup();
		}
		ImGui::SetNextWindowPos(ImVec2(viewport->GetCenter()), ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
		ImGui::SetNextWindowSizeConstraints(ImVec2(theme.metrics.Scaled(480.0f), 0.0f), ImVec2(theme.metrics.Scaled(640.0f), 600.0f));
		if (ImGui::BeginPopupModal("Delete branch?##agentDelete", nullptr, ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoSavedSettings))
		{
			if (ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows) && !ImGui::IsAnyItemActive() && ImGui::IsKeyPressed(ImGuiKey_Escape, false))
				ImGui::CloseCurrentPopup();   // Esc cancels, but never while a text input or drag is active
			ImGui::TextWrapped("This deletes the branch %s. These commits would be lost:", record.branch.c_str());
			for (const std::string& subject : facts.subjects)
				ImGui::BulletText("%s", subject.c_str());
			if (facts.subjects.empty())
				TextDisabledWrapped("No commits.");
			if (MotionButton("Delete branch and its commits"))
			{
				SubmitOp(slot, "Agent delete branch", [](AgentJobRecord& work)
					{
						OpResult result;
						const AgentOutcome outcome = AgentDeleteBranch(work);
						result.error = !outcome.ok;
						result.notice = outcome.ok ? "The branch " + work.branch + " was deleted." : outcome.problem;
						return result;
					});
				ImGui::CloseCurrentPopup();
			}
			ImGui::SameLine();
			if (PrimaryButton(theme, "Keep the branch"))   // the safe choice is the default: Enter keeps
				ImGui::CloseCurrentPopup();
			ImGui::SetItemDefaultFocus();
			ImGui::EndPopup();
		}

		// ---- the commit cards, oldest first ----
		Editor& editor = TheEditor();
		ImGui::Spacing();
		const float room = ImGui::GetContentRegionAvail().x;
		const float gap = ImGui::GetStyle().ItemSpacing.x;
		const int perRow = (std::max)(1, (std::min)(4, static_cast<int>((room + gap) / (theme.metrics.Scaled(340.0f) + gap))));   // cards at least 340 wide, wrapping to the next row
		const float cardWidth = (room - gap * static_cast<float>(perRow - 1)) / static_cast<float>(perRow);
		for (std::size_t card = 0; card < record.commits.size(); ++card)
		{
			const AgentCommitRecord& commit = record.commits[card];
			const std::string number = std::to_string(card + 1);
			if (card % static_cast<std::size_t>(perRow) != 0)
				ImGui::SameLine();
			ImGui::PushID(static_cast<int>(card));
			if (ImGui::BeginChild("##agentCard", ImVec2(cardWidth, 0.0f), ImGuiChildFlags_Borders | ImGuiChildFlags_AutoResizeY))
			{
				ImGui::AlignTextToFramePadding();
				ImGui::Text("Commit %s", number.c_str());
				ImGui::SameLine();
				if (commit.review == AgentReview::Accepted)
					StateChip(theme, "Accepted", ChipState::Ok);
				else if (commit.review == AgentReview::Skipped)
					StateChip(theme, "Skipped", ChipState::Neutral);
				else if (commit.review == AgentReview::Edited)
					StateChip(theme, "Edited", ChipState::Ok);
				else
					TextDisabledWrapped("%s", ShortSha(commit.sha).c_str());
				ImGui::TextWrapped("%s", commit.subject.c_str());
				TextDisabledWrapped("%d %s  +%d -%d", static_cast<int>(commit.files.size()), (commit.files.size() == 1 ? "file" : "files"), commit.added, commit.removed);
				ImGui::Text("Why");
				TextDisabledWrapped("%s", commit.body.empty() ? commit.why.c_str() : commit.body.c_str());
				ImGui::Text("Tests run");
				ImGui::SameLine();
				if (commit.testsRun.empty())
					TextColoredWrapped(ToVec4(theme.Get(Token::TextMuted)), "not run");
				else
					TextColoredWrapped(ToVec4(theme.Get(commit.testsResult == "failed" ? Token::Error : Token::Success)), "%s", commit.testsRun.c_str());

				// Diff: closed until asked for; read on the Background lane the first time.
				static std::set<std::string> diffOpen;
				const bool diffShown = diffOpen.count(commit.sha) != 0;
				if (ImGui::SmallButton(diffShown ? "Diff (hide)" : "Diff"))
				{
					if (diffShown)
						diffOpen.erase(commit.sha);
					else
					{
						diffOpen.insert(commit.sha);
						bool ask = false;
						{
							std::lock_guard<std::mutex> guard(store.lock);
							ask = slot->patchAsked.insert(commit.sha).second;
						}
						if (ask)
							TaskHub::Instance().Submit("Agent commit diff", TaskKind::Git, [slot, sha = commit.sha, root = record.repoRoot](TaskContext&)
								{
									const AgentGitRun shown = AgentGit(FromUtf8(root), { "show", "--format=", "--patch", sha });
									std::lock_guard<std::mutex> guard(Shared().lock);
									slot->patches[sha] = shown.ok ? shown.output : shown.Text();
								}, InteractiveLane());
					}
				}
				if (diffShown)
				{
					std::string patch;
					bool have = false;
					{
						std::lock_guard<std::mutex> guard(store.lock);
						const auto found = slot->patches.find(commit.sha);
						if (found != slot->patches.end())
						{
							patch = found->second;
							have = true;
						}
					}
					if (!have)
						TextDisabledWrapped("Reading the diff...");
					else if (ImGui::BeginChild("##agentDiff", ImVec2(0.0f, theme.metrics.Scaled(150.0f)), ImGuiChildFlags_Borders, ImGuiWindowFlags_HorizontalScrollbar))
						DrawDiffText(theme, patch);
					if (have)
						ImGui::EndChild();
				}

				// The conflict a Skip ran into, with its two ways out.
				if (hasConflict && conflict.conflict && conflict.conflictCard == card)
				{
					TextColoredWrapped(ToVec4(theme.Get(Token::Warning)), "Skipping this commit conflicts with #%d", static_cast<int>(card + 1));
					std::string files;
					for (const std::string& file : conflict.conflictFiles)
						files += (files.empty() ? "" : ", ") + file;
					TextDisabledWrapped("Files: %s", files.c_str());
					if (!conflict.conflictHunk.empty())
						TextDisabledWrapped("%s", conflict.conflictHunk.c_str());
					TextDisabledWrapped("The branch was left as it was. Nothing was resolved for you.");
					std::string together = "Skip";
					bool firstNumber = true;
					for (const std::size_t other : conflict.together)
					{
						together += (firstNumber ? " #" : " and #") + std::to_string(other + 1);
						firstNumber = false;
					}
					together += " together";
					ImGui::BeginDisabled(busy);
					if (MotionButton(together.c_str()))
					{
						AgentRewrite request;
						request.skip = conflict.together;
						SubmitOp(slot, "Agent skip commits", [request](AgentJobRecord& work)
							{
								OpResult result;
								const AgentRewriteOutcome outcome = AgentRewriteBranch(work, request);
								if (!outcome.ok)
								{
									result.error = true;
									result.notice = outcome.problem;
									result.hasConflict = outcome.conflict;
									result.conflict = outcome;
								}
								return result;
							});
					}
					ImGui::SameLine();
					if (MotionButton("Keep it"))
					{
						std::lock_guard<std::mutex> guard(store.lock);
						slot->hasConflict = false;
						slot->notice.clear();
					}
					ImGui::EndDisabled();
				}

				// Accept, Skip, Edit message.
				const bool decidable = !busy;
				const bool onBranch = (commit.review != AgentReview::Skipped);
				const bool failedTests = (commit.testsResult == "failed");
				ImGui::BeginDisabled(!decidable || commit.review != AgentReview::Unreviewed);
				if (MotionButton(((failedTests ? "Accept anyway " : "Accept ") + number).c_str()))
				{
					{
						std::lock_guard<std::mutex> guard(store.lock);
						AgentAccept(slot->record, card);
					}
					SaveAsync(slot);
				}
				ImGui::EndDisabled();
				ImGui::SameLine();
				ImGui::BeginDisabled(!decidable || !onBranch || !worktreeThere);
				if (MotionButton(("Skip " + number).c_str()))
				{
					AgentRewrite request;
					request.skip.insert(card);
					SubmitOp(slot, "Agent skip commit", [request](AgentJobRecord& work)
						{
							OpResult result;
							const AgentRewriteOutcome outcome = AgentRewriteBranch(work, request);
							if (!outcome.ok)
							{
								result.error = true;
								result.notice = outcome.problem;
								result.hasConflict = outcome.conflict;
								result.conflict = outcome;
							}
							return result;
						});
				}
				ImGui::SameLine();
				if (MotionButton(("Edit message " + number).c_str()))
				{
					editor.card = static_cast<int>(card);
					editor.old = commit.subject;
					editor.text.fill('\0');
					std::copy_n(commit.subject.begin(), (std::min)(commit.subject.size(), editor.text.size() - 1), editor.text.begin());
					editor.pristine = true;
					editor.focus = true;
				}
				ImGui::EndDisabled();

				if (editor.card == static_cast<int>(card))
				{
					if (editor.focus)
					{
						ImGui::SetKeyboardFocusHere();
						editor.focus = false;
					}
					ImGui::SetNextItemWidth(-1.0f);
					ImGui::InputText("##agentCommitMessage", editor.text.data(), editor.text.size(),
						ImGuiInputTextFlags_AutoSelectAll | ImGuiInputTextFlags_CallbackEdit, EditCallback);
					TextDisabledWrapped("The first line of the message. The reason below it and the Agent-Job line stay.");
					const bool save = MotionButton("Save message");
					ImGui::SameLine();
					const bool cancel = MotionButton("Cancel");
					if (save)
					{
						const std::string subject = editor.text.data();
						editor.card = -1;
						if (subject != commit.subject && !subject.empty())
						{
							AgentRewrite request;
							request.subjects[card] = subject;
							SubmitOp(slot, "Agent edit message", [request](AgentJobRecord& work)
								{
									OpResult result;
									const AgentRewriteOutcome outcome = AgentRewriteBranch(work, request);
									if (!outcome.ok)
									{
										result.error = true;
										result.notice = outcome.problem;
									}
									return result;
								});
						}
					}
					else if (cancel)
						editor.card = -1;
				}
			}
			ImGui::EndChild();
			ImGui::PopID();
		}

		// ---- the other jobs of this repository ----
		if (showOthers && others.size() > 1)
		{
			ImGui::Spacing();
			SectionLabel(theme, "Agent jobs of this repository");
			for (std::size_t index = 0; index < others.size(); ++index)
			{
				if (index == selectedIndex)
					continue;
				if (ImGui::SmallButton((others[index].first + " (" + others[index].second + ")##agentJob" + std::to_string(index)).c_str()))
				{
					std::lock_guard<std::mutex> guard(store.lock);
					store.selected = index;
				}
			}
		}
	}

	Json AgentBranchStateJson()
	{
		Store& store = Shared();
		Json json = { { "agent_merged", "no" }, { "agent_commits_waiting", 0 } };
		std::lock_guard<std::mutex> guard(store.lock);
		int waiting = 0;
		std::set<std::string> ids;
		for (const std::shared_ptr<JobSlot>& slot : store.jobs)
		{
			waiting += slot->record.Waiting();
			ids.insert(slot->record.id);
		}
		json["agent_commits_waiting"] = waiting;
		json["agent_jobs_ids_distinct"] = (store.jobs.size() >= 2 && ids.size() == store.jobs.size()) ? "yes" : "no";
		if (store.jobs.empty())
			return json;
		const JobSlot& slot = *store.jobs[(std::min)(store.selected, store.jobs.size() - 1)];
		const AgentJobRecord& record = slot.record;
		const std::string prefix = "agent/";
		const std::string& name = record.branch;
		bool prefixOk = (name.rfind(prefix, 0) == 0 && name.size() > prefix.size() + 7 && name[name.size() - 7] == '-');
		for (std::size_t at = name.size() >= 6 ? name.size() - 6 : 0; prefixOk && at < name.size(); ++at)
			prefixOk = (std::isxdigit(static_cast<unsigned char>(name[at])) != 0);
		json["agent_job_id"] = record.id;
		json["agent_branch"] = record.branch;
		json["agent_branch_prefix_ok"] = prefixOk ? "yes" : "no";
		json["agent_worktree"] = record.worktree;
		json["agent_worktree_under_appdata"] = slot.underAppData ? "yes" : "no";
		json["agent_worktree_inside_repo"] = slot.insideRepo ? "yes" : "no";
		json["agent_worktree_exists"] = slot.facts.worktreeExists ? "yes" : "no";
		json["agent_branch_exists"] = slot.facts.branchExists ? "yes" : "no";
		json["agent_user_head_unchanged"] = slot.userUnchanged ? "yes" : "no";
		json["agent_job_status"] = record.status;
		json["agent_job_step"] = record.step;
		json["agent_job_commits"] = record.commits.size();
		json["agent_branch_commits"] = slot.facts.commitsBeyondBase;
		json["agent_review_accepted"] = record.Count(AgentReview::Accepted);
		json["agent_review_skipped"] = record.Count(AgentReview::Skipped);
		json["agent_review_edited"] = record.Count(AgentReview::Edited);
		for (std::size_t position = 0; position < slot.facts.subjects.size(); ++position)
			json["agent_branch_subject_" + std::to_string(position + 1)] = slot.facts.subjects[position];
		return json;
	}
}

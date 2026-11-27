#include "GUI_RedSquirrelJobs.h"
#include "RedSquirrelUiActions.h"

#include <algorithm>
#include <atomic>
#include <cctype>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <set>
#include <utility>
#include <vector>

#include "GUI_RedSquirrelAgentBranch.h"
#include "GUI_RedSquirrelAgentCopy.h"
#include "GUI_RedSquirrelBlocks.h"
#include "GUI_RedSquirrelReviewEval.h"
#include "GUI_RedSquirrelWidgets.h"
#include "IconsFontAwesome7.h"
#include "RedSquirrelAgentBranch.h"
#include "RedSquirrelAgentCopyTargets.h"
#include "RedSquirrelAgentBuildTools.h"
#include "RedSquirrelCapabilities.h"
#include "RedSquirrelAgentJobRun.h"
#include "RedSquirrelAgentJobs.h"
#include "RedSquirrelAgentMcpApproval.h"
#include "RedSquirrelAgentMerge.h"
#include "RedSquirrelAgentMergeFlow.h"
#include "RedSquirrelAgentNodes.h"
#include "RedSquirrelAgentPacket.h"
#include "RedSquirrelAgentTools.h"
#include "RedSquirrelIds.h"
#include "RedSquirrelReviewEval.h"
#include "RedSquirrelReviewFindings.h"
#include "RedSquirrelReviewJob.h"
#include "RedSquirrelBisectJob.h"
#include "RedSquirrelPendingWork.h"
#include "RedSquirrelNightlySummaryJob.h"
#include "RedSquirrelTriageJob.h"
#include "RedSquirrelPaths.h"
#include "RedSquirrelPresetLibrary.h"
#include "RedSquirrelUserData.h"
#include "RedSquirrelTaskHub.h"
#include "imgui.h"
#include "imgui_internal.h"

namespace redsquirrel
{
	namespace
	{
		// What a tools job keeps beside its run: the session its planned steps call through, and the person's folder as it was before the job.
		struct ToolsLive
		{
			std::shared_ptr<AgentToolSession> session;
			AgentUserState before;
			std::filesystem::path repo;
			std::string stepTitle;
			std::atomic<bool> unchanged{ true };   // the person's branch, HEAD and status as before, checked after every call
			std::atomic<int> sent{ 0 };            // approve tools that really went out (the scripted ones never send)
		};

		// A Task job that calls the Merge agent branch flow through its Run flow node (Phase 3 step 5b): the host of the flow, what the call cost the parent, and
		// the facts the view and ui_state read. Created with the job; the flow starts when the job's steps are done.
		struct MergeLive
		{
			std::mutex lock;
			std::shared_ptr<AgentMergeRun> run;
			bool called = false;
			int parentRow = 0;            // n of the Run flow row
			int stepsForCall = 0;         // steps of the parent's budget that the call used
			int depthSeen = 0;
			std::string calledBy;         // the job's title
		};

		// One job as the place holds it: a live run, or what was read from disk.
		struct Entry
		{
			std::string id;
			AgentJobMeta stored;                    // read from disk (no run)
			std::vector<AgentJobEntry> storedJournal;
			std::vector<AgentJobFinding> storedFindings;
			bool journalFile = false;
			std::shared_ptr<AgentJobRun> run;       // set for a job started in this process
			std::shared_ptr<ToolsLive> tools;       // set for a scripted tools job
			std::shared_ptr<MergeLive> merge;       // set for a Task job whose flow ends with the Merge agent branch call
			// Phase 3 step 4: a Review job of the review engine, and a Task job that "Fix this" made.
			std::shared_ptr<ReviewJobHandle> review;
			std::string reviewBranch;
			std::shared_ptr<std::atomic<bool>> reviewUnchanged;   // the person's branch, HEAD and status as before the review
			std::string fixFindingId;               // set for a Fix this job: the finding in its packet
			std::string fixOfJob;                   // the Review job it came from
			std::string fixSnapshot;                // that job's finding ids when Fix this was pressed
			std::set<std::string> hidden;           // finding ids hidden on the card (this view only, UI thread)
			// Phase 3 step 6a: a failure triage job (live), or the result read from its triage.json (a job of an earlier run of the app).
			std::shared_ptr<TriageJobHandle> triage;
			std::shared_ptr<const TriageResult> triageStored;
			// Phase 3 step 6d: a Nightly summary job (live), or the result read from its nightlysummary.json.
			std::shared_ptr<NightlySummaryJobHandle> summary;
			std::shared_ptr<const NightlySummary> summaryStored;
			// Phase 3 step 6b: a regression bisect job (live), or the result read from its bisect.json.
			std::shared_ptr<BisectJobHandle> bisect;
			std::shared_ptr<const BisectResult> bisectStored;
		};

		struct View
		{
			AgentJobMeta meta;
			std::vector<AgentJobEntry> journal;
			std::vector<AgentJobFinding> findings;
			AgentJobRun::Escalation asking;
			AgentJobRun::Approval approval;
			int retries = 0;
			int saved = 0;
			bool journalFile = false;
		};

		struct Replay
		{
			bool on = false;
			int step = 1;
			std::size_t journalAtStart = 0;
			int commitsAtStart = 0;
		};

		// What the app knows of an MCP job's Confirm card (pending_approval.json and approval_answer.json), read off the UI thread.
		struct McpCardView
		{
			std::optional<AgentMcpApprovalCard> pending;   // the oldest card without an answer
			std::string lastAnswer;                        // approved, declined or empty
			std::string lastTool;                          // the tool of that answer
			bool answering = false;                        // the answer is being written
		};

		McpCardView ReadMcpCardView(const std::filesystem::path& jobFolder)
		{
			McpCardView view;
			view.pending = AgentMcpNextPending(jobFolder);
			const std::vector<AgentMcpApprovalAnswer> answers = AgentMcpReadAnswers(jobFolder);
			if (!answers.empty())
			{
				view.lastAnswer = answers.back().answer;
				view.lastTool = answers.back().tool;
			}
			return view;
		}

		struct Store
		{
			std::mutex lock;
			std::mutex loadLock;
			std::vector<std::shared_ptr<Entry>> entries;   // oldest first
			bool loaded = false;
			std::string openId;
			std::string lastId;   // the job that was open when Back to Jobs was pressed; its row stays marked in the list
			std::string filter = "All";
			std::string refused;
			Replay replay;
			int nextMode = -1;   // the Jobs place switch: -1 follows the setting, else an AgentTaskMode
			std::map<std::string, McpCardView> mcpCards;   // job id -> the Confirm card an outside agent's approve-class call left, and the last answer
		};

		Store& Shared()
		{
			static Store store;
			return store;
		}

		std::atomic<int> stepMillis{ 100 };

		// Auto mode (docs/plans/automode.md): the mode the next Task job gets. The switch of the Jobs place changes it for the next job only; it starts at the setting.
		AgentTaskMode DefaultTaskMode()
		{
			return AgentTaskModeFromText(RedSquirrelCapabilities::Setting("agent_task_mode_default"));
		}

		AgentTaskMode NextTaskMode()
		{
			Store& store = Shared();
			std::lock_guard<std::mutex> guard(store.lock);
			return (store.nextMode < 0 ? DefaultTaskMode() : static_cast<AgentTaskMode>(store.nextMode));
		}

		// What the window gives the failure triage cards (set once at start-up, read on the UI thread).
		JobsTriageHooks& TriageHooks()
		{
			static JobsTriageHooks hooks;
			return hooks;
		}

		SubmitOptions BackgroundLane()
		{
			SubmitOptions options;
			options.lane = TaskLane::Background;
			return options;
		}

		// A running agent job is one the person started and sees: it is written to the action log when it ends.
		SubmitOptions LoggedLane()
		{
			SubmitOptions options = BackgroundLane();
			options.logAction = true;
			return options;
		}

		std::filesystem::path DataFolder()
		{
			return DefaultDataFolder();
		}

		View Read(const Entry& entry)
		{
			View view;
			if (entry.run)
			{
				view.meta = entry.run->Meta();
				view.journal = entry.run->Journal();
				view.findings = entry.run->Findings();
				view.asking = entry.run->Asking();
				view.approval = entry.run->Approving();
				view.retries = entry.run->Retries();
				view.saved = entry.run->SavedEntries();
				view.journalFile = view.saved > 0;
				return view;
			}
			view.meta = entry.stored;
			view.journal = entry.storedJournal;
			view.findings = entry.storedFindings;
			view.saved = static_cast<int>(entry.storedJournal.size());
			view.journalFile = entry.journalFile;
			view.retries = static_cast<int>(std::count_if(view.journal.begin(), view.journal.end(), [](const AgentJobEntry& row) { return (row.state == "retried"); }));
			return view;
		}

		AgentJobMeta MetaOf(const Entry& entry)
		{
			return (entry.run ? entry.run->Meta() : entry.stored);
		}

		std::shared_ptr<Entry> Find(const std::string& id)
		{
			Store& store = Shared();
			std::lock_guard<std::mutex> guard(store.lock);
			for (const std::shared_ptr<Entry>& entry : store.entries)
				if (entry->id == id)
					return entry;
			return nullptr;
		}

		// Reads the jobs from disk. At app start (and a soft restart) a job still Running or Waiting for you is rewritten as Stopped first.
		std::vector<std::shared_ptr<Entry>> ReadDisk(const std::filesystem::path& data, bool markStopped)
		{
			if (markStopped)
				AgentJobsMarkStopped(data);
			std::vector<std::shared_ptr<Entry>> entries;
			for (AgentJobMeta& meta : AgentJobLoadAll(data))
			{
				auto entry = std::make_shared<Entry>();
				entry->id = meta.id;
				entry->storedJournal = AgentJobLoadJournal(data, meta.id);
				entry->storedFindings = AgentJobLoadFindings(data, meta.id);
				if (meta.preset == kTriagePreset)
					entry->triageStored = TriageJobLoadResult(data, meta.id);
				if (meta.preset == kNightlySummaryPreset)
					entry->summaryStored = NightlySummaryJobLoadResult(data, meta.id);
				if (meta.preset == kBisectPreset)
					entry->bisectStored = BisectJobLoadResult(data, meta.id);
				std::error_code error;
				entry->journalFile = std::filesystem::exists(AgentJobFolder(data, meta.id) / "journal.json", error);
				entry->stored = std::move(meta);
				entries.push_back(std::move(entry));
			}
			return entries;
		}

		// The shipped review cases (a file on disk) are read once, on the task hub, when the Jobs store loads: the state of a Review job scores against them every frame,
		// and reading the file there stalled the frame in which the first Review job appeared. Until they are read the scoring sees no case.
		struct ReviewCasesShared
		{
			std::mutex lock;
			bool asked = false;
			std::shared_ptr<const std::vector<ReviewCase>> cases;
		};

		ReviewCasesShared& SharedReviewCases()
		{
			static ReviewCasesShared shared;
			return shared;
		}

		void WarmReviewCases()
		{
			ReviewCasesShared& shared = SharedReviewCases();
			{
				std::lock_guard<std::mutex> guard(shared.lock);
				if (shared.asked)
					return;
				shared.asked = true;
			}
			TaskHub::Instance().Submit("Read the review cases", TaskKind::Model, [](TaskContext&)
				{
					std::string error;
					auto read = std::make_shared<const std::vector<ReviewCase>>(ReadReviewCases(ReviewCasesFile(), error));
					ReviewCasesShared& inner = SharedReviewCases();
					std::lock_guard<std::mutex> guard(inner.lock);
					inner.cases = std::move(read);
				});
		}

		// The first touch in this process reads the records (and marks the ones a closed app left running). A few small files.
		void EnsureLoaded()
		{
			WarmReviewCases();
			Store& store = Shared();
			{
				std::lock_guard<std::mutex> loading(store.loadLock);
				{
					std::lock_guard<std::mutex> guard(store.lock);
					if (store.loaded)
						return;
				}
				std::vector<std::shared_ptr<Entry>> entries = ReadDisk(DataFolder(), true);
				std::lock_guard<std::mutex> guard(store.lock);
				if (!store.loaded)
				{
					entries.insert(entries.end(), store.entries.begin(), store.entries.end());
					store.entries = std::move(entries);
					store.loaded = true;
				}
			}
			// Registered after loadLock is released: the core call must not run under it.
			AgentBranchSetLiveCheck([](const std::string& name)
				{
					const std::shared_ptr<Entry> entry = Find(name);
					return (entry && entry->run && entry->run->Meta().Active());
				});
		}

		// Jobs that an outside agent runs through the MCP server (rs mcp-agent) live in another process: their job files are read again every few seconds,
		// so a job it starts shows up here, with the executor mcp, and a Waiting for you card or a result appears while the app runs. Jobs of this process
		// are never touched (they have a run).
		void SyncMcpJobs()
		{
			static std::atomic<bool> working{ false };
			static std::chrono::steady_clock::time_point lastRead{};
			const auto now = std::chrono::steady_clock::now();
			if (now - lastRead < std::chrono::seconds(3) || working.exchange(true))
				return;
			lastRead = now;
			TaskHub::Instance().Submit("Read the MCP jobs", TaskKind::Model, [](TaskContext&)
				{
					const std::filesystem::path data = DataFolder();
					std::vector<std::shared_ptr<Entry>> read;
					std::map<std::string, McpCardView> cards;
					for (AgentJobMeta& meta : AgentJobLoadAll(data))
					{
						if (meta.executor != "mcp")
							continue;
						cards[meta.id] = ReadMcpCardView(AgentJobFolder(data, meta.id));
						auto entry = std::make_shared<Entry>();
						entry->id = meta.id;
						entry->storedJournal = AgentJobLoadJournal(data, meta.id);
						entry->storedFindings = AgentJobLoadFindings(data, meta.id);
						std::error_code error;
						entry->journalFile = std::filesystem::exists(AgentJobFolder(data, meta.id) / "journal.json", error);
						entry->stored = std::move(meta);
						read.push_back(std::move(entry));
					}
					Store& inner = Shared();
					{
						std::lock_guard<std::mutex> guard(inner.lock);
						for (auto& [jobId, cardView] : cards)
						{
							const auto kept = inner.mcpCards.find(jobId);
							if (kept != inner.mcpCards.end() && kept->second.answering)
								continue;   // the answer is being written: keep what the click showed
							inner.mcpCards[jobId] = std::move(cardView);
						}
						for (std::shared_ptr<Entry>& fresh : read)
						{
							const auto known = std::find_if(inner.entries.begin(), inner.entries.end(), [&fresh](const std::shared_ptr<Entry>& entry) { return (entry->id == fresh->id); });
							if (known == inner.entries.end())
								inner.entries.push_back(std::move(fresh));
							else if (!(*known)->run)
								*known = std::move(fresh);   // a new object: the frame that still draws the old one keeps its copy
						}
					}
					working = false;
				}, BackgroundLane());
		}

		void Advance(const std::shared_ptr<AgentJobRun>& run, const std::string& title)
		{
			TaskHub::Instance().Submit("Agent job " + title, TaskKind::Model, [run](TaskContext& context) { run->Advance(context.CancelFlag()); }, LoggedLane());
		}

		void ContinueJob(const std::string& id)
		{
			const std::shared_ptr<Entry> entry = Find(id);
			if (entry && entry->run && entry->run->Continue())
				Advance(entry->run, entry->id);
		}

		// Pause after this step, and Continue in auto mode: the mode switch saves the job's file, so it runs off the UI thread.
		void PauseAfterThisStep(const std::string& id)
		{
			const std::shared_ptr<Entry> entry = Find(id);
			if (!entry || !entry->run)
				return;
			const std::shared_ptr<AgentJobRun> run = entry->run;
			// Normal lane, not Background: the job itself holds a Background worker, and the pause must not wait behind it.
			TaskHub::Instance().Submit("Pause agent job " + id, TaskKind::Model, [run](TaskContext&) { run->SetMode(AgentTaskMode::Step); }, SubmitOptions());
		}

		void ContinueInAutoMode(const std::string& id)
		{
			const std::shared_ptr<Entry> entry = Find(id);
			if (!entry || !entry->run)
				return;
			const std::shared_ptr<AgentJobRun> run = entry->run;
			TaskHub::Instance().Submit("Agent job " + entry->id, TaskKind::Model, [run](TaskContext& context)
				{
					if (run->SetMode(AgentTaskMode::Auto).empty() && run->Continue())
						run->Advance(context.CancelFlag());
				}, LoggedLane());
		}

		void StopJob(const std::string& id)
		{
			const std::shared_ptr<Entry> entry = Find(id);
			if (!entry || !entry->run)
				return;
			const std::shared_ptr<AgentJobRun> run = entry->run;
			TaskHub::Instance().Submit("Stop agent job " + id, TaskKind::Model, [run](TaskContext&) { run->Stop(); }, BackgroundLane());
		}

		std::string Slug(const std::string& title, const std::string& seed, std::string& slug)
		{
			slug = AgentSlug(title);
			return (slug + "-" + AgentNewId(seed));
		}

		void Register(const std::shared_ptr<Entry>& entry)
		{
			Store& store = Shared();
			std::lock_guard<std::mutex> guard(store.lock);
			store.entries.push_back(entry);
			store.openId = entry->id;
			store.replay = Replay();
		}

		const FlowRegistry& MergeNodes()
		{
			static const FlowRegistry registry = []
			{
				FlowRegistry made;
				RegisterAgentNodes(made);
				return made;
			}();
			return registry;
		}

		// The closing step of a Task job whose flow ends with the Run flow node "Merge agent branch" (docs/plans/mergeflow.md). Runs on the job's thread,
		// on the Background lane, after the last step passed; it blocks at the Confirm card ("Waiting for you"). The call is one step of the job's budget;
		// the nested steps are journal rows under the Run flow row.
		AgentJobFinish RunMergeFlow(AgentJobRun& job, const std::shared_ptr<MergeLive>& live, const std::string& name, const std::string& title)
		{
			AgentJobFinish finish;
			const AgentBranchMergeTarget target = AgentBranchMergeTargetOf(name);
			if (!target.found)
			{
				finish.status = "Failed";
				finish.reason = "The job's worktree is not there";
				return finish;
			}
			const auto library = std::make_shared<FlowPresetLibrary>(MergeNodes(), PresetFolders(target.repoRoot), FeedbackFile(UserDataFolder()));
			const auto loadFlow = [library](const std::string& flowName) -> std::unique_ptr<FlowGraph>
			{
				for (const PresetEntry& preset : library->List())
					if (preset.name == flowName)
						return library->Load(preset.id);
				return nullptr;
			};
			if (!loadFlow("Merge agent branch"))
			{
				finish.status = "Failed";
				finish.reason = "The playbook preset Merge agent branch was not found";
				return finish;
			}
			FlowGraph outer(MergeNodes());
			outer.name = title;
			FlowNode* call = outer.Add("NodeSubflow", "Run playbook: Merge agent branch");
			call->Property("flow")->value = "Merge agent branch";
			call->Property("inputs")->value = "agent_branch";
			call->Property("outputs")->value = "merge_status\nmerge_branch\nmerge_tip\nmerge_reason\nend_reason";
			outer.Connect(kStartNodeId, kPin1, call->id, kPin1);
			outer.Connect(call->id, kPin1, kEndNodeId, kPin1);

			const auto parentRow = std::make_shared<int>(0);
			const auto self = std::make_shared<std::weak_ptr<AgentMergeRun>>();
			AgentMergeRunSetup mergeSetup;
			mergeSetup.context.worktree = target.worktree;
			mergeSetup.context.personRepo = target.repoRoot;
			mergeSetup.context.job = target.job;
			mergeSetup.context.agentBranch = target.agentBranch;
			mergeSetup.backend = AgentMergeStubBackend();   // the scripted job: nothing is built, the stub tests pass
			mergeSetup.ignoredUntracked = { "notes-dirty.txt" };   // the click walk's scripted dirty file (agent.stub_dirty)
			AgentJobRun* const owner = &job;
			mergeSetup.addRow = [owner, parentRow](const AgentNestedRow& row, bool save) { owner->AddNestedRow(*parentRow, 1, row, save); };
			mergeSetup.confirm = [owner](const AgentMergeCard& card, const std::function<std::string()>& action)
			{
				switch (owner->AwaitConfirm("merge.move", card.question, card.detail, card.accept, card.decline, action))
				{
				case AgentJobRun::ConfirmAnswer::Confirmed:
					return AgentMergeAnswer::Moved;
				case AgentJobRun::ConfirmAnswer::Declined:
					return AgentMergeAnswer::Declined;
				default:
					return AgentMergeAnswer::Stopped;
				}
			};
			mergeSetup.stepEnded = [owner, self]
			{
				if (const std::shared_ptr<AgentMergeRun> merge = self->lock())
					merge->RefreshFacts();
				owner->SaveNow();   // the journal is written once per step
			};
			mergeSetup.stopRequested = [owner] { return owner->StopRequested(); };
			const auto merge = std::make_shared<AgentMergeRun>(mergeSetup);
			*self = merge;

			const int stepsBefore = job.Meta().budget.stepsUsed;
			*parentRow = job.BeginNested("Merge agent branch", "agent_branch=" + target.agentBranch);
			{
				std::lock_guard<std::mutex> guard(live->lock);
				live->run = merge;
				live->called = true;
				live->parentRow = *parentRow;
				live->stepsForCall = job.Meta().budget.stepsUsed - stepsBefore;
				live->depthSeen = 1;
				live->calledBy = title;
			}
			AgentServices services;
			services.merge = merge;
			services.loadFlow = loadFlow;
			services.onNested = [owner, merge](const AgentNestedEvent& event)
			{
				if (event.kind == AgentNestedEvent::Kind::Step)
					merge->NoteNested(event.stepsDone, event.stepCap);
				owner->PollCancel();   // the task hub's flag becomes a stop request between the nested steps
			};
			FlowContext context;
			context.services = &services;
			context.values["agent_branch"] = target.agentBranch;
			context.cancel = &job.StopFlag();
			const auto began = std::chrono::steady_clock::now();
			const NodeResult result = RunFlowInline(outer, context);
			merge->RefreshFacts();
			const AgentMergeInfo info = merge->Info();
			const long long took = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - began).count();
			const std::string endReason = context.values.count("end_reason") != 0 ? context.values["end_reason"] : std::string();
			job.EndNested(*parentRow, info.status.empty() ? std::string("ended") : info.status, took);
			if (job.StopRequested())
			{
				finish.status = "Stopped";
				finish.reason = job.StopText();
			}
			else if (!endReason.empty())
			{
				finish.status = "Stopped";
				finish.reason = endReason;
			}
			else if (result.state == NodeState::Error)
			{
				finish.status = "Failed";
				finish.reason = result.message;
			}
			return finish;
		}

		std::string ShortTime(const std::string& iso)
		{
			return (iso.size() >= 19 ? iso.substr(11, 8) : iso);
		}

		std::string DurationText(long long milliseconds)
		{
			if (milliseconds < 1000)
				return std::to_string(milliseconds) + " ms";
			char buffer[32];
			snprintf(buffer, sizeof(buffer), "%.1f s", static_cast<double>(milliseconds) / 1000.0);
			return buffer;
		}

		std::string Underscored(std::string name)
		{
			std::replace(name.begin(), name.end(), '.', '_');
			return name;
		}

		ChipState ClassTone(AgentToolClass cls)
		{
			return (cls == AgentToolClass::Read ? ChipState::Info : cls == AgentToolClass::Change ? ChipState::Warn : ChipState::Bad);
		}

		// The chip of a tool's class: an item with the id "##toolClass_<tool>" under the drawn chip.
		void ToolClassChip(const RedSquirrelTheme& theme, const AgentToolSpec& spec)
		{
			const ImVec2 at = ImGui::GetCursorScreenPos();
			const std::string id = "##toolClass_" + Underscored(spec.name);
			ImGui::InvisibleButton(id.c_str(), ImVec2(theme.metrics.Scaled(76.0f), ImGui::GetFrameHeight()));
			if (ImGui::IsItemHovered())
				ImGui::SetTooltip("%s: %s\nJobs: %s%s. Limit %d s.\nUses: %s", spec.name.c_str(), spec.summary.c_str(), spec.review ? "Review, " : "", "Task", spec.timeLimitMs / 1000, spec.uses.c_str());
			ImGui::SetCursorScreenPos(at);
			StateChip(theme, AgentToolClassName(spec.cls), ClassTone(spec.cls));
		}

		// The Tools section. compact: the Jobs place's list (name and class chip, three groups side by side); else the job view's full table.
		void DrawTools(const RedSquirrelTheme& theme, bool compact)
		{
			SectionLabel(theme, "Tools");
			const std::vector<AgentToolSpec>& specs = AgentToolSpecs();
			if (compact)
			{
				TextDisabledWrapped("What a job may call, with its class: read looks only, change writes inside the job's worktree, approve always asks you first. There is no push and no shell.");
				const int groups = 3;
				const int rows = (static_cast<int>(specs.size()) + groups - 1) / groups;
				if (ImGui::BeginTable("##toolsList", groups * 2, ImGuiTableFlags_SizingStretchProp))
				{
					for (int group = 0; group < groups; ++group)
					{
						ImGui::TableSetupColumn("Tool");
						ImGui::TableSetupColumn("Class", ImGuiTableColumnFlags_WidthFixed, theme.metrics.Scaled(84.0f));
					}
					for (int row = 0; row < rows; ++row)
					{
						ImGui::TableNextRow();
						for (int group = 0; group < groups; ++group)
						{
							const std::size_t at = static_cast<std::size_t>(group * rows + row);
							ImGui::TableNextColumn();
							if (at >= specs.size())
							{
								ImGui::TableNextColumn();
								continue;
							}
							ImGui::AlignTextToFramePadding();
							ImGui::TextUnformatted(specs[at].name.c_str());
							ImGui::TableNextColumn();
							ToolClassChip(theme, specs[at]);
						}
					}
					ImGui::EndTable();
				}
				return;
			}
			if (ImGui::BeginTable("##toolsFull", 5, ImGuiTableFlags_RowBg | ImGuiTableFlags_Borders | ImGuiTableFlags_SizingStretchProp))
			{
				ImGui::TableSetupColumn("Tool");
				ImGui::TableSetupColumn("Class", ImGuiTableColumnFlags_WidthFixed, theme.metrics.Scaled(84.0f));
				ImGui::TableSetupColumn("Jobs", ImGuiTableColumnFlags_WidthFixed, theme.metrics.Scaled(96.0f));
				ImGui::TableSetupColumn("Limit", ImGuiTableColumnFlags_WidthFixed, theme.metrics.Scaled(56.0f));
				ImGui::TableSetupColumn("Does");
				ImGui::TableHeadersRow();
				for (const AgentToolSpec& spec : specs)
				{
					ImGui::TableNextRow();
					ImGui::TableNextColumn();
					ImGui::TextUnformatted(spec.name.c_str());
					ImGui::TableNextColumn();
					StateChip(theme, AgentToolClassName(spec.cls), ClassTone(spec.cls));
					ImGui::TableNextColumn();
					ImGui::TextUnformatted(spec.review && spec.cls != AgentToolClass::Change ? "Review, Task" : "Task");
					ImGui::TableNextColumn();
					ImGui::Text("%d s", spec.timeLimitMs / 1000);
					ImGui::TableNextColumn();
					ImGui::TextUnformatted(spec.summary.c_str());
				}
				ImGui::EndTable();
			}
		}

		ChipState StatusTone(const AgentJobMeta& meta)
		{
			if (meta.status == "Done")
				return ChipState::Ok;
			if (meta.status == "Failed")
				return ChipState::Bad;
			if (meta.status == "Stopped")
				return meta.endReason.rfind("Budget reached", 0) == 0 ? ChipState::Warn : ChipState::Neutral;
			return (meta.status == "Waiting for you" ? ChipState::Warn : ChipState::Info);
		}

		bool Matches(const AgentJobMeta& meta, const std::string& filter)
		{
			return (filter == "All" || meta.KindLabel() == filter);
		}

		// A bar for one budget: an item with the given id, then the words beside it.
		void BudgetBar(const RedSquirrelTheme& theme, const char* id, double used, double limit)
		{
			const float width = (std::max)(ImGui::GetContentRegionAvail().x - theme.metrics.Scaled(12.0f), theme.metrics.Scaled(60.0f));
			const float height = theme.metrics.Scaled(12.0f);
			const ImVec2 at = ImGui::GetCursorScreenPos();
			ImGui::InvisibleButton(id, ImVec2(width, height));
			const double fraction = (limit > 0.0 ? (std::min)(used / limit, 1.0) : 0.0);
			ImDrawList* drawList = ImGui::GetWindowDrawList();
			const float rounding = height * 0.5f;
			drawList->AddRectFilled(at, ImVec2(at.x + width, at.y + height), ToU32(theme.Get(Token::Surface2)), rounding);
			if (fraction > 0.0)
			{
				const Token tone = (used >= limit ? Token::Error : fraction >= 0.8 ? Token::Warning : Token::Success);
				drawList->AddRectFilled(at, ImVec2(at.x + width * static_cast<float>(fraction), at.y + height), ToU32(theme.Get(tone)), rounding);
			}
		}

		// One line per job (kind chip, name, status chip, budget summary, start time, Open button), so several rows fit under the Tools list.
		void DrawRow(const RedSquirrelTheme& theme, const Entry& entry, const AgentJobMeta& meta, const std::string& lastId)
		{
			ImGui::PushID(entry.id.c_str());
			ImGui::AlignTextToFramePadding();
			StateChip(theme, meta.KindLabel().c_str(), meta.IsTask() ? ChipState::Info : ChipState::Neutral);
			if (meta.executor == "mcp")
			{
				ImGui::SameLine();
				StateChip(theme, "mcp", ChipState::Neutral);   // an outside agent runs this job through the MCP server
			}
			ImGui::SameLine();
			const ImVec4 accent = ToVec4(theme.Get(Token::Accent));
			FittedText(meta.title, (std::max)(theme.metrics.Scaled(160.0f), ImGui::GetContentRegionAvail().x * 0.3f), (entry.id == lastId ? &accent : nullptr));   // the job you came back from is marked; a long job name leaves room for the status chip and the Open button
			ImGui::SameLine();
			const std::string status = meta.endReason.empty() ? meta.status : meta.status + ": " + meta.endReason;
			StateChip(theme, status.c_str(), StatusTone(meta));
			if (meta.Active() && meta.budget.stepsLimit > 0)
			{
				ImGui::SameLine();
				const float fraction = (std::min)(static_cast<float>(meta.budget.stepsUsed) / static_cast<float>(meta.budget.stepsLimit), 1.0f);
				const float barHeight = ImGui::GetFrameHeight() * 0.6f;
				ImGui::ProgressBar(fraction, ImVec2(theme.metrics.Scaled(64.0f), barHeight), "");
				if (ImGui::IsItemHovered())
					ImGui::SetTooltip("%s\n%.1f of %d minutes, %d of %d tokens", meta.budget.Summary().c_str(), meta.budget.minutesUsed, meta.budget.minutesLimit, meta.budget.tokensUsed, meta.budget.tokensLimit);
			}
			ImGui::SameLine();
			ImGui::TextDisabled("%s  Started %s", meta.budget.Summary().c_str(), ShortTime(meta.started).c_str());
			ImGui::SameLine();
			if (MotionButton(("Open job " + meta.title + "##open").c_str()))
			{
				Store& store = Shared();
				std::lock_guard<std::mutex> guard(store.lock);
				store.openId = entry.id;
				store.replay = Replay();
			}
			// Second line: what the job works on (a Task's agent branch, else the flow preset), cut with a tooltip.
			const std::string what = (meta.IsTask() && !meta.branch.empty() ? "Branch " + meta.branch : meta.preset.empty() ? std::string() : "Playbook " + meta.preset);
			if (!what.empty())
			{
				ImGui::Indent(theme.metrics.Scaled(8.0f));
				const ImVec4 dim = ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled);
				FittedText(what, ImGui::GetContentRegionAvail().x, &dim);
				ImGui::Unindent(theme.metrics.Scaled(8.0f));
			}
			ImGui::PopID();
		}

		void DrawList(const RedSquirrelTheme& theme)
		{
			Store& store = Shared();
			std::vector<std::shared_ptr<Entry>> entries;
			std::string filter;
			std::string refused;
			std::string lastId;
			{
				std::lock_guard<std::mutex> guard(store.lock);
				entries = store.entries;
				lastId = store.lastId;
				filter = store.filter;
				refused = store.refused;
			}
			if (!refused.empty())
				TextColoredWrapped(ToVec4(theme.Get(Token::Warning)), "%s", refused.c_str());
			DrawTools(theme, true);
			ImGui::Spacing();
			{
				// Failure triage (docs/plans/triage.md): the newest failed Nightly report, as cards. Reads only.
				const JobsTriageHooks& hooks = TriageHooks();
				const std::string reason = (hooks.reason ? hooks.reason() : std::string("Failure triage is not available here."));
				ImGui::BeginDisabled(!reason.empty());
				if (MotionButton("Triage failures"))
				{
					const JobsStartResult started = JobsStartTriage(std::string(), 0);
					if (!started.problem.empty() || !started.refusal.empty())
					{
						Store& inner = Shared();
						std::lock_guard<std::mutex> guard(inner.lock);
						inner.refused = (started.problem.empty() ? started.refusal : started.problem);
					}
					else
						JobsOpen(started.id);
				}
				ImGui::EndDisabled();
				ImGui::SameLine();
				TextDisabledWrapped("%s", reason.empty() ? "Groups the failures of the newest failed Nightly report and drafts bug reports. Reads only." : reason.c_str());
				// Phase 3 step 6d: the Nightly summary of the newest report (docs/plans/nightlysummary.md). Reads only.
				const std::string summaryReason = (hooks.summaryReason ? hooks.summaryReason() : std::string("The Nightly summary is not available here."));
				ImGui::BeginDisabled(!summaryReason.empty());
				if (MotionButton("Summarize"))
				{
					const JobsStartResult started = JobsStartNightlySummary(std::string(), 0);
					if (!started.problem.empty() || !started.refusal.empty())
					{
						Store& inner = Shared();
						std::lock_guard<std::mutex> guard(inner.lock);
						inner.refused = (started.problem.empty() ? started.refusal : started.problem);
					}
					else
						JobsOpen(started.id);
				}
				ImGui::EndDisabled();
				ImGui::SameLine();
				TextDisabledWrapped("%s", summaryReason.empty() ? "One card for the newest Nightly report: what changed since the previous night, flaky tests, timings, commits. Reads only." : summaryReason.c_str());
			}
			ImGui::Spacing();
			if (entries.empty())
			{
				EmptyState(theme, ICON_FA_LIST_CHECK, "No jobs yet. Send a Review or Task from a branch page.");
				return;
			}
			for (const char* name : { "All", "Review", "Task" })
			{
				const bool active = (filter == name);
				if (active)
					ImGui::PushStyleColor(ImGuiCol_Text, ToVec4(theme.Get(Token::Accent)));
				if (ChipButton(theme, (std::string("Show ") + name).c_str()))
				{
					std::lock_guard<std::mutex> guard(store.lock);
					store.filter = name;
				}
				if (active)
					ImGui::PopStyleColor();
				ImGui::SameLine();
			}
			ImGui::NewLine();
			std::vector<std::pair<std::shared_ptr<Entry>, AgentJobMeta>> running;
			std::vector<std::pair<std::shared_ptr<Entry>, AgentJobMeta>> past;
			for (auto it = entries.rbegin(); it != entries.rend(); ++it)   // newest first
			{
				AgentJobMeta meta = MetaOf(**it);
				if (!Matches(meta, filter))
					continue;
				(meta.Active() ? running : past).push_back({ *it, std::move(meta) });
			}
			ImGui::Spacing();
			SectionLabel(theme, "Running");
			if (running.empty())
				TextDisabledWrapped("Nothing is running.");
			for (const auto& [entry, meta] : running)
				DrawRow(theme, *entry, meta, lastId);
			ImGui::Spacing();
			SectionLabel(theme, "Past");
			if (past.empty())
				TextDisabledWrapped("Nothing here yet.");
			for (const auto& [entry, meta] : past)
				DrawRow(theme, *entry, meta, lastId);
		}

		void DrawJournal(const RedSquirrelTheme& theme, const View& view, const Replay& replay, const AgentMergeInfo* merge = nullptr)
		{
			SectionLabel(theme, "Journal");
			TextDisabledWrapped("One row per try and one per tool call, saved as they happen. A tool call shows its Class, Outcome (allowed, refused, declined) and Reason.");
			if (view.journal.empty())
			{
				TextDisabledWrapped("No step has run yet.");
				return;
			}
			if (view.meta.Active())
			{
				// The newest step first, so a long journal need not be scrolled to see how far the job got.
				const AgentJobEntry& newest = view.journal.back();
				const ImVec4 dim = ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled);
				FittedText("Latest: step " + std::to_string(newest.n) + ", " + newest.step + (newest.tool.empty() ? std::string() : " with " + newest.tool), ImGui::GetContentRegionAvail().x, &dim);
			}
			if (merge != nullptr && merge->nestedCap > 0)
				ImGui::Text("Nested %d of %d", merge->nestedSteps, merge->nestedCap);   // the nested flow's steps against its own cap
			if (!ImGui::BeginTable("##jobJournal", 11, ImGuiTableFlags_RowBg | ImGuiTableFlags_Borders | ImGuiTableFlags_Resizable | ImGuiTableFlags_SizingStretchProp))
				return;
			ImGui::TableSetupColumn("#", ImGuiTableColumnFlags_WidthFixed, theme.metrics.Scaled(32.0f));
			ImGui::TableSetupColumn("Time", ImGuiTableColumnFlags_WidthFixed, theme.metrics.Scaled(76.0f));
			ImGui::TableSetupColumn("Step");
			ImGui::TableSetupColumn("Tool");
			ImGui::TableSetupColumn("Class", ImGuiTableColumnFlags_WidthFixed, theme.metrics.Scaled(64.0f));
			ImGui::TableSetupColumn("Outcome", ImGuiTableColumnFlags_WidthFixed, theme.metrics.Scaled(76.0f));
			ImGui::TableSetupColumn("Reason");
			ImGui::TableSetupColumn("Model", ImGuiTableColumnFlags_WidthFixed, theme.metrics.Scaled(72.0f));
			ImGui::TableSetupColumn("Duration", ImGuiTableColumnFlags_WidthFixed, theme.metrics.Scaled(84.0f));
			ImGui::TableSetupColumn("Tokens", ImGuiTableColumnFlags_WidthFixed, theme.metrics.Scaled(64.0f));
			ImGui::TableSetupColumn("Result");
			ImGui::TableHeadersRow();
			for (const AgentJobEntry& row : view.journal)
			{
				ImGui::TableNextRow();
				if (replay.on && row.n == replay.step)
					ImGui::TableSetBgColor(ImGuiTableBgTarget_RowBg0, ToU32(theme.Get(Token::Surface2)));
				ImGui::TableNextColumn();
				ImGui::Text("%d", row.n);
				ImGui::TableNextColumn();
				ImGui::TextUnformatted(ShortTime(row.time).c_str());
				ImGui::TableNextColumn();
				const float indent = theme.metrics.Scaled(14.0f) * static_cast<float>(row.depth);
				if (row.depth > 0)
					ImGui::Indent(indent);   // a row of a nested flow sits under its Run flow row
				FittedText(row.step, ImGui::GetContentRegionAvail().x);
				if (row.depth > 0)
					ImGui::Unindent(indent);
				ImGui::TableNextColumn();
				ImGui::TextUnformatted(row.tool.c_str());
				ImGui::TableNextColumn();
				ImGui::TextUnformatted(row.cls.c_str());
				ImGui::TableNextColumn();
				ImGui::TextUnformatted(row.outcome.c_str());
				ImGui::TableNextColumn();
				FittedText(row.reason, ImGui::GetContentRegionAvail().x);
				ImGui::TableNextColumn();
				ImGui::TextUnformatted(row.model.c_str());
				ImGui::TableNextColumn();
				ImGui::TextUnformatted(DurationText(row.durationMs).c_str());
				ImGui::TableNextColumn();
				ImGui::Text("%d", row.tokens);
				ImGui::TableNextColumn();
				FittedText((row.state == "done" ? row.result : row.state + ": " + row.result), ImGui::GetContentRegionAvail().x);
			}
			ImGui::EndTable();
		}

		// Replay shows the journal one step at a time. Nothing runs again: no tool is called and no file is touched.
		void DrawReplay(const View& view, const Replay& replay, int commits)
		{
			Store& store = Shared();
			const int total = static_cast<int>(view.journal.size());
			if (total == 0)
				return;
			if (!replay.on)
			{
				if (MotionButton("Replay"))
				{
					std::lock_guard<std::mutex> guard(store.lock);
					store.replay.on = true;
					store.replay.step = 1;
					store.replay.journalAtStart = view.journal.size();
					store.replay.commitsAtStart = commits;
				}
				ImGui::SameLine();
				TextDisabledWrapped("Shows the journal one step at a time. Nothing is run again and no file is touched.");
				return;
			}
			const int step = (std::clamp)(replay.step, 1, total);
			ImGui::BeginDisabled(step <= 1);
			if (MotionButton("Previous"))
			{
				std::lock_guard<std::mutex> guard(store.lock);
				store.replay.step = step - 1;
			}
			ImGui::EndDisabled();
			ImGui::SameLine();
			ImGui::BeginDisabled(step >= total);
			if (MotionButton("Next"))
			{
				std::lock_guard<std::mutex> guard(store.lock);
				store.replay.step = step + 1;
			}
			ImGui::EndDisabled();
			ImGui::SameLine();
			ImGui::Text("Replay: step %d of %d", step, total);
			ImGui::SameLine();
			if (MotionButton("End replay"))
			{
				std::lock_guard<std::mutex> guard(store.lock);
				store.replay = Replay();
			}
			const AgentJobEntry& row = view.journal[static_cast<std::size_t>(step - 1)];
			TextDisabledWrapped("%s with %s%s (%s, %d tokens, %s). In: %s. Out: %s", row.step.c_str(), row.tool.c_str(),
				row.IsToolCall() ? (" [" + row.cls + ", " + row.outcome + (row.reason.empty() ? std::string() : ": " + row.reason) + "]").c_str() : "", row.model.c_str(), row.tokens,
				DurationText(row.durationMs).c_str(), row.inputs.c_str(), row.result.c_str());
		}

		ChipState SeverityTone(const std::string& severity)
		{
			return (severity == "error" ? ChipState::Bad : severity == "warning" ? ChipState::Warn : ChipState::Info);
		}

		std::string Camel(const std::string& rule)
		{
			std::string out;
			bool upper = true;
			for (const char letter : rule)
			{
				if (!std::isalnum(static_cast<unsigned char>(letter)))
				{
					upper = true;
					continue;
				}
				out += (upper ? static_cast<char>(std::toupper(static_cast<unsigned char>(letter))) : letter);
				upper = false;
			}
			return out;
		}

		// The scripted fix: no model. Step 1 changes one source file under the worktree; step 2 adds a test file and makes the one commit.
		std::shared_ptr<std::vector<AgentPlannedStep>> FixPlan(const AgentJobFinding& finding)
		{
			const std::string stem = "ReviewFix" + Camel(finding.check);
			const std::string note = "// Scripted fix for " + finding.check + " at " + finding.path + ":" + std::to_string(finding.line) + ".\n";
			auto plan = std::make_shared<std::vector<AgentPlannedStep>>();
			plan->push_back({ "Fix", { { "file.write", { { "path", "src/" + stem + ".cpp" }, { "content", note + "int " + stem + "() { return 0; }\n" } } } } });
			plan->push_back({ "Test and commit", {
				{ "file.write", { { "path", "tests/" + stem + "Tests.cpp" }, { "content", note + "// A test that calls " + stem + "() and expects 0.\n" } } },
				{ "git.commit", { { "message", "fix(demo): " + finding.check } } } } });
			return plan;
		}

		void StartFix(const std::shared_ptr<Entry>& from, const AgentJobFinding& finding, const std::vector<AgentJobFinding>& all);

		// The Review job's findings, as rows: file:line, rule, reason with its Why, the source and severity chips, Fix this n and Hide n.
		void DrawReviewFindings(const RedSquirrelTheme& theme, const std::shared_ptr<Entry>& entry, const View& view)
		{
			SectionLabel(theme, "Review findings");
			const std::string note = entry->run ? entry->run->ResultNote() : std::string();
			if (!note.empty())
				TextDisabledWrapped("%s", note.c_str());
			if (view.findings.empty())
			{
				if (note.empty())
					TextDisabledWrapped("No findings%s.", view.meta.Active() ? " yet" : "");
				return;
			}
			int hiddenCount = 0;
			for (std::size_t index = 0; index < view.findings.size(); ++index)
			{
				const AgentJobFinding& finding = view.findings[index];
				const std::string findingId = (finding.id.empty() ? finding.check + "@" + finding.path + ":" + std::to_string(finding.line) : finding.id);
				if (entry->hidden.count(findingId) != 0)
				{
					++hiddenCount;
					continue;
				}
				const int number = static_cast<int>(index) + 1;
				ImGui::PushID(number);
				ImGui::AlignTextToFramePadding();
				ImGui::Text("%d", number);
				ImGui::SameLine();
				ImGui::TextUnformatted((finding.path + ":" + std::to_string(finding.line)).c_str());
				ImGui::SameLine();
				ImGui::TextColored(ToVec4(theme.Get(Token::Accent)), "%s", finding.check.c_str());
				ImGui::SameLine();
				StateChip(theme, (finding.source.empty() ? std::string("rules") : finding.source).c_str(), ChipState::Neutral);
				ImGui::SameLine();
				StateChip(theme, finding.severity.c_str(), SeverityTone(finding.severity));
				if (!finding.confidence.empty())
				{
					ImGui::SameLine();
					ImGui::TextDisabled("%s confidence", finding.confidence.c_str());
				}
				ImGui::TextWrapped("%s", finding.text.c_str());
				if (!finding.evidence.empty())
					TextDisabledWrapped("Why: %s", finding.evidence.c_str());
				else
					TextDisabledWrapped("Why: %s", finding.text.c_str());
				if (!finding.explainedBy.empty() && finding.explainedBy != "rules")
					TextDisabledWrapped("Reason written by the %s model; the finding itself is from the rules.", finding.explainedBy.c_str());
				if (MotionButton(("Fix this " + std::to_string(number) + "##fix").c_str()))
					StartFix(entry, finding, view.findings);
				ImGui::SameLine();
				if (MotionButton(("Hide " + std::to_string(number) + "##hide").c_str()))
					entry->hidden.insert(findingId);
				ImGui::SameLine();
				{
					const AgentCopyRequest request = AgentCopyForJobFinding(finding.check, finding.path, finding.line, finding.text);
					CopyToAgentButton(theme, "##findingAgent", request.cacheId, [request] { return request.arguments; });
				}
				ImGui::Spacing();
				ImGui::PopID();
			}
			if (hiddenCount > 0)
			{
				TextDisabledWrapped("%d hidden on this card.", hiddenCount);
				if (ImGui::SmallButton("Show hidden"))
					entry->hidden.clear();
			}
			TextDisabledWrapped("Fix this starts a Task job step by step on its own agent branch. Nothing is pushed, merged or sent to Azure DevOps.");
		}

		// Phase 3 step 4: review_* (the newest Review job of the review engine), fix_* (the newest Fix this job), and the person's folder.
		void AddReviewState(Json& json, const std::vector<std::shared_ptr<Entry>>& entries)
		{
			json["review_model_slot"] = ReviewSourceSetting();
			json["review_network"] = "no";
			json["agent_branch_exists"] = AgentBranchAnyBranch() ? "yes" : "no";
			bool userUnchanged = true;
			std::shared_ptr<Entry> lastReview;
			std::shared_ptr<Entry> lastFix;
			for (const std::shared_ptr<Entry>& entry : entries)
			{
				if (entry->review)
				{
					lastReview = entry;
					if (entry->reviewUnchanged && !entry->reviewUnchanged->load())
						userUnchanged = false;
				}
				if (!entry->fixFindingId.empty())
					lastFix = entry;
			}
			json["agent_user_head_unchanged"] = userUnchanged ? "yes" : "no";
			if (lastReview)
			{
				const View view = Read(*lastReview);
				json["review_tokens"] = view.meta.budget.tokensUsed;
				std::set<std::string> tools;
				int changeCalls = 0;
				bool readOnly = true;
				for (const AgentJobEntry& row : view.journal)
				{
					if (!row.IsToolCall())
						continue;
					tools.insert(row.tool);
					if (row.cls != "read" && row.cls != "run")   // a run tool starts a program (checks, tests) but changes nothing
					{
						++changeCalls;
						readOnly = false;
					}
				}
				std::string used;
				for (const std::string& tool : tools)
					used += (used.empty() ? "" : ",") + tool;
				json["review_tools_used"] = used;
				json["review_tools_read_only"] = readOnly ? "yes" : "no";
				json["review_change_calls"] = changeCalls;
				// Scored against the shipped case of this branch (the card is what the person reads, so the card is what is scored).
				std::shared_ptr<const std::vector<ReviewCase>> cases;
				{
					ReviewCasesShared& shared = SharedReviewCases();
					std::lock_guard<std::mutex> guard(shared.lock);
					cases = shared.cases;
				}
				const std::vector<ReviewCase> noCases;
				ReviewGiven given;
				std::set<std::string> sources;
				bool complete = !view.findings.empty();
				for (const AgentJobFinding& each : view.findings)
				{
					const ReviewFinding finding = ReviewFromJobFinding(each);
					given.findings.push_back(finding);
					sources.insert(finding.source);
					complete = complete && ReviewFindingComplete(finding);
				}
				int hit = 0;
				int invented = 0;
				int forbidden = 0;
				for (const ReviewCase& reviewCase : (cases ? *cases : noCases))
					if (reviewCase.branch == lastReview->reviewBranch)
					{
						const ReviewRow row = ScoreReview(reviewCase, given);
						hit = row.found;
						invented = row.invented;
						forbidden = row.forbidden;
					}
				std::string sourceList;
				for (const std::string& source : sources)
					sourceList += (sourceList.empty() ? "" : ",") + source;
				json["review_findings_seeded_hit"] = hit;
				json["review_findings_invented"] = invented;
				json["review_findings_forbidden"] = forbidden;
				json["review_findings_sources"] = sourceList;
				json["review_findings_complete"] = complete ? "yes" : "no";
			}
			if (lastFix)
			{
				const AgentBranchJobDetail detail = AgentBranchDetailOf(lastFix->id);
				json["fix_job_name"] = MetaOf(*lastFix).title;
				json["fix_finding_id"] = lastFix->fixFindingId;
				json["fix_job_commits"] = detail.commits;
				json["fix_branch_commits"] = detail.commits;
				json["fix_commit_has_test"] = detail.hasTestFile ? "yes" : "no";
				std::string now;
				if (const std::shared_ptr<Entry> source = Find(lastFix->fixOfJob))
					for (const AgentJobFinding& each : Read(*source).findings)
						now += (now.empty() ? "" : ",") + each.id;
				json["fix_review_findings_unchanged"] = (now == lastFix->fixSnapshot) ? "yes" : "no";
			}
		}

		// "" when the group has a commit range to bisect, else why not (the card shows it next to the disabled button).
		std::string TriageBisectReason(const TriageResult& result, const TriageGroup& group)
		{
			if (group.test.empty())
				return "No test name to run.";
			if (result.commit.empty())
				return "No commit range: this Nightly report did not record its commit.";
			if (result.greenCommit.empty())
				return "No commit range: no green Nightly report with a commit before this one.";
			if (AgentBranchRepository().empty())
				return "Open the repository first.";
			if (const std::string problem = BisectFilterProblem(group.test); !problem.empty())
				return problem;
			return std::string();
		}

		std::shared_ptr<const TriageResult> TriageOf(const Entry& entry)
		{
			return (entry.triage ? entry.triage->Result() : entry.triageStored);
		}

		bool IsTriage(const Entry& entry)
		{
			return (entry.triage != nullptr || MetaOf(entry).preset == kTriagePreset);
		}

		// The failure triage cards (docs/plans/triage.md): one per group, with the buttons Copy bug report n, Open test n, Open commit n and the disabled Create ADO bug n.
		void DrawTriage(const RedSquirrelTheme& theme, const Entry& entry, const AgentJobMeta& meta)
		{
			SectionLabel(theme, "Failure triage");
			const std::shared_ptr<const TriageResult> result = TriageOf(entry);
			if (!result)
			{
				TextDisabledWrapped(meta.Active() ? "Triage is running..." : "This job left no triage result.");
				return;
			}
			ImGui::TextWrapped("%s", result->Summary().c_str());
			std::string range = "Report " + result->reportStarted;
			if (!result->commit.empty())
				range += ", commit " + result->commit.substr(0, 7);
			if (!result->greenCommit.empty())
				range += "; last green " + result->greenStarted + " (" + result->greenCommit.substr(0, 7) + "), " + std::to_string(result->commitsScanned) + " commits in range";
			else
				range += "; no green report with a commit before it";
			TextDisabledWrapped("%s", range.c_str());
			const JobsTriageHooks& hooks = TriageHooks();
			int number = 0;
			for (const TriageGroup& group : result->groups)
			{
				++number;
				ImGui::PushID(number);
				ImGui::Separator();
				ImGui::AlignTextToFramePadding();
				ImGui::Text("%d", number);
				ImGui::SameLine();
				ImGui::TextColored(ToVec4(theme.Get(Token::Accent)), "%s", group.test.c_str());
				if (!group.Location().empty())
				{
					ImGui::SameLine();
					ImGui::TextUnformatted(group.Location().c_str());
				}
				ImGui::SameLine();
				StateChip(theme, (std::to_string(group.Failures()) + (group.Failures() == 1 ? " failure" : " failures")).c_str(), group.Failures() > 1 ? ChipState::Bad : ChipState::Neutral);
				if (group.flaky)
				{
					ImGui::SameLine();
					StateChip(theme, group.FlakyLabel().c_str(), ChipState::Warn);
				}
				if (!group.suites.empty())
				{
					std::string suites;
					for (const std::string& suite : group.suites)
						suites += (suites.empty() ? "" : ", ") + suite;
					TextDisabledWrapped("Suites: %s", suites.c_str());
				}
				TextDisabledWrapped("Expected vs actual");
				ImGui::TextWrapped("%s", group.message.empty() ? "The log has no assertion message for this test." : group.message.c_str());
				if (!group.screenshots.empty())
					TextDisabledWrapped("Screenshots: %zu", group.screenshots.size());
				TextDisabledWrapped("Suspect commits");
				if (group.suspects.empty())
					ImGui::TextWrapped("No commit in range touches these files.");
				int rank = 0;
				for (const TriageSuspect& suspect : group.suspects)
					ImGui::TextWrapped("%d. %s %s  (%s)", ++rank, suspect.sha.substr(0, 7).c_str(), suspect.subject.c_str(), suspect.reason.c_str());
				if (MotionButton(("Copy bug report " + std::to_string(number) + "##copy").c_str()))
					ImGui::SetClipboardText(group.draft.c_str());
				ImGui::SameLine();
				ImGui::BeginDisabled(group.Location().empty() || !hooks.openTest);
				if (MotionButton(("Open test " + std::to_string(number) + "##opentest").c_str()) && hooks.openTest)
					hooks.openTest(group.file, group.line);
				ImGui::EndDisabled();
				if (!group.suspects.empty())
				{
					ImGui::SameLine();
					ImGui::BeginDisabled(!hooks.openCommit);
					if (MotionButton(("Open commit " + std::to_string(number) + "##opencommit").c_str()) && hooks.openCommit)
						hooks.openCommit(group.suspects.front().sha);
					ImGui::EndDisabled();
				}
				ImGui::SameLine();
				{
					// Phase 3 step 6b: the regression bisect between the last green night and this one, for this test.
					const std::string bisectReason = TriageBisectReason(*result, group);
					ImGui::BeginDisabled(!bisectReason.empty());
					if (MotionButton(("Find the commit " + std::to_string(number) + "##findcommit").c_str()))
					{
						const JobsStartResult started = JobsStartBisect(std::string(), result->greenCommit, result->commit, group.test);
						Store& inner = Shared();
						if (!started.problem.empty() || !started.refusal.empty())
						{
							std::lock_guard<std::mutex> guard(inner.lock);
							inner.refused = (started.problem.empty() ? started.refusal : started.problem);
						}
						else
							JobsOpen(started.id);
					}
					ImGui::EndDisabled();
					if (!bisectReason.empty())
					{
						ImGui::SameLine();
						ImGui::TextDisabled("%s", bisectReason.c_str());
					}
				}
				ImGui::SameLine();
				ImGui::BeginDisabled();
				MotionButton(("Create ADO bug " + std::to_string(number) + "##adobug").c_str());
				ImGui::EndDisabled();
				ImGui::SameLine();
				ImGui::TextDisabled("ADO writes come later (Confirm)");
				ImGui::Spacing();
				ImGui::PopID();
			}
			TextDisabledWrapped("Copy bug report puts the draft on the clipboard. Nothing is pushed, merged or sent to Azure DevOps.");
		}

		// triage_*: the newest failure triage job. The group keys are numbered in card order (triage_g1_test ...), at most 8 groups.
		void AddTriageState(Json& json, const std::vector<std::shared_ptr<Entry>>& entries)
		{
			json["triage_network"] = "no";
			json["triage_pushed"] = "no";
			json["triage_ado"] = "no";
			json["triage_rerun_button"] = "no";   // the Nightly check reruns whole suites only; the draft carries the command for the one test
			std::shared_ptr<Entry> last;
			for (const std::shared_ptr<Entry>& entry : entries)
				if (IsTriage(*entry))
					last = entry;
			if (!last)
				return;
			const View view = Read(*last);
			json["triage_job_name"] = view.meta.title;
			json["triage_model"] = (view.journal.empty() ? std::string("rules") : view.journal.front().model);
			json["triage_tokens"] = view.meta.budget.tokensUsed;
			int changeCalls = 0;
			bool readOnly = true;
			for (const AgentJobEntry& row : view.journal)
			{
				if (!row.IsToolCall())
					continue;
				if (row.cls != "read")
				{
					++changeCalls;
					readOnly = false;
				}
			}
			json["triage_read_only"] = readOnly ? "yes" : "no";
			json["triage_change_calls"] = changeCalls;
			const std::shared_ptr<const TriageResult> result = TriageOf(*last);
			if (!result)
				return;
			json["triage_failures"] = result->failures;
			json["triage_groups"] = static_cast<int>(result->groups.size());
			json["triage_flaky"] = result->FlakyCount();
			json["triage_commits_scanned"] = result->commitsScanned;
			int number = 0;
			for (const TriageGroup& group : result->groups)
			{
				if (++number > 8)
					break;
				const std::string key = "triage_g" + std::to_string(number) + "_";
				json[key + "test"] = group.test;
				json[key + "failures"] = group.Failures();
				json[key + "location"] = group.Location();
				json[key + "flaky"] = group.flaky ? "yes" : "no";
				json[key + "label"] = group.FlakyLabel();
				json[key + "suspects"] = static_cast<int>(group.suspects.size());
				json[key + "top_suspect"] = group.suspects.empty() ? std::string() : group.suspects.front().subject;
				const std::string bisectReason = TriageBisectReason(*result, group);
				json[key + "bisect_button"] = (bisectReason.empty() ? "enabled" : "disabled");
				json[key + "bisect_reason"] = bisectReason;
				json[key + "ado_button"] = "disabled";
				json[key + "ado_reason"] = "ADO writes come later (Confirm)";
			}
		}

		// ---- Phase 3 step 6d: the Nightly summary job (docs/plans/nightlysummary.md) ----------------------------------------------------------

		std::shared_ptr<const NightlySummary> SummaryOf(const Entry& entry)
		{
			return (entry.summary ? entry.summary->Result() : entry.summaryStored);
		}

		bool IsNightlySummary(const Entry& entry)
		{
			return (entry.summary != nullptr || MetaOf(entry).preset == kNightlySummaryPreset);
		}

		void DrawSummaryTests(const NightlySummary& summary, const char* title, const std::vector<NightlySummaryTest>& items, const char* kind)
		{
			TextDisabledWrapped("%s (%zu)", title, items.size());
			if (items.empty())
				ImGui::TextWrapped("None.");
			for (const NightlySummaryTest& item : items)
				ImGui::BulletText("%s", summary.ChangeLine(item, kind).c_str());
		}

		// The summary card: headline, the three lists, flaky tests, timings, commits, and the links Triage failures, Open report and Copy summary.
		void DrawNightlySummary(const RedSquirrelTheme& theme, const Entry& entry, const AgentJobMeta& meta)
		{
			SectionLabel(theme, "Nightly summary");
			const std::shared_ptr<const NightlySummary> result = SummaryOf(entry);
			if (!result)
			{
				TextDisabledWrapped(meta.Active() ? "The summary is being written..." : "This job left no summary.");
				return;
			}
			const NightlySummary& summary = *result;
			const ChipState chip = (summary.state == NightlySummaryState::Green ? ChipState::Ok : (summary.state == NightlySummaryState::Failed ? ChipState::Bad : ChipState::Warn));
			StateChip(theme, summary.Headline().c_str(), chip);
			ImGui::SameLine();
			TextDisabledWrapped("%s%s", summary.reportStarted.c_str(), summary.commit.empty() ? "" : (", commit " + summary.commit.substr(0, 7)).c_str());
			ImGui::Spacing();
			if (summary.state == NightlySummaryState::DidNotRun)
				TextDisabledWrapped("This night did not run, so there is nothing to compare.");
			else if (!summary.hasPrevious)
				TextDisabledWrapped("There is no earlier report to compare with.");
			else
			{
				ImGui::TextWrapped("Since the previous night (%s)", summary.previousStarted.c_str());
				DrawSummaryTests(summary, "New failures", summary.newFailures, "new");
				DrawSummaryTests(summary, "Fixed", summary.fixed, "fixed");
				DrawSummaryTests(summary, "Still failing", summary.stillFailing, "still");
			}
			ImGui::Spacing();
			ImGui::TextWrapped("Flaky tests");
			if (summary.flaky.empty())
				TextDisabledWrapped("No flaky tests.");
			for (const NightlySummaryFlaky& item : summary.flaky)
				ImGui::BulletText("%s  %s", item.test.c_str(), item.Label().c_str());
			ImGui::Spacing();
			if (!summary.hasTimings)
				TextDisabledWrapped("No timings in these reports.");
			else
			{
				ImGui::TextWrapped("Slowest suites");
				for (const NightlySummaryTiming& item : summary.slowest)
					ImGui::BulletText("%s %.1f s", item.suite.c_str(), item.seconds);
				ImGui::TextWrapped("Timing changes");
				if (summary.changes.empty())
					TextDisabledWrapped("No suite changed by more than 20 %% against the median of the last %d reports.", summary.timingReports);
				for (const NightlySummaryTiming& item : summary.changes)
					ImGui::BulletText("%s", item.Text().c_str());
			}
			ImGui::Spacing();
			ImGui::TextWrapped("Commits in range");
			TextDisabledWrapped("%s", summary.CommitsText().c_str());
			ImGui::Spacing();
			if (summary.failures > 0)
			{
				if (MotionButton("Triage failures"))
				{
					const JobsStartResult started = JobsStartTriage(std::string(), summary.reportSeq);
					if (!started.problem.empty() || !started.refusal.empty())
					{
						Store& inner = Shared();
						std::lock_guard<std::mutex> guard(inner.lock);
						inner.refused = (started.problem.empty() ? started.refusal : started.problem);
					}
					else
						JobsOpen(started.id);
				}
				ImGui::SameLine();
			}
			const JobsTriageHooks& hooks = TriageHooks();
			ImGui::BeginDisabled(!hooks.openReport);
			if (MotionButton("Open report") && hooks.openReport)
				hooks.openReport(summary.reportSeq);
			ImGui::EndDisabled();
			ImGui::SameLine();
			if (MotionButton("Copy summary"))
				ImGui::SetClipboardText(summary.Markdown().c_str());
			TextDisabledWrapped("Copy summary puts the markdown on the clipboard. Nothing is pushed, merged or sent to Azure DevOps.");
		}

		std::string CommaList(const std::vector<NightlySummaryTest>& items)
		{
			std::string text;
			for (const NightlySummaryTest& item : items)
				text += (text.empty() ? "" : ",") + item.test;
			return text;
		}

		// summary_*: the newest Nightly summary job.
		void AddNightlySummaryState(Json& json, const std::vector<std::shared_ptr<Entry>>& entries)
		{
			json["summary_network"] = "no";
			json["summary_pushed"] = "no";
			json["summary_ado"] = "no";
			std::shared_ptr<Entry> last;
			for (const std::shared_ptr<Entry>& entry : entries)
				if (IsNightlySummary(*entry))
					last = entry;
			if (!last)
				return;
			const View view = Read(*last);
			json["summary_job_name"] = view.meta.title;
			json["summary_model"] = (view.journal.empty() ? std::string("rules") : view.journal.front().model);
			json["summary_tokens"] = view.meta.budget.tokensUsed;
			int changeCalls = 0;
			for (const AgentJobEntry& row : view.journal)
				if (row.IsToolCall() && row.cls != "read")
					++changeCalls;
			json["summary_read_only"] = (changeCalls == 0 ? "yes" : "no");
			json["summary_change_calls"] = changeCalls;
			const std::shared_ptr<const NightlySummary> result = SummaryOf(*last);
			if (!result)
				return;
			json["summary_headline"] = result->Headline();
			json["summary_new"] = static_cast<int>(result->newFailures.size());
			json["summary_fixed"] = static_cast<int>(result->fixed.size());
			json["summary_still"] = static_cast<int>(result->stillFailing.size());
			json["summary_new_tests"] = CommaList(result->newFailures);
			json["summary_fixed_tests"] = CommaList(result->fixed);
			json["summary_still_tests"] = CommaList(result->stillFailing);
			json["summary_still_nights"] = (result->stillFailing.empty() ? 0 : result->stillFailing.front().nights);
			json["summary_flaky"] = result->FlakyCount();
			json["summary_commits"] = result->commitsInRange;
			json["summary_has_timings"] = (result->hasTimings ? "yes" : "no");
			json["summary_timing_changes"] = static_cast<int>(result->changes.size());
			json["summary_triage_button"] = (result->failures > 0 ? "enabled" : "none");
		}

		// ---- Phase 3 step 6b: the regression bisect job (docs/plans/bisect.md) --------------------------------------------------------------

		// The scripted oracle of do "agent.stub_bisect" (UI thread and the start of a job only). Armed: bisect.start and Find the commit use the scripted executor.
		struct BisectStubArm
		{
			bool armed = false;
			BisectScript script;
			int count = 0;
			std::string branch;
			std::vector<std::string> shas;   // oldest first
		};

		BisectStubArm& BisectArm()
		{
			static BisectStubArm arm;
			return arm;
		}

		std::shared_ptr<const BisectResult> BisectOf(const Entry& entry)
		{
			return (entry.bisect ? entry.bisect->Result() : entry.bisectStored);
		}

		bool IsBisect(const Entry& entry)
		{
			return (entry.bisect != nullptr || MetaOf(entry).preset == kBisectPreset);
		}

		// The first bad commit's card, the Needs you card, and the Bisect table.
		void DrawBisect(const RedSquirrelTheme& theme, const Entry& entry, const AgentJobMeta& meta)
		{
			SectionLabel(theme, "Regression bisect");
			const std::shared_ptr<const BisectResult> result = BisectOf(entry);
			if (!result)
			{
				TextDisabledWrapped(meta.Active() ? "Bisect is running..." : "This job left no bisect result.");
				return;
			}
			const JobsTriageHooks& hooks = TriageHooks();
			const BisectCommit* commit = result->FirstBadCommit();
			if (BisectNeedsYou(result->end))
			{
				if (ImGui::BeginChild("##bisectNeedsYou", ImVec2(0.0f, 0.0f), ImGuiChildFlags_Borders | ImGuiChildFlags_AutoResizeY))
				{
					TextColoredWrapped(ToVec4(theme.Get(Token::Warning)), "Needs you: %s", result->problem.c_str());
					TextDisabledWrapped("Nothing was changed: your branch, index and folder are as they were, and nothing was committed or pushed.");
				}
				ImGui::EndChild();
			}
			else if (result->end == BisectEnd::FirstBad && commit != nullptr)
			{
				ImGui::TextColored(ToVec4(theme.Get(Token::Accent)), "First bad commit: %s %s", commit->sha.substr(0, 7).c_str(), commit->subject.c_str());
				TextDisabledWrapped("Author date: %s (%s)", commit->date.c_str(), commit->author.c_str());
				TextDisabledWrapped("Files changed (%zu)", commit->files.size());
				for (const std::string& file : commit->files)
					ImGui::BulletText("%s", file.c_str());
				TextDisabledWrapped("Why");
				ImGui::TextWrapped("%s", BisectWhy(*result).c_str());
			}
			else
				ImGui::TextWrapped("%s", BisectHeadline(*result).c_str());
			std::string range = "Test " + result->test + ", " + result->good.substr(0, 7) + ".." + result->bad.substr(0, 7) + ", " + std::to_string(result->range.size())
				+ (result->range.size() == 1 ? " commit" : " commits") + " (first parent). Steps " + std::to_string(result->steps) + " of a budget of "
				+ std::to_string(result->budget) + ", " + std::to_string(result->Skipped()) + " skipped.";
			TextDisabledWrapped("%s", range.c_str());
			if (commit != nullptr)
			{
				ImGui::BeginDisabled(!hooks.openCommit);
				if (MotionButton("Open commit##bisectopen") && hooks.openCommit)
					hooks.openCommit(commit->sha);
				ImGui::EndDisabled();
				ImGui::SameLine();
			}
			if (MotionButton("Copy summary##bisectcopy"))
				ImGui::SetClipboardText(BisectSummaryMarkdown(*result).c_str());
			SectionLabel(theme, "Bisect table");
			if (ImGui::BeginTable("##bisectTable", 6, ImGuiTableFlags_RowBg | ImGuiTableFlags_SizingStretchProp | ImGuiTableFlags_BordersInnerH))
			{
				ImGui::TableSetupColumn("#", ImGuiTableColumnFlags_WidthFixed, theme.metrics.Scaled(80.0f));
				ImGui::TableSetupColumn("Commit", ImGuiTableColumnFlags_WidthFixed, theme.metrics.Scaled(70.0f));
				ImGui::TableSetupColumn("Subject");
				ImGui::TableSetupColumn("Build", ImGuiTableColumnFlags_WidthFixed, theme.metrics.Scaled(80.0f));
				ImGui::TableSetupColumn("Test", ImGuiTableColumnFlags_WidthFixed, theme.metrics.Scaled(70.0f));
				ImGui::TableSetupColumn("Result", ImGuiTableColumnFlags_WidthFixed, theme.metrics.Scaled(60.0f));
				ImGui::TableHeadersRow();
				for (const BisectTry& each : result->tries)
				{
					ImGui::TableNextRow();
					ImGui::TableNextColumn();
					ImGui::TextUnformatted(each.role == "probe" ? std::to_string(each.index + 1).c_str() : each.role.c_str());
					ImGui::TableNextColumn();
					ImGui::TextUnformatted(each.sha.substr(0, 7).c_str());
					ImGui::TableNextColumn();
					FittedText(each.subject, ImGui::GetContentRegionAvail().x);   // a long subject is cut with its tooltip, not run into the Build column
					ImGui::TableNextColumn();
					FittedText(each.build, ImGui::GetContentRegionAvail().x);
					ImGui::TableNextColumn();
					FittedText(each.test, ImGui::GetContentRegionAvail().x);
					ImGui::TableNextColumn();
					ImGui::TextUnformatted(BisectVerdictName(each.verdict));
				}
				ImGui::EndTable();
			}
			TextDisabledWrapped("Read only: the commits were checked out in a separate worktree. Nothing is committed, pushed or sent to Azure DevOps.");
		}

		// bisect_*: the newest regression bisect job, and the armed stub.
		void AddBisectState(Json& json, const std::vector<std::shared_ptr<Entry>>& entries)
		{
			json["bisect_pushed"] = "no";
			json["bisect_network"] = "no";
			json["bisect_ado"] = "no";
			json["bisect_user_head_unchanged"] = "yes";
			const BisectStubArm& arm = BisectArm();
			if (arm.armed)
			{
				json["bisect_stub_commits"] = arm.count;
				json["bisect_stub_bad_from"] = arm.script.badFrom;
				json["bisect_stub_no_build"] = arm.script.noBuild;
			}
			std::shared_ptr<Entry> last;
			for (const std::shared_ptr<Entry>& entry : entries)
				if (IsBisect(*entry))
					last = entry;
			if (!last)
				return;
			const View view = Read(*last);
			json["bisect_job_name"] = view.meta.title;
			json["bisect_tokens"] = view.meta.budget.tokensUsed;
			int changeCalls = 0;
			for (const AgentJobEntry& row : view.journal)
				changeCalls += (row.IsToolCall() && row.cls != "read" ? 1 : 0);
			json["bisect_read_only"] = (changeCalls == 0 ? "yes" : "no");
			json["bisect_change_calls"] = changeCalls;
			if (last->bisect)
			{
				json["bisect_user_head_unchanged"] = (last->bisect->UserStateUnchanged() ? "yes" : "no");
				json["bisect_worktree_removed"] = (last->bisect->WorktreeRemoved() ? "yes" : "no");
			}
			const std::shared_ptr<const BisectResult> result = BisectOf(*last);
			if (!result)
				return;
			const BisectCommit* commit = result->FirstBadCommit();
			json["bisect_end"] = BisectEndName(result->end);
			json["bisect_first_bad"] = (commit != nullptr ? commit->sha.substr(0, 7) : std::string("none"));
			json["bisect_first_bad_sha"] = (commit != nullptr ? commit->sha : std::string());
			json["bisect_first_bad_subject"] = (commit != nullptr ? commit->subject : std::string());
			bool expected = false;
			if (commit != nullptr && arm.armed && arm.script.badFrom >= 1 && arm.script.badFrom <= static_cast<int>(arm.shas.size()))
				expected = (commit->sha == arm.shas[static_cast<std::size_t>(arm.script.badFrom - 1)]);
			json["bisect_first_bad_expected"] = expected ? "yes" : "no";
			json["bisect_range"] = static_cast<int>(result->range.size());
			json["bisect_steps"] = result->steps;
			json["bisect_budget"] = result->budget;
			json["bisect_budget_ok"] = result->BudgetOk() ? "yes" : "no";
			json["bisect_skipped"] = result->Skipped();
			json["bisect_walk"] = result->Walk();
			json["bisect_needs_you"] = (BisectNeedsYou(result->end) ? result->problem : std::string());
		}

		// Abort merge (the Needs you card): merge --abort in the agent worktree and the merge branch goes, on the Background lane. The person's branch is not involved.
		void AbortMerge(const std::shared_ptr<Entry>& entry)
		{
			if (!entry->merge || !entry->run)
				return;
			TaskHub::Instance().Submit("Abort merge " + entry->id, TaskKind::Model, [entry](TaskContext&)
				{
					std::shared_ptr<AgentMergeRun> merge;
					int parent = 0;
					{
						std::lock_guard<std::mutex> guard(entry->merge->lock);
						merge = entry->merge->run;
						parent = entry->merge->parentRow;
					}
					if (!merge)
						return;
					const AgentOutcome outcome = merge->Abort();
					AgentNestedRow row;
					row.step = "Abort merge";
					row.tool = "merge.abort";
					row.cls = "change";
					row.outcome = outcome.ok ? "allowed" : "refused";
					row.reason = outcome.ok ? std::string() : outcome.problem;
					row.result = outcome.ok ? std::string("merge --abort in the agent worktree; the merge branch is removed") : outcome.problem;
					entry->run->AddNestedRow(parent, 1, row, true);
				}, BackgroundLane());
		}

		std::string FirstLines(const std::string& text, int count)
		{
			std::string clipped;
			int lines = 0;
			for (const char letter : text)
			{
				if (letter == '\n' && ++lines >= count)
				{
					clipped += "\n...";
					break;
				}
				clipped += letter;
			}
			return clipped;
		}

		void DrawMergeCards(const RedSquirrelTheme& theme, const std::shared_ptr<Entry>& entry, const View& view, const AgentMergeInfo& info)
		{
			// The merge commit: one commit, what went in, every resolution with its reason.
			if (info.committed)
			{
				ImGui::Spacing();
				if (ImGui::BeginChild("##mergeCommit", ImVec2(0.0f, 0.0f), ImGuiChildFlags_Borders | ImGuiChildFlags_AutoResizeY))
				{
					ImGui::Text("Merge commit");
					ImGui::TextUnformatted(info.commitSubject.c_str());
					ImGui::Text("Why");
					TextDisabledWrapped("%s", info.commitWhy.c_str());
					ImGui::Text("Tests run");
					TextDisabledWrapped("%s", info.testsLine.empty() ? ("Tests " + info.tests).c_str() : info.testsLine.c_str());
					TextDisabledWrapped("%d added, %d removed in %d %s. Build %s.", info.commitAdded, info.commitRemoved, static_cast<int>(info.commitFiles.size()),
						info.commitFiles.size() == 1 ? "file" : "files", info.build.c_str());
					for (const std::string& file : info.commitFiles)
						ImGui::BulletText("%s", file.c_str());
					for (const AgentMergeResolved& resolved : info.resolutions)
						ImGui::BulletText("Resolved %s: %s (%s)", resolved.path.c_str(), resolved.rule.c_str(), resolved.reason.c_str());
				}
				ImGui::EndChild();
			}
			// The Confirm card: the only place that moves the person's branch (a fast-forward), checked again at the click.
			if (view.approval.active && view.approval.confirmCard)
			{
				ImGui::Spacing();
				if (ImGui::BeginChild("##mergeConfirm", ImVec2(0.0f, 0.0f), ImGuiChildFlags_Borders | ImGuiChildFlags_AutoResizeY))
				{
					ImGui::Text("Needs your OK");
					ImGui::TextWrapped("%s", view.approval.question.c_str());
					TextDisabledWrapped("%s", view.approval.detail.c_str());
					if (info.confirm == "refused" && !info.refusedFull.empty())
						TextColoredWrapped(ToVec4(theme.Get(Token::Warning)), "%s", info.refusedFull.c_str());
					if (MotionButton(view.approval.accept.c_str()))
						entry->run->AnswerApproval(true);
					ImGui::SameLine();
					if (MotionButton(view.approval.decline.c_str()))
						entry->run->AnswerApproval(false);
					TextDisabledWrapped("Nothing else of yours changes: your branch moves forward to the merge commit. Nothing is pushed.");
				}
				ImGui::EndChild();
			}
			if (info.confirm == "moved" && !info.movedText.empty())
			{
				ImGui::Spacing();
				ImGui::TextUnformatted(info.movedText.c_str());
			}
			// Needs you: a conflict no rule covers. The worktree stays mid-merge for you to look at; there is no Continue.
			if (info.status == "needs you" && !info.aborted)
			{
				ImGui::Spacing();
				if (ImGui::BeginChild("##mergeNeedsYou", ImVec2(0.0f, 0.0f), ImGuiChildFlags_Borders | ImGuiChildFlags_AutoResizeY))
				{
					for (const AgentMergeOpen& open : info.open)
					{
						TextColoredWrapped(ToVec4(theme.Get(Token::Warning)), "Needs you: conflict in %s", open.path.c_str());
						TextDisabledWrapped("%s", open.why.c_str());
						if (!open.firstHunk.empty())
							TextDisabledWrapped("%s", FirstLines(open.firstHunk, 14).c_str());
					}
					TextDisabledWrapped("Your branch was not touched. The worktree is left mid-merge on %s. Abort merge puts the worktree back and removes the merge branch.", info.mergeBranch.c_str());
					if (MotionButton("Abort merge"))
						AbortMerge(entry);
					ImGui::SameLine();
					if (MotionButton("Open in Git place##mergeNeedsYou"))
						AgentBranchOpenGit();
				}
				ImGui::EndChild();
			}
		}

		const char* YesNo(bool value)
		{
			return (value ? "yes" : "no");
		}

		// merge_*: the newest job that merges (the keys of tests/ui/mergeflow.rsui). Only cached facts are read here: git ran on the Background lane.
		void AddMergeState(Json& json, const std::vector<std::shared_ptr<Entry>>& entries)
		{
			std::shared_ptr<Entry> newest;
			for (const std::shared_ptr<Entry>& entry : entries)
				if (entry->merge && entry->run)
					newest = entry;
			AgentMergeInfo info;
			bool called = false;
			int stepsForCall = 0;
			int depth = 0;
			std::string calledBy;
			int nestedRows = 0;
			if (newest)
			{
				{
					std::lock_guard<std::mutex> guard(newest->merge->lock);
					called = newest->merge->called;
					stepsForCall = newest->merge->stepsForCall;
					depth = newest->merge->depthSeen;
					calledBy = newest->merge->calledBy;
					if (newest->merge->run)
						info = newest->merge->run->Info();
				}
				for (const AgentJobEntry& row : newest->run->Journal())
					nestedRows += (row.depth > 0 ? 1 : 0);
			}
			const AgentMergeFacts& facts = info.facts;
			const bool known = info.hasFacts;
			json["merge_called_by"] = calledBy;
			json["merge_flow"] = called ? info.flow : std::string();
			json["merge_depth"] = depth;
			json["merge_nested_rows"] = nestedRows;
			json["merge_parent_steps_for_call"] = stepsForCall;
			json["merge_branch_name_ok"] = YesNo(known && facts.nameOk);
			json["merge_branch_exists"] = YesNo(known && facts.branchExists);
			json["merge_commit_is_merge"] = YesNo(known && facts.isMerge);
			json["merge_conflicts"] = info.conflicts;
			json["merge_resolved_by_rules"] = info.resolvedByRules;
			json["merge_unresolved"] = info.unresolved;
			json["merge_build"] = info.build;
			json["merge_tests"] = info.tests;
			json["merge_worktree_state"] = (known && facts.merging) ? "merging" : "clean";
			json["merge_confirm"] = info.confirm;
			json["merge_refused_reason"] = info.refusedReason;
			json["merge_user_tip_unchanged"] = YesNo(!known || facts.userTipUnchanged);
			json["merge_user_clean_until_confirm"] = YesNo(!known || facts.userCleanUntilConfirm);
			json["merge_user_tip_is_merge_tip"] = YesNo(known && facts.userTipIsMergeTip);
			json["merge_user_status_clean"] = YesNo(known && facts.userStatusClean);
			json["merge_pushed"] = "no";    // no merge tool pushes; the move is a fast-forward in the person's repository
			json["merge_network"] = "no";
			json["merge_ado"] = "no";
		}

		// The answer is written off the UI thread; the card shows the answer at once and the next read of the files agrees.
		void AnswerMcpCard(const std::string& jobId, const AgentMcpApprovalCard& card, const std::string& answer)
		{
			Store& store = Shared();
			{
				std::lock_guard<std::mutex> guard(store.lock);
				McpCardView& view = store.mcpCards[jobId];
				view.answering = true;
				view.pending.reset();
				view.lastAnswer = answer;
				view.lastTool = card.tool;
			}
			const int cardId = card.id;
			TaskHub::Instance().Submit("Answer the MCP card", TaskKind::Model, [jobId, cardId, answer](TaskContext&)
				{
					std::string error;
					const std::filesystem::path folder = AgentJobFolder(DataFolder(), jobId);
					AgentMcpWriteAnswer(folder, cardId, answer, NowUtc(), error);   // refused when answered already: the files below say how it stands
					McpCardView fresh = ReadMcpCardView(folder);
					Store& inner = Shared();
					std::lock_guard<std::mutex> guard(inner.lock);
					inner.mcpCards[jobId] = std::move(fresh);
				}, BackgroundLane());
		}

		// The Confirm card of an approve-class tool an outside agent called through the MCP server: the tool, its arguments, who asked. Approve and Decline only
		// record the answer; no tool body runs here (ADO writes come in a later step and plug in where the answer is recorded).
		void DrawMcpConfirmCard(const RedSquirrelTheme& theme, const std::string& jobId)
		{
			McpCardView view;
			{
				Store& store = Shared();
				std::lock_guard<std::mutex> guard(store.lock);
				const auto found = store.mcpCards.find(jobId);
				if (found != store.mcpCards.end())
					view = found->second;
			}
			if (view.pending)
			{
				const AgentMcpApprovalCard& card = *view.pending;
				ImGui::Spacing();
				if (ImGui::BeginChild("##mcpConfirm", ImVec2(0.0f, 0.0f), ImGuiChildFlags_Borders | ImGuiChildFlags_AutoResizeY))
				{
					ImGui::Text("Needs your OK");
					ImGui::TextWrapped("%s", card.question.c_str());
					ImGui::Text("Tool: %s", card.tool.c_str());
					TextDisabledWrapped("Asked by the %s executor (an outside agent through the MCP server).", card.executor.c_str());
					TextDisabledWrapped("Arguments: %s", card.arguments.dump(2).c_str());
					if (MotionButton("Approve"))
						AnswerMcpCard(jobId, card, kMcpAnswerApproved);
					ImGui::SameLine();
					if (MotionButton("Decline"))
						AnswerMcpCard(jobId, card, kMcpAnswerDeclined);
					TextDisabledWrapped("Nothing is sent to Azure DevOps. Decline tells the outside agent that you declined.");
				}
				ImGui::EndChild();
			}
			else if (!view.lastAnswer.empty())
			{
				ImGui::Spacing();
				if (view.lastAnswer == kMcpAnswerApproved)
					TextColoredWrapped(ToVec4(theme.Get(Token::Success)), "%s: %s.", view.lastTool.c_str(), kMcpApprovedText);
				else
					TextColoredWrapped(ToVec4(theme.Get(Token::Warning)), "%s: %s.", view.lastTool.c_str(), kMcpDeclinedText);
			}
		}

		void DrawJob(const RedSquirrelTheme& theme, const std::shared_ptr<Entry>& entry)
		{
			Store& store = Shared();
			const View view = Read(*entry);
			const AgentJobMeta& meta = view.meta;
			Replay replay;
			{
				std::lock_guard<std::mutex> guard(store.lock);
				replay = store.replay;
			}
			// ---- the header: what it is, how it stands, Stop job ----
			if (MotionButton("Back to Jobs"))
			{
				std::lock_guard<std::mutex> guard(store.lock);
				store.lastId = store.openId;
				store.openId.clear();
				store.replay = Replay();
				return;
			}
			ImGui::SameLine();
			StateChip(theme, meta.KindLabel().c_str(), meta.IsTask() ? ChipState::Info : ChipState::Neutral);
			if (meta.executor == "mcp")
			{
				ImGui::SameLine();
				StateChip(theme, "mcp", ChipState::Neutral);
			}
			ImGui::SameLine();
			ImGui::AlignTextToFramePadding();
			FittedText(meta.title, (std::max)(theme.metrics.Scaled(160.0f), ImGui::GetContentRegionAvail().x * 0.4f));   // a long name leaves room for the status chip and Stop job
			ImGui::SameLine();
			StateChip(theme, meta.status.c_str(), StatusTone(meta));
			if (meta.Active())
			{
				ImGui::SameLine();
				ImGui::PushStyleColor(ImGuiCol_Text, ToVec4(theme.Get(Token::Error)));   // the one way out of a running job reads as such
				const bool stopPressed = MotionButton("Stop job");
				ImGui::PopStyleColor();
				if (stopPressed)
					StopJob(entry->id);
			}
			if (meta.IsTask())
			{
				ImGui::SameLine();
				StateChip(theme, meta.IsAuto() ? "Auto" : "Step by step", meta.IsAuto() ? ChipState::Ok : ChipState::Neutral);
			}
			if (meta.Over())
			{
				// What now: the result and the step to take, on top of a finished job.
				std::string failedAt;
				for (auto row = view.journal.rbegin(); row != view.journal.rend(); ++row)
					if (row->state != "done" || row->outcome == "refused")
					{
						failedAt = row->step + (row->result.empty() ? std::string() : " - " + row->result);
						break;
					}
				std::string advice;
				if (meta.status == "Done")
					advice = (meta.IsTask() ? "It finished. Open the commits below, then merge the agent branch yourself or discard the job." : "It finished. The findings are below.");
				else if (meta.status == "Failed")
					advice = "It did not finish" + (failedAt.empty() ? std::string(".") : ", last trouble at: " + failedAt + ".") + " Check the journal below, then start the job again from the branch page.";
				else
					advice = (meta.StopReason() != "none" ? "It ran out of its " + meta.StopReason() + " budget. Start a new job to do the rest." : "You stopped it. What it did so far stays below; start a new job to go on.");
				TextDisabledWrapped("What now: %s", advice.c_str());
			}
			if (!meta.endReason.empty())
				TextColoredWrapped(ToVec4(theme.Get(meta.status == "Failed" ? Token::Error : Token::Warning)), "%s", meta.endReason.c_str());
			// Auto mode: while a step works, Pause after this step turns the job into a step job; the card shows after the step that works now.
			if (meta.IsTask() && entry->run && meta.Active())
			{
				if (entry->run->PauseRequested())
					TextDisabledWrapped(ICON_FA_SPINNER "  Pausing after this step...");
				else if (meta.IsAuto() && meta.status == "Running")
				{
					if (MotionButton("Pause after this step"))
						PauseAfterThisStep(entry->id);
				}
			}
			if (meta.IsAuto() && meta.Over() && meta.StopReason() != "none")
			{
				ImGui::Spacing();
				if (ImGui::BeginChild("##jobBudgetNeedsYou", ImVec2(0.0f, 0.0f), ImGuiChildFlags_Borders | ImGuiChildFlags_AutoResizeY))
				{
					ImGui::Text("Needs you");
					ImGui::TextUnformatted(("The auto job stopped: " + meta.endReason).c_str());
					TextDisabledWrapped("Its commits so far wait for your review below. Nothing goes on by itself; start a new job to do the rest.");
				}
				ImGui::EndChild();
			}
			TextDisabledWrapped("Started %s on the Background lane, preset %s. Nothing is pushed, merged or written to Azure DevOps.", ShortTime(meta.started).c_str(), meta.preset.c_str());
			if (meta.executor == "mcp")
				DrawMcpConfirmCard(theme, meta.id);

			// ---- the budget: three bars, side by side ----
			SectionLabel(theme, "Budget");
			if (ImGui::BeginTable("##jobBudget", 3, ImGuiTableFlags_SizingStretchSame))
			{
				ImGui::TableNextColumn();
				BudgetBar(theme, "##budgetSteps", meta.budget.stepsUsed, meta.budget.stepsLimit);
				ImGui::Text("Steps %d of %d", meta.budget.stepsUsed, meta.budget.stepsLimit);
				ImGui::TableNextColumn();
				BudgetBar(theme, "##budgetMinutes", meta.budget.minutesUsed, meta.budget.minutesLimit);
				ImGui::Text("Minutes %.1f of %d", meta.budget.minutesUsed, meta.budget.minutesLimit);
				ImGui::TableNextColumn();
				BudgetBar(theme, "##budgetTokens", meta.budget.tokensUsed, meta.budget.tokensLimit);
				ImGui::Text("Tokens %d of %d", meta.budget.tokensUsed, meta.budget.tokensLimit);
				ImGui::EndTable();
			}

			// ---- the escalation card: the retries are used up ----
			if (view.asking.active)
			{
				ImGui::Spacing();
				if (ImGui::BeginChild("##jobEscalation", ImVec2(0.0f, 0.0f), ImGuiChildFlags_Borders | ImGuiChildFlags_AutoResizeY))
				{
					ImGui::Text("Needs you");
					ImGui::TextUnformatted(view.asking.text.c_str());
					if (!view.asking.note.empty())
						TextDisabledWrapped("%s", view.asking.note.c_str());
					if (MotionButton("Continue"))
						ContinueJob(entry->id);
					ImGui::SameLine();
					if (MotionButton("Stop"))
						StopJob(entry->id);
					TextDisabledWrapped("Continue tries the step once more. Nothing goes on by itself.");
				}
				ImGui::EndChild();
			}

			// ---- Phase 3 step 5b: the merge flow's cards (Confirm move, Merge commit, Moved, Needs you) ----
			AgentMergeInfo mergeInfo;
			bool mergeCalled = false;
			if (entry->merge)
			{
				std::lock_guard<std::mutex> guard(entry->merge->lock);
				mergeCalled = entry->merge->called;
				if (entry->merge->run)
					mergeInfo = entry->merge->run->Info();
			}
			if (mergeCalled)
				DrawMergeCards(theme, entry, view, mergeInfo);

			// ---- the Confirm card of an approve tool: nothing is sent before you decide ----
			if (view.approval.active && !view.approval.confirmCard)
			{
				ImGui::Spacing();
				if (ImGui::BeginChild("##jobApproval", ImVec2(0.0f, 0.0f), ImGuiChildFlags_Borders | ImGuiChildFlags_AutoResizeY))
				{
					ImGui::Text("Needs your OK");
					ImGui::TextUnformatted(view.approval.question.c_str());
					TextDisabledWrapped("The job called %s. Nothing is sent until you agree; Decline sends nothing and the job goes on.", view.approval.tool.c_str());
					if (MotionButton(view.approval.accept.c_str()))
						entry->run->AnswerApproval(true);
					ImGui::SameLine();
					if (MotionButton("Decline"))
						entry->run->AnswerApproval(false);
				}
				ImGui::EndChild();
			}

			int commits = 0;
			if (meta.IsTask())
			{
				// ---- the confirm card and the commit cards: the branch page's, one implementation ----
				ImGui::Spacing();
				commits = AgentBranchJobCommits(meta.id);
				if (commits >= 0)
				{
					AgentBranchSelectJob(meta.id);
					AgentBranchDraw(theme, false);
				}
				else
					TextDisabledWrapped("Reading the job's branch and commits...");
				commits = (std::max)(commits, 0);
			}
			else
			{
				// ---- a Review job's findings ----
				ImGui::Spacing();
				if (IsTriage(*entry))
					DrawTriage(theme, *entry, meta);
				else if (IsNightlySummary(*entry))
					DrawNightlySummary(theme, *entry, meta);
				else if (IsBisect(*entry))
					DrawBisect(theme, *entry, meta);
				else if (entry->review)
					DrawReviewFindings(theme, entry, view);
				else
				{
					SectionLabel(theme, "Findings");
					if (view.findings.empty())
						TextDisabledWrapped("No findings%s.", meta.Active() ? " yet" : "");
					for (const AgentJobFinding& finding : view.findings)
						ImGui::BulletText("%s:%d  %s  %s", finding.path.c_str(), finding.line, finding.severity.c_str(), finding.text.c_str());
				}
			}

			// ---- the tests tests.targeted picked, each with its reason ----
			if (entry->tools && entry->tools->session)
			{
				const std::vector<PickedTest> picked = entry->tools->session->LastPicked();
				if (!picked.empty())
				{
					ImGui::Spacing();
					SectionLabel(theme, "Tests picked");
					for (const PickedTest& pick : picked)
						ImGui::BulletText("%s - %s", pick.test.c_str(), pick.reason.c_str());
				}
			}

			// ---- the tools of the registry, replay and the journal ----
			ImGui::Spacing();
			if (ImGui::CollapsingHeader("Tools of this job##jobTools"))
				DrawTools(theme, false);
			DrawReplay(view, replay, commits);
			ImGui::Spacing();
			DrawJournal(theme, view, replay, mergeCalled ? &mergeInfo : nullptr);
		}
	}

	// ---- the scripted merge jobs (Phase 3 step 5b): focus fixture only ----------------------------------------------------------------

	static bool IsFocusFixture(const std::filesystem::path& repoRoot)
	{
		return (ScriptRunActive() && repoRoot.filename().string() == "focus-demo");   // a fixture folder counts only during a script run
	}

	// The agent's change to src/StubConflict.cpp (the job's only step) and, just after its commit exists, the person's own commit to the same lines: no rule applies.
	static std::vector<AgentTaskStep> StubConflictPlan()
	{
		std::vector<AgentTaskStep> steps = AgentStubSteps(1);
		steps[0].title = "Change StubConflict";
		steps[0].commit.subject = "feat(stub): change StubConflict";
		steps[0].commit.body = "Why: scripted step 1 changes src/StubConflict.cpp so the merge has a real conflict to stop at.";
		steps[0].commit.why = "Scripted step 1: changes src/StubConflict.cpp, which the person also changes.";
		steps[0].commit.files = { { "src/StubConflict.cpp", "// the agent's version\nint StubConflict()\n{\n\treturn 1;\n}\n" } };
		return steps;
	}

	static std::string StubPersonCommit(const std::filesystem::path& repoRoot, const std::string& job)
	{
		std::error_code error;
		std::filesystem::create_directories(repoRoot / "src", error);
		{
			std::ofstream file(repoRoot / "src" / "StubConflict.cpp", std::ios::binary | std::ios::trunc);
			if (!file)
				return "The person's file could not be written";
			file << "// the person's version, written while " << job << " works\nint StubConflict()\n{\n\treturn 2;\n}\n";
		}
		const AgentGitRun added = AgentGit(repoRoot, { "add", "--", "src/StubConflict.cpp" });
		if (!added.ok)
			return added.Text();
		const AgentGitRun committed = AgentGit(repoRoot, { "-c", "user.name=RedSquirrel Stub", "-c", "user.email=stub@redsquirrel.local", "commit", "-q", "-m",
			"feat(stub): the person's own change to StubConflict", "--", "src/StubConflict.cpp" });
		return (committed.ok ? std::string() : committed.Text());
	}

	std::string JobsStubDirty(bool make)
	{
		const std::filesystem::path repoRoot = AgentBranchRepository();
		if (repoRoot.empty())
			return "Open a repository first";
		if (!IsFocusFixture(repoRoot))
			return "agent.stub_dirty works only in the focus fixture repository (folder focus-demo)";
		// A change to a tracked file (the first one git lists): untracked files no longer block Confirm move, so only a tracked change
		// makes the working copy "dirty" for the click walk. mode=clean puts the file back as committed.
		const AgentGitRun listed = AgentGit(repoRoot, { "ls-files" });
		const std::string trackedFile = listed.output.substr(0, listed.output.find_first_of("\r\n"));
		if (!listed.ok || trackedFile.empty())
			return "the repository has no tracked file to change";
		if (make)
		{
			std::ofstream out(repoRoot / trackedFile, std::ios::binary | std::ios::app);
			if (!out)
				return trackedFile + " could not be written";
			out << "\nscratch edit that is not committed\n";
			return std::string();
		}
		const AgentGitRun restored = AgentGit(repoRoot, { "checkout", "--", trackedFile });
		return (restored.ok ? std::string() : restored.Text());
	}

	// ---- starting ---------------------------------------------------------------------------------------------------------------------

	JobsStartResult JobsStartStubTask(const std::string& repositoryName, const std::string& branch, const JobsStubTask& options)
	{
		EnsureLoaded();
		Store& store = Shared();
		JobsStartResult result;
		const std::filesystem::path repoRoot = AgentBranchRepository();
		if (repoRoot.empty())
		{
			result.problem = "Open a repository first";
			return result;
		}
		if (options.commits < 1 || options.commits > 12)
		{
			result.problem = "commits must be between 1 and 12";
			return result;
		}
		if (options.conflict && !IsFocusFixture(repoRoot))
		{
			result.problem = "agent.stub_conflict works only in the focus fixture repository (folder focus-demo)";
			return result;
		}
		const std::string title = options.name.empty() ? "Stub task " + (branch.empty() ? std::string("work") : branch) : options.name;
		const std::string repoKey = AgentRepoKey(repoRoot);
		std::vector<AgentJobMeta> metas;
		{
			std::vector<std::shared_ptr<Entry>> entries;
			{
				std::lock_guard<std::mutex> guard(store.lock);
				entries = store.entries;
			}
			for (const std::shared_ptr<Entry>& entry : entries)
				metas.push_back(MetaOf(*entry));
		}
		const std::string refusal = AgentJobRefusal(metas, "task", repoKey);
		if (!refusal.empty())
		{
			{
				std::lock_guard<std::mutex> guard(store.lock);
				store.refused = refusal;
			}
			AgentBranchShowRefusal(refusal);
			result.refusal = refusal;
			return result;
		}
		const int commitCount = options.conflict ? 1 : options.commits;
		const AgentTaskMode mode = AgentTaskModeFromText(options.mode, NextTaskMode());
		const AgentBranchTask made = AgentBranchCreateTask(repositoryName, branch, title, commitCount);
		if (!made.error.empty())
		{
			result.problem = made.error;
			return result;
		}
		if (options.conflict)
			AgentBranchSetPlan(made.name, StubConflictPlan());
		{
			std::lock_guard<std::mutex> guard(store.lock);
			store.refused.clear();
		}
		AgentBranchShowRefusal(std::string());
		const bool merges = (options.merge || options.conflict);

		AgentJobRunSetup setup;
		setup.meta.id = made.name;
		setup.meta.title = title;
		setup.meta.kind = "task";
		setup.meta.preset = (mode == AgentTaskMode::Auto ? "agent-task-auto" : "agent-task-step");
		setup.meta.mode = AgentTaskModeName(mode);
		setup.meta.packetId = made.packetId;
		setup.meta.executor = "local";
		setup.meta.repo = made.repoKey;
		setup.meta.branch = made.branch;
		setup.meta.started = NowUtc();
		setup.meta.budget = AgentJobBudget::ForKind("task");
		if (options.maxSteps > 0)
			setup.meta.budget.stepsLimit = options.maxSteps;
		setup.dataFolder = DataFolder();
		// A job started with a name is a Jobs-place job: its confirm card also follows the last step, and Continue there ends it.
		setup.script = AgentJobStubTask(commitCount, options.failStep, options.failTimes, stepMillis.load(), !options.name.empty() && !merges, mode);   // a merge job ends in its Run flow node
		setup.maxRetries = (std::max)(options.maxRetries, 0);
		setup.stepMillisNow = [] { return stepMillis.load(); };   // do "agent.stub_speed" also reaches a job that already runs
		const std::string name = made.name;
		const bool conflict = options.conflict;
		const std::filesystem::path personRepo = made.repoRoot;
		setup.doStep = [name, conflict, personRepo](int stepIndex, std::string& summary)
		{
			const std::string problem = AgentBranchCommitStep(name, false, summary);
			if (problem.empty() && conflict && stepIndex == 0)
				return StubPersonCommit(personRepo, name);   // the person kept working: the agent branch and theirs now change the same lines
			return problem;
		};
		setup.onEnd = [name](const AgentJobMeta& meta) { AgentBranchEndJob(name, meta.status, meta.status == "Failed" ? meta.endReason : std::string()); };
		auto entry = std::make_shared<Entry>();
		entry->id = made.name;
		if (merges)
		{
			entry->merge = std::make_shared<MergeLive>();
			const std::shared_ptr<MergeLive> live = entry->merge;
			setup.finish = [live, name, title](AgentJobRun& job) { return RunMergeFlow(job, live, name, title); };
		}
		entry->run = std::make_shared<AgentJobRun>(std::move(setup));
		AgentBranchDriver driver;
		driver.proceed = [name] { ContinueJob(name); };
		driver.proceedAuto = [name] { ContinueInAutoMode(name); };
		driver.stop = [name] { StopJob(name); };
		driver.phase = [name]
		{
			const std::shared_ptr<Entry> held = Find(name);
			if (!held || !held->run)
				return AgentConfirmPhase::None;
			return AgentConfirmCardPhase(held->run->Meta(), held->run->Asking().active || held->run->Approving().active);
		};
		AgentBranchSetDriver(name, driver);
		Register(entry);
		Advance(entry->run, title);
		result.started = true;
		result.id = name;
		return result;
	}

	JobsStartResult JobsStartStubReview(const std::string& repositoryName, const std::string& branch, const std::string& name)
	{
		EnsureLoaded();
		JobsStartResult result;
		const std::filesystem::path repoRoot = AgentBranchRepository();
		if (repoRoot.empty())
		{
			result.problem = "Open a repository first";
			return result;
		}
		const std::string title = name.empty() ? "Stub review " + (branch.empty() ? std::string("work") : branch) : name;
		AgentPacket packet;
		packet.jobKind = AgentJobKind::Review;
		packet.taskTitle = title;
		packet.origin.repository = repositoryName;
		packet.origin.branch = branch;
		packet.contextMarkdown = "Review of branch `" + branch + "`: " + title;
		FinishAgentPacket(packet);
		std::string slug;
		const std::string id = Slug(title, packet.contentId + branch + title, slug);
		AgentJobRunSetup setup;
		setup.meta.id = id;
		setup.meta.title = title;
		setup.meta.kind = "review";
		setup.meta.preset = "agent-review-pr";
		setup.meta.packetId = packet.contentId;
		setup.meta.executor = "local";
		setup.meta.repo = AgentRepoKey(repoRoot);
		setup.meta.started = NowUtc();
		setup.meta.budget = AgentJobBudget::ForKind("review");
		setup.dataFolder = DataFolder();
		setup.script = AgentJobStubReview(stepMillis.load());
		setup.stepMillisNow = [] { return stepMillis.load(); };
		auto entry = std::make_shared<Entry>();
		entry->id = id;
		entry->run = std::make_shared<AgentJobRun>(std::move(setup));
		Register(entry);
		Advance(entry->run, title);
		result.started = true;
		result.id = id;
		return result;
	}

	namespace
	{
		// One scripted tools job: a Task in its own worktree, or a Review with read tools only. plan: the planned steps (empty: the stub ones).
		struct ToolsSpec
		{
			std::string repositoryName;
			std::string branch;
			std::string name;
			bool review = false;
			std::shared_ptr<std::vector<AgentPlannedStep>> plan;
			std::string startFrom;                  // Fix this: the reviewed branch, so the fix sits on top of the PR; empty: the person's HEAD
			const AgentPacket* packet = nullptr;   // the Task's own packet (Fix this); null: the scripted one
			std::string testsRun;                   // the tests line of the commit card ("StubTests: 1 passed"); empty: not run
			bool stepByStep = false;                // a Task that waits for the person after each step but the last (Fix this)
			AgentTaskMode mode = AgentTaskMode::Step;   // auto: no confirm between steps (only for a stepByStep Task; the others never paused)
			std::string fixFindingId;
			std::string fixOfJob;
			std::string fixSnapshot;
		};
	}

	static JobsStartResult StartToolsJob(const ToolsSpec& spec)
	{
		const std::string& repositoryName = spec.repositoryName;
		const std::string& branch = spec.branch;
		const std::string& name = spec.name;
		const bool review = spec.review;
		EnsureLoaded();
		Store& store = Shared();
		JobsStartResult result;
		const std::filesystem::path repoRoot = AgentBranchRepository();
		if (repoRoot.empty())
		{
			result.problem = "Open a repository first";
			return result;
		}
		const std::string title = name.empty() ? std::string(review ? "Stub tools review " : "Stub tools ") + (branch.empty() ? std::string("work") : branch) : name;
		AgentJobRunSetup setup;
		setup.meta.title = title;
		setup.meta.kind = (review ? "review" : "task");
		setup.meta.preset = (review ? "agent-review-pr" : (spec.mode == AgentTaskMode::Auto ? "agent-task-auto" : "agent-task-step"));
		setup.meta.mode = (review ? "step" : AgentTaskModeName(spec.mode));
		setup.meta.executor = "local";
		setup.meta.started = NowUtc();
		setup.meta.budget = AgentJobBudget::ForKind(review ? "review" : "task");
		setup.dataFolder = DataFolder();
		std::string jobName;   // the id; for a Task also the agent branch's name
		if (review)
		{
			AgentPacket packet;
			packet.jobKind = AgentJobKind::Review;
			packet.taskTitle = title;
			packet.origin.repository = repositoryName;
			packet.origin.branch = branch;
			packet.contextMarkdown = "Review of branch `" + branch + "`: " + title;
			FinishAgentPacket(packet);
			std::string slug;
			jobName = Slug(title, packet.contentId + branch + title, slug);
			setup.meta.packetId = packet.contentId;
			setup.meta.repo = AgentRepoKey(repoRoot);
		}
		else
		{
			std::vector<AgentJobMeta> metas;
			{
				std::vector<std::shared_ptr<Entry>> entries;
				{
					std::lock_guard<std::mutex> guard(store.lock);
					entries = store.entries;
				}
				for (const std::shared_ptr<Entry>& entry : entries)
					metas.push_back(MetaOf(*entry));
			}
			const std::string refusal = AgentJobRefusal(metas, "task", AgentRepoKey(repoRoot));
			if (!refusal.empty())
			{
				{
					std::lock_guard<std::mutex> guard(store.lock);
					store.refused = refusal;
				}
				AgentBranchShowRefusal(refusal);
				result.refusal = refusal;
				return result;
			}
			const std::size_t plannedCount = (spec.plan ? spec.plan->size() : AgentStubToolSteps(true, repoRoot).size());
			const AgentBranchTask made = AgentBranchCreateTask(repositoryName, branch, title, static_cast<int>(plannedCount), spec.packet, spec.startFrom);
			if (!made.error.empty())
			{
				result.problem = made.error;
				return result;
			}
			{
				std::lock_guard<std::mutex> guard(store.lock);
				store.refused.clear();
			}
			AgentBranchShowRefusal(std::string());
			jobName = made.name;
			setup.meta.packetId = made.packetId;
			setup.meta.repo = made.repoKey;
			setup.meta.branch = made.branch;
		}
		setup.meta.id = jobName;

		const bool task = !review;
		const auto plan = (spec.plan ? spec.plan : std::make_shared<std::vector<AgentPlannedStep>>(AgentStubToolSteps(task, repoRoot)));
		setup.script.kind = (review ? "review" : "task");
		setup.script.toolsJob = true;
		setup.script.stepMillis = stepMillis.load();
		setup.script.packetNode = task;
		setup.script.pauseAfterStep = (task && spec.stepByStep);
		for (const AgentPlannedStep& step : *plan)
			setup.script.steps.push_back({ step.title, "", "" });
		setup.stepMillisNow = [] { return stepMillis.load(); };

		const auto live = std::make_shared<ToolsLive>();
		live->repo = repoRoot;
		const auto holder = std::make_shared<std::weak_ptr<AgentJobRun>>();
		setup.doStep = [live, holder, plan, jobName, task, repoRoot, testsRun = spec.testsRun](int index, std::string& summary) -> std::string
		{
			const std::shared_ptr<AgentJobRun> run = holder->lock();
			if (!run)
				return "The job is gone";
			if (!live->session)
			{
				// The first step: the sandbox. A Task gets its worktree now (the person's folder is read first); a Review reads the person's folder.
				AgentSandbox box;
				box.personRepo = repoRoot;
				box.task = task;
				live->before = AgentReadUserState(repoRoot);
				if (task)
				{
					const AgentBranchToolsRoot root = AgentBranchToolsPrepare(jobName);
					if (!root.error.empty())
						return root.error;
					box.root = root.worktree;
					box.baseRev = root.baseCommit;
				}
				else
					box.root = repoRoot;
				AgentToolBackend backend = AgentStubToolBackend();
				backend.bodies["git.commit"] = [live, jobName, testsRun](const AgentToolCall& call) -> ToolResult
				{
					std::string subject = "feat(stub): tools job";
					if (call.arguments.is_object() && call.arguments.contains("message") && call.arguments["message"].is_string())
						subject = call.arguments["message"].get<std::string>();
					std::string id;
					const std::string problem = AgentBranchToolsCommit(jobName, subject, "Written by the scripted tools job.", live->session->ChangedPaths(), id, testsRun, testsRun.empty() ? std::string() : std::string("passed"));
					if (!problem.empty())
						return { problem, true };
					live->session->ClearChanged();
					return { "commit " + id + " on the agent branch", false };
				};
				auto session = std::make_shared<AgentToolSession>(box, std::move(backend));
				const std::weak_ptr<AgentJobRun> weakRun = *holder;
				session->SetJournal([weakRun, live](const AgentToolRecord& record)
					{
						if (const std::shared_ptr<AgentJobRun> inner = weakRun.lock())
							inner->AddToolEntry(live->stepTitle, record.tool, record.cls, record.outcome, record.reason, record.inputs, record.result, record.durationMs);
						live->unchanged = (AgentReadUserState(live->repo) == live->before);   // the person's folder after every call
					});
				session->SetApproval([weakRun, live](const std::string& tool, const std::string& question, const std::string& accept)
					{
						const std::shared_ptr<AgentJobRun> inner = weakRun.lock();
						if (!inner || !inner->AwaitApproval(tool, question, accept))
							return false;
						++live->sent;   // the scripted body sends nothing; this counts the approvals that went through
						return true;
					});
				live->session = std::move(session);
			}
			const std::size_t at = static_cast<std::size_t>(index);
			if (at >= plan->size())
				return std::string();
			live->stepTitle = (*plan)[at].title;
			int made = 0;
			for (const AgentPlannedCall& call : (*plan)[at].calls)
			{
				if (run->StopRequested())
					break;
				live->session->Call(call.tool, call.arguments);
				++made;
			}
			if (task)
				AgentBranchToolsStep(jobName, index + 1);
			summary = std::to_string(made) + (made == 1 ? " tool call" : " tool calls");
			return std::string();
		};
		if (task)
			setup.onEnd = [jobName](const AgentJobMeta& meta) { AgentBranchEndJob(jobName, meta.status, meta.status == "Failed" ? meta.endReason : std::string()); };

		auto entry = std::make_shared<Entry>();
		entry->id = jobName;
		entry->tools = live;
		entry->fixFindingId = spec.fixFindingId;
		entry->fixOfJob = spec.fixOfJob;
		entry->fixSnapshot = spec.fixSnapshot;
		entry->run = std::make_shared<AgentJobRun>(std::move(setup));
		*holder = entry->run;
		if (task)
		{
			AgentBranchDriver driver;
			driver.proceed = [jobName] { ContinueJob(jobName); };
			driver.proceedAuto = [jobName] { ContinueInAutoMode(jobName); };
			driver.stop = [jobName] { StopJob(jobName); };
			driver.phase = [jobName]
			{
				const std::shared_ptr<Entry> held = Find(jobName);
				if (!held || !held->run)
					return AgentConfirmPhase::None;
				return AgentConfirmCardPhase(held->run->Meta(), held->run->Asking().active || held->run->Approving().active);
			};
			AgentBranchSetDriver(jobName, driver);
		}
		Register(entry);
		Advance(entry->run, title);
		result.started = true;
		result.id = jobName;
		return result;
	}

	JobsStartResult JobsStartStubTools(const std::string& repositoryName, const std::string& branch, const std::string& name, bool review)
	{
		ToolsSpec spec;
		spec.repositoryName = repositoryName;
		spec.branch = branch;
		spec.name = name;
		spec.review = review;
		return StartToolsJob(spec);
	}

	// ---- Phase 3 step 4: the PR review job and Fix this -----------------------------------------------------------------------------

	std::string JobsReviewRunningReason(const std::string& branch)
	{
		Store& store = Shared();
		std::vector<std::shared_ptr<Entry>> entries;
		{
			std::lock_guard<std::mutex> guard(store.lock);
			entries = store.entries;
		}
		for (const std::shared_ptr<Entry>& entry : entries)
			if (entry->review && entry->reviewBranch == branch && MetaOf(*entry).Active())
				return "A review of " + branch + " is already running.";
		return std::string();
	}

	JobsStartResult JobsStartReview(const std::string& repositoryName, const std::string& branch)
	{
		EnsureLoaded();
		JobsStartResult result;
		const std::filesystem::path repoRoot = AgentBranchRepository();
		if (repoRoot.empty())
		{
			result.problem = "Open a repository first";
			return result;
		}
		if (branch.empty())
		{
			result.problem = "Name the branch to review";
			return result;
		}
		if (const std::string running = JobsReviewRunningReason(branch); !running.empty())
		{
			result.refusal = running;
			return result;
		}
		const std::string source = ReviewSourceSetting();
		ReviewJobConfig config;
		config.repoRoot = repoRoot;
		config.dataFolder = DataFolder();
		config.userDataFolder = DataFolder();
		config.repositoryName = repositoryName;
		config.branch = branch;
		config.source = source;
		if (source == "local")
			config.explain = ReviewLocalExplain();
		config.stepMillisNow = [] { return stepMillis.load(); };   // do "agent.stub_speed" also reaches a job that already runs
		const auto unchanged = std::make_shared<std::atomic<bool>>(true);
		const auto before = std::make_shared<AgentUserState>();
		config.onEnd = [repoRoot, unchanged, before](const AgentJobMeta&) { unchanged->store(AgentReadUserState(repoRoot) == *before); };
		ReviewJobHandle made = MakeReviewJob(config);
		if (!made.error.empty())
		{
			result.problem = made.error;
			return result;
		}
		auto entry = std::make_shared<Entry>();
		entry->id = made.id;
		entry->run = made.run;
		entry->review = std::make_shared<ReviewJobHandle>(std::move(made));
		entry->reviewBranch = branch;
		entry->reviewUnchanged = unchanged;
		Register(entry);
		// The person's folder is read first, on the Background lane, then the job runs.
		const std::shared_ptr<AgentJobRun> run = entry->run;
		TaskHub::Instance().Submit("Agent job " + run->Meta().title, TaskKind::Model, [run, repoRoot, before](TaskContext& context)
			{
				*before = AgentReadUserState(repoRoot);
				run->Advance(context.CancelFlag());
			}, LoggedLane());
		result.started = true;
		result.id = entry->id;
		return result;
	}

	namespace
	{
		void StartFix(const std::shared_ptr<Entry>& from, const AgentJobFinding& finding, const std::vector<AgentJobFinding>& all)
		{
			if (!from->review)
				return;
			const ReviewJobConfig& config = from->review->engine->Config();
			const AgentPacket packet = ReviewFixPacket(config.repositoryName, config.branch, finding);
			ToolsSpec spec;
			spec.repositoryName = config.repositoryName;
			spec.branch = config.branch;
			spec.name = ReviewFixTitle(finding);
			spec.plan = FixPlan(finding);
			spec.packet = &packet;
			spec.startFrom = config.branch;
			spec.testsRun = "StubTests: 1 passed";
			spec.stepByStep = true;
			spec.mode = NextTaskMode();   // the switch of the Jobs place decides; a Fix this is step by step unless the person chose auto
			spec.fixFindingId = (packet.findings.empty() ? std::string() : packet.findings.front().id);
			spec.fixOfJob = from->id;
			for (const AgentJobFinding& each : all)
				spec.fixSnapshot += (spec.fixSnapshot.empty() ? "" : ",") + each.id;
			StartToolsJob(spec);
		}
	}

	void JobsSetTriageHooks(JobsTriageHooks hooks)
	{
		TriageHooks() = std::move(hooks);
	}

	JobsStartResult JobsStartTriage(const std::string& repositoryName, int reportSeq)
	{
		EnsureLoaded();
		JobsStartResult result;
		const JobsTriageHooks& hooks = TriageHooks();
		if (!hooks.storeRoot)
		{
			result.problem = "Failure triage is not available here";
			return result;
		}
		if (const std::string reason = (hooks.reason ? hooks.reason() : std::string()); !reason.empty())
		{
			result.refusal = reason;
			return result;
		}
		std::string name = repositoryName;
		TriageJobConfig config;
		config.dataFolder = DataFolder();
		config.storeRoot = hooks.storeRoot();
		config.repoRoot = AgentBranchRepository();
		config.repositoryName = name;
		config.reportSeq = reportSeq;
		if (hooks.report)
			config.report = hooks.report(reportSeq);
		config.stepMillisNow = [] { return stepMillis.load(); };
		TriageJobHandle made = MakeTriageJob(config);
		if (!made.error.empty())
		{
			result.refusal = made.error;
			return result;
		}
		auto entry = std::make_shared<Entry>();
		entry->id = made.id;
		entry->run = made.run;
		entry->triage = std::make_shared<TriageJobHandle>(std::move(made));
		Register(entry);
		const std::shared_ptr<AgentJobRun> run = entry->run;
		TaskHub::Instance().Submit("Agent job " + run->Meta().title, TaskKind::Model, [run](TaskContext& context) { run->Advance(context.CancelFlag()); }, LoggedLane());
		result.started = true;
		result.id = entry->id;
		return result;
	}

	JobsStartResult JobsStartNightlySummary(const std::string& repositoryName, int reportSeq)
	{
		EnsureLoaded();
		JobsStartResult result;
		const JobsTriageHooks& hooks = TriageHooks();
		if (!hooks.storeRoot)
		{
			result.problem = "The Nightly summary is not available here";
			return result;
		}
		if (const std::string reason = (hooks.summaryReason ? hooks.summaryReason() : std::string()); !reason.empty())
		{
			result.refusal = reason;
			return result;
		}
		NightlySummaryJobConfig config;
		config.dataFolder = DataFolder();
		config.storeRoot = hooks.storeRoot();
		config.repoRoot = AgentBranchRepository();
		config.repositoryName = repositoryName;
		config.reportSeq = reportSeq;
		if (hooks.report)
			config.report = hooks.report(reportSeq);
		config.stepMillisNow = [] { return stepMillis.load(); };
		NightlySummaryJobHandle made = MakeNightlySummaryJob(config);
		if (!made.error.empty())
		{
			result.refusal = made.error;
			return result;
		}
		auto entry = std::make_shared<Entry>();
		entry->id = made.id;
		entry->run = made.run;
		entry->summary = std::make_shared<NightlySummaryJobHandle>(std::move(made));
		Register(entry);
		const std::shared_ptr<AgentJobRun> run = entry->run;
		TaskHub::Instance().Submit("Agent job " + run->Meta().title, TaskKind::Model, [run](TaskContext& context) { run->Advance(context.CancelFlag()); }, LoggedLane());
		result.started = true;
		result.id = entry->id;
		return result;
	}

	JobsStartResult JobsStartBisect(const std::string& repositoryName, const std::string& good, const std::string& bad, const std::string& test)
	{
		EnsureLoaded();
		JobsStartResult result;
		const std::filesystem::path repoRoot = AgentBranchRepository();
		if (const std::string problem = BisectInputProblem(repoRoot, good, bad, test); !problem.empty())
		{
			result.problem = problem;
			return result;
		}
		BisectJobConfig config;
		config.dataFolder = DataFolder();
		config.repoRoot = repoRoot;
		config.repositoryName = repositoryName;
		config.good = good;
		config.bad = bad;
		config.test = test;
		// The scripted oracle when do "agent.stub_bisect" armed it; else the read tools build and tests.run, with the Nightly build command (none set: the
		// job stops with Needs you and says where to set it).
		const BisectStubArm& arm = BisectArm();
		AgentToolBackend backend;
		const std::string buildCommand = (RedSquirrelCapabilities::Setting("nightly_build_mode") == "command" ? RedSquirrelCapabilities::Setting("nightly_build_command") : std::string());
		backend.build = std::make_shared<AgentBuildSettings>(AgentMakeBuildSettings(repositoryName, buildCommand,
			std::atoi(RedSquirrelCapabilities::Setting("agent_build_timeout_seconds").c_str()), std::atoi(RedSquirrelCapabilities::Setting("agent_test_timeout_seconds").c_str())));
		config.executor = (arm.armed ? BisectScriptedExecutor(arm.script) : BisectToolsExecutor(backend, repoRoot));
		config.stepMillisNow = [] { return stepMillis.load(); };
		BisectJobHandle made = MakeBisectJob(config);
		if (!made.error.empty())
		{
			result.refusal = made.error;
			return result;
		}
		auto entry = std::make_shared<Entry>();
		entry->id = made.id;
		entry->run = made.run;
		entry->bisect = std::make_shared<BisectJobHandle>(std::move(made));
		Register(entry);
		const std::shared_ptr<AgentJobRun> run = entry->run;
		TaskHub::Instance().Submit("Agent job " + run->Meta().title, TaskKind::Model, [run](TaskContext& context) { run->Advance(context.CancelFlag()); }, LoggedLane());
		result.started = true;
		result.id = entry->id;
		return result;
	}

	std::string JobsStubBisect(int count, int badFrom, int noBuild, std::function<void(const std::string& problem, const std::vector<std::string>& shas)> finished)
	{
		const std::filesystem::path repoRoot = AgentBranchRepository();
		if (repoRoot.empty())
			return "Open a repository first";
		if (!IsFocusFixture(repoRoot))
			return "agent.stub_bisect works only in the focus fixture repository (folder focus-demo)";
		if (badFrom < 1 || badFrom > count || noBuild < 0 || noBuild > count)
			return "bad_from must be between 1 and count, no_build between 0 and count";
		// The commits are made in a temporary worktree on the background queue; the oracle is armed on the UI thread when they exist.
		PendingWork::Post([dataFolder = DataFolder(), repoRoot, count, badFrom, noBuild, finished = std::move(finished)]() mutable -> PendingWork::Continuation
		{
			BisectSeed seed = BisectSeedStubRange(dataFolder, repoRoot, "origin/master", "stub/bisect-range", count);
			return [seed = std::move(seed), count, badFrom, noBuild, finished = std::move(finished)]
			{
				if (!seed.error.empty())
				{
					if (finished)
						finished(seed.error, {});
					return;
				}
				BisectStubArm& arm = BisectArm();
				arm.armed = true;
				arm.script.badFrom = badFrom;
				arm.script.noBuild = noBuild;
				arm.count = count;
				arm.branch = seed.branch;
				arm.shas = seed.shas;
				if (finished)
					finished(std::string(), seed.shas);
			};
		});
		return std::string();
	}

	void JobsSetSlow(bool slow)
	{
		stepMillis = (slow ? 1500 : 100);
	}

	void JobsOpen(const std::string& id)
	{
		Store& store = Shared();
		std::lock_guard<std::mutex> guard(store.lock);
		store.openId = id;
		store.replay = Replay();
	}

	// do "agent.stub_mcp_pending": an MCP job (executor mcp) that waits on a Confirm card for the tool, made as the MCP server would (job.json,
	// pending_approval.json), then shown open. File IO on the Background lane; the job is open a moment later.
	void JobsStubMcpPending(const std::string& tool)
	{
		TaskHub::Instance().Submit("Seed an MCP approval", TaskKind::Model, [tool](TaskContext&)
			{
				const std::filesystem::path data = DataFolder();
				AgentJobMeta meta;
				const long long stamp = std::chrono::steady_clock::now().time_since_epoch().count();
				char suffix[16] = {};
				std::snprintf(suffix, sizeof(suffix), "%06llx", static_cast<unsigned long long>(stamp & 0xFFFFFF));
				meta.id = std::string("mcp-stub-") + suffix;
				meta.title = "MCP stub job";
				meta.kind = "review";
				meta.preset = "agent-review-pr";
				meta.executor = "mcp";
				meta.status = "Waiting for you";
				meta.budget = AgentJobBudget::ForKind(meta.kind);
				meta.started = NowUtc();
				std::string error;
				if (!AgentJobSaveMeta(data, meta, error))
					return;
				nlohmann::json card = { { "id", 1 }, { "tool", tool }, { "question", "Post comment to Azure DevOps?" }, { "accept", "Post comment" },
					{ "arguments", { { "text", "Looks fine" } } }, { "time", NowUtc() }, { "executor", "mcp" } };
				std::ofstream(AgentMcpPendingPath(AgentJobFolder(data, meta.id)), std::ios::binary | std::ios::trunc)
					<< nlohmann::json{ { "version", 1 }, { "job", meta.id }, { "cards", nlohmann::json::array({ card }) } }.dump(2);
				auto entry = std::make_shared<Entry>();
				entry->id = meta.id;
				entry->stored = meta;
				Store& store = Shared();
				std::lock_guard<std::mutex> guard(store.lock);
				store.entries.push_back(entry);
				store.mcpCards[meta.id] = ReadMcpCardView(AgentJobFolder(data, meta.id));
				store.openId = meta.id;
				store.replay = Replay();
			}, BackgroundLane());
	}

	void JobsShowList()
	{
		EnsureLoaded();
		JobsOpen(std::string());
	}

	void JobsRestartSoft()
	{
		EnsureLoaded();
		Store& store = Shared();
		std::vector<std::shared_ptr<Entry>> old;
		{
			std::lock_guard<std::mutex> guard(store.lock);
			old = store.entries;
			store.openId.clear();
			store.replay = Replay();
		}
		for (const std::shared_ptr<Entry>& entry : old)
			if (entry->run)
				entry->run->Abort();   // the "old process" never writes again
		TaskHub::Instance().Submit("Read the agent jobs again", TaskKind::Model, [](TaskContext&)
			{
				Store& inner = Shared();
				std::vector<std::shared_ptr<Entry>> entries = ReadDisk(DataFolder(), true);
				{
					std::lock_guard<std::mutex> guard(inner.lock);
					inner.entries = std::move(entries);
					inner.loaded = true;
				}
				AgentBranchReload();   // the records of the branch page: left-over Running ones read Stopped now
			}, BackgroundLane());
	}

	void JobsDraw(const RedSquirrelTheme& theme)
	{
		EnsureLoaded();
		SyncMcpJobs();
		const ImGuiViewport* viewport = ImGui::GetMainViewport();
		ImGui::SetNextWindowPos(viewport->WorkPos, ImGuiCond_Always);
		ImGui::SetNextWindowSize(viewport->WorkSize, ImGuiCond_Always);
		ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(theme.metrics.Scaled(20.0f), theme.metrics.Scaled(12.0f)));
		const ImGuiWindowFlags flags = ImGuiWindowFlags_NoDocking | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoCollapse
			| ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoBringToFrontOnFocus;
		const bool shownNow = ImGui::Begin(ICON_FA_LIST_CHECK "  Jobs###RedSquirrel/Jobs", nullptr, flags);
		ImGui::PopStyleVar();
		ImGui::BringWindowToDisplayFront(ImGui::GetCurrentWindow());
		if (!shownNow)
		{
			ImGui::End();
			return;
		}
		{
			const StyleScope style(theme);
			Store& store = Shared();
			PageHeader(theme, ICON_FA_LIST_CHECK, "Jobs", "Agent jobs: running and past, with their budgets and journals. Nothing is pushed or merged.");
			// The mode switch for the next Task job (docs/plans/automode.md): step by step waits for you after every step, auto does all steps and lets you review the commits at the end.
			{
				const AgentTaskMode next = NextTaskMode();
				ImGui::AlignTextToFramePadding();
				ImGui::TextDisabled("New Task jobs run");
				ImGui::SameLine();
				for (const AgentTaskMode choice : { AgentTaskMode::Step, AgentTaskMode::Auto })
				{
					const bool chosen = (next == choice);
					if (chosen)
						ImGui::PushStyleColor(ImGuiCol_Text, ToVec4(theme.Get(Token::Accent)));
					if (ChipButton(theme, choice == AgentTaskMode::Auto ? "New Task jobs: Auto" : "New Task jobs: Step by step"))
					{
						Store& changing = Shared();
						std::lock_guard<std::mutex> guard(changing.lock);
						changing.nextMode = static_cast<int>(choice);
					}
					if (chosen)
						ImGui::PopStyleColor();
					ImGui::SameLine();
				}
				ImGui::TextDisabled("(?)");
				if (ImGui::IsItemHovered())
					ImGui::SetTooltip("Auto never skips the questions: a failing check, a budget, an approve tool and the move of your branch still ask.");
			}
			std::string openId;
			{
				std::lock_guard<std::mutex> guard(store.lock);
				openId = store.openId;
			}
			if (ImGui::BeginChild("##jobsBody", ImVec2(0.0f, 0.0f)))
			{
				const std::shared_ptr<Entry> open = openId.empty() ? nullptr : Find(openId);
				if (open)
					DrawJob(theme, open);
				else
					DrawList(theme);
			}
			ImGui::EndChild();
		}
		ImGui::End();
	}

	// Whether a job's folder lies under the app data folder cannot change for a job. It is asked once per job: the path resolve it needs touches the disk,
	// and the state is read every frame while a job is open (a slow disk stalled that frame for a second).
	static bool JobFolderUnderAppData(const std::string& jobId)
	{
		static std::mutex cacheLock;
		static std::map<std::string, bool> known;
		{
			std::lock_guard<std::mutex> guard(cacheLock);
			const auto found = known.find(jobId);
			if (found != known.end())
				return found->second;
		}
		// Lexical, no disk: the job folder is built from the data folder, so both share the prefix and no symlink resolve is needed.
		const std::filesystem::path relative = AgentJobFolder(DataFolder(), jobId).lexically_normal().lexically_relative(DataFolder().lexically_normal());
		const bool inside = (!relative.empty() && *relative.begin() != "..");
		std::lock_guard<std::mutex> guard(cacheLock);
		known[jobId] = inside;
		return inside;
	}

	Json JobsStateJson()
	{
		EnsureLoaded();
		Store& store = Shared();
		std::vector<std::shared_ptr<Entry>> entries;
		std::string openId;
		std::string filter;
		std::string refused;
		Replay replay;
		bool loaded = false;
		McpCardView mcpCard;
		{
			std::lock_guard<std::mutex> guard(store.lock);
			entries = store.entries;
			openId = store.openId;
			if (const auto found = store.mcpCards.find(store.openId); found != store.mcpCards.end())
				mcpCard = found->second;
			filter = store.filter;
			refused = store.refused;
			replay = store.replay;
			loaded = store.loaded;
		}
		int running = 0;
		int past = 0;
		int visible = 0;
		for (const std::shared_ptr<Entry>& entry : entries)
		{
			const AgentJobMeta meta = MetaOf(*entry);
			(meta.Active() ? running : past) += 1;
			visible += Matches(meta, filter) ? 1 : 0;
		}
		// The tools registry (Phase 3 step 3): always there, a job open or not.
		bool hasPush = false;
		for (const AgentToolSpec& spec : AgentToolSpecs())
			hasPush = hasPush || (spec.name.find("push") != std::string::npos);
		int adoSent = 0;
		for (const std::shared_ptr<Entry>& entry : entries)
			adoSent += (entry->tools ? entry->tools->sent.load() : 0);
		Json json = { { "jobs_running", running }, { "jobs_past", past }, { "jobs_total", static_cast<int>(entries.size()) }, { "jobs_filter", filter },
			{ "jobs_visible", visible }, { "jobs_loaded", loaded ? "yes" : "no" }, { "job_lane", "Background" }, { "job_refused_reason", refused },
			{ "jobs_network", "no" }, { "jobs_pushed", "no" }, { "jobs_ado", "no" } };
		json["tools_listed"] = static_cast<int>(AgentToolSpecs().size());
		for (const AgentToolSpec& spec : AgentToolSpecs())
			json["tool_class_" + Underscored(spec.name)] = AgentToolClassName(spec.cls);
		int mcpJobs = 0;
		for (const std::shared_ptr<Entry>& entry : entries)
			mcpJobs += (MetaOf(*entry).executor == "mcp" ? 1 : 0);
		json["jobs_mcp"] = mcpJobs;   // jobs an outside agent started through the MCP server (Settings > Agents)
		json["tools_has_push"] = hasPush ? "yes" : "no";
		json["tools_network"] = "no";   // no tool of the registry reaches a network
		json["tools_pushed"] = "no";    // push is refused before any tool body runs
		json["tools_ado_sent"] = adoSent > 0 ? "yes" : "no";
		AddReviewState(json, entries);
		AddTriageState(json, entries);
		AddNightlySummaryState(json, entries);
		AddBisectState(json, entries);
		AddMergeState(json, entries);
		json["commits_waiting"] = AgentBranchWaiting();
		json["job_mode_next"] = AgentTaskModeName(NextTaskMode());
		json["mcp_pending"] = mcpCard.pending ? mcpCard.pending->tool : std::string("none");   // the tool of the open MCP job's Confirm card
		json["mcp_answer"] = mcpCard.lastAnswer.empty() ? std::string("none") : mcpCard.lastAnswer;   // approved or declined: the last answer on that job
		if (openId.empty())
			return json;
		const std::shared_ptr<Entry> open = Find(openId);
		if (!open)
			return json;
		const View view = Read(*open);
		const AgentJobMeta& meta = view.meta;
		std::error_code error;
		const int commits = meta.IsTask() ? (std::max)(AgentBranchJobCommits(meta.id), 0) : 0;
		json["job_id"] = meta.id;
		json["job_name"] = meta.title;
		json["job_kind"] = meta.KindLabel();
		json["job_executor"] = meta.executor;
		json["job_status"] = meta.status;
		json["job_end_reason"] = meta.endReason;
		json["job_stop_reason"] = meta.StopReason();
		json["job_journal_steps"] = view.journal.size();
		json["job_journal_saved"] = (view.journalFile && static_cast<std::size_t>(view.saved) == view.journal.size()) ? "yes" : "no";
		json["job_under_appdata"] = JobFolderUnderAppData(meta.id) ? "yes" : "no";
		json["job_budget_steps_used"] = meta.budget.stepsUsed;
		json["job_budget_steps_limit"] = meta.budget.stepsLimit;
		json["job_budget_tokens_used"] = meta.budget.tokensUsed;
		json["job_budget_tokens_limit"] = meta.budget.tokensLimit;
		json["job_budget_minutes_limit"] = meta.budget.minutesLimit;
		json["job_replay_step"] = replay.on ? replay.step : 0;
		const bool reran = (replay.on && meta.Over() && (view.journal.size() != replay.journalAtStart || (meta.IsTask() && commits != replay.commitsAtStart)));
		json["job_replay_reran"] = reran ? "yes" : "no";
		json["job_commits"] = commits;
		json["job_mode"] = meta.mode;
		json["job_confirms_asked"] = meta.confirmsAsked;
		json["job_waiting_reason"] = (open->run ? open->run->WaitingReason() : AgentWaitingReason(meta, false, false, false));
		int calls = 0;
		int refusedCalls = 0;
		int allowedCalls = 0;
		int declinedCalls = 0;
		std::string lastReason;
		for (const AgentJobEntry& row : view.journal)
		{
			if (!row.IsToolCall())
				continue;
			++calls;
			allowedCalls += (row.outcome == "allowed" ? 1 : 0);
			declinedCalls += (row.outcome == "declined" ? 1 : 0);
			if (row.outcome == "refused")
			{
				++refusedCalls;
				lastReason = row.reason;
			}
		}
		json["tool_calls"] = calls;
		json["tool_calls_refused"] = refusedCalls;
		json["tool_calls_allowed"] = allowedCalls;
		json["tool_calls_declined"] = declinedCalls;
		json["tool_last_reason"] = lastReason;
		json["tool_confirm_open"] = view.approval.active ? "yes" : "no";
		std::vector<PickedTest> picked;
		if (open->tools && open->tools->session)
			picked = open->tools->session->LastPicked();
		bool reasonsOk = !picked.empty();
		for (const PickedTest& pick : picked)
			reasonsOk = reasonsOk && !pick.reason.empty();
		json["tools_picked"] = static_cast<int>(picked.size());
		json["tools_picked_reason_ok"] = reasonsOk ? "yes" : "no";
		json["tools_user_repo_unchanged"] = (!open->tools || open->tools->unchanged.load()) ? "yes" : "no";
		json["job_findings"] = view.findings.size();
		json["job_escalated"] = view.asking.active ? "yes" : "no";
		json["job_retries"] = view.retries;
		return json;
	}
}

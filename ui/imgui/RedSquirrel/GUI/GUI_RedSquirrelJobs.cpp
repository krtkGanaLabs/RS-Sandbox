#include "GUI_RedSquirrelJobs.h"

#include <algorithm>
#include <atomic>
#include <cstdio>
#include <memory>
#include <mutex>
#include <set>
#include <utility>
#include <vector>

#include "GUI_RedSquirrelAgentBranch.h"
#include "GUI_RedSquirrelBlocks.h"
#include "GUI_RedSquirrelWidgets.h"
#include "IconsFontAwesome7.h"
#include "RedSquirrelAgentBranch.h"
#include "RedSquirrelAgentJobRun.h"
#include "RedSquirrelAgentJobs.h"
#include "RedSquirrelAgentPacket.h"
#include "RedSquirrelIds.h"
#include "RedSquirrelPaths.h"
#include "RedSquirrelTaskHub.h"
#include "imgui.h"
#include "imgui_internal.h"

namespace redsquirrel
{
	namespace
	{
		// One job as the place holds it: a live run, or what was read from disk.
		struct Entry
		{
			std::string id;
			AgentJobMeta stored;                    // read from disk (no run)
			std::vector<AgentJobEntry> storedJournal;
			std::vector<AgentJobFinding> storedFindings;
			bool journalFile = false;
			std::shared_ptr<AgentJobRun> run;       // set for a job started in this process
		};

		struct View
		{
			AgentJobMeta meta;
			std::vector<AgentJobEntry> journal;
			std::vector<AgentJobFinding> findings;
			AgentJobRun::Escalation asking;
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

		struct Store
		{
			std::mutex lock;
			std::mutex loadLock;
			std::vector<std::shared_ptr<Entry>> entries;   // oldest first
			bool loaded = false;
			std::string openId;
			std::string filter = "All";
			std::string refused;
			Replay replay;
		};

		Store& Shared()
		{
			static Store store;
			return store;
		}

		std::atomic<int> stepMillis{ 100 };

		SubmitOptions BackgroundLane()
		{
			SubmitOptions options;
			options.lane = TaskLane::Background;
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
				std::error_code error;
				entry->journalFile = std::filesystem::exists(AgentJobFolder(data, meta.id) / "journal.json", error);
				entry->stored = std::move(meta);
				entries.push_back(std::move(entry));
			}
			return entries;
		}

		// The first touch in this process reads the records (and marks the ones a closed app left running). A few small files.
		void EnsureLoaded()
		{
			Store& store = Shared();
			std::lock_guard<std::mutex> loading(store.loadLock);
			{
				std::lock_guard<std::mutex> guard(store.lock);
				if (store.loaded)
					return;
			}
			std::vector<std::shared_ptr<Entry>> entries = ReadDisk(DataFolder(), true);
			AgentBranchSetLiveCheck([](const std::string& name)
				{
					const std::shared_ptr<Entry> entry = Find(name);
					return (entry && entry->run && entry->run->Meta().Active());
				});
			std::lock_guard<std::mutex> guard(store.lock);
			if (!store.loaded)
			{
				entries.insert(entries.end(), store.entries.begin(), store.entries.end());
				store.entries = std::move(entries);
				store.loaded = true;
			}
		}

		void Advance(const std::shared_ptr<AgentJobRun>& run, const std::string& title)
		{
			TaskHub::Instance().Submit("Agent job " + title, TaskKind::Model, [run](TaskContext& context) { run->Advance(context.CancelFlag()); }, BackgroundLane());
		}

		void ContinueJob(const std::string& id)
		{
			const std::shared_ptr<Entry> entry = Find(id);
			if (entry && entry->run && entry->run->Continue())
				Advance(entry->run, entry->id);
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

		void DrawRow(const RedSquirrelTheme& theme, const Entry& entry, const AgentJobMeta& meta)
		{
			ImGui::PushID(entry.id.c_str());
			if (ImGui::BeginChild("##jobRow", ImVec2(0.0f, 0.0f), ImGuiChildFlags_Borders | ImGuiChildFlags_AutoResizeY))
			{
				ImGui::AlignTextToFramePadding();
				StateChip(theme, meta.KindLabel().c_str(), meta.IsTask() ? ChipState::Info : ChipState::Neutral);
				ImGui::SameLine();
				ImGui::TextUnformatted(meta.title.c_str());
				ImGui::SameLine();
				const std::string status = meta.endReason.empty() ? meta.status : meta.status + ": " + meta.endReason;
				StateChip(theme, status.c_str(), StatusTone(meta));
				TextDisabledWrapped("%s  Started %s", meta.budget.Summary().c_str(), ShortTime(meta.started).c_str());
				if (ImGui::Button(("Open job " + meta.title + "##open").c_str()))
				{
					Store& store = Shared();
					std::lock_guard<std::mutex> guard(store.lock);
					store.openId = entry.id;
					store.replay = Replay();
				}
			}
			ImGui::EndChild();
			ImGui::PopID();
		}

		void DrawList(const RedSquirrelTheme& theme)
		{
			Store& store = Shared();
			std::vector<std::shared_ptr<Entry>> entries;
			std::string filter;
			std::string refused;
			{
				std::lock_guard<std::mutex> guard(store.lock);
				entries = store.entries;
				filter = store.filter;
				refused = store.refused;
			}
			if (!refused.empty())
				TextColoredWrapped(ToVec4(theme.Get(Token::Warning)), "%s", refused.c_str());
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
				DrawRow(theme, *entry, meta);
			ImGui::Spacing();
			SectionLabel(theme, "Past");
			if (past.empty())
				TextDisabledWrapped("Nothing here yet.");
			for (const auto& [entry, meta] : past)
				DrawRow(theme, *entry, meta);
		}

		void DrawJournal(const RedSquirrelTheme& theme, const View& view, const Replay& replay)
		{
			SectionLabel(theme, "Journal");
			TextDisabledWrapped("One row per try, saved after every step. Columns: Step, Tool, Model, Duration.");
			if (view.journal.empty())
			{
				TextDisabledWrapped("No step has run yet.");
				return;
			}
			if (!ImGui::BeginTable("##jobJournal", 8, ImGuiTableFlags_RowBg | ImGuiTableFlags_Borders | ImGuiTableFlags_Resizable | ImGuiTableFlags_SizingStretchProp))
				return;
			ImGui::TableSetupColumn("#", ImGuiTableColumnFlags_WidthFixed, theme.metrics.Scaled(32.0f));
			ImGui::TableSetupColumn("Time", ImGuiTableColumnFlags_WidthFixed, theme.metrics.Scaled(76.0f));
			ImGui::TableSetupColumn("Step");
			ImGui::TableSetupColumn("Tool");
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
				ImGui::TextUnformatted(row.step.c_str());
				ImGui::TableNextColumn();
				ImGui::TextUnformatted(row.tool.c_str());
				ImGui::TableNextColumn();
				ImGui::TextUnformatted(row.model.c_str());
				ImGui::TableNextColumn();
				ImGui::TextUnformatted(DurationText(row.durationMs).c_str());
				ImGui::TableNextColumn();
				ImGui::Text("%d", row.tokens);
				ImGui::TableNextColumn();
				ImGui::TextUnformatted((row.state == "done" ? row.result : row.state + ": " + row.result).c_str());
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
				if (ImGui::Button("Replay"))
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
			if (ImGui::Button("Previous"))
			{
				std::lock_guard<std::mutex> guard(store.lock);
				store.replay.step = step - 1;
			}
			ImGui::EndDisabled();
			ImGui::SameLine();
			ImGui::BeginDisabled(step >= total);
			if (ImGui::Button("Next"))
			{
				std::lock_guard<std::mutex> guard(store.lock);
				store.replay.step = step + 1;
			}
			ImGui::EndDisabled();
			ImGui::SameLine();
			ImGui::Text("Replay: step %d of %d", step, total);
			ImGui::SameLine();
			if (ImGui::Button("End replay"))
			{
				std::lock_guard<std::mutex> guard(store.lock);
				store.replay = Replay();
			}
			const AgentJobEntry& row = view.journal[static_cast<std::size_t>(step - 1)];
			TextDisabledWrapped("%s with %s (%s, %d tokens, %s). In: %s. Out: %s", row.step.c_str(), row.tool.c_str(), row.model.c_str(), row.tokens,
				DurationText(row.durationMs).c_str(), row.inputs.c_str(), row.result.c_str());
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
			if (ImGui::Button("Back to Jobs"))
			{
				std::lock_guard<std::mutex> guard(store.lock);
				store.openId.clear();
				store.replay = Replay();
				return;
			}
			ImGui::SameLine();
			StateChip(theme, meta.KindLabel().c_str(), meta.IsTask() ? ChipState::Info : ChipState::Neutral);
			ImGui::SameLine();
			ImGui::AlignTextToFramePadding();
			ImGui::TextUnformatted(meta.title.c_str());
			ImGui::SameLine();
			StateChip(theme, meta.status.c_str(), StatusTone(meta));
			if (meta.Active())
			{
				ImGui::SameLine();
				if (ImGui::Button("Stop job"))
					StopJob(entry->id);
			}
			if (!meta.endReason.empty())
				TextColoredWrapped(ToVec4(theme.Get(meta.status == "Failed" ? Token::Error : Token::Warning)), "%s", meta.endReason.c_str());
			TextDisabledWrapped("Started %s on the Background lane, preset %s. Nothing is pushed, merged or written to Azure DevOps.", ShortTime(meta.started).c_str(), meta.preset.c_str());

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
					if (ImGui::Button("Continue"))
						ContinueJob(entry->id);
					ImGui::SameLine();
					if (ImGui::Button("Stop"))
						StopJob(entry->id);
					TextDisabledWrapped("Continue tries the step once more. Nothing goes on by itself.");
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
				// ---- a Review job's findings (step 0) ----
				ImGui::Spacing();
				SectionLabel(theme, "Findings");
				if (view.findings.empty())
					TextDisabledWrapped("No findings%s.", meta.Active() ? " yet" : "");
				for (const AgentJobFinding& finding : view.findings)
					ImGui::BulletText("%s:%d  %s  %s", finding.path.c_str(), finding.line, finding.severity.c_str(), finding.text.c_str());
			}

			// ---- replay and the journal ----
			ImGui::Spacing();
			DrawReplay(view, replay, commits);
			ImGui::Spacing();
			DrawJournal(theme, view, replay);
		}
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
		const AgentBranchTask made = AgentBranchCreateTask(repositoryName, branch, title, options.commits);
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

		AgentJobRunSetup setup;
		setup.meta.id = made.name;
		setup.meta.title = title;
		setup.meta.kind = "task";
		setup.meta.preset = "agent-task-step";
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
		setup.script = AgentJobStubTask(options.commits, options.failStep, options.failTimes, stepMillis.load(), !options.name.empty());
		setup.maxRetries = (std::max)(options.maxRetries, 0);
		setup.stepMillisNow = [] { return stepMillis.load(); };   // do "agent.stub_speed" also reaches a job that already runs
		const std::string name = made.name;
		setup.doStep = [name](int, std::string& summary) { return AgentBranchCommitStep(name, false, summary); };
		setup.onEnd = [name](const AgentJobMeta& meta) { AgentBranchEndJob(name, meta.status, meta.status == "Failed" ? meta.endReason : std::string()); };
		auto entry = std::make_shared<Entry>();
		entry->id = made.name;
		entry->run = std::make_shared<AgentJobRun>(std::move(setup));
		AgentBranchDriver driver;
		driver.proceed = [name] { ContinueJob(name); };
		driver.stop = [name] { StopJob(name); };
		driver.hold = [name]
		{
			const std::shared_ptr<Entry> held = Find(name);
			return (held && held->run && held->run->Asking().active);
		};
		driver.working = [name]
		{
			const std::shared_ptr<Entry> held = Find(name);
			return (held && held->run && held->run->Meta().status == "Running");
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
		{
			std::lock_guard<std::mutex> guard(store.lock);
			entries = store.entries;
			openId = store.openId;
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
		Json json = { { "jobs_running", running }, { "jobs_past", past }, { "jobs_total", static_cast<int>(entries.size()) }, { "jobs_filter", filter },
			{ "jobs_visible", visible }, { "jobs_loaded", loaded ? "yes" : "no" }, { "job_lane", "Background" }, { "job_refused_reason", refused },
			{ "jobs_network", "no" }, { "jobs_pushed", "no" }, { "jobs_ado", "no" } };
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
		json["job_status"] = meta.status;
		json["job_end_reason"] = meta.endReason;
		json["job_stop_reason"] = meta.StopReason();
		json["job_journal_steps"] = view.journal.size();
		json["job_journal_saved"] = (view.journalFile && static_cast<std::size_t>(view.saved) == view.journal.size()) ? "yes" : "no";
		json["job_under_appdata"] = AgentIsInside(DataFolder(), AgentJobFolder(DataFolder(), meta.id)) ? "yes" : "no";
		json["job_budget_steps_used"] = meta.budget.stepsUsed;
		json["job_budget_steps_limit"] = meta.budget.stepsLimit;
		json["job_budget_tokens_used"] = meta.budget.tokensUsed;
		json["job_budget_tokens_limit"] = meta.budget.tokensLimit;
		json["job_budget_minutes_limit"] = meta.budget.minutesLimit;
		json["job_replay_step"] = replay.on ? replay.step : 0;
		const bool reran = (replay.on && meta.Over() && (view.journal.size() != replay.journalAtStart || (meta.IsTask() && commits != replay.commitsAtStart)));
		json["job_replay_reran"] = reran ? "yes" : "no";
		json["job_commits"] = commits;
		json["job_findings"] = view.findings.size();
		json["job_escalated"] = view.asking.active ? "yes" : "no";
		json["job_retries"] = view.retries;
		return json;
	}
}

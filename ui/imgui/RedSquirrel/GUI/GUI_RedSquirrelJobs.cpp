#include "GUI_RedSquirrelJobs.h"

#include <algorithm>
#include <atomic>
#include <cstdio>
#include <filesystem>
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
#include "RedSquirrelAgentTools.h"
#include "RedSquirrelIds.h"
#include "RedSquirrelPaths.h"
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
		void DrawRow(const RedSquirrelTheme& theme, const Entry& entry, const AgentJobMeta& meta)
		{
			ImGui::PushID(entry.id.c_str());
			ImGui::AlignTextToFramePadding();
			StateChip(theme, meta.KindLabel().c_str(), meta.IsTask() ? ChipState::Info : ChipState::Neutral);
			ImGui::SameLine();
			ImGui::TextUnformatted(meta.title.c_str());
			ImGui::SameLine();
			const std::string status = meta.endReason.empty() ? meta.status : meta.status + ": " + meta.endReason;
			StateChip(theme, status.c_str(), StatusTone(meta));
			ImGui::SameLine();
			ImGui::TextDisabled("%s  Started %s", meta.budget.Summary().c_str(), ShortTime(meta.started).c_str());
			ImGui::SameLine();
			if (ImGui::Button(("Open job " + meta.title + "##open").c_str()))
			{
				Store& store = Shared();
				std::lock_guard<std::mutex> guard(store.lock);
				store.openId = entry.id;
				store.replay = Replay();
			}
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
			DrawTools(theme, true);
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
			TextDisabledWrapped("One row per try and one per tool call, saved as they happen. A tool call shows its Class, Outcome (allowed, refused, declined) and Reason.");
			if (view.journal.empty())
			{
				TextDisabledWrapped("No step has run yet.");
				return;
			}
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
				ImGui::TextUnformatted(row.step.c_str());
				ImGui::TableNextColumn();
				ImGui::TextUnformatted(row.tool.c_str());
				ImGui::TableNextColumn();
				ImGui::TextUnformatted(row.cls.c_str());
				ImGui::TableNextColumn();
				ImGui::TextUnformatted(row.outcome.c_str());
				ImGui::TableNextColumn();
				ImGui::TextUnformatted(row.reason.c_str());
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
			TextDisabledWrapped("%s with %s%s (%s, %d tokens, %s). In: %s. Out: %s", row.step.c_str(), row.tool.c_str(),
				row.IsToolCall() ? (" [" + row.cls + ", " + row.outcome + (row.reason.empty() ? std::string() : ": " + row.reason) + "]").c_str() : "", row.model.c_str(), row.tokens,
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

			// ---- the Confirm card of an approve tool: nothing is sent before you decide ----
			if (view.approval.active)
			{
				ImGui::Spacing();
				if (ImGui::BeginChild("##jobApproval", ImVec2(0.0f, 0.0f), ImGuiChildFlags_Borders | ImGuiChildFlags_AutoResizeY))
				{
					ImGui::Text("Needs your OK");
					ImGui::TextUnformatted(view.approval.question.c_str());
					TextDisabledWrapped("The job called %s. Nothing is sent until you agree; Decline sends nothing and the job goes on.", view.approval.tool.c_str());
					if (ImGui::Button(view.approval.accept.c_str()))
						entry->run->AnswerApproval(true);
					ImGui::SameLine();
					if (ImGui::Button("Decline"))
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
				// ---- a Review job's findings (step 0) ----
				ImGui::Spacing();
				SectionLabel(theme, "Findings");
				if (view.findings.empty())
					TextDisabledWrapped("No findings%s.", meta.Active() ? " yet" : "");
				for (const AgentJobFinding& finding : view.findings)
					ImGui::BulletText("%s:%d  %s  %s", finding.path.c_str(), finding.line, finding.severity.c_str(), finding.text.c_str());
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

	JobsStartResult JobsStartStubTools(const std::string& repositoryName, const std::string& branch, const std::string& name, bool review)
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
		const std::string title = name.empty() ? std::string(review ? "Stub tools review " : "Stub tools ") + (branch.empty() ? std::string("work") : branch) : name;
		AgentJobRunSetup setup;
		setup.meta.title = title;
		setup.meta.kind = (review ? "review" : "task");
		setup.meta.preset = (review ? "agent-review-pr" : "agent-task-step");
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
			const std::vector<AgentPlannedStep> planned = AgentStubToolSteps(true, repoRoot);
			const AgentBranchTask made = AgentBranchCreateTask(repositoryName, branch, title, static_cast<int>(planned.size()));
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
		const auto plan = std::make_shared<std::vector<AgentPlannedStep>>(AgentStubToolSteps(task, repoRoot));
		setup.script.kind = (review ? "review" : "task");
		setup.script.toolsJob = true;
		setup.script.stepMillis = stepMillis.load();
		setup.script.packetNode = task;
		for (const AgentPlannedStep& step : *plan)
			setup.script.steps.push_back({ step.title, "", "" });
		setup.stepMillisNow = [] { return stepMillis.load(); };

		const auto live = std::make_shared<ToolsLive>();
		live->repo = repoRoot;
		const auto holder = std::make_shared<std::weak_ptr<AgentJobRun>>();
		setup.doStep = [live, holder, plan, jobName, task, repoRoot](int index, std::string& summary) -> std::string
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
				backend.bodies["git.commit"] = [live, jobName](const AgentToolCall& call) -> ToolResult
				{
					std::string subject = "feat(stub): tools job";
					if (call.arguments.is_object() && call.arguments.contains("message") && call.arguments["message"].is_string())
						subject = call.arguments["message"].get<std::string>();
					std::string id;
					const std::string problem = AgentBranchToolsCommit(jobName, subject, "Written by the scripted tools job.", live->session->ChangedPaths(), id);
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
		entry->run = std::make_shared<AgentJobRun>(std::move(setup));
		*holder = entry->run;
		if (task)
		{
			AgentBranchDriver driver;
			driver.proceed = [jobName] { ContinueJob(jobName); };
			driver.stop = [jobName] { StopJob(jobName); };
			driver.hold = [jobName]
			{
				const std::shared_ptr<Entry> held = Find(jobName);
				return (held && held->run && (held->run->Asking().active || held->run->Approving().active));
			};
			driver.working = [jobName]
			{
				const std::shared_ptr<Entry> held = Find(jobName);
				return (held && held->run && held->run->Meta().status == "Running");
			};
			AgentBranchSetDriver(jobName, driver);
		}
		Register(entry);
		Advance(entry->run, title);
		result.started = true;
		result.id = jobName;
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
		json["tools_has_push"] = hasPush ? "yes" : "no";
		json["tools_network"] = "no";   // no tool of the registry reaches a network
		json["tools_pushed"] = "no";    // push is refused before any tool body runs
		json["tools_ado_sent"] = adoSent > 0 ? "yes" : "no";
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

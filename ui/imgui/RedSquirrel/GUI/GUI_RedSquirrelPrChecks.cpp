#include "GUI_RedSquirrelPrChecks.h"
#include "RedSquirrelUiBackground.h"
#include "RedSquirrelLog.h"

#include <algorithm>
#include <chrono>
#include <map>
#include <set>
#include <thread>
#include <cmath>
#include <ctime>
#include <fstream>
#include <sstream>
#include <utility>

#include "GUI_RedSquirrelCitation.h"
#include "GUI_RedSquirrelThemeRuntime.h"
#include "GUI_RedSquirrelBlocks.h"
#include "GUI_RedSquirrelWidgets.h"
#include "GUI_RedSquirrelIcons.h"
#include "IconsFontAwesome7.h"
#include "RedSquirrelGuideMe.h"
#include "RedSquirrelPaths.h"
#include "RedSquirrelBaseline.h"
#include "RedSquirrelPrContext.h"
#include "RedSquirrelReportFiles.h"
#include "RedSquirrelReview.h"
#include "RedSquirrelRules.h"
#include "RedSquirrelSlowScope.h"
#include "RedSquirrelTaskHub.h"
#include "RedSquirrelUserData.h"
#include "RedSquirrelWorkState.h"
#include "imgui.h"
#include "imgui_internal.h"   // IM_PI for the ring

namespace redsquirrel
{
	// The array under a key, by reference: value("x", Json::array()) deep-copies the whole array every call, per frame.
	static const Json& ArrayOf(const Json& object, const char* key)
	{
		static const Json none = Json::array();
		return (object.contains(key) && object.at(key).is_array() ? object.at(key) : none);
	}

	// A small icon in a tone drawn as its own text; the paragraph that follows stays on its line.
	static void LeadIcon(const RedSquirrelTheme& theme, const char* icon, Token tone)
	{
		ImGui::PushStyleColor(ImGuiCol_Text, ToVec4(theme.Get(tone)));
		ImGui::TextUnformatted(icon);
		ImGui::PopStyleColor();
		ImGui::SameLine(0.0f, theme.metrics.Space(2));
	}

	namespace
	{
		using Json = nlohmann::json;

		Token Tone(const std::string& severity)
		{
			return severity == "error" ? Token::Error : severity == "warning" ? Token::Warning : Token::Info;
		}

		int SeverityRank(const std::string& severity)
		{
			return severity == "error" ? 0 : severity == "warning" ? 1 : 2;
		}

		// The new-side line numbers a unified diff adds or changes ("+" rows), from its hunk headers.
		std::set<int> AddedLines(const std::string& patch)
		{
			std::set<int> lines;
			std::istringstream stream(patch);
			std::string row;
			int next = 0;
			bool inHunk = false;
			while (std::getline(stream, row))
			{
				if (!row.empty() && row.back() == '\r')
					row.pop_back();
				if (row.rfind("diff --git", 0) == 0)
				{
					inHunk = false;
					continue;
				}
				if (row.rfind("@@", 0) == 0)
				{
					const std::size_t plus = row.find('+');
					next = plus == std::string::npos ? 0 : std::atoi(row.c_str() + plus + 1);
					inHunk = next > 0;
					continue;
				}
				if (!inHunk)
					continue;
				const char kind = row.empty() ? ' ' : row[0];
				if (kind == '+')
					lines.insert(next++);
				else if (kind != '-' && kind != '\\')
					++next;
			}
			return lines;
		}

		std::string ClockNow()
		{
			const std::time_t now = std::time(nullptr);
			std::tm local{};
#ifdef _WIN32
			localtime_s(&local, &now);
#else
			localtime_r(&now, &local);
#endif
			char text[16];
			std::strftime(text, sizeof(text), "%H:%M", &local);
			return text;
		}

		// A path cut at its start to fit `width` ("...src/motion/AxisController.cpp"): the file name is the part that matters.
		std::string FitPathTail(const std::string& path, float width)
		{
			if (ImGui::CalcTextSize(path.c_str()).x <= width)
				return path;
			std::size_t cut = 0;
			while (cut + 1 < path.size() && ImGui::CalcTextSize(("\xE2\x80\xA6" + path.substr(cut)).c_str()).x > width)
				++cut;
			return "\xE2\x80\xA6" + path.substr(cut);
		}

		// A small ring: the share of the stack in all findings shown, in the rule's tone.
		void Donut(const RedSquirrelTheme& theme, float share, Token tone)
		{
			const float size = theme.metrics.Scaled(30.0f);
			const ImVec2 at = ImGui::GetCursorScreenPos();
			ImGui::Dummy(ImVec2(size, size));
			ImDrawList* list = ImGui::GetWindowDrawList();
			const ImVec2 centre(at.x + size * 0.5f, at.y + size * 0.5f);
			const float radius = size * 0.38f;
			const float thickness = theme.metrics.Scaled(5.0f);
			list->AddCircle(centre, radius, ToU32(theme.Get(Token::Surface2)), 32, thickness);
			const float start = -IM_PI * 0.5f;
			list->PathArcTo(centre, radius, start, start + IM_PI * 2.0f * (std::clamp)(share, 0.02f, 1.0f), 32);
			list->PathStroke(ToU32(theme.Get(tone)), ImDrawFlags_None, thickness);
		}
	}

	namespace
	{
		// Whether a hub task is still queued or running; one cancelled while queued never runs its job.
		bool TaskActive(TaskId id)
		{
			TaskInfo info;
			return (id != 0 && TaskHub::Instance().Find(id, info) && !IsFinished(info.state));
		}
	}

	GUI_RedSquirrelPrChecks::~GUI_RedSquirrelPrChecks()
	{
		FlushNotes();   // a note typed and not yet saved is kept
		// Every run started here is a hub task that may still touch this object: stop them and wait (briefly) until the
		// hub says each is over, queued ones included.
		DropRun();
		for (int waited = 0; waited < 1000 && std::any_of(launched.begin(), launched.end(), [](TaskId id) { return TaskActive(id); }); ++waited)
			std::this_thread::sleep_for(std::chrono::milliseconds(10));
	}

	bool GUI_RedSquirrelPrChecks::Running() const
	{
		return (starting || (running.load() && TaskActive(task)));
	}

	// The run in progress stops counting (another repository, the panel going away): its callback sees the generation moved on.
	void GUI_RedSquirrelPrChecks::DropRun()
	{
		generation->fetch_add(1);
		cancel = true;
		if (task != 0)
			TaskHub::Instance().Cancel(task);
		if (hygieneTask != 0)
			TaskHub::Instance().Cancel(hygieneTask);
		running = false;
		starting = false;
		hygieneRunning = false;
		std::lock_guard<std::mutex> lock(mutex);
		result.reset();
		hygieneResults.clear();
	}

	void GUI_RedSquirrelPrChecks::SetRoot(const std::filesystem::path& folder)
	{
		if (folder == root)
			return;
		FlushNotes();   // into the old repository's checklist
		if (running.load() || hygieneRunning.load() || starting)
			DropRun();   // the old repository's run is not shown here
		root = folder;
		branches.clear();
		guideRules = DefaultRules();
		guideReady = false;
		guideWatch.Reset();
		noteDrafts.clear();
		dirtyNotes.clear();
		checklist = ChecklistCache{};
	}

	void GUI_RedSquirrelPrChecks::Start(const std::string& branch, const Json& report)
	{
		const SlowScope slow("pr checks start");
		if (Running() || root.empty())
			return;
		launched.erase(std::remove_if(launched.begin(), launched.end(), [](TaskId id) { return !TaskActive(id); }), launched.end());
		// What to check: each changed file with the lines the branch added or changed; without a patch (cut or binary),
		// the changed functions from start to end.
		std::vector<std::pair<std::string, std::set<int>>> files;
		for (const Json& file : ArrayOf(report, "files"))
		{
			if (file.value("status", std::string()) == "deleted")
				continue;
			std::set<int> lines = AddedLines(file.value("patch", std::string()));
			if (lines.empty())
				for (const Json& function : ArrayOf(file, "functions"))
					for (int line = function.value("start", 0); line > 0 && line <= function.value("end", 0); ++line)
						lines.insert(line);
			files.push_back({ file.value("path", std::string()), std::move(lines) });
		}
		// The files are looked at and the merged rules (built-in, team, personal) are read on the background queue, not in the
		// frame; the run starts when they are there. Meanwhile the page says the checks are running.
		starting = true;
		runningFor = branch;
		const std::uint64_t seen = generation->load();
		const std::shared_ptr<std::atomic<std::uint64_t>> asked = generation;
		UiBackground::Instance().Post([this, files = std::move(files), folder = root, userData = UserDataFolder(), branch, baseName = report.value("base", std::string()), seen, asked]() mutable
		{
			std::vector<std::string> paths;
			auto changed = std::make_shared<std::map<std::string, std::set<int>>>();
			std::error_code error;
			for (const auto& [path, lines] : files)
				if (std::filesystem::is_regular_file(folder / FromUtf8(path), error))
				{
					paths.push_back(path);
					(*changed)[path] = lines;
				}
			auto rules = std::make_shared<const RuleSet>(LoadRules(folder, userData));
			UiBackground::Instance().ToUi([this, branch, baseName, seen, asked, paths = std::move(paths), changed, rules]() mutable
			{
				if (asked->load() != seen)
					return;   // dropped meanwhile (another repository, the panel going away): this object may be gone
				starting = false;
				FinishStart(branch, baseName, std::move(paths), changed, rules);
			});
		});
	}

	void GUI_RedSquirrelPrChecks::FinishStart(const std::string& branch, const std::string& baseName, std::vector<std::string> paths,
		std::shared_ptr<std::map<std::string, std::set<int>>> changed, std::shared_ptr<const RuleSet> rulesRead)
	{
		const SlowScope slow("pr checks finish start");
		cancel = false;
		running = true;
		startedRules = rulesRead;
		const RuleSet& rules = *rulesRead;
		StaticOptions options;
		options.checks = rules.ChecksUpTo(3);
		options.rules = &rules;   // copied into the task
		options.cancelled = [this] { return cancel.load(); };
		// The baseline to say what is new: the base branch's (what the team kept for it), else this branch's own; read in the task.
		const std::filesystem::path baselines = reportsFolder ? reportsFolder() : std::filesystem::path();
		const std::vector<std::string> baselineNames = { baseName, branch };
		const std::uint64_t mine = generation->fetch_add(1) + 1;
		std::shared_ptr<std::atomic<std::uint64_t>> current = generation;
		task = StartStaticChecksTask(TaskHub::Instance(), "PR checks · " + branch, ToUtf8(root), paths, std::move(options),
			[this, changed, branch, baselines, baselineNames, paths, mine, current, rules, baseName, checkIds = options.checks](StaticRun run)
			{
				if (current->load() != mine)
					return;   // dropped: another repository, or the panel going away
				if (run.cancelled)
				{
					running = false;   // stopped part way: not a result to show as the branch's checks
					return;
				}
				std::shared_ptr<const Baseline> baseline;
				for (const std::string& name : baselineNames)
					if (!name.empty() && !baselines.empty() && baseline == nullptr)
						if (std::optional<Baseline> loaded = LoadBaseline(BaselineFile(baselines, name)))
							baseline = std::make_shared<const Baseline>(std::move(*loaded));
				// New vs the baseline, by the keys taken when the run read the files; only the files it read are compared.
				std::set<std::string> added;
				std::string summary;
				if (baseline != nullptr)
				{
					const BaselineComparison comparison = CompareToBaseline(*baseline, run, &paths);
					for (const KeyedFinding& keyed : comparison.added)
						added.insert(keyed.finding.check + "|" + keyed.finding.path + "|" + std::to_string(keyed.finding.line) + "|" + keyed.finding.message);
					summary = comparison.Summary() + " (" + baseline->branch + ")";
				}
				auto checks = std::make_unique<BranchChecks>();
				checks->ran = true;
				checks->when = ClockNow();
				checks->files = run.files;
				checks->checkInfo = run.checkInfo;
				checks->baselineKnown = baseline != nullptr;
				checks->baselineSummary = summary;
				for (const auto& [path, lines] : *changed)
					checks->changedLines += static_cast<int>(lines.size());
				std::map<std::string, std::set<std::string>> atBase;   // path -> the function findings its base version had
				for (StaticFinding& finding : run.findings)
				{
					Found found;
					const std::set<int>& lines = (*changed)[finding.path];
					const int last = (std::max)(finding.line, finding.endLine);
					const auto inside = lines.lower_bound(finding.line);
					found.onChangedLine = inside != lines.end() && *inside <= last;
					if (found.onChangedLine && IsFunctionFinding(finding.check))
					{
						// A function-level finding is the branch's only when the function is new or the change took it over the limit.
						auto before = atBase.find(finding.path);
						if (before == atBase.end())
							before = atBase.emplace(finding.path, FunctionFindingsAtBase(root, baseName, finding.path, checkIds, &rules)).first;
						found.onChangedLine = before->second.count(FunctionFindingKey(finding)) == 0;
					}
					found.key = finding.check + "|" + finding.path + "|" + std::to_string(finding.line) + "|" + finding.message;
					found.isNew = baseline == nullptr || added.count(found.key) != 0;
					found.finding = std::move(finding);
					checks->found.push_back(std::move(found));
				}
				std::lock_guard<std::mutex> lock(mutex);
				if (current->load() != mine)
					return;   // dropped while the run was being put together: DropRun has already cleared what was there
				result = std::move(checks);
				resultFor = branch;
				running = false;
			});
		launched.push_back(task);
		StartHygiene(branch, baseName, rules);
	}

	void GUI_RedSquirrelPrChecks::StartHygiene(const std::string& branch, const std::string& base, const RuleSet& rules)
	{
		const SlowScope slow("pr hygiene start");
		if (PrChecksUpTo(rules).empty() || root.empty())
			return;   // the team has no pull request rules: no stack
		// The pull request (its description, its work items) from the Azure DevOps copy, asked here on the UI thread.
		const PrData prData = pullRequestData ? pullRequestData(branch) : PrData{};
		const std::uint64_t mine = generation->load();
		std::shared_ptr<std::atomic<std::uint64_t>> current = generation;
		hygieneRunning = true;
		hygieneTask = TaskHub::Instance().Submit("PR hygiene · " + branch, TaskKind::Git,
			[this, rules, prData, branch, base, folder = root, mine, current](TaskContext& task)
			{
				auto outcome = std::make_unique<Hygiene>();
				outcome->ran = true;
				outcome->prKnown = prData.known;
				outcome->base = base;
				if (!task.Cancelled() && current->load() == mine)
				{
					const PrGitRange range = ReadGitRange(folder, base.empty() ? std::string() : base + ".." + branch);
					if (!range.error.empty())
						outcome->notes.push_back(range.error);
					else
					{
						outcome->notes = range.notes;
						outcome->findings = CheckPullRequest(prData, range.commits, range.diff, rules, range.branch, 3, &outcome->notes, &range.paths);
					}
				}
				std::lock_guard<std::mutex> lock(mutex);
				if (current->load() != mine || task.Cancelled())
					return;   // dropped: another repository, a new run, or the panel going away
				hygieneResults[branch] = std::move(outcome);
				hygieneRunning = false;
			},
			SubmitOptions{ TaskLane::Interactive, "pr.page:" + branch, 60.0 });
		launched.push_back(hygieneTask);
	}

	void GUI_RedSquirrelPrChecks::LoadMarks(BranchChecks& state, const std::string& branch)
	{
		state.marksLoaded = true;
		// UserData/pr-checks.json; marks the autosave held before it are read from there once.
		Json saved = UserDataStore::Instance().At("pr-checks", { "branches", branch });
		if (!saved.is_object())
			saved = WorkState::Instance().Get("prchecks:" + branch);
		if (!saved.is_object())
			return;
		for (const Json& key : ArrayOf(saved, "hidden"))
			if (key.is_string())
				state.marks.hidden.insert(key.get<std::string>());
		for (const Json& key : ArrayOf(saved, "accepted"))
			if (key.is_string())
				state.marks.accepted.insert(key.get<std::string>());
	}

	void GUI_RedSquirrelPrChecks::SaveMarks(const BranchChecks& state, const std::string& branch)
	{
		UserDataStore::Instance().SetAt("pr-checks", { "branches", branch }, Json{ { "hidden", state.marks.hidden }, { "accepted", state.marks.accepted } });
	}

	void GUI_RedSquirrelPrChecks::Change(BranchChecks& state, const std::string& branch, const Marks& next)
	{
		state.undo.push_back(state.marks);
		state.redo.clear();
		state.marks = next;
		SaveMarks(state, branch);
	}

	std::string GUI_RedSquirrelPrChecks::Markdown(const BranchChecks& state, const std::string& branch, const std::vector<const Found*>& rows) const
	{
		std::string text = "## Static checks on `" + branch + "`\n\n";
		text += std::string(onlyChanged ? "Findings on the lines this branch changed" : "Findings in the files this branch changed") + ", level L" +
			std::to_string(level) + ", " + std::to_string(rows.size()) + " to fix:\n\n";
		int number = 0;
		for (const Found* found : rows)
		{
			const StaticCheck* check = state.Info(found->finding.check);
			text += std::to_string(++number) + ". `" + found->finding.path + ":" + std::to_string(found->finding.line) + "` **" +
				(check ? check->name : found->finding.check) + "** (" + FindingSeverity(found->finding) + "): " + found->finding.message;
			if (!found->finding.symbol.empty())
				text += " In `" + found->finding.symbol + "`.";
			text += "\n";
		}
		(void)state;
		return text;
	}

	GUI_RedSquirrelPrChecks::Summary GUI_RedSquirrelPrChecks::SummaryFor(const std::string& branch) const
	{
		Summary summary;
		if (const auto found = branches.find(branch); found != branches.end())
		{
			const BranchChecks& state = found->second;
			summary = { state.ran, state.found.size(), state.marks.hidden.size(), state.marks.accepted.size(), !state.undo.empty(), !state.redo.empty() };
		}
		return summary;
	}

	// The one place a check button or a ui action does its work; the text says why nothing happened, else it is empty.
	std::string GUI_RedSquirrelPrChecks::Perform(const std::string& operation, const std::string& argument, const std::string& branch, const Json& report)
	{
		BranchChecks& state = branches[branch];
		if (!state.marksLoaded)
			LoadMarks(state, branch);
		if (operation == "run")
		{
			if (Running() || root.empty())
				return "The checks cannot start now";
			Start(branch, report);
			return {};
		}
		if (operation == "undo" || operation == "redo")
		{
			std::vector<Marks>& from = operation == "undo" ? state.undo : state.redo;
			std::vector<Marks>& to = operation == "undo" ? state.redo : state.undo;
			if (from.empty())
				return "Nothing to " + operation;
			to.push_back(state.marks);
			state.marks = from.back();
			from.pop_back();
			SaveMarks(state, branch);
			return {};
		}
		if (operation == "reset_marks")
		{
			// A clean slate for this branch (a script's start): the marks live in the person's UserData, so an earlier run or earlier work shows here.
			state.marks = Marks();
			state.undo.clear();
			state.redo.clear();
			SaveMarks(state, branch);
			return {};
		}
		// accept and hide name a finding by its key or by its number (#3) in the order of the run
		std::string key = argument;
		if (!argument.empty() && argument.front() == '#')
		{
			const std::size_t number = static_cast<std::size_t>((std::max)(0, std::atoi(argument.c_str() + 1)));
			if (number == 0 || number > state.found.size())
				return "No finding " + argument;
			key = state.found[number - 1].key;
		}
		else if (std::none_of(state.found.begin(), state.found.end(), [&key](const Found& found) { return (found.key == key); }))
			return "No finding " + argument;
		Marks next = state.marks;
		if (operation == "accept")
		{
			if (!next.accepted.erase(key))
				next.accepted.insert(key);
		}
		else
		{
			next.hidden.insert(key);
			next.accepted.erase(key);
		}
		notice.clear();
		Change(state, branch, next);
		return {};
	}

	void GUI_RedSquirrelPrChecks::Draw(const RedSquirrelTheme& theme, const std::string& branch, const Json& report, const std::string* header,
		const std::string* footer)
	{
		drawnBranch = branch;
		// The checks, and the guideline checklist beside them; below them when the room is narrow.
		// Both columns size to their content so the page around them scrolls to the end with one wheel.
		const float side = theme.metrics.Scaled(340.0f);
		const float gap = theme.metrics.Scaled(14.0f);
		const float room = ImGui::GetContentRegionAvail().x;
		if (room < theme.metrics.Scaled(900.0f))
		{
			DrawChecks(theme, branch, report, header, footer);
			DrawAnalysers(theme, branch, report);
			ImGui::Spacing();
			DrawGuidelines(theme, branch);
			return;
		}
		if (ImGui::BeginChild("##prChecksMain", ImVec2(room - side - gap, 0.0f), ImGuiChildFlags_AutoResizeY))
		{
			DrawChecks(theme, branch, report, header, footer);
			DrawAnalysers(theme, branch, report);
		}
		ImGui::EndChild();
		ImGui::SameLine(0.0f, gap);
		if (ImGui::BeginChild("##prGuidelines", ImVec2(0.0f, 0.0f), ImGuiChildFlags_AutoResizeY))
			DrawGuidelines(theme, branch);
		ImGui::EndChild();
	}

	void GUI_RedSquirrelPrChecks::DrawChecks(const RedSquirrelTheme& theme, const std::string& branch, const Json& report, const std::string* header,
		const std::string* footer)
	{
		const SlowScope slow("pr checks rows");
		std::vector<std::pair<std::string, std::string>> ranEvents;   // emitted after the lock is released
		{
			std::lock_guard<std::mutex> lock(mutex);
			if (result)
			{
				BranchChecks& state = branches[resultFor];
				state.ran = true;
				state.when = result->when;
				state.files = result->files;
				state.changedLines = result->changedLines;
				state.found = std::move(result->found);
				state.checkInfo = std::move(result->checkInfo);
				state.baselineKnown = result->baselineKnown;
				state.baselineSummary = std::move(result->baselineSummary);
				ranEvents.emplace_back(resultFor, std::to_string(state.found.size()));
				result.reset();
			}
			for (auto& [name, outcome] : hygieneResults)
			{
				BranchChecks& target = branches[name];
				target.hygieneRan = outcome->ran;
				target.hygienePrKnown = outcome->prKnown;
				target.hygieneBase = outcome->base;
				target.hygiene = std::move(outcome->findings);
				target.hygieneNotes = std::move(outcome->notes);
			}
			hygieneResults.clear();
		}
		for (const auto& [eventBranch, eventFindings] : ranEvents)
			GuideEventBus::Instance().Emit("pr.checks.ran", { { "branch", eventBranch }, { "findings", eventFindings } });   // Guide me ticks its step
		BranchChecks& state = branches[branch];
		if (!state.marksLoaded)
			LoadMarks(state, branch);
		for (const auto& [operation, argument] : std::exchange(pending, {}))   // asked by an action (ui_do) between frames
			lastOutcome = Perform(operation, argument, branch, report);
		if (running.load() && !TaskActive(task))
			running = false;   // stopped while queued: the job never ran, so nothing else would say so
		if (hygieneRunning.load() && !TaskActive(hygieneTask))
			hygieneRunning = false;
		// PR hygiene ran before the Azure DevOps copy knew the pull request: once it does, its description and work items count.
		if (state.hygieneRan && !state.hygienePrKnown && !hygieneRunning.load() && !Running() && pullRequestData &&
			ImGui::GetTime() - pullRequestPolledAt > 2.0)
		{
			pullRequestPolledAt = ImGui::GetTime();
			if (pullRequestData(branch).known && startedRules != nullptr)
				StartHygiene(branch, state.hygieneBase, *startedRules);
		}
		const bool busy = Running();

		// The bar: run, the level, the scope, then what the person did (undo, redo, reset hidden) and the copy.
		BeginSectionCard(theme, "##prChecksBar", "Static checks",
			{ state.ran ? HeaderChip{ "Ran " + state.when, ChipState::Ok, icons::Ok } : HeaderChip{ "Not run yet", ChipState::Neutral } }, icons::Checks);
		if (busy && runningFor == branch)
			TextDisabledWrapped(ICON_FA_SPINNER "  Running the checks on the changed files...");
		else
		{
			ImGui::BeginDisabled(busy || root.empty());
			if (PrimaryButton(theme, state.ran ? ICON_FA_ROTATE_RIGHT "  Re-run checks" : ICON_FA_PLAY "  Run checks"))
				Perform("run", {}, branch, report);
			ImGui::EndDisabled();
			if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
				ImGui::SetTooltip("The static checks on this branch's changed files, from the syntax tree: no build, nothing leaves this PC.");
		}
		ImGui::SameLine();
		static const char* const levels[] = { "L0 Essentials", "L1 Team", "L2 Style", "L3 All" };
		SegmentedControl(theme, "##prChecksLevel", levels, 4, &level, theme.metrics.Scaled(400.0f));
		ImGui::SameLine();
		ImGui::Checkbox("Only changed lines", &onlyChanged);
		if (ImGui::IsItemHovered())
			ImGui::SetTooltip("Only findings on lines this branch added or changed: what the change brings, not what was there before.");
		if (state.baselineKnown)
		{
			// Besides the changed lines: only what the baseline did not have (a moved or re-indented line keeps its key).
			ImGui::SameLine();
			ImGui::Checkbox("New vs baseline", &onlyNew);
			if (ImGui::IsItemHovered())
				ImGui::SetTooltip("Only findings the saved baseline does not have: %s", state.baselineSummary.c_str());
		}

		EndSectionCard();
		ImGui::Dummy(ImVec2(0.0f, theme.metrics.Space(2)));
		if (!state.ran)
		{
			EmptyState(theme, icons::Checks, "Run checks reads the changed files of this branch from the working copy and keeps the findings on the lines the branch "
				"changed. Hide what you do not want to see, Accept what you will fix; the copy for Copilot or Claude takes what is left.");
			return;
		}

		// The rows on show: at or below the level, in scope, not hidden.
		std::vector<const Found*> rows;
		int older = 0;
		int hiddenHere = 0;
		for (const Found& found : state.found)
		{
			const StaticCheck* check = state.Info(found.finding.check);
			if (check == nullptr || check->level > level)
				continue;
			if (onlyChanged && !found.onChangedLine)
			{
				++older;
				continue;
			}
			if (onlyNew && state.baselineKnown && !found.isNew)
				continue;
			if (state.marks.hidden.count(found.key) != 0)
			{
				++hiddenHere;
				continue;
			}
			rows.push_back(&found);
		}
		int errors = 0;
		int warnings = 0;
		int notes = 0;
		int accepted = 0;
		for (const Found* found : rows)
		{
			const std::string severity = FindingSeverity(found->finding);
			errors += severity == "error";
			warnings += severity == "warning";
			notes += severity == "note";
			accepted += state.marks.accepted.count(found->key) != 0;
		}

		BeginSectionCard(theme, "##prChecksFindings", onlyChanged ? ("Findings on the lines " + branch + " changed").c_str() : ("Findings in the files " + branch + " changed").c_str(),
			{ HeaderChip{ std::to_string(rows.size()) + " to look at", rows.empty() ? ChipState::Ok : ChipState::Warn, rows.empty() ? icons::Ok : icons::Warning },
			  HeaderChip{ std::to_string(errors) + (errors == 1 ? " error" : " errors"), errors > 0 ? ChipState::Bad : ChipState::Neutral, icons::Bug },
			  HeaderChip{ std::to_string(warnings) + (warnings == 1 ? " warning" : " warnings"), warnings > 0 ? ChipState::Warn : ChipState::Neutral },
			  HeaderChip{ std::to_string(notes) + (notes == 1 ? " note" : " notes"), ChipState::Neutral } }, icons::Bug);   // worst first: the stacks below follow the same order
		ImGui::BeginDisabled(state.undo.empty());
		if (SecondaryButton(theme, ICON_FA_ROTATE_LEFT "  Undo"))
			Perform("undo", {}, branch, report);
		ImGui::EndDisabled();
		ImGui::SameLine();
		ImGui::BeginDisabled(state.redo.empty());
		if (SecondaryButton(theme, ICON_FA_ROTATE_RIGHT "  Redo"))
			Perform("redo", {}, branch, report);
		ImGui::EndDisabled();
		ImGui::SameLine();
		ImGui::BeginDisabled(state.marks.hidden.empty());
		if (SecondaryButton(theme, (ICON_FA_EYE "  Reset hidden (" + std::to_string(state.marks.hidden.size()) + ")##resetHidden").c_str()))
		{
			Marks next = state.marks;
			next.hidden.clear();
			Change(state, branch, next);
		}
		ImGui::EndDisabled();
		if (header != nullptr && footer != nullptr)
		{
			ImGui::SameLine();
			ImGui::BeginDisabled(rows.empty());
			if (SecondaryButton(theme, ICON_FA_COPY "  Copy to Copilot / Claude##prChecksCopy"))
			{
				// The accepted findings when some are, else all that are left; between the packet's prompts.
				std::vector<const Found*> picked;
				for (const Found* found : rows)
					if (accepted == 0 || state.marks.accepted.count(found->key) != 0)
						picked.push_back(found);
				const std::string text = *header + "\n\n" + Markdown(state, branch, picked) + "\n" + *footer + "\n";
				ImGui::SetClipboardText(text.c_str());
				notice = "Copied " + std::to_string(picked.size()) + (picked.size() == 1 ? " finding" : " findings") + " with the header and footer prompts.";
			}
			ImGui::EndDisabled();
			if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
				ImGui::SetTooltip("%s", accepted > 0 ? ("All " + std::to_string(accepted) + " accepted findings as Markdown, between the header and footer prompts of My PRs. One finding: Copy finding on its row.").c_str()
					: ("All " + std::to_string(rows.size()) + " findings left (none accepted yet) as Markdown, between the header and footer prompts of My PRs. One finding: Copy finding on its row.").c_str());
		}
		LeadIcon(theme, icons::Note, Token::TextMuted);
		TextDisabledWrapped(state.files == 1 ? "%d to look at · %d error · %d warning · %d note · %d accepted · %d hidden · %d file, %d changed lines · run %s%s"
			: "%d to look at · %d error · %d warning · %d note · %d accepted · %d hidden · %d files, %d changed lines · run %s%s", static_cast<int>(rows.size()),
			errors, warnings, notes, accepted, hiddenHere, state.files, state.changedLines, state.when.c_str(),
			onlyChanged && older > 0 ? (" · " + std::to_string(older) + " older findings in these files not shown").c_str() : "");
		if (!notice.empty() && header != nullptr)
			TextColoredWrapped(ToVec4(theme.Get(Token::Success)), "%s", notice.c_str());
		EndSectionCard();
		ImGui::Dummy(ImVec2(0.0f, theme.metrics.Space(2)));
		if (state.hygieneRan)
			DrawHygiene(theme, state, branch);
		if (rows.empty())
		{
			EmptyState(theme, icons::Ok, state.found.empty() ? (level < 3 ? "Nothing found in the changed files. Pick L3 All to see the style rules too." : "Nothing found in the changed files.")
				: onlyChanged ? "Nothing new on the changed lines at this level. Switch off Only changed lines or pick a higher level to see more."
				: "Nothing left at this level. Pick a higher level, or Reset hidden to bring back what you hid.");
			return;
		}

		// Stacked by rule: errors first, then the biggest stacks.
		std::map<std::string, std::vector<const Found*>> stacks;
		for (const Found* found : rows)
			stacks[found->finding.check].push_back(found);
		std::vector<std::string> order;
		for (const auto& [id, list] : stacks)
			order.push_back(id);
		std::sort(order.begin(), order.end(), [&](const std::string& left, const std::string& right)
		{
			const StaticCheck* leftCheck = state.Info(left);
			const StaticCheck* rightCheck = state.Info(right);
			const int leftRank = SeverityRank(leftCheck != nullptr ? leftCheck->severity : std::string("note"));
			const int rightRank = SeverityRank(rightCheck != nullptr ? rightCheck->severity : std::string("note"));
			if (leftRank != rightRank)
				return leftRank < rightRank;
			return stacks[left].size() > stacks[right].size();
		});
		const Token fileTones[] = { Token::Accent, Token::Info, Token::Success, Token::Warning, Token::TextSecondary };
		std::map<std::string, int> fileIndex;
		for (const Found* found : rows)
			fileIndex.emplace(found->finding.path, static_cast<int>(fileIndex.size()));
		Marks next = state.marks;
		bool changed = false;
		for (const std::string& id : order)
		{
			const StaticCheck* check = state.Info(id);
			const std::vector<const Found*>& list = stacks[id];
			ImGui::PushID(id.c_str());
			if (BeginFlatCard(theme, "##ruleStack"))
			{
				Donut(theme, static_cast<float>(list.size()) / static_cast<float>(rows.size()), Tone(check->severity));
				ImGui::SameLine();
				ImGui::BeginGroup();
				SeverityMark(theme, check->severity.c_str());
				ImGui::SameLine();
				ImGui::TextUnformatted((check->name + " · " + std::to_string(list.size())).c_str());
				ImGui::SameLine();
				ImGui::TextColored(ToVec4(theme.Get(Tone(check->severity))), "L%d · %s", check->level, check->severity.c_str());
				// A dot per file the stack is in, coloured per file, the name on hover.
				std::set<std::string> files;
				for (const Found* found : list)
					files.insert(found->finding.path);
				for (const std::string& path : files)
				{
					ImGui::SameLine();
					const ImVec2 at = ImGui::GetCursorScreenPos();
					const float dot = theme.metrics.Scaled(10.0f);
					ImGui::Dummy(ImVec2(dot, ImGui::GetTextLineHeight()));
					ImGui::GetWindowDrawList()->AddCircleFilled(ImVec2(at.x + dot * 0.5f, at.y + ImGui::GetTextLineHeight() * 0.5f), dot * 0.4f,
						ToU32(theme.Get(fileTones[fileIndex[path] % 5])));
					if (ImGui::IsItemHovered())
						ImGui::SetTooltip("%s", path.c_str());
				}
				TextDisabledWrapped("%s", check->why.c_str());
				ImGui::EndGroup();
				const bool open = state.opened.count(id) != 0;
				const std::size_t shownCount = (std::min)(list.size(), open ? static_cast<std::size_t>(300) : static_cast<std::size_t>(3));   // a stack can hold thousands
				for (std::size_t index = 0; index < shownCount; ++index)
				{
					const Found& found = *list[index];
					const bool isAccepted = state.marks.accepted.count(found.key) != 0;
					ImGui::PushID(found.key.c_str());
					ImGui::AlignTextToFramePadding();
					if (isAccepted)
						ImGui::TextColored(ToVec4(theme.Get(Token::Success)), "%s", icons::Ok);
					else
						SeverityMark(theme, check->severity.c_str());
					ImGui::SameLine();
					const std::string where = found.finding.path + ":" + std::to_string(found.finding.line);
					const std::string whereShown = FitPathTail(where, (std::max)(theme.metrics.Scaled(120.0f), ImGui::GetContentRegionAvail().x * 0.4f - theme.metrics.Scaled(24.0f)));
					if (ChipButton(theme, whereShown.c_str()) && openFile)
						openFile(found.finding.path, found.finding.line);
					if (ImGui::IsItemHovered())
						ImGui::SetTooltip("Open %s in Code", where.c_str());
					ImGui::SameLine();
					const bool canCopyOne = header != nullptr && footer != nullptr;
					// The width the buttons really take at this scale and font (pill = text + Space(3) each side), so none leaves the row.
					const auto pillWidth = [&theme](const char* label) { return (ImGui::CalcTextSize(label).x + theme.metrics.Space(3) * 2.0f); };
					const float itemGap = ImGui::GetStyle().ItemSpacing.x;
					const float buttons = pillWidth(isAccepted ? ICON_FA_CHECK "  Accepted" : "Accept") + itemGap + pillWidth(ICON_FA_EYE_SLASH "  Hide")
						+ (canCopyOne ? itemGap + pillWidth(ICON_FA_COPY "  Copy finding") : 0.0f) + itemGap;
					const float textWidth = (std::max)(theme.metrics.Scaled(80.0f), ImGui::GetContentRegionAvail().x - buttons);
					ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + textWidth);
					ImGui::AlignTextToFramePadding();
					ImGui::TextUnformatted((found.finding.message + (found.onChangedLine ? "" : "  (older)")).c_str());
					ImGui::PopTextWrapPos();
					if (!found.finding.citation.Empty())
					{
						ImGui::SameLine();
						CitationLink(theme, found.finding.citation, std::to_string(index));
					}
					ImGui::SameLine((std::max)(ImGui::GetCursorPosX(), ImGui::GetContentRegionMax().x - buttons));
					if (ChipButton(theme, (std::string(isAccepted ? ICON_FA_CHECK "  Accepted" : "Accept") + "##accept-" + found.finding.check).c_str()))   // the id names the check, so a script can pick one row
						Perform("accept", found.key, branch, report);
					if (ImGui::IsItemHovered())
						ImGui::SetTooltip(isAccepted ? "Click to take it back" : "You will fix it: it goes into the copy for Copilot or Claude");
					ImGui::SameLine();
					if (ChipButton(theme, (std::string(ICON_FA_EYE_SLASH "  Hide##hide-") + found.finding.check).c_str()))
						Perform("hide", found.key, branch, report);
					if (ImGui::IsItemHovered())
						ImGui::SetTooltip("Only hides it for you; Undo or Reset hidden brings it back");
					if (canCopyOne)
					{
						ImGui::SameLine();
						if (ChipButton(theme, (std::string(ICON_FA_COPY "  Copy finding##copyOne-") + found.finding.check).c_str()))
						{
							const std::string text = *header + "\n\n" + Markdown(state, branch, { &found }) + "\n" + *footer + "\n";
							ImGui::SetClipboardText(text.c_str());
							notice = "Copied this finding with the header and footer prompts.";
						}
						if (ImGui::IsItemHovered())
							ImGui::SetTooltip("Copy only this finding, with the header and footer prompts. Copy to Copilot / Claude at the top copies all of them (or the accepted ones).");
					}
					ImGui::PopID();
				}
				if (open && list.size() > shownCount)
					TextDisabledWrapped("Showing the first %zu of %zu.", shownCount, list.size());
				if (list.size() > 3)
				{
					if (ChipButton(theme, open ? "Show fewer" : ("Show all " + std::to_string(list.size())).c_str()))
					{
						if (open)
							state.opened.erase(id);
						else
							state.opened.insert(id);
					}
				}
			}
			EndFlatCard();
			ImGui::Spacing();
			ImGui::PopID();
		}
		if (changed)
		{
			notice.clear();
			Change(state, branch, next);
		}
	}

	// What MSVC Code Analysis, clang-tidy and cppcheck found in the last Tests › Static run of this branch, on the PR's files.
	void GUI_RedSquirrelPrChecks::DrawAnalysers(const RedSquirrelTheme& theme, const std::string& branch, const Json& report)
	{
		const double now = ImGui::GetTime();
		if (analysers.branch != branch)
		{
			analysers.branch = branch;
			analysers.read = std::make_shared<AnalyserRead>();   // a read still running for the old branch fills the old one
			analysers.readAt = -100.0;
		}
		if (now - analysers.readAt > 3.0 && reportsFolder)
		{
			analysers.readAt = now;
			const std::shared_ptr<AnalyserRead> state = analysers.read;
			bool start = false;
			{
				std::lock_guard<std::mutex> lock(state->mutex);
				start = !state->reading;
				state->reading = true;
			}
			if (start)
			{
				// A Background task (listed in Activity, cancelled on close), not a detached thread: it parses a whole static report.
				TaskHub::Instance().Submit("Read the last static run of " + branch, TaskKind::Export,
					[state, folder = reportsFolder(), branch](TaskContext& context)
					{
						StaticRun last;
						const bool found = !context.Cancelled() && LoadLastStaticRun(folder, branch, last);
						auto all = std::make_shared<const std::vector<StaticFinding>>(found ? AnalyserFindings(last, {}) : std::vector<StaticFinding>());
						std::lock_guard<std::mutex> lock(state->mutex);
						state->found = found;
						state->started = last.started;
						state->all = std::move(all);
						++state->version;
						state->reading = false;
					},
					SubmitOptions{ TaskLane::Normal, "pr.lastrun:" + branch, 0.0 });   // the page waits for it: not behind an index run
			}
		}
		{
			const SlowScope slow("pr analyser rows");
			std::shared_ptr<const std::vector<StaticFinding>> all;
			std::uint64_t version = 0;
			{
				std::lock_guard<std::mutex> lock(analysers.read->mutex);
				analysers.found = analysers.read->found;
				analysers.started = analysers.read->started;
				all = analysers.read->all;
				version = analysers.read->version;
			}
			std::string filesKey;
			std::set<std::string> prFiles;
			for (const Json& file : ArrayOf(report, "files"))
			{
				const std::string path = file.value("path", std::string());
				if (prFiles.insert(path).second)
					filesKey += path + "|";
			}
			if (analysers.rowsOf != all || analysers.rowsVersion != version || analysers.rowsFiles != filesKey)
			{
				analysers.rowsOf = all;
				analysers.rowsVersion = version;
				analysers.rowsFiles = filesKey;
				analysers.rows.clear();
				for (const StaticFinding& finding : *all)
					if (prFiles.count(finding.path) > 0)
						analysers.rows.push_back(&finding);
				std::vector<std::pair<int, const StaticFinding*>> ranked;
				ranked.reserve(analysers.rows.size());
				for (const StaticFinding* finding : analysers.rows)
					ranked.push_back({ SeverityRank(FindingSeverity(*finding)), finding });
				std::stable_sort(ranked.begin(), ranked.end(), [](const auto& left, const auto& right) { return left.first < right.first; });
				for (std::size_t index = 0; index < ranked.size(); ++index)
					analysers.rows[index] = ranked[index].second;
			}
		}
		const bool found = analysers.found;
		const std::string& started = analysers.started;
		const std::vector<const StaticFinding*>& rows = analysers.rows;
		ImGui::Dummy(ImVec2(0.0f, theme.metrics.Space(2)));
		ImGui::PushID("##prAnalysers");
		if (BeginSectionCard(theme, "##prAnalysersCard", ("Analysers \xC2\xB7 " + std::to_string(rows.size())).c_str(),
			{ HeaderChip{ rows.empty() ? "none" : "to look at", rows.empty() ? ChipState::Neutral : ChipState::Warn } }, icons::Tool))
		{
			if (rows.empty())
				EmptyState(theme, icons::Tool, "No analyser findings on this branch's files yet: run Tests \xE2\x80\xBA Static with MSVC or clang-tidy on, scope Branch, then come back.");
			else
			{
				LeadIcon(theme, icons::History, Token::TextMuted);
				TextDisabledWrapped("From the Tests \xE2\x80\xBA Static run of %s", started.c_str());
			}
			// A branch can have thousands: the worst first are drawn and the rest is said.
			const std::size_t drawn = (std::min<std::size_t>)(rows.size(), 300);
			for (std::size_t index = 0; index < drawn; ++index)
			{
				const StaticFinding& finding = *rows[index];
				ImGui::PushID(static_cast<int>(index));
				ImGui::AlignTextToFramePadding();
				SeverityMark(theme, FindingSeverity(finding).c_str());
				ImGui::SameLine();
				const std::string where = finding.path + (finding.line > 0 ? ":" + std::to_string(finding.line) : std::string());
				if (SecondaryButton(theme, (FitPathTail(where, (std::max)(theme.metrics.Scaled(140.0f), ImGui::GetContentRegionAvail().x * 0.35f)) + "##analyserAt").c_str()) && openFile)
					openFile(finding.path, (std::max)(1, finding.line));
				if (ImGui::IsItemHovered())
					ImGui::SetTooltip("Open %s in Code", where.c_str());
				ImGui::SameLine();
				const std::size_t colon = finding.check.find(':');
				StateChip(theme, finding.check.substr(0, colon).c_str(), ChipState::Info);
				ImGui::SameLine();
				ImGui::TextColored(ToVec4(theme.Get(Token::TextMuted)), "%s", finding.check.substr(colon + 1).c_str());
				ImGui::SameLine();
				ImGui::PushTextWrapPos(0.0f);
				ImGui::TextUnformatted(finding.message.c_str());
				ImGui::PopTextWrapPos();
				ImGui::PopID();
			}
			if (rows.size() > drawn)
				TextDisabledWrapped("Showing the first %zu of %zu findings, worst first.", drawn, rows.size());
		}
		EndSectionCard();
		ImGui::PopID();
	}

	// The team's pull request rules on the branch's commits, as one stack above the code findings.
	void GUI_RedSquirrelPrChecks::DrawHygiene(const RedSquirrelTheme& theme, const BranchChecks& state, const std::string& branch)
	{
		ImGui::PushID("##prHygiene");
		int hygieneErrors = 0;
		for (const StaticFinding& finding : state.hygiene)
			hygieneErrors += FindingSeverity(finding) == "error" ? 1 : 0;
		const std::string hygieneWord = hygieneErrors > 0 ? std::to_string(hygieneErrors) + (hygieneErrors == 1 ? " error" : " errors") : state.hygiene.empty() ? "all fine" : "to look at";
		const char* hygieneVerdict = hygieneErrors > 0 ? "Fail" : state.hygiene.empty() ? "Pass" : "Warn";
		const std::string hygieneReason = hygieneErrors > 0 ? std::to_string(hygieneErrors) + (hygieneErrors == 1 ? " rule broken" : " rules broken") + " on the commits: fix it before the pull request."
			: state.hygiene.empty() ? "The commits follow the team's pull request rules."
			: std::to_string(state.hygiene.size()) + (state.hygiene.size() == 1 ? " thing" : " things") + " to look at on the commits; none breaks a rule outright.";
		if (BeginSectionCard(theme, "##prHygieneCard", ("PR hygiene \xC2\xB7 " + std::to_string(state.hygiene.size())).c_str(),
			{ HeaderChip{ hygieneWord, hygieneErrors > 0 ? ChipState::Bad : state.hygiene.empty() ? ChipState::Ok : ChipState::Warn } }, icons::Guard))
		{
			LeadIcon(theme, icons::Tip, Token::Info);
			TextDisabledWrapped("The team's pull request rules on the commits of %s: subjects, work item, description, tests, branch name, diff content.",
				branch.c_str());
			TextColoredWrapped(ToVec4(theme.Get(hygieneErrors > 0 ? Token::Error : state.hygiene.empty() ? Token::Success : Token::Warning)), "%s: %s", hygieneVerdict, hygieneReason.c_str());
			if (state.hygiene.empty())
				EmptyState(theme, icons::Ok, "Nothing found: the commits follow the pull request rules.");
			for (std::size_t index = 0; index < state.hygiene.size(); ++index)
			{
				const StaticFinding& finding = state.hygiene[index];
				ImGui::PushID(static_cast<int>(index));
				ImGui::AlignTextToFramePadding();
				SeverityMark(theme, FindingSeverity(finding).c_str());
				ImGui::SameLine();
				if (!finding.path.empty())
				{
					const std::string where = finding.path + (finding.line > 0 ? ":" + std::to_string(finding.line) : std::string());
					if (SecondaryButton(theme, (FitPathTail(where, (std::max)(theme.metrics.Scaled(140.0f), ImGui::GetContentRegionAvail().x * 0.35f)) + "##hygieneAt").c_str()) && openFile)
						openFile(finding.path, (std::max)(1, finding.line));
					if (ImGui::IsItemHovered())
						ImGui::SetTooltip("Open %s in Code", where.c_str());
				}
				else
					ImGui::TextColored(ToVec4(theme.Get(Token::TextSecondary)), "%s", finding.symbol.c_str());
				ImGui::SameLine();
				const StaticCheck* check = state.Info(finding.check);
				ImGui::TextColored(ToVec4(theme.Get(Token::TextMuted)), "%s", check != nullptr ? check->name.c_str() : finding.check.c_str());
				ImGui::SameLine();
				// The message wraps short of the source link: wrapped at the window's edge it pushed the link out of the card, where
				// it was clipped away and could neither be seen nor opened.
				const std::string sourceLabel = finding.citation.Label().empty() ? finding.citation.url : finding.citation.Label();
				const float linkRoom = finding.citation.Empty() ? 0.0f : ImGui::CalcTextSize(sourceLabel.c_str()).x + theme.metrics.Space(4);
				ImGui::PushTextWrapPos((std::max)(ImGui::GetCursorPosX() + theme.metrics.Scaled(120.0f), ImGui::GetContentRegionMax().x - linkRoom));
				ImGui::TextUnformatted(finding.message.c_str());
				ImGui::PopTextWrapPos();
				if (!finding.citation.Empty())
				{
					ImGui::SameLine();
					CitationLink(theme, finding.citation, "hygiene" + std::to_string(index));
				}
				ImGui::PopID();
			}
			for (const std::string& note : state.hygieneNotes)
				TextDisabledWrapped(ICON_FA_CIRCLE_INFO "  %s", note.c_str());
		}
		EndSectionCard();
		ImGui::PopID();
		ImGui::Dummy(ImVec2(0.0f, theme.metrics.Space(2)));
	}

	const RuleSet& GUI_RedSquirrelPrChecks::GuideRules()
	{
		const SlowScope slow("pr guideline rules");
		// Read again only when the team's or the person's rules file changed.
		// The rules are read on the background queue; until they are there the checklist waits (GuideRulesReady).
		if (!root.empty() && !guideLoading && guideWatch.Changed(root))
		{
			guideLoading = true;
			UiBackground::Instance().Post([this, folder = root, userData = UserDataFolder(), asked = generation, seen = generation->load()]
			{
				RuleSet loaded = LoadRules(folder, userData);
				UiBackground::Instance().ToUi([this, folder, asked, seen, loaded = std::move(loaded)]() mutable
				{
					if (asked->load() != seen)
						return;   // dropped meanwhile: this object may be gone
					guideLoading = false;
					if (folder != root)
					{
						guideWatch.Reset();   // another repository meanwhile: read again
						return;
					}
					FlushNotes();   // typed notes go to the checklist before it is built again
					guideRules = std::move(loaded);
					guideReady = true;
					checklist.valid = false;
				});
			});
		}
		return guideRules;
	}

	std::string GUI_RedSquirrelPrChecks::RepositoryKey() const
	{
		return (repositoryId.empty() ? ToUtf8(root) : repositoryId);
	}

	// By branch: the key stays the same when the Azure DevOps copy learns of the pull request later.
	std::string GUI_RedSquirrelPrChecks::ChecklistKey(const std::string& branch) const
	{
		return PacketId(0, branch);
	}

	// Items an earlier build kept under the pull request's number move to the branch's key once, when the branch has none.
	void GUI_RedSquirrelPrChecks::MigrateChecklist(const std::string& branch, const std::string& key)
	{
		const PrData pullRequest = pullRequestData ? pullRequestData(branch) : PrData{};
		if (!pullRequest.known || pullRequest.id <= 0)
			return;
		UserDataStore& store = UserDataStore::Instance();
		const Json mine = store.At("pr-checklist", { "repositories", RepositoryKey(), key });
		const Json older = store.At("pr-checklist", { "repositories", RepositoryKey(), std::to_string(pullRequest.id) });
		if ((mine.is_object() && !mine.empty()) || !older.is_object() || older.empty())
			return;
		store.SetAt("pr-checklist", { "repositories", RepositoryKey(), key }, older);
		UiBackground::Instance().Post([] { UserDataStore::Instance().Save("pr-checklist"); });   // the file is written off the UI thread
	}

	bool GUI_RedSquirrelPrChecks::SaveItem(const std::string& id, ChecklistState state, const std::string& note)
	{
		if (!checklist.valid)
			return false;
		// The item is set and the file written on the background queue (the write flushes to the disk); the cached list below
		// is what the page shows meanwhile.
		UiBackground::Instance().Post([repository = RepositoryKey(), key = checklist.key, id, state, note]
		{
			if (!SetChecklistItem(UserDataStore::Instance(), repository, key, id, state, note))
				Log(LogLevel::Warning, "The PR checklist could not be saved for " + id);
		});
		const bool saved = true;
		// The cached list follows the write; nothing is read back.
		for (ChecklistItem& item : checklist.list.items)
			if (item.guideline == id)
			{
				item.state = state;
				item.note = note;
			}
		dirtyNotes.erase(id);
		return saved;
	}

	// Notes typed but not saved yet (the field still had focus when the page, the branch or the repository changed).
	void GUI_RedSquirrelPrChecks::FlushNotes()
	{
		if (!checklist.valid || dirtyNotes.empty())
			return;
		for (const std::string& id : std::set<std::string>(dirtyNotes))
			for (const ChecklistItem& item : checklist.list.items)
				if (item.guideline == id)
					SaveItem(id, item.state, noteDrafts[checklist.key + "|" + id]);
		dirtyNotes.clear();
	}

	std::string GUI_RedSquirrelPrChecks::SetGuideline(const std::string& id, const std::string& stateName, const std::string& note)
	{
		if (drawnBranch.empty())
			return "Open the Checks of a branch first";
		ChecklistState state = ChecklistState::Open;
		if (!ChecklistStateFromName(stateName, state))
			return "The state is open, ok or not-ok";
		if (GuideRules().FindGuideline(id) == nullptr)
			return "No guideline card " + id;
		if (!checklist.valid || checklist.branch != drawnBranch)
			return "Open the Checks of " + drawnBranch + " first";
		noteDrafts[checklist.key + "|" + id] = note;
		if (!SaveItem(id, state, note))
			return "The checklist could not be saved";
		return {};
	}

	namespace
	{
		int ResizeNote(ImGuiInputTextCallbackData* data)
		{
			if (data->EventFlag == ImGuiInputTextFlags_CallbackResize)
			{
				std::string* text = static_cast<std::string*>(data->UserData);
				text->resize(static_cast<std::size_t>(data->BufTextLen));
				data->Buf = text->data();
			}
			return 0;
		}
	}

	// Beside the checks: the guideline cards only a person can judge, each open, ok or not ok with a note, per branch.
	void GUI_RedSquirrelPrChecks::DrawGuidelines(const RedSquirrelTheme& theme, const std::string& branch)
	{
		const SlowScope slow("pr guidelines");
		// Shown again after another page (or the first time): what was typed and not saved is saved now.
		const int frame = ImGui::GetFrameCount();
		if (frame > guidelinesFrame + 1)
			FlushNotes();
		guidelinesFrame = frame;
		const RuleSet& rules = GuideRules();
		if (!guideReady)
		{
			SectionTitle(theme, "Guidelines");
			TextDisabledWrapped("Reading the team's guidelines...");
			return;
		}
		if (!checklist.valid || checklist.branch != branch)
		{
			FlushNotes();   // the other branch's typed notes, into its own checklist
			checklist = ChecklistCache{};
			checklist.branch = branch;
			checklist.key = ChecklistKey(branch);
			checklist.cards = ChecklistCards(rules, {});
			MigrateChecklist(branch, checklist.key);
			checklist.list = LoadPrChecklist(UserDataStore::Instance(), RepositoryKey(), checklist.key, checklist.cards);
			checklist.valid = true;
		}
		SectionTitle(theme, "Guidelines");
		const std::vector<GuidelineCard>& cards = checklist.cards;
		if (cards.empty())
		{
			LeadIcon(theme, icons::Note, Token::TextMuted);
			TextDisabledWrapped("No team guidelines yet \xE2\x80\x94 add .redsquirrel/rules.json");
			const std::string doc = "docs/rules/Guidelines.md";
			std::error_code error;
			const bool here = !root.empty() && std::filesystem::is_regular_file(root / FromUtf8(doc), error);
			if (Link(theme, (doc + "##guidelinesDoc").c_str(), doc.c_str()) && here && openFile)
				openFile(doc, 1);
			if (ImGui::IsItemHovered())
				ImGui::SetTooltip(here ? "Open it in Code" : "How to write the team's file: docs/rules/Guidelines.md in RedSquirrel's repository");
			return;
		}
		const PrChecklist& list = checklist.list;
		TextDisabledWrapped("%d ok · %d not ok · %d open · for %s", list.Count(ChecklistState::Ok), list.Count(ChecklistState::NotOk),
			list.Count(ChecklistState::Open), branch.c_str());
		if (SecondaryButton(theme, ICON_FA_COPY "  Copy checklist##guidelinesCopy"))
		{
			FlushNotes();
			ImGui::SetClipboardText(ChecklistMarkdown(checklist.list).c_str());
		}
		if (ImGui::IsItemHovered())
			ImGui::SetTooltip("The checklist as Markdown, for a review comment");
		ImGui::Spacing();
		static const char* const states[] = { "Still open", "Ok", "Not ok" };
		for (std::size_t index = 0; index < cards.size() && index < checklist.list.items.size(); ++index)
		{
			const GuidelineCard& card = cards[index];
			const ChecklistItem item = checklist.list.items[index];   // a copy: a save below changes the cached one
			const std::string draftKey = checklist.key + "|" + card.id;
			std::string& draft = noteDrafts.try_emplace(draftKey, item.note).first->second;
			ImGui::PushID(card.id.c_str());
			if (BeginFlatCard(theme, "##guidelineCard"))
			{
				const Token tone = item.state == ChecklistState::Ok ? Token::Success : item.state == ChecklistState::NotOk ? Token::Error : Token::TextMuted;
				ImGui::TextColored(ToVec4(theme.Get(tone)), item.state == ChecklistState::Ok ? ICON_FA_CIRCLE_CHECK : item.state == ChecklistState::NotOk
					? ICON_FA_CIRCLE_XMARK : ICON_FA_CIRCLE);
				ImGui::SameLine();
				ImGui::PushTextWrapPos(0.0f);
				ImGui::TextUnformatted((card.id + "  " + card.title).c_str());
				ImGui::PopTextWrapPos();
				CitationLink(theme, card.citation, card.id);
				if (!card.text.empty() && card.text != card.title)
					TextDisabledWrapped("%s", card.text.c_str());
				int picked = static_cast<int>(item.state);
				const float width = ImGui::GetContentRegionAvail().x;
				// The state goes with the note as typed so far: neither is lost when both change in one frame.
				if (SegmentedControl(theme, "##guidelineState", states, 3, &picked, width))
					SaveItem(card.id, static_cast<ChecklistState>(picked), draft);
				if (ImGui::InputTextMultiline("##guidelineNote", draft.data(), draft.capacity() + 1, ImVec2(width, ImGui::GetTextLineHeight() * 2.6f),
						ImGuiInputTextFlags_CallbackResize, ResizeNote, &draft))
					dirtyNotes.insert(card.id);
				if (draft.empty() && !ImGui::IsItemActive())
				{
					// A multi-line field has no hint of its own: the same muted text, drawn in its corner.
					const ImVec2 corner = ImGui::GetItemRectMin();
					ImGui::GetWindowDrawList()->AddText(ImVec2(corner.x + ImGui::GetStyle().FramePadding.x, corner.y + ImGui::GetStyle().FramePadding.y),
						ToU32(theme.Get(Token::TextMuted)), "a note: where, what to change");
				}
				if (ImGui::IsItemHovered())
					ImGui::SetTooltip("Saved when you leave the field.");
				if (ImGui::IsItemDeactivatedAfterEdit())
				{
					ChecklistState now = item.state;
					for (const ChecklistItem& cached : checklist.list.items)
						if (cached.guideline == card.id)
							now = cached.state;   // a state picked this frame is kept
					SaveItem(card.id, now, draft);
				}
			}
			EndFlatCard();
			ImGui::PopID();
			ImGui::Spacing();
		}
	}
}

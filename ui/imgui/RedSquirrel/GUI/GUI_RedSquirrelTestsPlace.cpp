#include "GUI_RedSquirrelTestsPlace.h"

#include <algorithm>
#include <cstdio>
#include <chrono>
#include <ctime>
#include <thread>
#include <fstream>
#include <map>
#include <sstream>
#include <utility>

#include "GUI_RedSquirrelAgentCopy.h"
#include "GUI_RedSquirrelBlocks.h"
#include "RedSquirrelAgentContext.h"
#include "GUI_RedSquirrelCitation.h"
#include "GUI_RedSquirrelMarkdown.h"
#include "GUI_RedSquirrelThemeRuntime.h"
#include "RedSquirrelMarkdown.h"
#include "GUI_RedSquirrelWidgets.h"
#include "IconsFontAwesome7.h"
#include "RedSquirrelCapabilities.h"
#include "RedSquirrelPaths.h"
#include "RedSquirrelReportFiles.h"
#include "RedSquirrelUserData.h"
#include "RedSquirrelSecretStore.h"
#include "RedSquirrelShare.h"
#include "RedSquirrelBaseline.h"
#include "RedSquirrelGitStatus.h"
#include "RedSquirrelPrCheck.h"
#include "RedSquirrelRules.h"
#include "RedSquirrelTaskHub.h"
#include "imgui.h"
#include "imgui_internal.h"   // BringWindowToDisplayFront: the page stays over the docked panels

namespace redsquirrel
{
	namespace
	{
		// The arguments of Copy to agent for a finding: the report carries the findings of the same check, so the similar ones travel with it.
		Json FindingAgentArguments(const StaticRun& run, const StaticFinding& finding)
		{
			StaticRun same;
			same.scope = run.scope;
			same.findings.push_back(finding);
			for (const StaticFinding& other : run.findings)
				if (other.check == finding.check && !(other.path == finding.path && other.line == finding.line) && same.findings.size() < 60)
					same.findings.push_back(other);
			return Json{ { "kind", "finding" }, { "check", finding.check }, { "path", finding.path }, { "line", finding.line }, { "message", finding.message },
				{ "report", StaticReportJson(same) } };
		}
	}
}

namespace redsquirrel
{
	using Json = nlohmann::json;

	namespace
	{
		// A check's severity as the run's rules rated it (its checkInfo), else the catalogue's; "note" when unknown.
		std::string CheckSeverity(const StaticRun& run, const std::string& id)
		{
			for (const StaticCheck& info : run.checkInfo)
				if (info.id == id)
					return info.severity;
			const StaticCheck* check = FindStaticCheck(id);
			return (check != nullptr ? check->severity : std::string("note"));
		}

		std::string CheckName(const StaticRun& run, const std::string& id)
		{
			for (const StaticCheck& info : run.checkInfo)
				if (info.id == id && !info.name.empty())
					return info.name;
			const StaticCheck* check = FindStaticCheck(id);
			return (check != nullptr ? check->name : id);
		}

		Token Tone(const std::string& severity)
		{
			return severity == "error" ? Token::Error : severity == "warning" ? Token::Warning : Token::Info;
		}

		std::string Stamp()
		{
			const std::time_t now = std::time(nullptr);
			std::tm local{};
#ifdef _WIN32
			localtime_s(&local, &now);
#else
			localtime_r(&now, &local);
#endif
			char text[32];
			std::strftime(text, sizeof(text), "%Y%m%d-%H%M%S", &local);
			return text;
		}

		bool InputString(const char* id, std::string& text, const char* hint)
		{
			char buffer[512];
			const std::size_t length = (std::min)(text.size(), sizeof(buffer) - 1);
			std::copy_n(text.data(), length, buffer);
			buffer[length] = '\0';
			ImGui::SetNextItemWidth(-1.0f);
			if (!ImGui::InputTextWithHint(id, hint, buffer, sizeof(buffer)))
				return false;
			text = buffer;
			return true;
		}
	}

	GUI_RedSquirrelTestsPlace::~GUI_RedSquirrelTestsPlace()
	{
		cancel = true;
		Join();
	}

	namespace
	{
		// Whether a hub task is still queued or running. One cancelled while queued never runs its job, so the place
		// cannot wait for the job's last step to say it is over: it asks the hub.
		bool TaskActive(TaskId id)
		{
			TaskInfo info;
			return (id != 0 && TaskHub::Instance().Find(id, info) && !IsFinished(info.state));
		}
	}

	bool GUI_RedSquirrelTestsPlace::Running() const
	{
		return (running.load() && TaskActive(task));
	}

	// The run on show stops counting: a newer run, another repository or the place going away. Its callback sees the
	// generation moved on and leaves everything as it is.
	void GUI_RedSquirrelTestsPlace::DropRun()
	{
		generation->fetch_add(1);
		cancel = true;
		if (task != 0)
			TaskHub::Instance().Cancel(task);
		running = false;
		std::lock_guard<std::mutex> lock(mutex);
		result.reset();
	}

	void GUI_RedSquirrelTestsPlace::Cancel()
	{
		cancel = true;
		if (task != 0)
			TaskHub::Instance().Cancel(task);
	}

	void GUI_RedSquirrelTestsPlace::Join()
	{
		// Every run started here is a hub task that may still touch this object: stop them and wait (briefly) until the
		// hub says each is over, queued ones included.
		DropRun();
		DropPrCheck();
		for (int waited = 0; waited < 1000 && std::any_of(launched.begin(), launched.end(), [](TaskId id) { return TaskActive(id); }); ++waited)
			std::this_thread::sleep_for(std::chrono::milliseconds(10));
		launched.clear();
	}

	void GUI_RedSquirrelTestsPlace::SetRepository(const std::string& name, const std::filesystem::path& folder)
	{
		if (folder == root)
			return;
		if (running.load())
			DropRun();   // the old repository's run is not shown or saved against this one
		repoName = name;
		root = folder;
		// PR & commit starts empty for the new repository; an answer for the old one is dropped.
		DropPrCheck();
		prShown.reset();
		prRange.clear();
		prNotice.clear();
		prRulesWatch.Reset();
		testEditor.SetRepository(folder);
		ReloadRules();
		enabled.clear();   // the level's checks come from this repository's rules
		shown.reset();
		reportsReadAt = -100.0;
	}

	void GUI_RedSquirrelTestsPlace::SetBranch(const std::string& name, std::function<std::vector<std::string>()> files)
	{
		branch = name;
		changedFiles = files;
		testEditor.SetBranch(name, std::move(files));
	}

	std::filesystem::path GUI_RedSquirrelTestsPlace::ReportsFolder() const
	{
		return DefaultDataFolder() / "Reports" / (repoName.empty() ? std::string("unnamed") : repoName);
	}

	void GUI_RedSquirrelTestsPlace::ShowStatic(bool run)
	{
		tab = 0;
		focusNext = true;
		if (!run || Running())
			return;
		scope = 0;
		ReadGroups();
		if (enabled.empty())
			ApplyGroups();
		Start();
	}

	// The old level scale on the groups: L0 and L1 the team's checks, L2 adds My style, L3 adds Other checks.
	void GUI_RedSquirrelTestsPlace::SetLevel(int index)
	{
		level = index;
		ReadGroups();
		groupOn[0] = true;
		groupOn[1] = index >= 2;
		groupOn[2] = index >= 3;
		ApplyGroups();
	}

	void GUI_RedSquirrelTestsPlace::ReadGroups()
	{
		if (groupsRead)
			return;
		groupsRead = true;
		std::ifstream in(UserDataFolder() / "static-groups.json");
		if (!in)
			return;
		const Json document = Json::parse(in, nullptr, false);
		if (!document.is_object())
			return;
		static const char* const keys[] = { "team", "myStyle", "more" };
		for (int index = 0; index < 3; ++index)
			if (document.contains(keys[index]) && document[keys[index]].is_boolean())
				groupOn[index] = document[keys[index]].get<bool>();
	}

	void GUI_RedSquirrelTestsPlace::SaveGroups() const
	{
		std::string problem;
		const Json document = { { "team", groupOn[0] }, { "myStyle", groupOn[1] }, { "more", groupOn[2] } };
		WriteFileAtomic(UserDataFolder() / "static-groups.json", document.dump(2), problem, false);
	}

	void GUI_RedSquirrelTestsPlace::ApplyGroups()
	{
		enabled.clear();
		for (const std::string& id : rules.ChecksUpTo(3))
		{
			const Rule* rule = rules.Find(id);
			if (rule != nullptr && groupOn[static_cast<int>(RuleGroupOf(*rule))])
				enabled.insert(id);
		}
	}

	std::string GUI_RedSquirrelTestsPlace::RunStatic(int scopeIndex, int levelIndex)
	{
		if (Running())
			return "The checks are running already";
		if (root.empty())
			return "No repository is open";
		scope = scopeIndex;
		if (scope == 2 && scopePath.empty())
			return "The Path scope needs a folder or file in the app first";
		tab = 0;
		focusNext = true;
		SetLevel(levelIndex);
		Start();
		return {};
	}

	std::string GUI_RedSquirrelTestsPlace::ExportShown(const std::string& format)
	{
		if (!shown)
			return "Run the static checks first: there is nothing to export";
		Export(*shown, format);
		return notice;
	}

	std::string GUI_RedSquirrelTestsPlace::ImportReport(const std::string& path)
	{
		importPath = path;
		std::string error;
		const std::filesystem::path imported = ImportReportFile(FromUtf8(path), ReportsFolder(), repoName, Stamp(), error);
		reportsNotice = imported.empty() ? error : "Imported " + ToUtf8(imported.filename()) + ": newest below.";
		reportsNoticeWarns = imported.empty();
		if (!imported.empty())
			importEdited = false;
		reportsListing.clear();
		reportsReadAt = -100.0;
		return reportsNotice;
	}

	std::string GUI_RedSquirrelTestsPlace::Progress() const
	{
		return "Static checks · " + std::to_string(done.load()) + " of " + std::to_string(total.load()) + " files";
	}

	void GUI_RedSquirrelTestsPlace::Start()
	{
		if (Running() || root.empty())
			return;
		launched.erase(std::remove_if(launched.begin(), launched.end(), [](TaskId id) { return !TaskActive(id); }), launched.end());
		cancel = false;
		done = 0;
		total = 0;
		running = true;
		std::vector<std::string> picked;
		std::string label;
		if (scope == 1)
		{
			picked = changedFiles ? changedFiles() : std::vector<std::string>();
			label = "Branch " + branch + " · changed files";
		}
		else if (scope == 2)
		{
			picked = { scopePath };
			label = "Path " + scopePath;
		}
		else
			label = "Repository " + repoName;
		const std::vector<std::string> checks(enabled.begin(), enabled.end());
		const std::string base = ToUtf8(root);
		const std::filesystem::path folder = ReportsFolder();
		const bool whole = scope == 0;
		// On the task hub's pool (its threads and priority come from Settings › Performance): the Activity drawer lists the
		// run with its progress, Stop and Pause. The files are listed in the task too: a whole-repository walk takes a while.
		auto listed = std::make_shared<std::vector<std::string>>();
		const std::uint64_t mine = generation->fetch_add(1) + 1;
		std::shared_ptr<std::atomic<std::uint64_t>> current = generation;
		StaticOptions options;
		options.checks = checks;
		options.rules = &rules;   // copied into the task
		options.cancelled = [this] { return cancel.load(); };
		options.progress = [this](int count, int all) { done = count; total = all; };
		task = StartStaticChecksTask(TaskHub::Instance(), "Static checks · " + label, base,
			[base, picked, whole, listed] { *listed = whole || !picked.empty() ? StaticFilesUnder(base, picked) : std::vector<std::string>(); return *listed; },
			std::move(options),
			[this, label, base, folder, listed, whole, mine, current](StaticRun finished)
			{
				if (current->load() != mine)
					return;   // dropped: a newer run or another repository
				auto run = std::make_shared<StaticRun>(std::move(finished));
				run->root = base;
				run->scope = label;
				std::error_code error;
				std::filesystem::create_directories(folder, error);
				std::string problem;
				WriteFileAtomic(folder / ("static-" + Stamp() + ".json"), StaticReportJson(*run), problem, false);
				{
					std::lock_guard<std::mutex> lock(mutex);
					result = run;
					resultFiles = whole ? nullptr : std::shared_ptr<const std::vector<std::string>>(listed);   // what a partial run read, for the baseline
				}
				running = false;
			});
		launched.push_back(task);
	}

	void GUI_RedSquirrelTestsPlace::Export(const StaticRun& run, const std::string& format)
	{
		const std::string text = format == "html" ? StaticReportHtml(run) : format == "md" ? StaticReportMarkdown(run) : format == "sarif" ? StaticReportSarif(run)
			: format == "junit" ? StaticReportJUnit(run) : format == "json" ? StaticReportJson(run) : StaticReportCsv(run);
		const std::string extension = format == "junit" ? "xml" : format == "sarif" ? "sarif" : format;
		std::error_code error;
		std::filesystem::create_directories(ReportsFolder(), error);
		const std::filesystem::path file = ReportsFolder() / ("static-" + Stamp() + "." + extension);
		std::string problem;
		notice = WriteFileAtomic(file, text, problem, false) ? "Saved " + ToUtf8(file) : problem;
		reportsReadAt = -100.0;
		reportsListing.clear();
		if (format == "html")
		{
			std::string failure;
			OpenWithSystem(file, failure);
		}
	}

	void GUI_RedSquirrelTestsPlace::Draw(const RedSquirrelTheme& theme, unsigned int dockTarget)
	{
		if (running.load() && !TaskActive(task))
			running = false;   // stopped while queued: the job never ran, so nothing else would say so
		{
			std::lock_guard<std::mutex> lock(mutex);
			if (result)
			{
				shown = result;
				result.reset();
				shownFiles = resultFiles;
				compared = nullptr;
				reportsReadAt = -100.0;
			}
		}
		testEditor.Keep();   // edits are kept even when the Integration tab is left at once
		// Over the whole work area right of the rail, like the Flows canvas: a page of its own, not a tab in a dock node.
		(void)dockTarget;
		const ImGuiViewport* viewport = ImGui::GetMainViewport();
		ImGui::SetNextWindowPos(viewport->WorkPos, ImGuiCond_Always);
		ImGui::SetNextWindowSize(viewport->WorkSize, ImGuiCond_Always);
		ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(theme.metrics.Scaled(20.0f), theme.metrics.Scaled(12.0f)));
		const ImGuiWindowFlags flags = ImGuiWindowFlags_NoDocking | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoCollapse
			| ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoBringToFrontOnFocus;
		const bool shownNow = ImGui::Begin(ICON_FA_FLASK "  Tests###RedSquirrel/Tests", nullptr, flags);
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
		ImGui::Dummy(ImVec2(0.0f, theme.metrics.Scaled(4.0f)));
		// PR & commit lives under PR › Git now; its engine stays here.
		static const char* const tabs[] = { ICON_FA_MAGNIFYING_GLASS "  Static", ICON_FA_DIAGRAM_PROJECT "  Integration", ICON_FA_FILE_LINES "  Reports" };
		if (tab > 2)
			tab = 0;
		int pickedTab = tab;
		if (SegmentedControl(theme, "##testsTab", tabs, 3, &pickedTab, theme.metrics.Scaled(480.0f)) && pickedTab != tab)
		{
			static const char* const names[] = { "static", "integration", "reports" };
			ChooseVia(uiCall, "tests.tab", { { "tab", names[pickedTab] } }, [&] { tab = pickedTab; });
		}
		ImGui::Dummy(ImVec2(0.0f, theme.metrics.Scaled(10.0f)));
		if (root.empty())
			TextDisabledWrapped("Open a repository to run checks on it.");
		else if (tab == 0)
			DrawStatic(theme);
		else if (tab == 1)
			DrawIntegration(theme);
		else
			DrawReports(theme);
		}
		ImGui::End();
	}

	// The rules the checks follow: built-in, then the team's .redsquirrel/rules.json, then the person's UserData/rules.json.
	void GUI_RedSquirrelTestsPlace::ReloadRules()
	{
		rules = root.empty() ? DefaultRules() : LoadRules(root, UserDataFolder());
		rulesReadAt = ImGui::GetCurrentContext() != nullptr ? ImGui::GetTime() : 0.0;
	}

	void GUI_RedSquirrelTestsPlace::DrawStatic(const RedSquirrelTheme& theme)
	{
		if (ImGui::GetTime() - rulesReadAt > 3.0 && !running.load())
			ReloadRules();   // a rules file edited by hand shows within a few seconds
		ReadGroups();
		if (enabledFromLevel && enabled.empty())
			ApplyGroups();
		PageHeader(theme, ICON_FA_CHECK, "Static checks", "Pick a scope and the groups of checks, then run. Results export to Markdown, SARIF or CSV.");
		BeginSplitPane(theme, "##staticSplit", theme.metrics.Scaled(400.0f));
		const float sideWidth = theme.metrics.Scaled(360.0f);
		(void)sideWidth;
		{
			if (BeginSectionCard(theme, "##staticSetup", "Setup"))
			{
				const float inner = ImGui::GetContentRegionAvail().x;
				SectionLabel(theme, "Scope");
				static const char* const scopes[] = { "Repository", "Branch", "Path" };
				SegmentedControl(theme, "##scope", scopes, 3, &scope, inner);
				ImGui::Spacing();
				if (scope == 0)
					TextDisabledWrapped("Every C and C++ file of %s, without build and third-party folders.", repoName.c_str());
				else if (scope == 1)
				{
					const std::size_t count = changedFiles ? changedFiles().size() : 0;
					if (branch.empty())
						TextDisabledWrapped("No branch checked out.");
					else if (count == 0)
						TextDisabledWrapped("%s: no changed files known yet. Build its review under PR first.", branch.c_str());
					else
						TextDisabledWrapped("%s: %zu changed files.", branch.c_str(), count);
				}
				else
					InputString("##scopePath", scopePath, "a folder or file, e.g. src/planner");
				ImGui::Spacing();
				SectionLabel(theme, "Checks");
				{
					int counts[3] = { 0, 0, 0 };
					for (const Rule& rule : rules.rules)
						if (rule.kind != RuleKind::Pr && rule.enabled)
							++counts[static_cast<int>(RuleGroupOf(rule))];
					static const char* const details[] = { "APACE conventions: PascalCase files, classes and methods, camelCase members, CREATE_THREAD thread functions, the guidelines file.",
						"Your own taste: parentheses around computed returns, descriptive names. Kept for you only.", "Checks Visual Studio does not run: test design, TODO and commented-out code, header guards, size and complexity, float ==, empty catch." };
					for (int index = 0; index < 3; ++index)
					{
						bool on = groupOn[index];
						const std::string title = std::string(RuleGroupName(static_cast<RuleGroup>(index))) + " · " + std::to_string(counts[index]);
						if (SwitchRow(theme, (std::string("##group") + std::to_string(index)).c_str(), title.c_str(), details[index], &on))
						{
							groupOn[index] = on;
							SaveGroups();
							ApplyGroups();
						}
					}
				}
				ImGui::Spacing();
				const bool busy = Running();
				if (busy)
				{
					const float fraction = total.load() > 0 ? static_cast<float>(done.load()) / static_cast<float>(total.load()) : -1.0f;
					ThinProgress(theme, fraction, "");
					TextDisabledWrapped("%s", Progress().c_str());
					if (SecondaryButton(theme, ICON_FA_STOP "  Stop"))
						cancel = true;
				}
				else
				{
					if (PrimaryButton(theme, ICON_FA_PLAY "  Run the checks", !(enabled.empty() || (scope == 2 && scopePath.empty()))))
						Start();
					ImGui::SameLine();
					StateChip(theme, (std::to_string(enabled.size()) + " checks").c_str(), ChipState::Neutral);
				}
				ImGui::Spacing();
				{
					// Where the rules come from, and what was not taken (a damaged file, a bad pattern, loosening a locked rule).
					int team = 0;
					int personal = 0;
					for (const Rule& rule : rules.rules)
					{
						team += rule.source == RuleSource::Team ? 1 : 0;
						personal += rule.source == RuleSource::Personal ? 1 : 0;
					}
					TextDisabledWrapped("Rules: built-in%s%s.", team > 0 ? (", " + std::to_string(team) + " from the team's .redsquirrel/rules.json").c_str() : "",
						personal > 0 ? (", " + std::to_string(personal) + " from your rules.json").c_str() : "");
					for (const std::string& note : rules.notes)
						TextColoredWrapped(ToVec4(theme.Get(Token::Warning)), ICON_FA_TRIANGLE_EXCLAMATION "  %s", note.c_str());
				}
			}
			EndSectionCard();
			ImGui::Dummy(ImVec2(0.0f, theme.metrics.Space(2)));
			int prRules = 0;
			int shownRules = 0;
			for (const Rule& rule : rules.rules)
			{
				prRules += rule.kind == RuleKind::Pr ? 1 : 0;
				shownRules += rule.kind != RuleKind::Pr ? 1 : 0;
			}
			if (BeginSectionCard(theme, "##staticChecks", "Checks", { { std::to_string(enabled.size()) + " of " + std::to_string(shownRules) + " on", ChipState::Neutral } }))
			{
				for (int groupIndex = 0; groupIndex < 3; ++groupIndex)
				{
				if (groupIndex > 0)
					GroupSeparator(theme);
				int inGroup = 0;
				int onInGroup = 0;
				for (const Rule& rule : rules.rules)
					if (rule.kind != RuleKind::Pr && static_cast<int>(RuleGroupOf(rule)) == groupIndex)
					{
						++inGroup;
						onInGroup += enabled.count(rule.id) != 0 ? 1 : 0;
					}
				SectionLabel(theme, (std::string(RuleGroupName(static_cast<RuleGroup>(groupIndex))) + " · " + std::to_string(onInGroup) + " of " + std::to_string(inGroup) + " on").c_str());
				if (!groupOn[groupIndex])
				{
					TextDisabledWrapped("Switched off.");
					continue;
				}
				for (const Rule& rule : rules.rules)
				{
					if (rule.kind == RuleKind::Pr || static_cast<int>(RuleGroupOf(rule)) != groupIndex)
						continue;   // pr rules are checked under PR & commit, not in a static run
					const StaticCheck* check = FindStaticCheck(rule.kind == RuleKind::Static && !rule.check.empty() ? rule.check : rule.id);
					const std::string name = !rule.title.empty() ? rule.title : check != nullptr ? check->name : rule.id;
					ImGui::BeginDisabled(!rule.enabled);
					bool on = rule.enabled && enabled.count(rule.id) != 0;
					if (ImGui::Checkbox((name + "##" + rule.id).c_str(), &on))
					{
						if (on)
							enabled.insert(rule.id);
						else
							enabled.erase(rule.id);
					}
					ImGui::EndDisabled();
					if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
						ImGui::SetTooltip("%s\n%s · L%d · %s · %s%s%s%s", check != nullptr ? check->why.c_str() : rule.message.c_str(), RuleKindName(rule.kind), rule.level,
							rule.severity.c_str(), RuleSourceName(rule.source), rule.locked ? " · locked by the team" : "", rule.enabled ? "" : " · off in the rules",
							rule.citation.Empty() ? "" : ("\nSource: " + rule.citation.Label()).c_str());
					if (rule.kind != RuleKind::Static)
					{
						ImGui::SameLine();
						ImGui::TextColored(ToVec4(theme.Get(Token::TextSecondary)), "%s", RuleKindName(rule.kind));
					}
					if (rule.source != RuleSource::Default)
					{
						ImGui::SameLine();
						ImGui::TextColored(ToVec4(theme.Get(Token::TextMuted)), "%s", rule.source == RuleSource::Team ? "team" : "yours");
					}
					LevelPill(theme, rule.level, true);
				}
				}
				if (prRules > 0)
				{
					ImGui::Spacing();
					TextDisabledWrapped("%d pull request %s: PR & commit runs %s.", prRules, prRules == 1 ? "rule" : "rules", prRules == 1 ? "it" : "them");
				}
				if (!rules.guidelines.empty())
					TextDisabledWrapped("%zu guideline %s (built-in plus team) for the review checklist (PR place) and the packet.", rules.guidelines.size(),
						rules.guidelines.size() == 1 ? "card" : "cards");
			}
			EndSectionCard();
		}
		SplitPaneNext(theme);
		{
			if (shown)
			{
				int errors = 0, warnings = 0, notes = 0;
				for (const StaticFinding& finding : shown->findings)
				{
					const std::string severity = FindingSeverity(finding);
					errors += severity == "error";
					warnings += severity == "warning";
					notes += severity == "note";
				}
				std::vector<HeaderChip> chips = { { std::to_string(shown->findings.size()) + " findings", ChipState::Neutral } };
				if (errors > 0)
					chips.push_back({ std::to_string(errors) + " errors", ChipState::Bad });
				if (warnings > 0)
					chips.push_back({ std::to_string(warnings) + " warnings", ChipState::Warn });
				if (notes > 0)
					chips.push_back({ std::to_string(notes) + " notes", ChipState::Info });
				if (BeginSectionCard(theme, "##staticResults", "Results", chips))
					DrawResults(theme, *shown);
				EndSectionCard();
			}
			else if (BeginSectionCard(theme, "##staticResults", "Results"))
			{
				EmptyState(theme, ICON_FA_CIRCLE_INFO, "No results yet: pick a scope and a level, then run.");
				ImGui::Spacing();
				TextDisabledWrapped("The checks read the syntax tree of each file: no build, no model, nothing leaves this PC. Each run is kept under Reports "
					"and can be exported as HTML, Markdown, SARIF (Visual Studio's Error List), JUnit or CSV.");
			}
			if (!shown)
				EndSectionCard();
		}
		EndSplitPane();
	}

	std::string GUI_RedSquirrelTestsPlace::BaselineBranch() const
	{
		return (branch.empty() ? std::string("default") : branch);
	}

	// The baseline of the checked-out branch, read again when the branch changed or one was saved.
	const Baseline* GUI_RedSquirrelTestsPlace::CurrentBaseline()
	{
		const std::string wanted = repoName + "|" + BaselineBranch();
		if (baselineFor != wanted)
		{
			baselineFor = wanted;
			baseline = LoadBaseline(BaselineFile(ReportsFolder(), BaselineBranch()));
			compared = nullptr;
		}
		return (baseline ? &*baseline : nullptr);
	}

	std::optional<BaselineComparison> GUI_RedSquirrelTestsPlace::LastRunAgainstBaseline()
	{
		const std::shared_ptr<const StaticRun> run = LastRun();
		const Baseline* against = CurrentBaseline();
		if (!run || against == nullptr)
			return std::nullopt;
		if (run != homeRun || homeBaselineFor != baselineFor)
		{
			homeRun = run;
			homeBaselineFor = baselineFor;
			homeComparison = CompareToBaseline(*against, *run);
		}
		return homeComparison;
	}

	std::string GUI_RedSquirrelTestsPlace::SaveAsBaseline()
	{
		if (!shown)
			return "Run the static checks first";
		if (shown->scope.rfind("Repository", 0) != 0 || shown->cancelled)
			return "A baseline is a whole-repository run that finished: run the Repository scope first";
		if (shown->findingKeys.size() != shown->findings.size())
			return "A baseline is made from a run made here (an opened report has no keys of its lines): run the checks again";
		std::string error;
		const Baseline made = MakeBaseline(*shown, repoName, BaselineBranch());
		if (!SaveBaseline(BaselineFile(ReportsFolder(), BaselineBranch()), made, error))
			return error;
		baseline = made;
		homeRun.reset();   // Home compares again with the new baseline
		baselineFor = repoName + "|" + BaselineBranch();
		compared = nullptr;
		baselineFilter = 0;
		notice = "Saved as the baseline of " + BaselineBranch() + ": " + std::to_string(made.entries.size()) + " findings.";
		return {};
	}

	// Findings new since the baseline of a whole-repository run made here; without one every finding counts as new.
	Json GUI_RedSquirrelTestsPlace::ReportAgentArguments(const StaticRun& run) const
	{
		const Baseline* kept = const_cast<GUI_RedSquirrelTestsPlace*>(this)->CurrentBaseline();
		const std::string cacheKey = std::to_string(reinterpret_cast<std::uintptr_t>(&run)) + "|" + run.scope + "|" + run.started + "|" + std::to_string(run.findings.size())
			+ "|" + (kept != nullptr ? kept->created : std::string());
		if (cacheKey == agentReportKey)
			return agentReportArguments;
		Json arguments = { { "kind", "tests_report" }, { "report", StaticReportJson(run) } };
		if (kept != nullptr && run.findingKeys.size() == run.findings.size() && run.scope.rfind("Repository", 0) == 0)
		{
			Json keys = Json::array();
			for (const KeyedFinding& added : CompareToBaseline(*kept, run).added)
				keys.push_back(AgentFindingKey(added.finding));
			arguments["new_findings"] = keys;
			arguments["baseline"] = true;
		}
		agentReportKey = cacheKey;
		agentReportArguments = arguments;
		return arguments;
	}

	Json GUI_RedSquirrelTestsPlace::AgentReportArguments() const
	{
		return (shown ? ReportAgentArguments(*shown) : Json());
	}

	void GUI_RedSquirrelTestsPlace::DrawResults(const RedSquirrelTheme& theme, const StaticRun& run)
	{
		ImGui::TextUnformatted(run.scope.c_str());
		TextDisabledWrapped("%s · %d files · %d lines · %.1f s%s", run.started.c_str(), run.files, run.lines, run.seconds, run.cancelled ? " · stopped early" : "");
		ImGui::Spacing();
		std::map<std::string, int> counts;
		ImGui::Spacing();
		ImGui::TextColored(ToVec4(theme.Get(Token::TextMuted)), "Export");
		ImGui::SameLine();
		const std::pair<const char*, const char*> formats[] = { { "HTML", "html" }, { "Markdown", "md" }, { "SARIF", "sarif" }, { "JUnit", "junit" }, { "CSV", "csv" }, { "JSON", "json" } };
		for (const auto& [label, format] : formats)
		{
			if (ChipButton(theme, label))
				Export(run, format);
			ImGui::SameLine();
		}
		if (ChipButton(theme, ICON_FA_FOLDER_OPEN "  Reports folder"))
		{
			std::string failure;
			std::error_code error;
			std::filesystem::create_directories(ReportsFolder(), error);
			OpenWithSystem(ReportsFolder(), failure);
		}
		ImGui::SameLine();
		{
			const bool whole = run.scope.rfind("Repository", 0) == 0 && !run.cancelled && run.findingKeys.size() == run.findings.size();
			ImGui::BeginDisabled(!whole);
			if (ChipButton(theme, ICON_FA_BOOKMARK "  Save as baseline"))
			{
				const std::string problem = SaveAsBaseline();
				if (!problem.empty())
					notice = problem;
			}
			ImGui::EndDisabled();
			if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
				ImGui::SetTooltip(whole ? "Keep this run as the baseline of %s: later runs say what is new, fixed or unchanged."
					: "Only a whole-repository run that finished can be the baseline (of %s).", BaselineBranch().c_str());
		}
		ImGui::SameLine();
		CopyToAgentButton(theme, "##reportAgent", "report|" + run.scope + "|" + run.started + "|" + std::to_string(run.findings.size()),
			[this, &run] { return ReportAgentArguments(run); });
		if (!notice.empty())
			TextDisabledWrapped("%s", notice.c_str());
		ImGui::Spacing();

		// Against the branch's baseline, when there is one: New, Fixed and Unchanged. Without one nothing changes here.
		const Baseline* kept = CurrentBaseline();
		// Only a run made here: its keys were taken when it read the files, so nothing is read from the working tree now.
		const bool keyed = run.findingKeys.size() == run.findings.size();
		const bool comparable = kept != nullptr && keyed && (run.scope.rfind("Repository", 0) == 0 || shownFiles != nullptr);
		if (comparable && compared != &run)
		{
			comparison = CompareToBaseline(*kept, run, run.scope.rfind("Repository", 0) == 0 ? nullptr : shownFiles.get());
			compared = &run;
		}
		if (comparable)
		{
			static const char* const filters[] = { "All", "New", "Fixed", "Unchanged" };
			SegmentedControl(theme, "##baselineFilter", filters, 4, &baselineFilter, theme.metrics.Scaled(360.0f));
			ImGui::SameLine();
			ImGui::AlignTextToFramePadding();
			TextDisabledWrapped("%s (baseline of %s, %s)", comparison.Summary().c_str(), kept->branch.c_str(), kept->created.c_str());
			ImGui::Spacing();
		}
		else
		{
			baselineFilter = 0;
			if (kept == nullptr)
				TextDisabledWrapped("No baseline for %s yet: Save as baseline after a whole-repository run to see what is new.", BaselineBranch().c_str());
			else if (!keyed)
				TextDisabledWrapped("An opened report is not compared with the baseline: run the checks here to see what is new.");
		}
		if (comparable && baselineFilter == 2)
		{
			SectionTitle(theme, ("Fixed since the baseline · " + std::to_string(comparison.fixed.size())).c_str());
			if (comparison.fixed.empty())
				TextDisabledWrapped("Nothing fixed yet.");
			for (std::size_t index = 0; index < comparison.fixed.size() && index < 500; ++index)
			{
				const BaselineEntry& entry = comparison.fixed[index];
				ImGui::PushID(static_cast<int>(index));
				ImGui::TextColored(ToVec4(theme.Get(Token::Success)), ICON_FA_CHECK);
				ImGui::SameLine();
				const std::string where = entry.path + ":" + std::to_string(entry.line);
				if (ImGui::SmallButton(where.c_str()) && openFile)
					openFile(entry.path, entry.line);
				ImGui::SameLine();
				ImGui::TextColored(ToVec4(theme.Get(Token::TextMuted)), "%s · %s", CheckName(run, entry.check).c_str(), entry.message.c_str());
				ImGui::PopID();
			}
			return;
		}
		// The findings the filter keeps (all of them without a baseline or with All).
		std::vector<const StaticFinding*> keptRows;
		if (comparable && baselineFilter == 1)
			for (const KeyedFinding& keyed : comparison.added)
				keptRows.push_back(&keyed.finding);
		else if (comparable && baselineFilter == 3)
			for (const KeyedFinding& keyed : comparison.unchanged)
				keptRows.push_back(&keyed.finding);
		else
			for (const StaticFinding& finding : run.findings)
				keptRows.push_back(&finding);
		counts.clear();
		for (const StaticFinding* finding : keptRows)
			++counts[finding->check];

		// By check: a bar each, longest first; a click shows that check alone.
		SectionTitle(theme, "By check");
		std::vector<std::pair<std::string, int>> order(counts.begin(), counts.end());
		std::sort(order.begin(), order.end(), [](const auto& a, const auto& b) { return a.second > b.second; });
		const int most = order.empty() ? 1 : order.front().second;
		const float barSpace = (std::max)(theme.metrics.Scaled(120.0f), ImGui::GetContentRegionAvail().x - theme.metrics.Scaled(330.0f));
		for (const auto& [id, count] : order)
		{
			const std::string name = CheckName(run, id);
			const ImVec2 at = ImGui::GetCursorScreenPos();
			const float rowHeight = ImGui::GetTextLineHeightWithSpacing();
			if (ImGui::InvisibleButton((name + "##bar").c_str(), ImVec2(ImGui::GetContentRegionAvail().x, rowHeight)))
				filter = filter == id ? std::string() : id;
			ImDrawList* list = ImGui::GetWindowDrawList();
			if (filter == id || ImGui::IsItemHovered())
				list->AddRectFilled(at, ImVec2(at.x + ImGui::GetContentRegionAvail().x, at.y + rowHeight), ToU32(theme.Get(Token::Surface2)), theme.metrics.Scaled(4.0f));
			const float x = at.x + theme.metrics.Scaled(260.0f);
			DrawFittedText(list, ImVec2(at.x + 6.0f, at.y + 2.0f), ImVec2(x - 8.0f, at.y + rowHeight), name, ToU32(theme.Get(Token::Text)));
			const float width = barSpace * static_cast<float>(count) / static_cast<float>(most);
			list->AddRectFilled(ImVec2(x, at.y + rowHeight * 0.3f), ImVec2(x + (std::max)(2.0f, width), at.y + rowHeight * 0.75f),
				ToU32(theme.Get(Tone(CheckSeverity(run, id)))), 3.0f);
			const std::string number = std::to_string(count);
			list->AddText(ImVec2(x + width + 8.0f, at.y + 2.0f), ToU32(theme.Get(Token::TextMuted)), number.c_str());
		}
		ImGui::Spacing();
		SectionTitle(theme, filter.empty() ? "Findings" : ("Findings · " + CheckName(run, filter)).c_str());
		std::vector<const StaticFinding*> rows;
		for (const StaticFinding* finding : keptRows)
			if (filter.empty() || finding->check == filter)
				rows.push_back(finding);
		if (rows.empty())
			TextDisabledWrapped(keptRows.empty() ? (baselineFilter == 1 ? "Nothing new since the baseline." : "Nothing found.") : "None for this check.");
		// The level of a finding is its rule's; a finding of a check without a rule takes it from its severity.
		const auto levelOf = [this](const StaticFinding& finding)
		{
			for (const Rule& rule : rules.rules)
				if (rule.id == finding.check || rule.check == finding.check)
					return rule.level;
			const std::string severity = FindingSeverity(finding);
			return (severity == "error" ? 0 : severity == "warning" ? 1 : 2);
		};
		ImGuiListClipper clipper;
		clipper.Begin(static_cast<int>(rows.size()));
		while (clipper.Step())
			for (int index = clipper.DisplayStart; index < clipper.DisplayEnd; ++index)
			{
				const StaticFinding& finding = *rows[static_cast<std::size_t>(index)];
				ImGui::PushID(index);
				LevelPill(theme, levelOf(finding));
				ImGui::SameLine();
				const std::string where = finding.path + ":" + std::to_string(finding.line);
				if (ImGui::SmallButton(where.c_str()) && openFile)
					openFile(finding.path, finding.line);
				ImGui::SameLine();
				if (!finding.symbol.empty())
				{
					ImGui::TextColored(ToVec4(theme.Get(Token::TextSecondary)), "%s", finding.symbol.c_str());
					ImGui::SameLine();
				}
				ImGui::TextUnformatted(finding.message.c_str());
				if (!finding.citation.Empty())
				{
					ImGui::SameLine();
					CitationLink(theme, finding.citation, std::to_string(index));
				}
				ImGui::SameLine();
				CopyToAgentButton(theme, "##findingAgent", "finding|" + AgentFindingKey(finding) + "|" + run.started,
					[&run, &finding] { return FindingAgentArguments(run, finding); }, true);
				GroupSeparator(theme, true);
				ImGui::PopID();
			}
	}

	void GUI_RedSquirrelTestsPlace::DrawIntegration(const RedSquirrelTheme& theme)
	{
		// The suites as flows on stub data until the Test nodes and the hook's verb catalogue exist.
		InfoBanner(theme, ChipState::Info, "Demo data: Integration is not connected yet");
		ImGui::Dummy(ImVec2(0.0f, theme.metrics.Space(2)));
		testEditor.Draw(theme);
	}

	void GUI_RedSquirrelTestsPlace::RefreshReports()
	{
		// The folder's list as index.json has it (newest first), read again only when the folder changed.
		std::string listing;
		std::error_code error;
		for (std::filesystem::directory_iterator it(ReportsFolder(), error), end; !error && it != end; it.increment(error))
			if (it->is_regular_file(error) && it->path().filename() != "index.json")
				listing += ToUtf8(it->path().filename()) + ":" + std::to_string(it->file_size(error)) + ";";
		if (listing == reportsListing)
			return;
		reportsListing = listing;
		reportIndex = ReportIndexDocument(ReportsFolder(), repoName).value("reports", Json::array());
		if (!listing.empty())
			WriteReportIndex(ReportsFolder(), repoName);
		// Until a path is typed, the import field offers the newest JSON exported here, so it can be read back at once.
		if (!importEdited)
		{
			importPath.clear();
			for (const Json& entry : reportIndex)
			{
				const std::string file = entry.value("file", std::string());
				if (!entry.value("imported", false) && entry.value("kind", std::string()) != "export")
				{
					importPath = ToUtf8(ReportsFolder() / FromUtf8(file));
					break;
				}
			}
		}
	}

	void GUI_RedSquirrelTestsPlace::DrawPacket(const RedSquirrelTheme& theme)
	{
		// A packet opened from Reports, read-only: what was copied to Copilot or Claude, as it was.
		const Json& packet = *shownPacket;
		if (SecondaryButton(theme, ICON_FA_ARROW_LEFT "  All reports"))
		{
			shownPacket.reset();
			return;
		}
		ImGui::Dummy(ImVec2(0.0f, theme.metrics.Space(1)));
		PageHeader(theme, ICON_FA_BOX_OPEN, ("Packet \xC2\xB7 " + packet.value("flow", std::string()) + " \xC2\xB7 " + packet.value("branch", std::string())).c_str(),
			(packet.value("made", std::string()) + " \xC2\xB7 against " + packet.value("base", std::string("the base")) + " \xC2\xB7 read-only \xC2\xB7 " + shownPacketFile).c_str());
		if (SecondaryButton(theme, ICON_FA_COPY "  Copy the packet"))
			ImGui::SetClipboardText(PacketMarkdownText(packet).c_str());
		ImGui::Dummy(ImVec2(0.0f, theme.metrics.Space(2)));
		if (ImGui::BeginChild("##packetView", ImVec2(0.0f, 0.0f)))
		{
			const auto block = [&](const char* id, const std::string& title, const std::string& text, Token tone, bool markdown = false)
			{
				(void)tone;
				if (BeginSectionCard(theme, id, title.c_str()))
				{
					if (markdown)
						DrawMarkdown(theme, ParseMarkdown(text), ImGui::GetContentRegionAvail().x, nullptr);
					else
					{
						ImGui::PushTextWrapPos(0.0f);
						ImGui::TextUnformatted(text.c_str());
						ImGui::PopTextWrapPos();
					}
				}
				EndSectionCard();
				ImGui::Dummy(ImVec2(0.0f, theme.metrics.Space(2)));
			};
			block("##packetHeaderView", ICON_FA_ARROW_UP "  Header prompt", packet.value("header", std::string()), Token::Accent);
			int index = 0;
			for (const Json& section : packet.value("sections", Json::array()))
			{
				ImGui::PushID(index++);
				block("##packetSectionView", section.value("title", std::string()), section.value("markdown", std::string()), Token::Text, true);
				ImGui::PopID();
			}
			block("##packetFooterView", ICON_FA_ARROW_DOWN "  Footer prompt", packet.value("footer", std::string()), Token::Accent);
		}
		ImGui::EndChild();
	}

	void GUI_RedSquirrelTestsPlace::DrawReports(const RedSquirrelTheme& theme)
	{
		if (shownPacket)
		{
			DrawPacket(theme);
			return;
		}
		// Twice a second: only the folder's names and sizes are read; the files only when those changed.
		if (ImGui::GetTime() - reportsReadAt > 0.5)
		{
			reportsReadAt = ImGui::GetTime();
			RefreshReports();
		}
		PageHeader(theme, ICON_FA_FILE_LINES, "Reports", ("Every report made for " + repoName + ", newest first: the runs and packets to open again, and the files exported from them. "
			"index.json lists them (rs schema get report-index).").c_str());
		// Import a report: a static report or packet JSON from anywhere (another PC, a colleague, an agent).
		BeginSectionCard(theme, "##reportImport", "Import a report");
		const float buttonWidth = theme.metrics.Scaled(120.0f);
		ImGui::PushItemWidth(ImGui::GetContentRegionAvail().x - buttonWidth);
		{
			char buffer[1024];
			const std::size_t length = (std::min)(importPath.size(), sizeof(buffer) - 1);
			std::copy_n(importPath.data(), length, buffer);
			buffer[length] = '\0';
			if (ImGui::InputTextWithHint("##importReport", "the full path of a static report or packet JSON", buffer, sizeof(buffer)))
			{
				importPath = buffer;
				importEdited = true;
			}
		}
		ImGui::PopItemWidth();
		ImGui::SameLine();
		ImGui::BeginDisabled(importPath.empty());
		if (PrimaryButton(theme, ICON_FA_FILE_IMPORT "  Import", !importPath.empty()))
		{
			std::string path = importPath;
			if (path.size() > 1 && path.front() == '"' && path.back() == '"')
				path = path.substr(1, path.size() - 2);   // pasted from Explorer's Copy as path
			ImportReport(path);
		}
		ImGui::EndDisabled();
		if (!reportsNotice.empty())
			TextColoredWrapped(ToVec4(theme.Get(reportsNoticeWarns ? Token::Warning : Token::Success)), "%s", reportsNotice.c_str());
		EndSectionCard();
		ImGui::Dummy(ImVec2(0.0f, theme.metrics.Space(2)));
		BeginSectionCard(theme, "##reportList", "Reports", { HeaderChip{ std::to_string(reportIndex.size()), reportIndex.empty() ? ChipState::Neutral : ChipState::Info } });
		if (reportIndex.empty())
			EmptyState(theme, ICON_FA_FILE_LINES, "None yet. Run the static checks to make the first, or import one.");
		bool firstReport = true;
		for (const Json& entry : reportIndex)
		{
			if (!firstReport)
				GroupSeparator(theme, true);
			firstReport = false;
			const std::string name = entry.value("file", std::string());
			const std::filesystem::path file = ReportsFolder() / FromUtf8(name);
			const std::string kind = entry.value("kind", std::string());
			const bool imported = entry.value("imported", false);
			ImGui::PushID(name.c_str());
			{
				const std::string mark = imported ? "  ·  imported" : "";
				if (kind == "static" || kind == "packet")
				{
					const char* icon = kind == "static" ? ICON_FA_MAGNIFYING_GLASS : ICON_FA_BOX_OPEN;
					ImGui::AlignTextToFramePadding();
					ImGui::TextUnformatted((std::string(icon) + "  " + entry.value("title", name) + mark).c_str());
					if (kind == "static")
						TextDisabledWrapped("Static · %s · %d findings", entry.value("made", std::string()).c_str(), entry.value("findings", 0));
					else
						TextDisabledWrapped("Packet · %s · opens read-only", entry.value("made", std::string()).c_str());
					// Imported ones say so on the button too, so each can be told apart (and picked by a script).
					const std::string openLabel = std::string(imported ? "Open imported " : "Open ") + (kind == "static" ? "run" : "packet");
					if (SecondaryButton(theme, kind == "static" && !imported ? "Open" : openLabel.c_str()))
					{
						std::ifstream stream(file, std::ios::binary);
						std::ostringstream text;
						text << stream.rdbuf();
						auto loaded = std::make_shared<StaticRun>();
						Json packet;
						if (kind == "static" && StaticRunFromJson(text.str(), *loaded))
						{
							shown = loaded;
							shownFiles = nullptr;
							compared = nullptr;
							filter.clear();
							notice = "Opened " + name;
							tab = 0;
						}
						else if (kind == "packet" && PacketFromJson(text.str(), packet))
						{
							shownPacket = std::make_shared<Json>(packet);
							shownPacketFile = name;
						}
					}
				}
				else
				{
					ImGui::AlignTextToFramePadding();
					ImGui::TextUnformatted((ICON_FA_FILE_EXPORT "  " + name + mark).c_str());
					TextDisabledWrapped("Exported %s", ToUtf8(file.extension()).c_str() + (file.has_extension() ? 1 : 0));
					if (SecondaryButton(theme, "Open with the system"))
					{
						std::string failure;
						OpenWithSystem(file, failure);
					}
				}
			}
			ImGui::PopID();
		}
		EndSectionCard();
	}

	bool GUI_RedSquirrelTestsPlace::PrCheckRunning() const
	{
		return (prRunning.load() && TaskActive(prTask));
	}

	void GUI_RedSquirrelTestsPlace::DropPrCheck()
	{
		prGeneration->fetch_add(1);
		if (prTask != 0)
			TaskHub::Instance().Cancel(prTask);
		prRunning = false;
		std::lock_guard<std::mutex> lock(mutex);
		prResult.reset();
	}

	void GUI_RedSquirrelTestsPlace::CancelPrCheck()
	{
		DropPrCheck();
		prNotice = "Stopped.";
	}

	void GUI_RedSquirrelTestsPlace::ReadPrBases()
	{
		prBasesFor = ToUtf8(root) + "|" + branch;
		prBases = root.empty() ? std::vector<BaseCandidate>() : FindBaseCandidates(root);
		const bool stillThere = std::any_of(prBases.begin(), prBases.end(), [this](const BaseCandidate& candidate) { return candidate.name == prBase; });
		if (!stillThere)
			prBase = PickBase(prBases);
	}

	std::string GUI_RedSquirrelTestsPlace::RunPrCheck(const std::string& range, const std::string& base)
	{
		if (root.empty())
			return "Open a repository first";
		if (PrCheckRunning())
			return "The pull request checks are running";
		prRange = range;
		if (!base.empty())
			prBase = base;
		prNotice.clear();
		ReloadRules();
		launched.erase(std::remove_if(launched.begin(), launched.end(), [](TaskId id) { return !TaskActive(id); }), launched.end());
		const std::uint64_t mine = prGeneration->fetch_add(1) + 1;
		std::shared_ptr<std::atomic<std::uint64_t>> current = prGeneration;
		prRunning = true;
		// git is asked on the shared pool: a big range must not stop the window, and Stop or a new repository drops it.
		prTask = TaskHub::Instance().Submit("PR checks · " + (range.empty() ? std::string("this branch") : range), TaskKind::Git,
			[this, folder = root, wanted = range, chosen = prBase, ruleSet = rules, mine, current](TaskContext& task)
		{
			const auto publish = [&](std::shared_ptr<const PrCheckOutcome> outcome)
			{
				std::lock_guard<std::mutex> lock(mutex);
				if (current->load() != mine)
					return;   // dropped meanwhile: a late answer changes nothing
				prResult = std::move(outcome);
				prRunning = false;
			};
			auto outcome = std::make_shared<PrCheckOutcome>();
			std::string text = wanted;
			if (text.empty() && !chosen.empty())
				text = chosen + "..HEAD";   // the base picked in the dropdown; else ReadGitRange finds one
			if (task.Cancelled() || current->load() != mine)
				return;
			const PrGitRange read = ReadGitRange(folder, text);
			if (task.Cancelled() || current->load() != mine)
				return;
			if (!read.error.empty())
			{
				outcome->error = read.error;
				publish(outcome);
				return;
			}
			outcome->notes = ruleSet.notes;
			outcome->notes.insert(outcome->notes.end(), read.notes.begin(), read.notes.end());
			// No pull request data here (the PR place has the Azure DevOps copy): pr-description says it was not checked.
			const std::vector<StaticFinding> findings = CheckPullRequest({}, read.commits, read.diff, ruleSet, read.branch, 3, &outcome->notes, &read.paths);
			outcome->run = PrCheckRun("Pull request checks " + read.base + ".." + read.head, findings, ruleSet);
			outcome->run.root = ToUtf8(folder);
			const std::time_t now = std::time(nullptr);
			std::tm local{};
#ifdef _WIN32
			localtime_s(&local, &now);
#else
			localtime_r(&now, &local);
#endif
			char started[32];
			std::strftime(started, sizeof(started), "%Y-%m-%d %H:%M", &local);
			outcome->run.started = started;
			outcome->commits = static_cast<int>(read.commits.size());
			if (outcome->run.checks.empty())
				outcome->notes.push_back("No pull request rules yet: add rules of kind \"pr\" to .redsquirrel/rules.json (docs/rules/Guidelines.md).");
			publish(outcome);
		});
		launched.push_back(prTask);
		return {};
	}

	std::string GUI_RedSquirrelTestsPlace::ExportPrCheck(const std::string& format)
	{
		if (!HasPrCheck())
			return "Check a range of commits first";
		const StaticRun& run = prShown->run;
		const std::string text = format == "sarif" ? StaticReportSarif(run) : format == "json" ? StaticReportJson(run) : StaticReportMarkdown(run);
		const std::string extension = format == "sarif" || format == "json" ? format : "md";
		std::error_code error;
		std::filesystem::create_directories(ReportsFolder(), error);
		// Two exports in the same second get -2, -3 ...: one never replaces the other.
		const std::string stamp = Stamp();
		std::filesystem::path file = ReportsFolder() / ("prcheck-" + stamp + "." + extension);
		for (int number = 2; std::filesystem::exists(file, error) && number < 1000; ++number)
			file = ReportsFolder() / ("prcheck-" + stamp + "-" + std::to_string(number) + "." + extension);
		std::string problem;
		prNotice = WriteFileAtomic(file, text, problem, false) ? "Saved " + ToUtf8(file) : "Could not save the report: " + problem;
		return prNotice;
	}

	void GUI_RedSquirrelTestsPlace::DrawPullRequest(const RedSquirrelTheme& theme)
	{
		{
			std::lock_guard<std::mutex> lock(mutex);
			if (prResult)
				prShown = std::exchange(prResult, nullptr);
		}
		if (prRunning.load() && !TaskActive(prTask))
			prRunning = false;   // cancelled while queued: the job never ran
		if (prRulesWatch.Changed(root) && !PrCheckRunning())
			ReloadRules();   // only when a rules file changed
		// The header sits on top of the page across the full width; the columns (base and rules, result) follow below it.
		if (prShown == nullptr)
			PageHeader(theme, ICON_FA_CODE_PULL_REQUEST, "PR & commit", "The team's pull request rules on a range of commits: commit subjects, a linked work item, tests next to source changes, "
				"the branch name and what the diff must not add. From git only: nothing is fetched and nothing leaves this PC.");
		else if (!prShown->error.empty())
			PageHeader(theme, ICON_FA_CODE_PULL_REQUEST, "PR & commit", "The team's pull request rules on a range of commits.");
		else
		{
			const StaticRun& shownRun = prShown->run;
			int shownErrors = 0;
			for (const StaticFinding& finding : shownRun.findings)
				shownErrors += FindingSeverity(finding) == "error" ? 1 : 0;
			char summary[256];
			std::snprintf(summary, sizeof(summary), "%s \xC2\xB7 %d commits \xC2\xB7 %d rules \xC2\xB7 %zu findings \xC2\xB7 %d errors", shownRun.started.c_str(), prShown->commits,
				static_cast<int>(shownRun.checks.size()), shownRun.findings.size(), shownErrors);
			PageHeader(theme, ICON_FA_CODE_PULL_REQUEST, shownRun.scope.c_str(), summary);
		}
		const float sideWidth = theme.metrics.Scaled(360.0f);
		if (ImGui::BeginChild("##prCheckSide", ImVec2(sideWidth, 0.0f)))
		{
			// The base: found from the upstream, origin/HEAD and the main branch names; the dropdown changes it.
			if (prBasesFor != ToUtf8(root) + "|" + branch)
				ReadPrBases();
			BeginSectionCard(theme, "##prBaseCard", "Base and range");
			SectionLabel(theme, "Base");
			const auto label = [](const BaseCandidate& candidate)
			{
				return (candidate.name + "  \xC2\xB7  " + candidate.why + ", " + std::to_string(candidate.commits) + (candidate.commits == 1 ? " commit" : " commits"));
			};
			std::string preview = prBase.empty() ? std::string("No main branch found") : prBase;
			for (const BaseCandidate& candidate : prBases)
				if (candidate.name == prBase)
					preview = label(candidate);
			ImGui::SetNextItemWidth(-1.0f);
			if (ImGui::BeginCombo("##prBase", preview.c_str()))
			{
				for (const BaseCandidate& candidate : prBases)
					if (ImGui::Selectable((label(candidate) + "##" + candidate.name).c_str(), candidate.name == prBase))
					{
						prBase = candidate.name;
						if (prBaseChanged)
							prBaseChanged(prBase);
					}
				if (prBases.empty())
					ImGui::TextDisabled("No upstream, origin/HEAD, main, master or develop here.");
				ImGui::EndCombo();
			}
			if (SecondaryButton(theme, ICON_FA_ROTATE "  Refresh##prBases"))
				ReadPrBases();
			if (prBases.empty())
				TextDisabledWrapped("No main branch to compare with: type the range below, e.g. trunk..HEAD.");
			GroupSeparator(theme);
			SectionLabel(theme, "Range");
			InputString("##prRange", prRange, "base..head");
			TextDisabledWrapped("Empty: this branch against the base above.");
			ImGui::Dummy(ImVec2(0.0f, theme.metrics.Space(1)));
			if (PrCheckRunning())
			{
				TextDisabledWrapped(ICON_FA_SPINNER "  Reading the commits and the diff...");
				if (SecondaryButton(theme, ICON_FA_STOP "  Cancel##prCheckCancel"))
					CancelPrCheck();
			}
			else if (PrimaryButton(theme, ICON_FA_PLAY "  Check the commits##prCheckRun"))
				prNotice = RunPrCheck(prRange);
			EndSectionCard();
			ImGui::Dummy(ImVec2(0.0f, theme.metrics.Space(2)));
			const std::vector<std::string> ids = PrChecksUpTo(rules);
			BeginSectionCard(theme, "##prRulesCard", "Pull request rules", { HeaderChip{ std::to_string(ids.size()), ids.empty() ? ChipState::Neutral : ChipState::Info } });
			if (ids.empty())
				TextDisabledWrapped("None yet. Add rules of kind \"pr\" to the team's .redsquirrel/rules.json: commit format, a linked work item, tests "
					"with the sources, the branch name, what the diff must not add (docs/rules/Guidelines.md).");
			for (const std::string& id : ids)
			{
				const Rule* rule = rules.Find(id);
				if (rule == nullptr)
					continue;
				ImGui::PushID(id.c_str());
				ImGui::TextColored(ToVec4(theme.Get(Tone(rule->severity))), ICON_FA_CIRCLE);
				ImGui::SameLine();
				ImGui::PushTextWrapPos(0.0f);   // a long title wraps inside the card, under its first line
				ImGui::TextUnformatted(rule->title.c_str());
				ImGui::PopTextWrapPos();
				ImGui::Indent(theme.metrics.Scaled(20.0f));
				ImGui::TextColored(ToVec4(theme.Get(Token::TextSecondary)), "%s", (rule->check.empty() ? rule->id : rule->check).c_str());
				ImGui::Unindent(theme.metrics.Scaled(20.0f));
				if (!rule->citation.Empty())
				{
					ImGui::Indent(theme.metrics.Scaled(20.0f));
					CitationLink(theme, rule->citation, "rule");
					ImGui::Unindent(theme.metrics.Scaled(20.0f));
				}
				ImGui::PopID();
			}
			for (const std::string& note : rules.notes)
				TextColoredWrapped(ToVec4(theme.Get(Token::Warning)), ICON_FA_TRIANGLE_EXCLAMATION "  %s", note.c_str());
			EndSectionCard();
		}
		ImGui::Dummy(ImVec2(0.0f, 1.0f));
		ImGui::EndChild();
		ImGui::SameLine(0.0f, theme.metrics.Scaled(18.0f));
		if (!ImGui::BeginChild("##prCheckMain", ImVec2(0.0f, 0.0f)))
		{
			ImGui::Dummy(ImVec2(0.0f, 1.0f));
		ImGui::EndChild();
			return;
		}
		if (prShown == nullptr)
		{
			if (!prNotice.empty())
				TextDisabledWrapped("%s", prNotice.c_str());
			ImGui::Dummy(ImVec2(0.0f, 1.0f));
		ImGui::EndChild();
			return;
		}
		if (!prShown->error.empty())
		{
			InfoBanner(theme, ChipState::Bad, prShown->error.c_str());
			ImGui::Dummy(ImVec2(0.0f, 1.0f));
		ImGui::EndChild();
			return;
		}
		const StaticRun& run = prShown->run;
		int errors = 0;
		for (const StaticFinding& finding : run.findings)
			errors += FindingSeverity(finding) == "error" ? 1 : 0;
		BeginSectionCard(theme, "##prExportCard", "Export");
		const std::pair<const char*, const char*> formats[] = { { "Markdown##prExportMd", "md" }, { "SARIF##prExportSarif", "sarif" }, { "JSON##prExportJson", "json" } };
		bool firstFormat = true;
		for (const auto& [label, format] : formats)
		{
			if (!firstFormat)
				ImGui::SameLine();
			firstFormat = false;
			if (SecondaryButton(theme, label))
				ExportPrCheck(format);
		}
		if (!prNotice.empty())
			TextDisabledWrapped("%s", prNotice.c_str());
		for (const std::string& note : prShown->notes)
			TextDisabledWrapped(ICON_FA_CIRCLE_INFO "  %s", note.c_str());
		EndSectionCard();
		ImGui::Dummy(ImVec2(0.0f, theme.metrics.Space(2)));
		BeginSectionCard(theme, "##prFindingsCard", "Findings", { HeaderChip{ std::to_string(run.findings.size()), run.findings.empty() ? ChipState::Ok : errors > 0 ? ChipState::Bad : ChipState::Warn } });
		if (run.findings.empty())
			EmptyState(theme, ICON_FA_CHECK, run.checks.empty() ? "No pull request rules ran." : "Nothing found: the commits follow the rules.");
		for (std::size_t index = 0; index < run.findings.size(); ++index)
		{
			const StaticFinding& finding = run.findings[index];
			ImGui::PushID(static_cast<int>(index));
			ImGui::TextColored(ToVec4(theme.Get(Tone(FindingSeverity(finding)))), ICON_FA_CIRCLE);
			ImGui::SameLine();
			if (!finding.path.empty())
			{
				const std::string where = finding.path + ":" + std::to_string(finding.line);
				if (ImGui::SmallButton(where.c_str()) && openFile)
					openFile(finding.path, finding.line);
				ImGui::SameLine();
			}
			else if (!finding.symbol.empty())
			{
				ImGui::TextColored(ToVec4(theme.Get(Token::TextSecondary)), "%s", finding.symbol.c_str());
				ImGui::SameLine();
			}
			ImGui::TextColored(ToVec4(theme.Get(Token::TextMuted)), "%s", CheckName(run, finding.check).c_str());
			ImGui::SameLine();
			ImGui::TextUnformatted(finding.message.c_str());
			if (!finding.citation.Empty())
			{
				ImGui::SameLine();
				CitationLink(theme, finding.citation, std::to_string(index));
			}
			if (!finding.path.empty())
			{
				ImGui::SameLine();
				CopyToAgentButton(theme, "##prFindingAgent", "prfinding|" + AgentFindingKey(finding) + "|" + run.started,
					[&run, &finding] { return FindingAgentArguments(run, finding); }, true);
			}
			ImGui::PopID();
		}
		EndSectionCard();
		ImGui::Dummy(ImVec2(0.0f, 1.0f));
		ImGui::EndChild();
	}
}

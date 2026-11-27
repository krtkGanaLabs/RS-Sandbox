#include "GUI_RedSquirrelMainWindow.h"
#include "GUI_RedSquirrelAgentBranch.h"
#include "GUI_RedSquirrelJobs.h"
#include "GUI_RedSquirrelHomeScreen.h"
#include "GUI_RedSquirrelAgentCopy.h"
#include "GUI_RedSquirrelAgentSend.h"
#include "GUI_RedSquirrelGuideMe.h"
#include "RedSquirrelFocusHub.h"
#include "RedSquirrelLog.h"
#include "RedSquirrelSlowScope.h"
#include "RedSquirrelUiBackground.h"

#include <algorithm>
#include <filesystem>
#include <cstdlib>

#include "RedSquirrelTaskHub.h"
#include <array>

#include "RedSquirrelGuidelines.h"
#include "RedSquirrelPaths.h"
#include "RedSquirrelAnswerEval.h"
#include "RedSquirrelReviewEval.h"
#include "GUI_RedSquirrelReviewEval.h"
#include "RedSquirrelFakeLlama.h"
#include "RedSquirrelLocalModelManager.h"
#include <charconv>
#include <fstream>

// The UI actions: every important button as a tool with a stable id (RedSquirrelUiActions.h). The buttons call
// OpenPlace / RunUiAction themselves where they can, so a click and a tool call take the same path. The
// tools (ui_actions, ui_do, ui_state, ui_wait_for) and the script runner's `do` step reach them through the hub.
namespace redsquirrel
{
	namespace
	{
		struct PlaceName
		{
			const char* name;
			int place;   // ShowPlace's number; -1 ask, -2 settings
		};
		constexpr std::array<PlaceName, 10> kPlaces = { { { "home", 4 }, { "ask", -1 }, { "code", 0 }, { "pr", 1 }, { "git", 7 }, { "tests", 6 }, { "jobs", 8 }, { "flows", 5 },
			{ "memory", 2 }, { "settings", -2 } } };
		const std::vector<std::string> kPlaceChoices = { "home", "ask", "code", "pr", "git", "tests", "jobs", "flows", "memory", "settings",
#ifdef REDSQUIRREL_WITH_APACE_LINK
			"apace",   // only in a build with the APACE link
#endif
		};
		const std::vector<std::string> kSectionChoices = { "atlas", "walkthrough", "code", "survey", "wiki" };
		// Settings pages by name; the number is the page the Settings window keeps.
		constexpr std::array<std::pair<const char*, int>, 12> kSettingsPages = { { { "models", 0 }, { "connections", 1 }, { "local_model", 2 }, { "changes", 3 },
			{ "appearance", 4 }, { "usage", 5 }, { "mode", 6 }, { "performance", 7 }, { "data", 8 }, { "agents", 9 }, { "run_apace", 10 }, { "about", 11 } } };

		std::string Text(const Json& arguments, const char* name)
		{
			return (arguments.contains(name) && arguments[name].is_string() ? arguments[name].get<std::string>() : std::string());
		}

		std::string Lower(std::string text)
		{
			std::transform(text.begin(), text.end(), text.begin(), [](unsigned char letter) { return static_cast<char>(std::tolower(letter)); });
			return text;
		}

		std::vector<std::string> Names(const auto& table)
		{
			std::vector<std::string> names;
			for (const auto& entry : table)
				names.push_back(entry.first);
			return names;
		}

		int IndexOf(const std::vector<std::string>& choices, const std::string& value)
		{
			const auto found = std::find(choices.begin(), choices.end(), value);
			return (found == choices.end() ? -1 : static_cast<int>(found - choices.begin()));
		}
	}

	std::string GUI_RedSquirrelMainWindow::CurrentPlace() const
	{
		const bool separate = SeparateChat() && RedSquirrelCapabilities::ChatPanel();
		if (showHome && homeActive)
			return "home";
		if (settings.IsOpen() && frontPanel == 3)
			return "settings";
		if ((frontPanel == 5 || flowsInCentre) && showFlows)
			return "flows";
		if (frontPanel == 6)
			return "tests";
#ifdef REDSQUIRREL_WITH_APACE_LINK
		if (frontPanel == 9)
			return "apace";
#endif
		if (frontPanel == 8)
			return "jobs";
		if (frontPanel == 7)
			return "git";
		if (frontPanel == 0)
			return (separate && chatFront ? "ask" : "code");
		return (frontPanel == 1 ? "pr" : "memory");
	}

	// The rail's buttons and place.open.
	bool GUI_RedSquirrelMainWindow::OpenPlace(const std::string& name)
	{
		if (name == "ask")
		{
			if (!(SeparateChat() && RedSquirrelCapabilities::ChatPanel()))
				return false;
			ShowChatView();
			return true;
		}
		if (name == "settings")
		{
			settings.Open();
			return true;
		}
#ifdef REDSQUIRREL_WITH_APACE_LINK
		if (name == "apace")
		{
			ShowPlace(9);
			return true;
		}
#endif
		for (const PlaceName& place : kPlaces)
			if (name == place.name && place.place >= 0)
			{
				ShowPlace(place.place);
				return true;
			}
		return false;
	}

	UiActionResult GUI_RedSquirrelMainWindow::RunUiAction(const std::string& id, const Json& arguments)
	{
		return bridge.Session().UiActions().RunNow(id, arguments, { true, true });   // a click is a person
	}

	// A script's do (a person) and refuse (an AI caller with no approval).
	std::pair<bool, std::string> GUI_RedSquirrelMainWindow::RunScriptAction(const std::string& id, const std::vector<std::pair<std::string, std::string>>& arguments, bool person)
	{
		Json given = Json::object();
		for (const auto& [name, value] : arguments)
			given[name] = value;
		const UiActionResult result = bridge.Session().UiActions().RunNow(id, given, { person, person });
		return { result.ok, result.text };
	}

	Json GUI_RedSquirrelMainWindow::UiStateJson()
	{
		static const char* const sectionNames[] = { "atlas", "walkthrough", "code", "survey", "wiki" };
		const std::string place = CurrentPlace();
		const WorkSession& session = sessions.Active();
		// "branch" is the branch the app is about: the focused branch (or the focused pull request's source), else the checked-out one.
		const FocusData focusNow = RedSquirrelFocusHub::Instance().Snapshot();
		const std::string focusedBranch = focusNow.kind == FocusKind::Repo ? std::string() : focusNow.branch;
		Json state = { { "place", place }, { "session", { { "id", session.id }, { "name", session.name } } }, { "repository", navigator.RepositoryId() },
			{ "branch", focusedBranch.empty() ? branch : focusedBranch }, { "checked_out_branch", branch }, { "sessions", sessions.All().size() }, { "activity_open", activityOpen }, { "background_tasks", BackgroundTasks(false).size() } };
		{
			// The task hub: what runs (id, kind, state, how far) and how much history it keeps.
			const TaskSnapshot& hubState = HubSnapshot();
			Json active = Json::array();
			for (const TaskInfo& info : hubState.active)
				active.push_back({ { "id", info.id }, { "title", info.title }, { "kind", TaskKindName(info.kind) }, { "state", TaskStateName(info.state) },
					{ "done", info.done }, { "total", info.total } });
			Json finished = Json::array();
			for (const TaskInfo& info : hubState.history)
				finished.push_back({ { "title", info.title }, { "kind", TaskKindName(info.kind) }, { "state", TaskStateName(info.state) } });
			state["tasks"] = { { "paused", hubState.paused }, { "pool", hubState.poolSize }, { "active", active }, { "history", finished } };
		}
		const int section = (std::clamp)(atlas.CurrentSection(), 0, 4);
		if (place == "code")
			state["code"] = { { "section", sectionNames[section] }, { "tabs", atlas.TabCount() }, { "page", atlas.CurrentPageKey() },
				{ "walkthrough_step", atlas.WalkStepNumber() }, { "walkthrough_steps", atlas.WalkStepCount() }, { "page_scope", atlas.PageScope() }, { "refreshed_pages", atlas.Refreshes() },
				{ "changed_in", atlas.ChangedElsewhere() }, { "overlay", { { "shown", codeOverlays.Shown() }, { "file", codeOverlays.RailFile() },
				{ "findings", codeOverlays.RailFindings() } } }, { "folder_summary", code.FolderShown() } };
		if (place == "ask")
		{
			Json groups = Json::object();
			for (const auto& [session, count] : navigator.ChatsBySession())
				groups[session] = count;
			state["ask"] = { { "chat", chat.ConversationId() }, { "chat_session", GUI_RedSquirrelSessions::ChatSession(chat.ConversationId()) },
				{ "chat_groups", groups } };
		}
		if (place == "pr")
		{
			static const char* const views[] = { "home", "mine", "reviews" };
			static const char* const reviewViews[] = { "review", "diff", "agent_page", "merge", "board", "checks", "packet" };
			const int view = (std::clamp)(reviewPanel.PrView(), 0, 2);
			Json pr = { { "view", views[view] }, { "checked_out", reviewPanel.CheckedOutBranch() }, { "reviewing", reviewPanel.ShownBranch() } };
			if (view == 1)
				pr["page"] = reviewPanel.MyPrPage() == 1 ? "checks" : "packet";
			else if (view == 2)
				pr["page"] = reviewViews[(std::clamp)(reviewPanel.ReviewViewIndex(), 0, 6)];
			const GUI_RedSquirrelPrChecks::Summary checks = reviewPanel.Checks().SummaryFor(reviewPanel.ChecksBranch());
			pr["checks"] = { { "ran", checks.ran }, { "findings", checks.found }, { "hidden", checks.hidden }, { "accepted", checks.accepted },
				{ "new_vs_baseline", reviewPanel.Checks().OnlyNew() } };
			if (reviewPanel.PacketVisible())
			{
				GUI_RedSquirrelPrStudio& studio = reviewPanel.StudioInView();
				const std::vector<std::string> flows = studio.FlowNames();
				pr["packet"] = { { "flow", studio.FlowIndex() < static_cast<int>(flows.size()) ? flows[static_cast<std::size_t>(studio.FlowIndex())] : std::string() },
					{ "depth", studio.Full() ? "full" : "small" }, { "has_packet", studio.HasPacket() } };
			}
			state["pr"] = pr;
			state["pr_loaded"] = reviewPanel.PageLoaded() ? "yes" : "no";   // flat, for `expect state pr_loaded=yes`
		}
		if (place == "home")
			state["home"] = { { "repositories", navigator.Repositories().size() }, { "changed_commits", homeScreen.ChangedCommits() } };
		if (place == "git")
		{
			Json git = gitPlace.StateJson();
			if (gitPlace.Page() == 2)
				git["commits"] = { { "base", testsPlace.PrBase() }, { "shown", testsPlace.HasPrCheck() }, { "running", testsPlace.PrCheckRunning() } };
			state["git_loaded"] = git.value("loaded", "no");                    // flat, for `expect state git_loaded=yes`
			state["git_history_loaded"] = git.value("history_loaded", "no");
			state["git"] = git;
		}
		if (place == "tests")
		{
			static const char* const tabs[] = { "static", "integration", "reports", "nightly", "review_eval", "bench" };
			Json tests = { { "tab", tabs[(std::clamp)(testsPlace.Tab(), 0, 5)] }, { "static_run_shown", testsPlace.HasRun() }, { "running", testsPlace.Running() },
				{ "reports", testsPlace.ReportCount() }, { "tools_found", testsPlace.ToolsFound() }, { "analysis", testsPlace.AnalysisState() } };
			static const char* const baselineFilters[] = { "all", "new", "fixed", "unchanged" };
			tests["baseline"] = { { "exists", testsPlace.HasBaseline() }, { "filter", baselineFilters[(std::clamp)(testsPlace.BaselineFilter(), 0, 3)] } };
			if (testsPlace.Tab() == 1)
				tests["integration"] = { { "page", GUI_RedSquirrelTestEditor::PageNames()[static_cast<std::size_t>((std::clamp)(testsPlace.Editor().Page(), 0, 3))] },
					{ "mode", testsPlace.Editor().RealMode() ? "real" : "sim" }, { "suites", testsPlace.Editor().SuiteCount() }, { "run_finished", testsPlace.Editor().RunFinished() } };
			state["tests"] = tests;
		}
		{
			// The flow canvas in front: the Flows place, or the Integration editor's test canvas.
			GUI_RedSquirrelFlowEditor* canvas = place == "flows" ? &flowEditor
				: (place == "tests" && testsPlace.Tab() == 1 && testsPlace.Editor().Page() == 0) ? testsPlace.Editor().FlowCanvas() : nullptr;
			if (place == "flows")
			{
				GUI_RedSquirrelFlowLibrary& library = flowEditor.PresetLibrary();
				state["flows"] = { { "view", flowEditor.CurrentView() == GUI_RedSquirrelFlowEditor::View::Library ? "library" : "editor" },
					{ "library_section", library.Section() }, { "library_tag", library.Tag() }, { "library_shown", library.Shown().size() },
					{ "preset", flowEditor.OpenPresetId() }, { "sheet", library.PreviewKey() }, { "palette", flowEditor.PaletteShown() },
					{ "inspector", flowEditor.InspectorShown() } };
			}
			if (canvas != nullptr && canvas->HasFlow())
				state["flow"] = { { "name", canvas->OpenName() }, { "run", canvas->RunState() }, { "dry", canvas->RunWasDry() },
					{ "breakpoints", canvas->BreakpointCount() }, { "test_mode", place == "tests" },
					{ "flow_laid_out", canvas->LaidOut() ? "yes" : "no" }, { "wires", canvas->Graph()->Wires().size() }, { "frames", canvas->Graph()->frames.size() } };
			if (canvas != nullptr && canvas->HasFlow())
			{
				// Which sides of the flow are out of view, for the scroll checks.
				const GUI_RedSquirrelFlowEditor::CanvasView shown = canvas->CanvasViewNow();
				state["flow"]["hidden"] = { { "left", shown.hiddenLeft }, { "right", shown.hiddenRight }, { "top", shown.hiddenTop }, { "bottom", shown.hiddenBottom } };
				for (const auto& [name, value] : canvas->AgentState())
					state["flow"][name] = value;   // agent_status, agent_model, agent_network, agent_escalated
			}
		}
		if (place == "settings")
			for (const auto& [name, number] : kSettingsPages)
				if (number == settings.Section())
				{
					state["settings"] = { { "page", name } };
					state["settings.page"] = name;   // flat, because `expect state` reads the dumped text: a nested object would read settings={page=agents}
				}
		if (place == "settings" && settings.Section() == GUI_RedSquirrelSettings::kAboutSection)
			state["about.build_features"] = settings.AboutText();   // the whole block, as `rs about` prints it
		if (place == "settings" && settings.Section() == GUI_RedSquirrelSettings::kAgentsSection)
		{
			state["settings"]["mcp_enabled"] = (RedSquirrelCapabilities::Setting("mcp_enabled") == "on" ? "on" : "off");
			state["settings"]["mcp_command"] = settings.McpCommandLine();
			state["settings.mcp_enabled"] = state["settings"]["mcp_enabled"];
			state["settings.mcp_command"] = state["settings"]["mcp_command"];
		}
		// Readiness for a script's `wait ready [index]`: the window has drawn and the startup list has arrived; a repository is open;
		// no index run is active on it and it has an index.
		state["app_ready"] = (windowsDrawn && navigator.RepositoriesLoaded()) ? "yes" : "no";
		state["repo_open"] = navigator.RepositoryOpen() ? "yes" : "no";
		if (*testFolderState != 0)
			state["test_folders"] = (*testFolderState == 2 ? "ready" : *testFolderState == 3 ? "failed" : "writing");
		state["index_ready"] = navigator.IndexReady() ? "yes" : "no";
		state["home_loading"] = HomeCardsLoading() ? "yes" : "no";   // a Home card still shows grey bars; `expect screenshot` waits for it
		{ const SlowScope slow("state bench"); state.update(bench.StateJson()); }   // bench_state, bench_lanes, bench_failed, bench_pushed ...
		state.update(actionLog.StateJson());   // actionlog_total, actionlog_shown, actionlog_has_<kind> ...
		{ const SlowScope slow("state nightly"); state.update(nightly.StateJson()); }   // nightly_status, nightly_failed, nightly_flaky, nightly_step, nightly_lane, nightly_next ...
		state.update(AgentCopyStateJson());   // agent_copy_last
		{ const SlowScope slow("state agent send"); state.update(AgentSendStateJson()); }   // agent_copy_content_id, agent_packet_*, agent_exec_*, agent_job_*, agent_network ...
		{ const SlowScope slow("state jobs"); state.update(JobsStateJson()); }   // jobs_*, job_* of the Jobs place
		{ const SlowScope slow("state agent branch"); state.update(AgentBranchStateJson()); }   // the agent branch's job: agent_branch, agent_worktree_*, agent_review_*, agent_commits_waiting ...; its status and counts win
		state.update(gearRecord.StateJson());   // gear_recording, gear_steps, gear_folder, gear_sent
		{ const SlowScope slow("state local model"); state.update(LocalModelManager::Shared().StateJson()); }   // model_status, model_restarts, model_network (always no), model_message
		state.update(ReviewEvalService::Shared().StateJson());   // review_eval_*
		state.update(AnswerEvalService::Shared().StateJson());   // eval_state, eval_questions, eval_hits, eval_madeup
		state.update(chat.AnswerStateJson());                    // answer_state, answer_source
		{
			const std::string slot = RedSquirrelCapabilities::Setting("model_slot");
			state["model_slot"] = slot.empty() ? "default" : slot;   // local, rules, or the usual models
		}
		state.update(settings.ApaceStateJson());   // apace_status, apace_exit, scripts_allowed, script_step
		{ const SlowScope slow("state guide me"); state.update(guideMe.StateJson()); }      // guideme_open, guideme_route, guideme_step, guideme_progress, guideme_step_state.<id>, guideme_problems
		return state;
	}

	void GUI_RedSquirrelMainWindow::RegisterUiActions()
	{
		UiActionHub& hub = bridge.Session().UiActions();
		hub.SetStateProvider([this] { return UiStateJson(); });
		const auto argument = [](const char* name, const char* type, bool required, std::vector<std::string> choices = {}) { return UiActionArgument{ name, type, required, std::move(choices) }; };
		const auto done = [](std::string text) { return UiActionResult::Done(std::move(text)); };
		const auto no = [](std::string text) { return UiActionResult::Failed(std::move(text)); };
		const auto inPlace = [this](const char* place) { return [this, place] { return (CurrentPlace() == place); }; };

		hub.Register({ "place.open", "Open a place", "Bring a place of the app to the front.", { argument("place", "choice", true, kPlaceChoices) }, UiActionClass::Navigate, {},
			[this, done, no](const Json& arguments)
			{
				const std::string place = Text(arguments, "place");
				return (OpenPlace(place) ? done("Opened " + place) : no(place + " is not available in this window"));
			} });
		hub.Register({ "session.switch", "Switch session", "Switch to a work session by its id or name (see ui_state).", { argument("session", "text", true) },
			UiActionClass::Navigate, {},
			[this, done, no](const Json& arguments)
			{
				const std::string wanted = Text(arguments, "session");
				for (const WorkSession& session : sessions.All())
					if (session.id == wanted || Lower(session.name) == Lower(wanted))
					{
						const std::string id = session.id;
						sessions.Activate(id);
						return done("Switched to " + id);
					}
				return no("No session " + wanted);
			} });
		hub.Register({ "session.open_in", "Open in session", "On a Global page changed in a session: switch to that session and show the page there.",
			{}, UiActionClass::Navigate, [this] { return (CurrentPlace() == "code" && !atlas.ChangedElsewhere().empty()); },
			[this, done, no](const Json&)
			{
				const std::string id = atlas.ChangedElsewhere();
				if (id.empty())
					return no("The page in front is not changed in any session");
				OpenInSession(id, atlas.CurrentPageKey());
				return done("Opened in " + id);
			} });
		hub.Register({ "session.new", "New session", "Start a session by hand and switch to it.", {}, UiActionClass::Navigate, {},
			[this, done](const Json&)
			{
				const std::string id = sessions.NewSession();
				sessions.Activate(id);
				return done("Started " + id);
			} });
		hub.Register({ "session.chooser", "Session list", "Open the session chip's list.", {}, UiActionClass::Navigate, {},
			[this, done](const Json&) { sessions.OpenChooser(); return done("Opened the session list"); } });
		hub.Register({ "activity.open", "Open Activity", "Open the Activity drawer: running and finished background work.", {}, UiActionClass::Navigate, {},
			[this, done](const Json&) { activityOpen = true; return done("Activity is open"); } });
		hub.Register({ "activity.pause", "Pause background work", "Pause or resume the task hub: queued work waits, running work stops at its next safe point.",
			{ argument("state", "choice", true, { "on", "off" }) }, UiActionClass::Change, {},
			[done](const Json& arguments)
			{
				if (Text(arguments, "state") == "on")
					TaskHub::Instance().Pause();
				else
					TaskHub::Instance().Resume();
				return done(TaskHub::Instance().Paused() ? "Background work is paused" : "Background work goes on");
			} });
		hub.Register({ "activity.stop", "Stop a background task", "Stop one task of the Activity drawer by its id (see ui_state tasks), or all of them.",
			{ argument("task", "text", true) }, UiActionClass::Change, {},
			[done, no](const Json& arguments)
			{
				const std::string wanted = Text(arguments, "task");
				if (wanted == "all")
				{
					TaskHub::Instance().CancelAll();
					return done("Stopped all background tasks");
				}
				const TaskId id = static_cast<TaskId>(std::strtoull(wanted.c_str(), nullptr, 10));
				return (TaskHub::Instance().Cancel(id) ? done("Stopped task " + wanted) : no("No running task " + wanted));
			} });
		hub.Register({ "activity.close", "Close Activity", "Close the Activity drawer.", {}, UiActionClass::Navigate, [this] { return activityOpen; },
			[this, done](const Json&) { activityOpen = false; return done("Activity is closed"); } });
		hub.Register({ "gear.start", "Record what you do", "Start a GEAR recording, the same as the Record button: clicks and key presses become steps, each click with a marked screenshot, saved on this PC.",
			{}, UiActionClass::Change, [this] { return (screenshots.Available() && !gearRecord.Recording()); },
			[this, done, no](const Json&)
			{
				const std::string started = gearRecord.StartRecording("person");
				return (gearRecord.Recording() ? done("Recording " + started) : no(started));
			} });
		hub.Register({ "gear.stop", "Stop recording", "Stop the GEAR recording, the same as the Stop button: it is saved and the Recording saved card shows its steps.",
			{}, UiActionClass::Change, [this] { return gearRecord.Recording(); },
			[this, done](const Json&) { return done("Saved " + gearRecord.StopRecording()); } });
		// Nightly flows (docs/plans/nightly.md): the buttons of Tests > Nightly and the Home card, and the controls the click script
		// tests/ui/nightly.rsui drives (demo suites, a fixed clock, the schedule, the stub speed, a simulated start of the app).
		const auto result = [done, no](const std::string& problem, const std::string& text) { return (problem.empty() ? done(text) : no(problem)); };
		hub.Register({ "nightly.run", "Run the Nightly check now", "Start the Nightly check at once, the same as Run now; it does not move the schedule. Refused while a run is on.",
			{}, UiActionClass::Change, {},
			[this, result](const Json&) { return result(nightly.RunNow(), "The Nightly check started on the Background lane"); } });
		hub.Register({ "nightly.cancel", "Cancel the Nightly check", "Stop the Nightly check that is running: the rest is skipped, the Morning report still runs and says Stopped by you.",
			{}, UiActionClass::Change, [this] { return nightly.Running(); },
			[this, result](const Json&) { return result(nightly.Cancel(), "Stopping the Nightly check"); } });
		// Bench (docs/plans/bench.md): the button of Tests > Bench, and the scripted executor tests/ui/bench.rsui runs instead of a compiler.
		hub.Register({ "bench.run", "Run Bench", "Build in a build folder of its own, run the unit tests as parallel shards, the serial-only tests alone and the optional click scripts, "
			"the same as Run all in Tests > Bench. Read-only on the code. Refused while a run is on.",
			{}, UiActionClass::Change, {},
			[this, result](const Json&) { return result(bench.RunAll(), "Bench started on the Background lane"); } });
		hub.Register({ "bench.cancel", "Cancel Bench", "Stop the Bench run: every child program and what it started is killed.",
			{}, UiActionClass::Change, [this] { return bench.Running(); },
			[this, result](const Json&) { return result(bench.Cancel(), "Stopping Bench"); } });
		hub.Register({ "log.filter", "Filter the action log", "Set the Log tab's filter: kinds (outbound, process, file, clipboard, job, ado, git, apace, comma separated, or all), sources (person, chain, background, or all), a search text and whether housekeeping detail shows.",
			{ argument("kinds", "text", false), argument("sources", "text", false), argument("text", "text", false), argument("detail", "choice", false, { "yes", "no" }) }, UiActionClass::Change, {},
			[this, result](const Json& arguments)
			{
				ShowPlace(6);
				testsPlace.SetTab(6);
				return result(actionLog.SetFilter(Text(arguments, "kinds"), Text(arguments, "sources"), Text(arguments, "text"), Text(arguments, "detail")), "The action log filter is set");
			} });
		hub.Register({ "log.export", "Export the action log", "The Log tab's Export: what the timeline shows as CSV and Markdown files in the Reports folder.", {}, UiActionClass::Change, {},
			[this, result](const Json&)
			{
				ShowPlace(6);
				testsPlace.SetTab(6);
				return result(actionLog.Export(), "Exporting the action log");
			} });
		hub.Register({ "log.add_run", "Add a My runs card", "Add a card to My runs: a name, a kind (test_filter, click_script, chain, run_apace) and its target (a gtest filter, a script name, a preset id; none for run_apace).",
			{ argument("name", "text", true), argument("kind", "choice", true, { "test_filter", "click_script", "chain", "run_apace" }), argument("target", "text", false) }, UiActionClass::Change, {},
			[this, result](const Json& arguments)
			{
				ShowPlace(6);
				testsPlace.SetTab(6);
				return result(actionLog.AddRun(Text(arguments, "name"), Text(arguments, "kind"), Text(arguments, "target")), "Added " + Text(arguments, "name"));
			} });
		hub.Register({ "log.remove_run", "Remove a My runs card", "Remove a My runs card by id or name.", { argument("card", "text", true) }, UiActionClass::Change, {},
			[this, result](const Json& arguments) { return result(actionLog.RemoveRun(Text(arguments, "card")), "Removed " + Text(arguments, "card")); } });
		hub.Register({ "log.run", "Run a My runs card", "Run a My runs card by id or name, the same as its Run button (refused with the reason when this build or the settings do not allow it).",
			{ argument("card", "text", true) }, UiActionClass::Change, {},
			[this, result](const Json& arguments) { return result(actionLog.RunCardNamed(Text(arguments, "card")), "Started " + Text(arguments, "card")); } });
		hub.Register({ "bench.stub", "Bench stub executor", "Test hook: the next Run all uses a scripted executor (a fake build and 3 shards with fixed timings, one failed test, one slow test) instead of a compiler.",
			{}, UiActionClass::Change, {},
			[this, result](const Json&) { return result(bench.ArmStub(), "Bench uses the stub executor"); } });
		hub.Register({ "nightly.open_report", "Open the Morning report", "Open the newest Morning report page.", {}, UiActionClass::Navigate, {},
			[this, done](const Json&) { nightly.OpenReport(); return done("The Morning report is open"); } });
		hub.Register({ "nightly.dismiss", "Dismiss the Morning report", "Take the Morning report card off Home until the next report.", {}, UiActionClass::Change, {},
			[this, done](const Json&) { nightly.Dismiss(); return done("Dismissed"); } });
		hub.Register({ "nightly.demo_world", "Nightly demo suites", "Load the demo suite set of the Nightly check: five stub suites, one failing test, one flaky test, no build and no APACE.",
			{}, UiActionClass::Change, {},
			[this, result](const Json&) { return result(nightly.DemoWorld(), "The demo suites are loaded"); } });
		hub.Register({ "nightly.clock", "Nightly clock", "Fix the clock the Nightly scheduler reads (ISO local time, e.g. 2026-11-15T21:00), or real to undo it.",
			{ argument("now", "text", true) }, UiActionClass::Change, {},
			[this, result](const Json& arguments) { return result(nightly.SetClock(Text(arguments, "now")), "The Nightly clock reads " + Text(arguments, "now")); } });
		hub.Register({ "nightly.schedule", "Nightly schedule", "Set the time of day, the days of the week and on or off, the same as the Time field, the day chips and the switch.",
			{ argument("time", "text", false), argument("days", "text", false), argument("enabled", "choice", false, { "yes", "no" }) }, UiActionClass::Change, {},
			[this, result](const Json& arguments) { return result(nightly.SetSchedule(Text(arguments, "time"), Text(arguments, "days"), Text(arguments, "enabled")), "The Nightly schedule is set"); } });
		hub.Register({ "nightly.stub_speed", "Nightly stub speed", "How long each demo suite takes: fast (about half a second) or slow (about 2 s, so Cancel can hit a run).",
			{ argument("mode", "choice", true, { "fast", "slow" }) }, UiActionClass::Change, {},
			[this, result](const Json& arguments) { return result(nightly.SetStubSpeed(Text(arguments, "mode")), "The demo suites run " + Text(arguments, "mode")); } });
		hub.Register({ "nightly.restart_app", "Simulate a start of the app", "Run the start-up check of the Nightly check without leaving the app: a night missed while it was closed runs once.",
			{}, UiActionClass::Change, {},
			[this, result](const Json&) { return result(nightly.RestartApp(), "Started again"); } });
		hub.Register({ "nightly.config", "Nightly settings", "Set what the real Nightly check runs, the same as the settings under Tests > Nightly: the tier, the steps, the build mode, the repository (app: the one the running app was built in) and gtest (a --gtest_filter for the unit tests; all clears it).",
			{ argument("tier", "choice", false, { "fast", "merge", "full", "nightly" }), argument("steps", "text", false), argument("repo", "text", false),
				argument("build", "choice", false, { "installed", "command" }), argument("gtest", "text", false) }, UiActionClass::Change, {},
			[this, result](const Json& arguments) { return result(nightly.Configure(Text(arguments, "tier"), Text(arguments, "steps"), Text(arguments, "repo"), Text(arguments, "build"), Text(arguments, "gtest")), "The Nightly settings are set"); } });
		hub.Register({ "ask.chat.open", "Open a chat", "Open a chat of the Ask side bar by its id or title.", { argument("chat", "text", true) },
			UiActionClass::Navigate, {},
			[this, done, no](const Json& arguments)
			{
				const std::string id = navigator.ChatIdFor(Text(arguments, "chat"));
				if (id.empty() || !OpenPlace("ask"))
					return no("No chat " + Text(arguments, "chat"));
				chat.OpenConversation(id);
				return done("Opened the chat " + id);
			} });
		hub.Register({ "ask.prefill", "Prefill the question", "Put a question in the chat box of the Ask view without sending it.", { argument("text", "text", true) },
			UiActionClass::Navigate, {},
			[this, done, no](const Json& arguments)
			{
				if (!OpenPlace("ask"))
					return no("The Ask view is not available in this window");
				chat.Prefill(Text(arguments, "text"));
				return done("The question is in the chat box");
			} });
		hub.Register({ "ask.context_panel", "Ask context panel", "Show or fold the context panel beside the chat.", { argument("state", "choice", true, { "on", "off" }) },
			UiActionClass::Change, {},
			[this, done, no](const Json& arguments)
			{
				if (!OpenPlace("ask"))
					return no("The Ask view is not available in this window");
				RedSquirrelCapabilities::SetSetting("ask_context_panel", Text(arguments, "state"));
				return done("The context panel is " + Text(arguments, "state"));
			} });

		hub.Register({ "code.section", "Code section", "Show a section of the Code place.", { argument("section", "choice", true, kSectionChoices) }, UiActionClass::Navigate, {},
			[this, done](const Json& arguments)
			{
				ShowPlace(0);
				atlas.ShowSection(IndexOf(kSectionChoices, Text(arguments, "section")));
				return done("Code shows " + Text(arguments, "section"));
			} });
		hub.Register({ "atlas.open", "Open in the Atlas", "Open a function, class, file or module page of the Atlas by name.", { argument("name", "text", true) },
			UiActionClass::Navigate, {},
			[this, done](const Json& arguments)
			{
				ShowPlace(0);
				atlas.ShowSection(GUI_RedSquirrelAtlas::SectionAtlas);
				atlas.OpenName(Text(arguments, "name"));
				return done("Opened " + Text(arguments, "name"));
			} });
		hub.Register({ "code.open", "Open a file or folder", "Open the summary of a repository file or folder in the Code place.",
			{ argument("path", "text", true) }, UiActionClass::Navigate, {},
			[this, done](const Json& arguments)
			{
				const std::string relPath = Text(arguments, "path");
				ShowPlace(0);
				atlas.ShowSection(GUI_RedSquirrelAtlas::SectionAtlas);
				atlas.OpenFile(relPath, 0);
				return done("Opened " + relPath);
			} });
		hub.Register({ "code.open_line", "Open code at a line", "Open a repository file's code in the Code place at a line.",
			{ argument("path", "text", true), argument("line", "text", false) }, UiActionClass::Navigate, {},
			[this, done](const Json& arguments)
			{
				const std::string relPath = Text(arguments, "path");
				const int line = (std::max)(1, std::atoi(Text(arguments, "line").c_str()));
				ShowPlace(0);
				atlas.ShowSection(GUI_RedSquirrelAtlas::SectionAtlas);
				atlas.OpenFile(relPath, line);
				return done("Opened " + relPath + ":" + std::to_string(line));
			} });
		hub.Register({ "repo.open", "Open a repository", "Open a folder as a repository and index it, as the folder field's Open and index does.",
			{ argument("path", "text", true) }, UiActionClass::Change, {},
			[this, done](const Json& arguments)
			{
				bridge.OpenRepository(Text(arguments, "path"), std::string());
				return done("Opening " + Text(arguments, "path"));
			} });
		// Test only: makes a big folder for a click script that opens it (the file list and the tree of 100k+ files must not freeze the
		// window). Registered and enabled only while a --script runs, so it is not in the action list of a normal session and no
		// tool can call it. It writes under fx/big-folder in the run folder (the working folder of the script), nothing else.
		hub.Register({ "test.make_folders", "Make a big test folder", "Test only (a running script): write many small source files into fx/big-folder in the run folder, in the background; "
			"state test_folders is writing, then ready. folders: sibling folders (at most 150000); files: files in each (1 to 20, at most 300000 in all).",
			{ argument("folders", "int", true), argument("files", "int", false) }, UiActionClass::Change, [this] { return (scriptRunning.load()); },
			[this, done, no](const Json& arguments)
			{
				const auto count = [&arguments](const char* name, int fallback)
				{
					return (arguments.contains(name) && arguments[name].is_number_integer() ? arguments[name].get<int>() : fallback);
				};
				const int folders = count("folders", 0);
				const int filesPerFolder = count("files", 1);
				if (!scriptRunning)
					return no("Only a running script can make test folders");
				if (folders < 1 || folders > 150000 || filesPerFolder < 1 || filesPerFolder > 20 || static_cast<long long>(folders) * filesPerFolder > 300000)
					return no("folders must be 1..150000, files 1..20, and at most 300000 files in all");
				if (*testFolderState == 1)
					return no("Already writing");
				*testFolderState = 1;
				const std::filesystem::path target = std::filesystem::current_path() / "fx" / "big-folder";
				UiBackground::Instance().Post([state = testFolderState, target, folders, filesPerFolder]
				{
					std::error_code failure;
					std::filesystem::remove_all(target, failure);
					for (int folder = 0; folder < folders && !failure; ++folder)
					{
						const std::filesystem::path directory = target / ("part" + std::to_string(folder));
						std::filesystem::create_directories(directory, failure);
						for (int file = 0; file < filesPerFolder && !failure; ++file)
							std::ofstream(directory / ("unit" + std::to_string(file) + ".cpp")) << "int Unit" << folder << "_" << file << "() { return " << file << "; }\n";
					}
					*state = failure ? 3 : 2;
				});
				return done("Writing " + std::to_string(folders) + " folders to " + target.string());
			} });
		hub.Register({ "code.overlay.toggle", "Code context", "Show or hide the context rail and gutter marks of the Code view and the PR diff.",
			{ argument("state", "choice", false, { "on", "off" }) }, UiActionClass::Navigate, {},
			[this, done](const Json& arguments)
			{
				const std::string wanted = Text(arguments, "state");
				codeOverlays.SetShown(wanted.empty() ? !codeOverlays.Shown() : wanted == "on");
				return done(codeOverlays.Shown() ? "The context rail is on" : "The context rail is off");
			} });
		hub.Register({ "code.overlay.check", "Check this file", "Run the static checks on the file the context rail shows.", {}, UiActionClass::Navigate,
			[this] { return (!codeOverlays.RailFile().empty()); },
			[this, done, no](const Json&)
			{
				const std::string problem = codeOverlays.CheckNow(codeOverlays.RailFile());
				return (problem.empty() ? done("Checking " + codeOverlays.RailFile() + "; the rail shows the findings when done") : no(problem));
			} });
		hub.Register({ "tests.baseline.save", "Save as baseline", "Keep the whole-repository run on show as the checked-out branch's baseline.", {},
			UiActionClass::Change, [this] { return (CurrentPlace() == "tests" && testsPlace.HasRun()); },
			[this, done, no](const Json&)
			{
				const std::string problem = testsPlace.SaveAsBaseline();
				return (problem.empty() ? done("Saved the baseline") : no(problem));
			} });
		hub.Register({ "tests.finding.suppress", "Suppress a finding", "Suppress the analyser finding at this row of the findings on show, with a reason.",
			{ argument("index", "text", true), argument("reason", "text", true), argument("scope", "choice", true, { "line", "file", "all" }) },
			UiActionClass::Change, [this] { return (CurrentPlace() == "tests" && testsPlace.HasRun()); },
			[this, done, no](const Json& arguments)
			{
				const std::string problem = testsPlace.SuppressFinding(std::atoi(Text(arguments, "index").c_str()), Text(arguments, "reason"), Text(arguments, "scope"));
				return (problem.empty() ? done("Suppressed finding " + Text(arguments, "index")) : no(problem));
			} });
		hub.Register({ "tests.baseline.filter", "Baseline filter", "Show all findings, or only those new, fixed or unchanged against the baseline.",
			{ argument("filter", "choice", true, { "all", "new", "fixed", "unchanged" }) }, UiActionClass::Navigate, {},
			[this, done](const Json& arguments)
			{
				static const std::vector<std::string> filters = { "all", "new", "fixed", "unchanged" };
				testsPlace.SetBaselineFilter(IndexOf(filters, Text(arguments, "filter")));
				return done("Showing " + Text(arguments, "filter"));
			} });
		hub.Register({ "pr.checks.new_only", "New vs baseline", "In the PR checks, show only findings the baseline does not have.",
			{ argument("state", "choice", true, { "on", "off" }) }, UiActionClass::Navigate, {},
			[this, done](const Json& arguments)
			{
				reviewPanel.Checks().SetOnlyNew(Text(arguments, "state") == "on");
				return done(std::string("New vs baseline is ") + Text(arguments, "state"));
			} });
		hub.Register({ "walkthrough.next", "Walkthrough: next step", "Mark the step as read and go to the next one.", {}, UiActionClass::Navigate,
			[this] { return (CurrentPlace() == "code" && atlas.CurrentSection() == GUI_RedSquirrelAtlas::SectionWalkthrough); },
			[this, done](const Json&) { atlas.WalkMove(1); return done("Next step"); } });
		hub.Register({ "walkthrough.previous", "Walkthrough: previous step", "Go back one step.", {}, UiActionClass::Navigate,
			[this] { return (CurrentPlace() == "code" && atlas.CurrentSection() == GUI_RedSquirrelAtlas::SectionWalkthrough); },
			[this, done](const Json&) { atlas.WalkMove(-1); return done("Previous step"); } });

		hub.Register({ "pr.view", "PR view", "Show Home, My PRs or Reviews in the PR place; page: packet or checks (My PRs), review, diff, agent, merge, board, checks or packet (Reviews).",
			{ argument("view", "choice", true, { "home", "mine", "reviews" }), argument("page", "choice", false, { "packet", "checks", "review", "diff", "agent", "merge", "board", "agent_branch" }) }, UiActionClass::Navigate, {},
			[this, done](const Json& arguments)
			{
				ShowPlace(1);
				const std::string view = Text(arguments, "view");
				const std::string page = Text(arguments, "page");
				reviewPanel.SetPrView(view == "mine" ? 1 : view == "reviews" ? 2 : 0);
				if (view == "mine" && !page.empty())
					reviewPanel.SetMyPrPage(page == "checks" ? 1 : 0);
				else if (view == "reviews" && !page.empty())
					reviewPanel.SetReviewViewIndex(page == "diff" ? 1 : page == "agent" ? 2 : page == "merge" ? 3 : page == "board" ? 4 : page == "checks" ? 5 : page == "packet" ? 6 : page == "agent_branch" ? 7 : 0);
				return done("PR shows " + view + (page.empty() ? "" : " / " + page));
			} });
		hub.Register({ "nav.back", "Back", "Same as the Back button: leaves a PR page for its list, else steps the Atlas back.", {}, UiActionClass::Navigate,
			[this] { return (reviewPanel.CanGoBack() || atlas.CanStep(-1)); },
			[this, done](const Json&)
			{
				if (reviewPanel.CanGoBack())
				{
					ShowPlace(1);
					reviewPanel.GoBack();
				}
				else
				{
					ShowPlace(0);
					atlas.Step(-1);
				}
				return done("Back");
			} });
		hub.Register({ "pr.review_branch", "Review a branch", "Build (or show) the review of a branch in Reviews. Without a branch: the focused one.", { argument("branch", "text", false) },
			UiActionClass::Navigate, {},
			[this, done, no](const Json& arguments)
			{
				std::string target = Text(arguments, "branch");
				if (target.empty())
					if (const FocusData focus = RedSquirrelFocusHub::Instance().Snapshot(); focus.kind != FocusKind::Repo)
						target = focus.branch;
				if (target.empty())
					return no("pr.review_branch needs a branch: name one or focus a branch first");
				ShowPlace(1);
				reviewPanel.SetPrView(2);
				RedSquirrelFocusHub::Instance().SelectBranch(target);   // reviewing a branch focuses it (docs/design/RedSquirrel_Focus.md: review is bound to a focus)
				reviewPanel.Review(target);
				return done("Reviewing " + target);
			} });
		// Guide me (docs/plans/guideme.md): routes through the app. It only shows and highlights; a step ticks from the app event of the
		// real action, never from a click here. There is deliberately no action that ticks a step. Skip decides for a person.
		const auto routeOf = [](const Json& arguments) { return Text(arguments, "route"); };
		hub.Register({ "guideme.open", "Open Guide me", "Open the Guide me page: the routes to pick from, and the one left half way.", {}, UiActionClass::Navigate, {},
			[this, done](const Json&) { guideMe.SetOpen(true); return done("Guide me is open"); } });
		hub.Register({ "guideme.reload", "Reload the routes", "Read the Guide me routes again from a folder (empty: the shipped routes). A file that fails its schema is listed under Problems.",
			{ argument("folder", "text", false) }, UiActionClass::Navigate, {},
			[this, done](const Json& arguments)
			{
				guideMe.Reload(Text(arguments, "folder"));
				return done("Guide me has " + std::to_string(guideMe.Model().Routes().size()) + " routes, " + std::to_string(guideMe.Model().ProblemFiles()) + " files with problems");
			} });
		hub.Register({ "guideme.demo_world", "Guide me demo world", "Start Guide me clean for this repository: the shipped routes and none of the progress made before.", {},
			UiActionClass::Change, {},
			[this, done](const Json&) { guideMe.DemoWorld(); return done("Guide me starts clean"); } });
		hub.Register({ "guideme.start", "Start or resume a route", "Open a route's panel; progress made before in this repository is kept.", { argument("route", "text", true) },
			UiActionClass::Navigate, {},
			[this, done, no, routeOf](const Json& arguments)
			{
				return (guideMe.Start(routeOf(arguments)) ? done("Guide me shows " + routeOf(arguments)) : no("There is no route " + routeOf(arguments) + " here, or no repository is open"));
			} });
		hub.Register({ "guideme.restart", "Start a route again", "Forget the progress on a route in this repository and begin at step 1.", { argument("route", "text", true) },
			UiActionClass::Change, {},
			[this, done, routeOf](const Json& arguments) { guideMe.Restart(routeOf(arguments)); return done("Guide me starts " + routeOf(arguments) + " again"); } });
		hub.Register({ "guideme.skip", "Skip the step", "Skip the open step of the route (not a required one); it shows as skipped, not done.", {}, UiActionClass::Approve,
			[this] { return guideMe.Model().Active() && !guideMe.Model().Finished(); },
			[this, done, no](const Json&)
			{
				std::string why;
				return (guideMe.Skip(&why) ? done("Step skipped") : no(why));
			} });
		hub.Register({ "guideme.leave", "Leave the route", "Close the route's panel and keep the progress; Resume picks it up.", {}, UiActionClass::Navigate,
			[this] { return guideMe.Model().Active(); },
			[this, done](const Json&) { guideMe.Leave(); return done("Left the route"); } });
		hub.Register({ "guideme.close", "Close the summary", "Close the summary card of a finished route.", {}, UiActionClass::Navigate,
			[this] { return guideMe.Model().Active(); },
			[this, done](const Json&) { guideMe.Close(); return done("Guide me is closed"); } });
		// The Git place. Reading may run freely; deleting a backup branch and every Update branch step that writes are approvals,
		// so only a person (or a script acting as one) runs them and an AI caller is refused. Nothing pushes.
		hub.Register({ "git.page", "Git page", "Show a page of the Git place: overview, update (Update branch), commits (PR & commit, also called changes), history or branches.",
			{ argument("page", "choice", true, GUI_RedSquirrelGitPlace::PageChoices()) }, UiActionClass::Navigate, {},
			[this, done](const Json& arguments)
			{
				ShowPlace(7);
				const std::string wanted = Text(arguments, "page");
				gitPlace.SetPage(IndexOf(GUI_RedSquirrelGitPlace::PageNames(), wanted == "changes" ? std::string("commits") : wanted));
				return done("Git shows " + wanted);
			} });
		// Open in Git place (the agent branch's "merge it yourself"): the branches page, where the log and the merge are the person's own tools.
		AgentBranchSetOpenGit([this]
			{
				ShowPlace(7);
				gitPlace.SetPage(IndexOf(GUI_RedSquirrelGitPlace::PageNames(), std::string("branches")));
			});
		const auto gitShown = [this] { return (CurrentPlace() == "git"); };
		hub.Register({ "git.refresh", "Read git again", "Read the branch, upstream, base, files, history and branches again.", {}, UiActionClass::Navigate, gitShown,
			[this, done](const Json&) { gitPlace.Refresh(); return done("Reading git again"); } });
		hub.Register({ "git.base", "Pick the base", "Compare the branch with another of the bases found (see ui_state git.bases).", { argument("name", "text", true) },
			UiActionClass::Navigate, gitShown,
			[this, done, no](const Json& arguments)
			{
				const std::string problem = gitPlace.SetBase(Text(arguments, "name"));
				return (problem.empty() ? done("The base is " + Text(arguments, "name")) : no(problem));
			} });
		hub.Register({ "git.history.filter", "Filter the history", "Show only the commits whose subject, author or hash has these words.", { argument("text", "text", false) },
			UiActionClass::Navigate, gitShown,
			[this, done](const Json& arguments)
			{
				gitPlace.SetPage(3);
				gitPlace.SetHistoryText(Text(arguments, "text"));
				return done("History filtered by \"" + Text(arguments, "text") + "\"");
			} });
		hub.Register({ "git.history.show", "Show a commit", "Show what a commit of the history changed (its hash or the start of it).", { argument("commit", "text", true) },
			UiActionClass::Navigate, gitShown,
			[this, done, no](const Json& arguments)
			{
				const std::string problem = gitPlace.ShowCommit(Text(arguments, "commit"));
				return (problem.empty() ? done("Showing " + Text(arguments, "commit")) : no(problem));
			} });
		hub.Register({ "git.branch.delete", "Delete a backup branch", "Delete a local backup/ branch: without confirm=yes it asks first. Never another branch, never a remote one.",
			{ argument("name", "text", true), argument("confirm", "choice", false, { "yes" }) }, UiActionClass::Approve, gitShown,
			[this, done, no](const Json& arguments)
			{
				const std::string name = Text(arguments, "name");
				const bool confirmed = Text(arguments, "confirm") == "yes";
				const std::string problem = confirmed ? gitPlace.ConfirmDelete(name) : gitPlace.AskDelete(name);
				return (problem.empty() ? done(confirmed ? "Deleting " + name : "Confirm the delete of " + name) : no(problem));
			} });
		hub.Register({ "git.fetch", "Fetch", "git fetch a remote (the first one when none is named): only the server's branches move. Stop it in Activity.",
			{ argument("remote", "text", false) }, UiActionClass::Change, gitShown,
			[this, done, no](const Json& arguments)
			{
				const std::string problem = gitPlace.Fetch(Text(arguments, "remote"));
				return (problem.empty() ? done("Fetching") : no(problem));
			} });
		hub.Register({ "git.fetch.stop", "Stop the fetch", "Stop a fetch that is running.", {}, UiActionClass::Navigate, gitShown,
			[this, done](const Json&) { gitPlace.StopFetch(); return done("Stopping the fetch"); } });
		hub.Register({ "git.ado.sync", "Sync Azure DevOps", "Read Azure DevOps once now (the same sync as the PR place's Refresh).", {}, UiActionClass::Change, gitShown,
			[this, done, no](const Json&)
			{
				const std::string problem = gitPlace.SyncAdo();
				return (problem.empty() ? done("Syncing with Azure DevOps") : no(problem));
			} });
		hub.Register({ "git.connections.settings", "Connection settings", "Open Settings › Connections (Azure DevOps organisation, project and sign-in).", {},
			UiActionClass::Navigate, {},
			[this, done](const Json&) { gitPlace.OpenConnections(); return done("Settings › Connections is open"); } });
		// Git › Update branch: each step by id.
		hub.Register({ "git.update.open", "Update branch", "Show Git › Update branch: replay the checked-out branch onto the latest main branch.", {},
			UiActionClass::Navigate, {},
			[this, done](const Json&)
			{
				gitPlace.SetPage(1);
				ShowPlace(7);
				return done("Update branch is open");
			} });
		const auto replayShown = [this] { return (CurrentPlace() == "git" && gitPlace.Page() == 1); };
		struct ReplayAction { const char* id; const char* title; const char* summary; const char* operation; UiActionClass kind; const char* argumentName; };
		static const ReplayAction replayActions[] = {
			{ "git.update.check", "Check again", "Check the repository, the branch and a clean working tree again.", "refresh", UiActionClass::Navigate, nullptr },
			{ "git.update.fetch", "Confirm fetch", "Fetch the remote (only its branches move).", "fetch", UiActionClass::Approve, nullptr },
			{ "git.update.backup", "Confirm backup", "Make the backup branch and compare its hash; name: empty for the setup's.", "backup", UiActionClass::Approve, "name" },
			{ "git.update.skip", "Skip a commit", "Tick or untick a commit in the skip form: commit=<hash>=on|off.", "skip", UiActionClass::Change, "commit" },
			{ "git.update.start", "Confirm new branch", "Make the new branch at the remote main branch with the commits not skipped; branch: empty for the setup's.", "start", UiActionClass::Approve, "branch" },
			{ "git.update.pick", "Confirm pick next group", "Cherry-pick the next group of commits; stops on a conflict.", "pick", UiActionClass::Approve, nullptr },
			{ "git.update.pick_all", "Confirm pick all", "Cherry-pick the groups one after another until done or a conflict.", "pick_all", UiActionClass::Approve, nullptr },
			{ "git.update.resolve", "Resolve a conflicted file", "Keep a side of a conflicted file and mark it resolved: file=<path>=master|mine|both.", "resolve", UiActionClass::Approve, "file" },
			{ "git.update.continue", "Confirm continue", "Commit what is resolved and pick the rest.", "continue", UiActionClass::Approve, nullptr },
			{ "git.update.abort", "Confirm abort", "Abort: the original branch back at its commit, the new branch deleted, the backup kept.", "abort", UiActionClass::Approve, nullptr },
			{ "git.update.verify", "Run verify", "Check the replayed branch: clean, and the difference to the main branch only in your files.", "verify", UiActionClass::Navigate, nullptr },
			{ "git.update.card_toggle", "Fold or unfold a card", "Fold or unfold one step's card: index=<step number from 0>. A click on its header row does the same.", "toggle", UiActionClass::Navigate, "index" },
			{ "git.update.copy_steps", "Copy the steps", "Copy the replay's steps as Markdown; setup=yes adds this repository's setup.", "copy_steps", UiActionClass::Read, "setup" },
		};
		for (const ReplayAction& action : replayActions)
		{
			std::vector<UiActionArgument> arguments;
			if (action.argumentName != nullptr)
				arguments.push_back(argument(action.argumentName, "text", std::string(action.operation) == "skip" || std::string(action.operation) == "resolve" || std::string(action.operation) == "toggle"));
			const std::string operation = action.operation;
			const std::string argumentName = action.argumentName != nullptr ? action.argumentName : "";
			hub.Register({ action.id, action.title, action.summary, arguments, action.kind, replayShown,
				[this, done, operation, argumentName](const Json& given)
				{
					std::string value = argumentName.empty() ? std::string() : Text(given, argumentName.c_str());
					std::string asked = operation;
					if (operation == "copy_steps" && (value == "yes" || value == "on" || value == "true"))
						asked = "copy_steps_setup";
					gitPlace.Replay().Ask(asked, value);
					return done("Update branch: " + operation + " at the next frame");
				} });
		}
		hub.Register({ "git.update.run_command", "Run a command row", "Press the Run button of one command row in a step's card: step=<step number from 0> line=<row number from 0>. Read-only runs at once; a write acts as the step's Confirm or asks first; a push never runs.",
			{ argument("step", "text", true), argument("line", "text", false) }, UiActionClass::Approve, replayShown,
			[this, done](const Json& given)
			{
				gitPlace.Replay().Ask("run_command", Text(given, "step") + "," + Text(given, "line"));
				return done("Update branch: run_command at the next frame");
			} });
		const auto checksShown = [this] { return (CurrentPlace() == "pr" && reviewPanel.ChecksVisible()); };
		hub.Register({ "pr.run_checks", "Run PR checks", "Run the static checks on the lines the branch changed (the Checks page of My PRs or a review).", {},
			UiActionClass::Navigate, checksShown,
			[this, done](const Json&) { reviewPanel.Checks().Ask("run"); return done("The checks start at the next frame"); } });
		hub.Register({ "pr.check.accept", "Accept a finding", "Accept (or take back) a finding by its number #n or key: it goes into the copy for Copilot or Claude.",
			{ argument("id", "text", true) }, UiActionClass::Change, checksShown,
			[this, done](const Json& arguments) { reviewPanel.Checks().Ask("accept", Text(arguments, "id")); return done("Accepted " + Text(arguments, "id")); } });
		hub.Register({ "pr.check.hide", "Hide a finding", "Hide a finding by its number #n or key, for you only.", { argument("id", "text", true) }, UiActionClass::Change, checksShown,
			[this, done](const Json& arguments) { reviewPanel.Checks().Ask("hide", Text(arguments, "id")); return done("Hid " + Text(arguments, "id")); } });
		hub.Register({ "pr.check.reset_marks", "Clear accepted and hidden", "Forget every accept and hide of this branch's findings, with Undo and Redo: the clean slate a script starts from.", {},
			UiActionClass::Change, checksShown,
			[this, done](const Json&) { reviewPanel.Checks().Ask("reset_marks"); return done("Accepted and hidden cleared"); } });
		hub.Register({ "pr.guideline.set", "Set a guideline", "On the checklist beside the Checks: mark a guideline card open, ok or not-ok, with a note.",
			{ argument("id", "text", true), argument("state", "choice", true, { "open", "ok", "not-ok" }), argument("note", "text", false) }, UiActionClass::Change,
			checksShown,
			[this, done, no](const Json& arguments)
			{
				const std::string problem = reviewPanel.Checks().SetGuideline(Text(arguments, "id"), Text(arguments, "state"), Text(arguments, "note"));
				return (problem.empty() ? done(Text(arguments, "id") + " is " + Text(arguments, "state")) : no(problem));
			} });
		hub.Register({ "pr.undo", "Undo a mark", "Undo the last accept or hide on the Checks page.", {}, UiActionClass::Change, checksShown,
			[this, done](const Json&) { reviewPanel.Checks().Ask("undo"); return done("Undo"); } });
		hub.Register({ "pr.redo", "Redo a mark", "Redo the last undone accept or hide.", {}, UiActionClass::Change, checksShown,
			[this, done](const Json&) { reviewPanel.Checks().Ask("redo"); return done("Redo"); } });

		const auto packetShown = [this] { return (CurrentPlace() == "pr" && reviewPanel.PacketVisible()); };
		hub.Register({ "packet.flow", "Packet playbook", "Pick the packet playbook by name (Review, Self-review, Describe, Test plan, Risk check, ...).", { argument("name", "text", true) },
			UiActionClass::Navigate, packetShown,
			[this, done, no](const Json& arguments)
			{
				const std::string problem = reviewPanel.StudioInView().SelectFlow(Text(arguments, "name"));
				return (problem.empty() ? done("Playbook " + Text(arguments, "name")) : no(problem));
			} });
		hub.Register({ "packet.guideline_tags", "Guideline tags", "Pick the guideline tags of the packet's Guidelines card (\"naming, threading\"); empty for every card.",
			{ argument("tags", "text", false) }, UiActionClass::Navigate, packetShown,
			[this, done](const Json& arguments)
			{
				reviewPanel.StudioInView().SetGuidelineTags(ParseTagList(Text(arguments, "tags")));
				return done("Guideline tags: " + (Text(arguments, "tags").empty() ? std::string("every card") : Text(arguments, "tags")));
			} });
		hub.Register({ "packet.depth", "Packet depth", "Gather Small or Full context.", { argument("depth", "choice", true, { "small", "full" }) }, UiActionClass::Navigate, packetShown,
			[this, done](const Json& arguments) { reviewPanel.StudioInView().SetDepth(Text(arguments, "depth") == "full"); return done("Depth " + Text(arguments, "depth")); } });
		hub.Register({ "packet.deliver", "Deliver the packet", "Hand the packet over: show the MCP call, write the prompt file or the context file, or copy it.",
			{ argument("how", "choice", true, { "mcp", "prompt_file", "context_file", "clipboard" }) }, UiActionClass::Change, packetShown,
			[this, done, no](const Json& arguments)
			{
				const std::string problem = reviewPanel.StudioInView().DeliverNow(Text(arguments, "how"));
				return (problem.empty() ? done("Delivered by " + Text(arguments, "how")) : no(problem));
			} });

		// Copy to agent by its id: kind symbol (target symbol:Name or file:path), selection (path, first_line, last_line), finding (check, path,
		// line, message), tests_report (the run on show), conflict (path, or every file) or pr (target: the branch). The text is asked of
		// the agent_context command and lands on the clipboard when it arrives (ui_wait_for or a short wait in a script).
		hub.Register({ "agent.copy", "Copy to agent", "Copy only the relevant context as Markdown for an external agent: a symbol or file, a code selection, a finding, the Tests report, "
			"an Update branch conflict or a pull request, Small or Large. The same text the agent_context tool gives.",
			{ argument("kind", "choice", true, { "symbol", "selection", "finding", "tests_report", "conflict", "pr", "commit" }), argument("depth", "choice", false, { "small", "large" }),
				argument("target", "text", false), argument("path", "text", false), argument("first_line", "int", false), argument("last_line", "int", false),
				argument("check", "text", false), argument("line", "int", false), argument("message", "text", false) },
			UiActionClass::Navigate, {},
			[this, done, no](const Json& arguments)
			{
				Json asked = Json::object();
				for (const char* name : { "kind", "depth", "path", "check", "message" })
					if (arguments.contains(name) && arguments[name].is_string())
						asked[name] = arguments[name];
				if (!Text(arguments, "target").empty())
					asked["key"] = Text(arguments, "target");   // "key" would be refused as a secret-like argument name
				for (const char* name : { "first_line", "last_line", "line" })
					if (arguments.contains(name) && arguments[name].is_number_integer())
						asked[name] = arguments[name];
				if (Text(arguments, "kind") == "tests_report")
				{
					if (!testsPlace.HasRun())
						return no("Run the static checks first");
					Json report = testsPlace.AgentReportArguments();
					for (const auto& [name, value] : asked.items())
						report[name] = value;
					asked = report;
				}
				const std::string problem = AgentCopyStart(asked);
				return (problem.empty() ? done("Asked for the " + Text(arguments, "kind") + " context; it is on the clipboard when it arrives") : no(problem));
			} });
		// Send to: the scripted executor in the Local slot (deterministic, no model, no files written), for click scripts.
		hub.Register({ "agent.stub_executor", "Scripted agent executor", "Put a scripted executor in the Local slot of Copy to agent's Send to: no model, no files; its job has 3 journal steps "
			"and 2 findings (Stub finding 1 and 2 in src/Axis.cpp), status Done, no commits.", {}, UiActionClass::Navigate, {},
			[done](const Json&)
			{
				AgentSendUseStubExecutor();
				return done("The Local slot runs the scripted executor");
			} });
		// Phase 3 steps 1 and 2: scripted jobs on the branch page's packet. Deterministic, no model; a Task's commits are real, in the job's own worktree.
		const auto number = [](const Json& arguments, const char* name, int fallback)
		{
			return (arguments.contains(name) && arguments[name].is_number_integer() ? arguments[name].get<int>() : fallback);
		};
		hub.Register({ "agent.stub_task", "Scripted agent Task job", "Send the packet of the branch page as a Task job (preset Task (step by step)) to the scripted executor "
			"of the Local slot, run on the Background lane: it works step by step (a confirm card between steps), each step changes src/Stub<n>.cpp and makes one real commit "
			"\"feat(stub): change <n>\" in the job's own branch agent/<job>-<id> and worktree under the app data folder. It is a job of the Jobs place. name: the job's title "
			"(a named job also waits for you after its last step); max_steps: the step budget; merge=yes: the job's playbook ends with the Run playbook node \"Merge agent branch\" (rule-only conflict resolution, scripted build and tests, then a Confirm card that fast-forwards your branch); fail_step, fail_times: the check of that step fails that many times in a row; "
			"max_retries: more tries before it asks you; mode=auto|step: auto does all steps without a confirm between them and ends with one review card of all commits (preset Task (auto); it still asks on a failing check, a budget, an approve tool and before your branch moves), step is the default; without mode the Jobs place switch decides (setting agent_task_mode_default). A second Task job on the same repo is refused with a reason. Your branch and folder are never touched; nothing is merged or pushed.",
			{ argument("name", "text", false), argument("commits", "int", false), argument("max_steps", "int", false), argument("fail_step", "int", false),
				argument("fail_times", "int", false), argument("max_retries", "int", false), argument("merge", "text", false), argument("mode", "choice", false, { "step", "auto" }) }, UiActionClass::Change, {},
			[this, done, no, number](const Json& arguments)
			{
				const RepositoryRow* repository = navigator.CurrentRepository();
				if (repository == nullptr)
					return no("Open a repository first");
				JobsStubTask options;
				options.mode = Text(arguments, "mode");
				if (!options.mode.empty() && options.mode != "step" && options.mode != "auto")
					return no("mode must be step or auto");
				options.merge = (Text(arguments, "merge") == "yes");
				options.name = Text(arguments, "name");
				options.commits = number(arguments, "commits", 3);
				options.maxSteps = number(arguments, "max_steps", 0);
				options.failStep = number(arguments, "fail_step", 0);
				options.failTimes = number(arguments, "fail_times", 0);
				options.maxRetries = number(arguments, "max_retries", 2);
				const JobsStartResult started = JobsStartStubTask(repository->name, reviewPanel.ShownBranch(), options);
				if (!started.problem.empty())
					return no(started.problem);
				if (!started.refusal.empty())
				{
					ShowPlace(1);
					reviewPanel.ShowAgentBranch();   // the reason is shown on the branch page
					return done("Refused: " + started.refusal);
				}
				if (options.name.empty())
				{
					ShowPlace(1);
					reviewPanel.ShowAgentBranch();
				}
				else
				{
					ShowPlace(8);
					JobsOpen(started.id);
				}
				return done("A Task job started with " + std::to_string(options.commits) + " scripted steps");
			} });
		// Phase 3 step 5b: the merge click walk's two fixtures. Both refuse outside the focus fixture repository (folder focus-demo).
		hub.Register({ "agent.stub_conflict", "Scripted agent Task job with a merge conflict", "Like agent.stub_task commits=1 merge=yes, but the job's step changes src/StubConflict.cpp and, "
			"just after the agent's commit exists, one more commit on your checked-out branch changes the same lines differently (a stand-in for you kept working): the merge playbook "
			"then stops \"Needs you: conflict in src/StubConflict.cpp\". Only in the focus fixture repository (folder focus-demo); refused elsewhere.",
			{ argument("name", "text", false) }, UiActionClass::Change, {},
			[this, done, no](const Json& arguments)
			{
				const RepositoryRow* repository = navigator.CurrentRepository();
				if (repository == nullptr)
					return no("Open a repository first");
				JobsStubTask options;
				options.name = Text(arguments, "name");
				options.commits = 1;
				options.merge = true;
				options.conflict = true;
				const JobsStartResult started = JobsStartStubTask(repository->name, reviewPanel.ShownBranch(), options);
				if (!started.problem.empty())
					return no(started.problem);
				if (!started.refusal.empty())
				{
					ShowPlace(1);
					reviewPanel.ShowAgentBranch();
					return done("Refused: " + started.refusal);
				}
				ShowPlace(8);
				JobsOpen(started.id);
				return done("A Task job started; it will end at a merge conflict");
			} });
		hub.Register({ "agent.stub_dirty", "Make or clean a tracked change", "mode=make appends a line to a tracked file of your checked-out repository (so the working copy has a change), "
			"mode=clean restores that file with git checkout. Nothing else is touched. Only in the focus fixture repository (folder focus-demo); refused elsewhere.",
			{ argument("mode", "text", true) }, UiActionClass::Change, {},
			[done, no](const Json& arguments)
			{
				const std::string mode = Text(arguments, "mode");
				if (mode != "make" && mode != "clean")
					return no("mode must be make or clean");
				const std::string problem = JobsStubDirty(mode == "make");
				return (problem.empty() ? done(mode == "make" ? "notes-dirty.txt is in your repository" : "notes-dirty.txt is gone") : no(problem));
			} });
		hub.Register({ "agent.stub_review", "Scripted agent Review job", "Send the packet of the branch page as a Review job (preset Review a PR) to the scripted executor of the "
			"Local slot, run on the Background lane: 4 journal steps with the tools packet_get, rule_check, symbol_find and findings_collect, 2 findings. No worktree, no commit.",
			{ argument("name", "text", false) }, UiActionClass::Change, {},
			[this, done, no](const Json& arguments)
			{
				const RepositoryRow* repository = navigator.CurrentRepository();
				if (repository == nullptr)
					return no("Open a repository first");
				const JobsStartResult started = JobsStartStubReview(repository->name, reviewPanel.ShownBranch(), Text(arguments, "name"));
				if (!started.problem.empty())
					return no(started.problem);
				return done("A Review job started");
			} });
		// Phase 3 step 3: scripted jobs whose planned steps call tools through the one registry and its sandbox.
		const auto startTools = [this, done, no](const Json& arguments, bool review)
		{
			const RepositoryRow* repository = navigator.CurrentRepository();
			if (repository == nullptr)
				return no("Open a repository first");
			const JobsStartResult started = JobsStartStubTools(repository->name, reviewPanel.ShownBranch(), Text(arguments, "name"), review);
			if (!started.problem.empty())
				return no(started.problem);
			if (!started.refusal.empty())
			{
				ShowPlace(1);
				reviewPanel.ShowAgentBranch();   // the reason is shown on the branch page
				return done("Refused: " + started.refusal);
			}
			if (Text(arguments, "name").empty())
				ShowPlace(1);
			else
			{
				ShowPlace(8);
				JobsOpen(started.id);
			}
			return done(review ? "A Review job started; it tries a write and a search" : "A Task job started; it calls its tools and waits at the Azure DevOps Confirm card");
		};
		hub.Register({ "agent.stub_tools", "Scripted agent tools Task", "Send a scripted Task job (preset Task (step by step), stub model) that calls, in order: index.search, file.write in its worktree, "
			"file.write at the path of your repository, file.write \"../escape.txt\", git.push, ado.comment, tests.targeted and git.commit. Each refusal is journaled with its reason and the job goes on; "
			"ado.comment waits on a Confirm card (\"Post comment to Azure DevOps?\"). name: the job's title. Nothing is pushed, merged or sent; your folder is not touched.",
			{ argument("name", "text", false) }, UiActionClass::Change, {},
			[startTools](const Json& arguments) { return startTools(arguments, false); } });
		hub.Register({ "agent.stub_tools_review", "Scripted agent tools Review", "Send a scripted Review job that calls file.write once (refused: review jobs do not change files) and index.search (allowed). "
			"name: the job's title.", { argument("name", "text", false) }, UiActionClass::Change, {},
			[startTools](const Json& arguments) { return startTools(arguments, true); } });
		// Phase 3 step 4: the PR review job and its evaluation (tests/ui/prreview.rsui). Plan: docs/plans/prreview.md.
		hub.Register({ "review.mode", "Choose who explains the review", "rules: the review job has no model step and uses 0 tokens; local: the local model writes the reason and the order of "
			"each finding (it never adds one). Sets the review_source setting.", { argument("source", "choice", true, { "rules", "local" }) }, UiActionClass::Change, {},
			[done](const Json& arguments)
			{
				RedSquirrelCapabilities::SetSetting("review_source", Text(arguments, "source"));
				return done("The review source is " + Text(arguments, "source"));
			} });
		hub.Register({ "review.start", "Review with agent", "Start a Review job for a branch (empty: the one the review page shows). It reads only; findings appear in the Jobs place.",
			{ argument("branch", "text", false) }, UiActionClass::Change, {},
			[this, done, no](const Json& arguments)
			{
				const RepositoryRow* repository = navigator.CurrentRepository();
				if (repository == nullptr)
					return no("Open a repository first");
				std::string target = Text(arguments, "branch");
				if (target.empty())
					target = reviewPanel.ShownBranch();
				const JobsStartResult started = JobsStartReview(repository->name, target);
				if (!started.problem.empty())
					return no(started.problem);
				if (!started.refusal.empty())
					return no(started.refusal);
				return done("A Review job started for " + target + "; it is in the Jobs place");
			} });
		hub.Register({ "review.stub_fix", "Scripted fix behind Fix this", "Fix this on a finding starts a Task job with a scripted executor (no model): step 1 changes one source file under the agent "
			"worktree, step 2 adds one test file and makes ONE commit \"fix(demo): <rule>\" with a passing test run \"StubTests: 1 passed\". In this build the executor is always the scripted one.",
			{}, UiActionClass::Change, {}, [done](const Json&) { return done("Fix this uses the scripted executor"); } });
		hub.Register({ "review.eval_seed", "Save an earlier review run", "Test hook: saves earlier review runs as the last run, deterministic: today's scores with one finding found fewer.",
			{ argument("runs", "text", false) }, UiActionClass::Change, {},
			[done, no](const Json& arguments)
			{
				int runs = 1;
				const std::string text = Text(arguments, "runs");
				if (!text.empty() && (std::from_chars(text.data(), text.data() + text.size(), runs).ec != std::errc() || runs < 1 || runs > 5))
					return no("runs is a number from 1 to 5");
				ReviewEvalService::Shared().SeedLastRun(runs, 1);
				return done("Saved " + std::to_string(runs) + " earlier review run" + (runs == 1 ? "" : "s"));
			} });
		hub.Register({ "review.eval", "Run the review evaluation", "Scores the known review cases (tests/eval/reviews.json) with the Review job on the Background lane and shows them in Tests > Review eval. "
			"source: rules or local (default: the review source setting).", { argument("source", "choice", false, { "rules", "local" }) }, UiActionClass::Change, {},
			[this, done, no](const Json& arguments)
			{
				const std::string source = Text(arguments, "source").empty() ? ReviewSourceSetting() : Text(arguments, "source");
				const std::string problem = ReviewEvalStart(AgentBranchRepository(), source);
				if (!problem.empty())
					return no(problem);
				ShowPlace(6);
				testsPlace.SetTab(4);
				return done("The review evaluation started (" + source + ")");
			} });
		// Phase 3 step 6a: failure triage (tests/ui/triage.rsui). Plan: docs/plans/triage.md. A Review-kind job that reads a failed Nightly report; nothing is written.
		{
			JobsTriageHooks hooks;
			hooks.storeRoot = [this] { return nightly.StoreRoot(); };
			hooks.report = [this](int seq) { return nightly.ReportBySeq(seq); };
			hooks.reason = [this] { return nightly.TriageReason(); };
			hooks.openTest = [this](const std::string& path, int line)
			{
				ShowPlace(0);
				atlas.ShowSection(GUI_RedSquirrelAtlas::SectionAtlas);
				atlas.OpenFile(path, (std::max)(1, line));
			};
			hooks.openCommit = [this](const std::string& sha)
			{
				ShowPlace(7);
				gitPlace.SetPage(3);
				return gitPlace.ShowCommit(sha);
			};
			hooks.openReport = [this](int seq)
			{
				ShowPlace(8);
				return nightly.OpenReportSeq(seq);
			};
			hooks.summaryReason = [this] { return nightly.SummaryReason(); };
			JobsSetTriageHooks(std::move(hooks));
			// Phase 3 step 6d: the Nightly summary (tests/ui/nightlysummary.rsui). Plan: docs/plans/nightlysummary.md.
			nightly.SetSummaryHandler([this](int seq)
				{
					const RepositoryRow* repository = navigator.CurrentRepository();
					const JobsStartResult started = JobsStartNightlySummary(repository != nullptr ? repository->name : std::string(), seq);
					if (!started.problem.empty())
						return started.problem;
					if (!started.refusal.empty())
						return started.refusal;
					ShowPlace(8);
					JobsOpen(started.id);   // the summary card is on the job's page
					return std::string();
				});
			nightly.SetTriageHandler([this](int seq)
				{
					const RepositoryRow* repository = navigator.CurrentRepository();
					const JobsStartResult started = JobsStartTriage(repository != nullptr ? repository->name : std::string(), seq);
					if (!started.problem.empty())
						return started.problem;
					if (!started.refusal.empty())
						return started.refusal;
					ShowPlace(8);
					JobsOpen(started.id);   // the triage cards are on the job's page
					return std::string();
				});
		}
		hub.Register({ "agent.stub_nightly_fail", "Seed a failed Nightly night", "Test hook for the failure triage walk: the demo Nightly store holds five seeded reports, oldest first; the newest "
			"failed with 4 failed tests (2 of one signature in two suites, 1 other, 1 known flaky). Their commits are origin/master and story/2201-retrigger-review of the open repository (the focus fixture).",
			{ argument("nights", "text", false) }, UiActionClass::Change, {},
			[this, done, no](const Json& arguments)
			{
				const std::string nights = Text(arguments, "nights");
				if (!nights.empty() && nights != "5" && nights != "7")
					return no("nights is 5 or 7 (7 adds two later failed nights for the Nightly summary walk)");
				const RepositoryRow* repository = navigator.CurrentRepository();
				const std::string problem = nightly.StubFailedNight(repository != nullptr ? repository->rootPath : std::string(), "story/2201-retrigger-review", nights == "7");
				return (problem.empty() ? done(nights == "7" ? "Seven Nightly reports are seeded; the newest failed" : "Five Nightly reports are seeded; the newest failed") : no(problem));
			} });
		hub.Register({ "nightly.summary", "Summarize a Nightly report", "Start the Nightly summary job on a Nightly report (the newest by default), the same as the Summarize button. It reads only: "
			"compares the night with the previous ones (new, fixed, still failing), lists the flaky tests, the slowest suites and timing changes, and counts the commits in range. Opens the job in the Jobs place.",
			{ argument("report", "text", false) }, UiActionClass::Change, {},
			[this, done, no](const Json& arguments)
			{
				const std::string text = Text(arguments, "report");
				int seq = 0;
				if (!text.empty() && text != "latest" && (std::from_chars(text.data(), text.data() + text.size(), seq).ec != std::errc() || seq < 1))
					return no("report is latest or a report number");
				const RepositoryRow* repository = navigator.CurrentRepository();
				const JobsStartResult started = JobsStartNightlySummary(repository != nullptr ? repository->name : std::string(), seq);
				if (!started.problem.empty())
					return no(started.problem);
				if (!started.refusal.empty())
					return no(started.refusal);
				ShowPlace(8);
				JobsOpen(started.id);
				return done("A Nightly summary job started; it is in the Jobs place");
			} });
		hub.Register({ "triage.start", "Triage failures", "Start the failure triage job on a Nightly report (the newest failed one by default), the same as the Triage failures button. It reads only: "
			"groups the failures, checks known flaky tests, ranks the suspect commits and drafts bug reports. Opens the job in the Jobs place.",
			{ argument("report", "text", false) }, UiActionClass::Change, {},
			[this, done, no](const Json& arguments)
			{
				const std::string text = Text(arguments, "report");
				int seq = 0;
				if (!text.empty() && text != "latest" && (std::from_chars(text.data(), text.data() + text.size(), seq).ec != std::errc() || seq < 1))
					return no("report is latest or a report number");
				const RepositoryRow* repository = navigator.CurrentRepository();
				const JobsStartResult started = JobsStartTriage(repository != nullptr ? repository->name : std::string(), seq);
				if (!started.problem.empty())
					return no(started.problem);
				if (!started.refusal.empty())
					return no(started.refusal);
				ShowPlace(8);
				JobsOpen(started.id);
				return done("A failure triage job started; it is in the Jobs place");
			} });
		// Phase 3 step 6b: the regression bisect (tests/ui/bisect.rsui). Plan: docs/plans/bisect.md. A Review-kind job in its own detached worktree; it reads and runs, nothing is written.
		hub.Register({ "agent.stub_bisect", "Seed a scripted bisect range", "Test hook for the regression bisect walk: makes the branch stub/bisect-range with count commits on top of origin/master "
			"(made in a temporary worktree; your checkout is not touched) and arms the scripted oracle: the test fails from commit bad_from on and commit no_build does not build. nightly=yes also "
			"points the failing Nightly report of agent.stub_nightly_fail at the new tip. Only in the focus fixture repository (folder focus-demo).",
			{ argument("count", "text", false), argument("bad_from", "text", false), argument("no_build", "text", false), argument("nightly", "text", false) }, UiActionClass::Change, {},
			[this, done, no](const Json& arguments)
			{
				const auto number = [&arguments](const char* name, int fallback, int& value)
				{
					const std::string text = Text(arguments, name);
					value = fallback;
					return (text.empty() || std::from_chars(text.data(), text.data() + text.size(), value).ec == std::errc());
				};
				int count = 10;
				int badFrom = 7;
				int noBuild = 5;
				if (!number("count", 10, count) || !number("bad_from", 7, badFrom) || !number("no_build", 5, noBuild))
					return no("count, bad_from and no_build are numbers");
				const std::string nightlyText = Text(arguments, "nightly");
				const bool pointNightly = (nightlyText == "yes" || nightlyText == "true");
				// The commits are made on the background queue and the script's next step waits for them (PendingWork).
				if (const std::string problem = JobsStubBisect(count, badFrom, noBuild, [this, pointNightly](const std::string& madeProblem, const std::vector<std::string>& shas)
					{
						if (!madeProblem.empty())
						{
							Log(LogLevel::Warning, "agent.stub_bisect: " + madeProblem);
							return;
						}
						if (!pointNightly)
							return;
						const RepositoryRow* repository = navigator.CurrentRepository();
						if (const std::string nightlyProblem = nightly.StubFailedNight(repository != nullptr ? repository->rootPath : std::string(), shas.back()); !nightlyProblem.empty())
							Log(LogLevel::Warning, "agent.stub_bisect: " + nightlyProblem);
					}); !problem.empty())
					return no(problem);
				return done("stub/bisect-range is made with " + std::to_string(count) + " commits; the test fails from commit " + std::to_string(badFrom) + " on, commit " + std::to_string(noBuild) + " does not build");
			} });
		hub.Register({ "bisect.start", "Find the commit", "Start the regression bisect job: the first commit after `good` up to `bad` (shas or refs) at which the gtest filter `test` fails, found in the job's own "
			"detached worktree by halving the range. Read only: your branch, index and folder are not touched, nothing is committed or pushed. Opens the job in the Jobs place.",
			{ argument("good", "text", true), argument("bad", "text", true), argument("test", "text", true) }, UiActionClass::Change, {},
			[this, done, no](const Json& arguments)
			{
				const RepositoryRow* repository = navigator.CurrentRepository();
				const JobsStartResult started = JobsStartBisect(repository != nullptr ? repository->name : std::string(), Text(arguments, "good"), Text(arguments, "bad"), Text(arguments, "test"));
				if (!started.problem.empty())
					return no(started.problem);
				if (!started.refusal.empty())
					return no(started.refusal);
				ShowPlace(8);
				JobsOpen(started.id);
				return done("A bisect job started; it is in the Jobs place");
			} });
		hub.Register({ "agent.stub_mcp_pending", "Seed an MCP approval card", "Test hook for the MCP Confirm card: makes a job of the executor mcp that waits for you on an approve-class tool "
			"(tool: ado.comment, ado.set_state or ado.link; default ado.comment) with the arguments text=Looks fine, and opens it in the Jobs place. Approve or Decline records the answer; nothing is sent.",
			{ argument("tool", "choice", false, { "ado.comment", "ado.set_state", "ado.link" }) }, UiActionClass::Change, {},
			[this, done](const Json& arguments)
			{
				const std::string tool = Text(arguments, "tool");
				JobsStubMcpPending(tool.empty() ? std::string("ado.comment") : tool);
				ShowPlace(8);
				return done("An MCP job waits for you on a Confirm card");
			} });
		hub.Register({ "agent.stub_speed", "Scripted agent speed", "How long each scripted step of the next agent jobs takes: slow (about 1.5 s, so Running can be seen) or fast (about 0.1 s).",
			{ argument("mode", "choice", true, { "slow", "fast" }) }, UiActionClass::Change, {},
			[done](const Json& arguments)
			{
				JobsSetSlow(Text(arguments, "mode") == "slow");
				return done("The scripted agent steps run " + Text(arguments, "mode"));
			} });
		hub.Register({ "app.restart_soft", "Simulate a restart of the app", "Close and reopen the app's state without leaving the script: the agent jobs are read from disk again, "
			"and the ones that were Running or Waiting for you read Stopped (app closed).",
			{}, UiActionClass::Change, {},
			[done](const Json&)
			{
				JobsRestartSoft();
				return done("The app's state is read again");
			} });
		hub.Register({ "tests.tab", "Tests tab", "Show Static, Integration, Reports, Nightly, Review eval, Bench or Log in the Tests place (pr: Git › PR & commit, where it moved).",
			{ argument("tab", "choice", true, { "static", "integration", "reports", "nightly", "review_eval", "bench", "log", "pr" }) }, UiActionClass::Navigate, {},
			[this, done](const Json& arguments)
			{
				const std::string tab = Text(arguments, "tab");
				if (tab == "pr")
				{
					gitPlace.SetPage(2);
					ShowPlace(7);
					return done("PR & commit is in the Git place");
				}
				ShowPlace(6);
				testsPlace.SetTab(tab == "integration" ? 1 : tab == "reports" ? 2 : tab == "nightly" ? 3 : tab == "review_eval" ? 4 : tab == "bench" ? 5 : tab == "log" ? 6 : 0);
				return done("Tests shows " + tab);
			} });
		// Git › PR & commit. The tests.pr.* ids are the same actions under their old names, so scripts and callers keep working.
		for (const char* id : { "git.commits.run", "tests.pr.run" })
			hub.Register({ id, "Check commits", "Run the team's pull request rules on base..head (empty: the checked-out branch against the base picked, "
				"or the one found from the upstream, origin/HEAD, main, master or develop).",
				{ argument("range", "text", false), argument("base", "text", false) }, UiActionClass::Navigate, {},
				[this, done, no](const Json& arguments)
				{
					gitPlace.SetPage(2);
					ShowPlace(7);
					const std::string problem = testsPlace.RunPrCheck(Text(arguments, "range"), Text(arguments, "base"));
					return (problem.empty() ? done("The pull request checks started") : no(problem));
				} });
		for (const char* id : { "git.commits.export", "tests.pr.export" })
			hub.Register({ id, "Export PR checks", "Write the PR & commit run on show as md, sarif or json under Reports.",
				{ argument("format", "choice", true, { "md", "sarif", "json" }) }, UiActionClass::Change, [this] { return testsPlace.HasPrCheck(); },
				[this, done, no](const Json& arguments)
				{
					const std::string notice = testsPlace.ExportPrCheck(Text(arguments, "format"));
					return (notice.rfind("Saved", 0) == 0 ? done(notice) : no(notice));
				} });
		hub.Register({ "tests.integration.page", "Integration page", "Show the Editor, Run, Coverage or Processes page of the Integration tab.",
			{ argument("page", "choice", true, GUI_RedSquirrelTestEditor::PageNames()) }, UiActionClass::Navigate, {},
			[this, done](const Json& arguments)
			{
				ShowPlace(6);
				testsPlace.SetTab(1);
				testsPlace.Editor().ShowPage(IndexOf(GUI_RedSquirrelTestEditor::PageNames(), Text(arguments, "page")));
				return done("Integration shows " + Text(arguments, "page"));
			} });
		hub.Register({ "tests.static.run", "Run static checks", "Run the static checks over the repository, the branch's changes or a path, at a level 0 to 3.",
			{ argument("scope", "choice", false, { "repository", "branch", "path" }), argument("level", "int", false) }, UiActionClass::Navigate, {},
			[this, done, no](const Json& arguments)
			{
				ShowPlace(6);
				const std::string scope = Text(arguments, "scope");
				const int level = arguments.contains("level") && arguments["level"].is_number_integer() ? arguments["level"].get<int>() : 1;
				const std::string problem = testsPlace.RunStatic(scope == "branch" ? 1 : scope == "path" ? 2 : 0, (std::clamp)(level, 0, 3));
				return (problem.empty() ? done("The static checks started") : no(problem));
			} });
		hub.Register({ "tests.tools.set", "Analyser on or off", "Switch one analyser (msvc, clang-tidy, cppcheck) on or off on Tests > Static and pick its level: bugs, recommended or full.",
			{ argument("tool", "choice", true, { "msvc", "clang-tidy", "cppcheck" }), argument("on", "choice", true, { "true", "false" }),
				argument("level", "choice", false, { "bugs", "recommended", "full" }) }, UiActionClass::Change, {},
			[this, done, no](const Json& arguments)
			{
				const std::string problem = testsPlace.SetTool(Text(arguments, "tool"), Text(arguments, "on") != "false", Text(arguments, "level"));
				return (problem.empty() ? done("Tool " + Text(arguments, "tool") + " is set") : no(problem));
			} });
		hub.Register({ "tests.compiledb.prepare", "Prepare compile database", "Configure the repository with CMake (no build) so the analysers get its real compiler flags.", {},
			UiActionClass::Change, {},
			[this, done, no](const Json&)
			{
				const std::string problem = testsPlace.PrepareCompileDbNow();
				return (problem.empty() ? done("Preparing the compile database") : no(problem));
			} });
		hub.Register({ "tests.static.export", "Export static report", "Write the shown static run as a report: html, md, sarif, junit, csv or json.",
			{ argument("format", "choice", true, { "html", "md", "sarif", "junit", "csv", "json" }) }, UiActionClass::Change, [this] { return testsPlace.HasRun(); },
			[this, done, no](const Json& arguments)
			{
				const std::string notice = testsPlace.ExportShown(Text(arguments, "format"));   // "Saving ..." once the task is started
				return (notice.rfind("Saving", 0) == 0 || notice.rfind("Saved", 0) == 0 ? done(notice) : no(notice));
			} });
		hub.Register({ "tests.report.import", "Import a report", "Import a static report or packet JSON from a path into the Reports tab.", { argument("path", "text", true) },
			UiActionClass::Change, {},
			[this, done, no](const Json& arguments)
			{
				ShowPlace(6);
				testsPlace.SetTab(2);
				const std::string notice = testsPlace.ImportReport(Text(arguments, "path"));
				return (notice.rfind("Importing", 0) == 0 || notice.rfind("Imported", 0) == 0 ? done(notice) : no(notice));
			} });
		// The Flows place's Library: the view, its filters, and a preset opened, dry run, run or rated.
		hub.Register({ "flowlib.view", "Playbooks view", "Show the Library of presets or the playbook editor in Playbooks.", { argument("view", "choice", true, { "library", "editor" }) },
			UiActionClass::Navigate, {},
			[this, done](const Json& arguments)
			{
				OpenPlace("flows");
				flowEditor.ShowView(Text(arguments, "view") == "library" ? GUI_RedSquirrelFlowEditor::View::Library : GUI_RedSquirrelFlowEditor::View::Editor);
				return done("Playbooks shows the " + Text(arguments, "view"));
			} });
		hub.Register({ "flowlib.filter", "Filter the library", "Filter the playbook library by section (PR, Ask & Atlas, Tests, Code analysis, Process, Flow pack; empty for all), tag and search text.",
			{ argument("section", "text", false), argument("tag", "text", false), argument("search", "text", false) }, UiActionClass::Navigate, {},
			[this, done](const Json& arguments)
			{
				OpenPlace("flows");
				flowEditor.ShowView(GUI_RedSquirrelFlowEditor::View::Library);
				GUI_RedSquirrelFlowLibrary& library = flowEditor.PresetLibrary();
				if (arguments.contains("section"))
					library.SetSection(Text(arguments, "section") == "all" ? std::string() : Text(arguments, "section"));
				if (arguments.contains("tag"))
					library.SetTag(Text(arguments, "tag") == "any" ? std::string() : Text(arguments, "tag"));
				if (arguments.contains("search"))
					library.SetSearch(Text(arguments, "search"));
				{ const size_t shown = library.Shown().size(); return done(std::to_string(shown) + (shown == 1 ? " playbook shown" : " playbooks shown")); }
			} });
		const auto presetAction = [this, done, no](int runKind, const char* what)
		{
			return [this, done, no, runKind, what](const Json& arguments)
			{
				OpenPlace("flows");
				const std::string problem = flowEditor.OpenPreset(Text(arguments, "preset"), runKind);
				return (problem.empty() ? done(std::string(what) + " " + Text(arguments, "preset")) : no(problem));
			};
		};
		hub.Register({ "flowlib.preview", "Preview a playbook", "Open the library's preview sheet on a preset (by id) or a playbook (by name); empty closes it.",
			{ argument("preset", "text", false), argument("flow", "text", false) }, UiActionClass::Navigate, {},
			[this, done, no](const Json& arguments)
			{
				OpenPlace("flows");
				flowEditor.ShowView(GUI_RedSquirrelFlowEditor::View::Library);
				const std::string key = !Text(arguments, "preset").empty() ? "preset:" + Text(arguments, "preset")
					: !Text(arguments, "flow").empty() ? "flow:" + Text(arguments, "flow") : std::string();
				const std::string problem = flowEditor.PresetLibrary().Preview(key);
				return (problem.empty() ? done(key.empty() ? "Closed the preview" : "Previewing " + key) : no(problem));
			} });
		hub.Register({ "flowlib.new", "New playbook", "Open an empty playbook (Start and End) in the playbook editor.", {}, UiActionClass::Navigate, {},
			[this, done](const Json&)
			{
				OpenPlace("flows");
				flowEditor.NewFlow();
				return done("A new playbook is open");
			} });
		hub.Register({ "flowlib.panels", "Editor panels", "Show or fold the playbook editor's palette and inspector panels.",
			{ argument("palette", "choice", false, { "on", "off" }), argument("inspector", "choice", false, { "on", "off" }) }, UiActionClass::Navigate, {},
			[this, done](const Json& arguments)
			{
				const bool palette = arguments.contains("palette") ? Text(arguments, "palette") == "on" : flowEditor.PaletteShown();
				const bool inspector = arguments.contains("inspector") ? Text(arguments, "inspector") == "on" : flowEditor.InspectorShown();
				flowEditor.SetPanels(palette, inspector);
				return done("The editor's panels are set");
			} });
		hub.Register({ "flowlib.open", "Open a preset", "Open a playbook preset in the editor (a copy; Save keeps it as yours).", { argument("preset", "text", true) },
			UiActionClass::Navigate, {}, presetAction(0, "Opened") });
		hub.Register({ "flowlib.dry_run", "Dry run a preset", "Open a playbook preset and dry run it: model and changing steps are stubbed.", { argument("preset", "text", true) },
			UiActionClass::Navigate, {}, presetAction(1, "Dry run of") });
		hub.Register({ "flowlib.run", "Run a preset", "Open a playbook preset and run it (offline only presets without a model step).", { argument("preset", "text", true) },
			UiActionClass::Change, {}, presetAction(2, "Running") });
		hub.Register({ "flowlib.rate", "Rate a preset", "Save a tester's rating (1 to 5, 0 for none) and note for a playbook preset.",
			{ argument("preset", "text", true), argument("rating", "text", true), argument("note", "text", false) }, UiActionClass::Change, {},
			[this, done, no](const Json& arguments)
			{
				const std::string problem = flowEditor.PresetLibrary().Rate(Text(arguments, "preset"), std::atoi(Text(arguments, "rating").c_str()), Text(arguments, "note"));
				return (problem.empty() ? done("Rated " + Text(arguments, "preset")) : no(problem));
			} });
		hub.Register({ "pr.preset", "Packet from a preset", "In the PR packet, take a playbook preset: a PR prompt preset becomes the packet playbook, any other opens in Playbooks.",
			{ argument("preset", "text", true) }, UiActionClass::Navigate, {},
			[this, done, no](const Json& arguments)
			{
				const std::string problem = reviewPanel.StudioInView().PickPreset(Text(arguments, "preset"));
				return (problem.empty() ? done("Took the preset " + Text(arguments, "preset")) : no(problem));
			} });
		// The flow canvas in front, for the run view's actions: the Flows place, or the Integration editor's test canvas.
		const auto activeCanvas = [this]() -> GUI_RedSquirrelFlowEditor*
		{
			if (CurrentPlace() == "tests" && testsPlace.Tab() == 1 && testsPlace.Editor().Page() == 0)
				return testsPlace.Editor().FlowCanvas();
			return (CurrentPlace() == "flows" ? &flowEditor : nullptr);
		};
		const char* const noCanvas = "Open a playbook in Playbooks, or the Integration editor in Tests, first";
		hub.Register({ "flow.run", "Run the open playbook", "Run the open playbook: in Playbooks a normal run (with its breakpoints), in the Integration editor a simulation with the machine steps stubbed.",
			{}, UiActionClass::Change, {},
			[activeCanvas, noCanvas, done, no](const Json&)
			{
				GUI_RedSquirrelFlowEditor* canvas = activeCanvas();
				if (canvas == nullptr)
					return no(noCanvas);
				const std::string problem = canvas->RunNow(false);
				return (problem.empty() ? done("The playbook runs") : no(problem));
			} });
		hub.Register({ "flow.dry_run", "Dry run the open playbook", "Run only the logic of the open playbook (Flow, Logic, Loop); tools, models and APACE steps are stubbed and marked.",
			{}, UiActionClass::Navigate, {},
			[activeCanvas, noCanvas, done, no](const Json&)
			{
				GUI_RedSquirrelFlowEditor* canvas = activeCanvas();
				if (canvas == nullptr)
					return no(noCanvas);
				const std::string problem = canvas->RunNow(true);
				return (problem.empty() ? done("The dry run started") : no(problem));
			} });
		hub.Register({ "flow.step", "Step the open playbook once", "Run the next node of the open playbook and pause (starts a run that pauses after Start when none is going).",
			{}, UiActionClass::Change, {},
			[activeCanvas, noCanvas, done, no](const Json&)
			{
				GUI_RedSquirrelFlowEditor* canvas = activeCanvas();
				if (canvas == nullptr)
					return no(noCanvas);
				const std::string problem = canvas->StepOnce();
				return (problem.empty() ? done("Stepped once") : no(problem));
			} });
		hub.Register({ "flow.scroll", "Scroll the playbook canvas", "Move the canvas in front by most of a page, as a click on its scroll bar does.",
			{ argument("to", "choice", true, { "left", "right", "up", "down" }) }, UiActionClass::Navigate, {},
			[activeCanvas, noCanvas, done, no](const Json& arguments)
			{
				GUI_RedSquirrelFlowEditor* canvas = activeCanvas();
				if (canvas == nullptr || !canvas->HasFlow())
					return no(noCanvas);
				const std::string to = Text(arguments, "to");
				canvas->ScrollCanvasPage(to == "right" ? 1.0f : to == "left" ? -1.0f : 0.0f, to == "down" ? 1.0f : to == "up" ? -1.0f : 0.0f);
				return done("Scrolled the canvas " + to);
			} });
		hub.Register({ "flow.breakpoint", "Toggle a breakpoint", "Pause before a node of the open playbook: the node by name, or the selected one.",
			{ argument("node", "text", false) }, UiActionClass::Navigate, {},
			[activeCanvas, noCanvas, done, no](const Json& arguments)
			{
				GUI_RedSquirrelFlowEditor* canvas = activeCanvas();
				if (canvas == nullptr || !canvas->HasFlow())
					return no(noCanvas);
				NodeId target = 0;
				const std::string wanted = Text(arguments, "node");
				if (!wanted.empty())
					for (const auto& node : canvas->Graph()->Nodes())
						if (target == 0 && (node->name == wanted || node->Type() == "Node" + wanted))
							target = node->id;
				if (!wanted.empty() && target == 0)
					return no("No node called " + wanted);
				const std::string problem = canvas->ToggleBreakpoint(target);
				return (problem.empty() ? done("Toggled the breakpoint") : no(problem));
			} });
		hub.Register({ "flow.set", "Set a setting of a node", "Set one setting of a node of the open playbook: the node by name or title, the setting by key or label (text: the node's main text field). A number, a toggle (on/off) or a choice is checked.",
			{ argument("node", "text", true), argument("setting", "text", true), argument("value", "text", false) }, UiActionClass::Change, {},
			[activeCanvas, noCanvas, done, no](const Json& arguments)
			{
				GUI_RedSquirrelFlowEditor* canvas = activeCanvas();
				if (canvas == nullptr || !canvas->HasFlow())
					return no(noCanvas);
				const std::string problem = canvas->SetNodeSetting(Text(arguments, "node"), Text(arguments, "setting"), Text(arguments, "value"));
				return (problem.empty() ? done("Set " + Text(arguments, "setting") + " of " + Text(arguments, "node")) : no(problem));
			} });
		hub.Register({ "flow.answer", "Answer the Agent loop banner", "Answer the banner an Agent loop shows when its retries or budget ran out: continue (one more try) or stop. The same as its two buttons.",
			{ argument("choice", "choice", true, { "continue", "stop" }) }, UiActionClass::Change, {},
			[activeCanvas, noCanvas, done, no](const Json& arguments)
			{
				GUI_RedSquirrelFlowEditor* canvas = activeCanvas();
				if (canvas == nullptr || !canvas->HasFlow())
					return no(noCanvas);
				const bool carryOn = (Text(arguments, "choice") == "continue");
				const std::string problem = canvas->AnswerEscalation(carryOn);
				return (problem.empty() ? done(carryOn ? "The Agent loop goes on" : "The Agent loop was stopped") : no(problem));
			} });
		// Building a flow: the quick-add popup, a typed data wire, auto layout, a frame, the shortcuts card, the flow again from its file.
		hub.Register({ "flows.quick_add", "Quick add a step", "Open the quick-add search popup in the open playbook with the text typed; Enter adds the top match.",
			{ argument("query", "text", false) }, UiActionClass::Navigate, {},
			[activeCanvas, noCanvas, done, no](const Json& arguments)
			{
				GUI_RedSquirrelFlowEditor* canvas = activeCanvas();
				if (canvas == nullptr || !canvas->HasFlow())
					return no(noCanvas);
				canvas->OpenQuickAdd(Text(arguments, "query"));
				return done("The quick-add popup is open");
			} });
		hub.Register({ "flows.wire", "Wire two nodes", "Make a typed data wire in the open playbook from a node's output port to another node's input port (nodes by name or title, ports by name or label). A wire the types do not allow is refused with the reason, shown on the canvas.",
			{ argument("from", "text", true), argument("port", "text", true), argument("to", "text", true), argument("toPort", "text", true) }, UiActionClass::Change, {},
			[activeCanvas, noCanvas, done, no](const Json& arguments)
			{
				GUI_RedSquirrelFlowEditor* canvas = activeCanvas();
				if (canvas == nullptr || !canvas->HasFlow())
					return no(noCanvas);
				const std::string problem = canvas->WireByName(Text(arguments, "from"), Text(arguments, "port"), Text(arguments, "to"), Text(arguments, "toPort"));
				return done(problem.empty() ? "Wired " + Text(arguments, "from") + "." + Text(arguments, "port") + " to " + Text(arguments, "to") + "." + Text(arguments, "toPort")
					: "Not wired: " + problem);
			} });
		hub.Register({ "flows.layout", "Auto layout the playbook", "Put the nodes of the open playbook in columns from Start to End.",
			{}, UiActionClass::Change, {},
			[activeCanvas, noCanvas, done, no](const Json&)
			{
				GUI_RedSquirrelFlowEditor* canvas = activeCanvas();
				if (canvas == nullptr || !canvas->HasFlow())
					return no(noCanvas);
				canvas->AutoLayout();
				return done("The playbook is laid out");
			} });
		hub.Register({ "flows.frame", "Frame the selection", "Put a titled frame behind the selected nodes of the open playbook.",
			{ argument("title", "text", false) }, UiActionClass::Change, {},
			[activeCanvas, noCanvas, done, no](const Json& arguments)
			{
				GUI_RedSquirrelFlowEditor* canvas = activeCanvas();
				if (canvas == nullptr || !canvas->HasFlow())
					return no(noCanvas);
				const std::string said = canvas->FrameSelection(Text(arguments, "title"));
				return (said.rfind("Framed", 0) == 0 ? done(said) : no(said));
			} });
		hub.Register({ "flows.shortcuts", "Show the shortcuts", "Open the keyboard shortcuts card of the playbook editor.",
			{}, UiActionClass::Navigate, {},
			[activeCanvas, noCanvas, done, no](const Json&)
			{
				GUI_RedSquirrelFlowEditor* canvas = activeCanvas();
				if (canvas == nullptr || !canvas->HasFlow())
					return no(noCanvas);
				canvas->ShowShortcuts();
				return done("The shortcuts card is open");
			} });
		hub.Register({ "flows.reopen", "Open the saved playbook again", "Read the open playbook again from its saved file (save it first).",
			{}, UiActionClass::Navigate, {},
			[activeCanvas, noCanvas, done, no](const Json&)
			{
				GUI_RedSquirrelFlowEditor* canvas = activeCanvas();
				if (canvas == nullptr || !canvas->HasFlow())
					return no(noCanvas);
				const std::string problem = canvas->Reopen();
				return (problem.empty() ? done("Opened the saved playbook again") : no(problem));
			} });
		hub.Register({ "tests.integration.run", "Run integration tests (Sim)", "Run the open suite of the Integration tab in the simulator. Real runs are refused.", {},
			UiActionClass::Navigate, {},
			[this, done, no](const Json&)
			{
				ShowPlace(6);
				testsPlace.SetTab(1);
				const std::string problem = testsPlace.Editor().RunSuite();
				return (problem.empty() ? done("The suite runs in Sim") : no(problem));
			} });

		hub.Register({ "settings.open", "Open a Settings page", "Open Settings at a page.", { argument("page", "choice", true, Names(kSettingsPages)) }, UiActionClass::Navigate, {},
			[this, done, no](const Json& arguments)
			{
				const std::string page = Text(arguments, "page");
				for (const auto& [name, number] : kSettingsPages)
					if (page == name)
					{
						if ((number == 0 || number == 2) && !RedSquirrelCapabilities::ModelSettings())
							return no("The model pages are not listed in Offline mode");
						settings.OpenAt(number);
						return done("Settings shows " + page);
					}
				return no("No page " + page);
			} });
		// Run APACE, for tests/ui/runapace.rsui: the stand-in program the test build has, set as if a person had chosen it.
		hub.Register({ "apace.use_test_program", "Use the test APACE program", "Test hook: sets Settings > Run APACE to the stand-in program the test build has (fake_apace), "
			"as if it was chosen with Browse. Nothing else can be set this way.", {}, UiActionClass::Change, {},
			[this, done, no](const Json&)
			{
#ifdef REDSQUIRREL_FAKE_APACE
				const std::filesystem::path program = FromUtf8(REDSQUIRREL_FAKE_APACE);
				settings.SetApaceProgram(ToUtf8(program));
				return done("The APACE program is the stand-in " + ToUtf8(program.filename()));
#else
				return no("This build has no stand-in program");
#endif
			} });
		// Test only: the stand-in program copied into the run folder with an Application folder beside it, as APACE has one, so
		// the Run APACE page offers that folder as the working folder (tests/ui/runapace.rsui).
		hub.Register({ "test.apace_program_with_workspace", "Use a test APACE program that has a workspace folder", "Test only (a running script): copies the stand-in "
			"program to fx/apace/_Release in the run folder, makes fx/apace/Application beside it and sets it as the APACE program.", {}, UiActionClass::Change,
			[this] { return (scriptRunning.load()); },
			[this, done, no](const Json&)
			{
#ifdef REDSQUIRREL_FAKE_APACE
				std::error_code error;
				const std::filesystem::path base = std::filesystem::absolute(std::filesystem::path("fx") / "apace", error);
				std::filesystem::create_directories(base / "_Release", error);
				std::filesystem::create_directories(base / "Application", error);
				std::filesystem::copy_file(FromUtf8(REDSQUIRREL_FAKE_APACE), base / "_Release" / "standin.exe", std::filesystem::copy_options::overwrite_existing, error);
				if (error)
					return no("The stand-in could not be copied: " + error.message());
				settings.SetApaceProgram(ToUtf8(base / "_Release" / "standin.exe"));
				return done("The APACE program is the stand-in with an Application folder beside it");
#else
				return no("This build has no stand-in program");
#endif
			} });
		// The local model, for the acceptance walk (tests/ui/localmodel.rsui): a stand-in server in the app, a crash, the model slot, an earlier AnswerEval result.
		hub.Register({ "model.fake_server", "Use a stand-in model server", "Test hook: a stand-in for llama-server inside the app answers with canned, deterministic, streamed text "
			"(no socket, nothing leaves the PC). Writes a tiny model file, fills in Program, Model file and Port of Settings > Local model and shows the model pages (Connected).",
			{ argument("model", "text", false) }, UiActionClass::Change, {},
			[this, done, no](const Json& arguments)
			{
				std::string name = Text(arguments, "model");
				name = ToUtf8(FromUtf8(name.empty() ? std::string("stand-in.gguf") : name).filename());   // a plain file name
				const std::filesystem::path folder = DefaultDataFolder() / "fake-llama";
				std::error_code error;
				std::filesystem::create_directories(folder, error);
				const std::filesystem::path program = folder / "llama-server-stand-in";
				const std::filesystem::path model = folder / FromUtf8(name);
				std::ofstream(program, std::ios::trunc) << "stand-in for llama-server\n";
				std::ofstream(model, std::ios::trunc) << "stand-in weights\n";
				if (!std::filesystem::is_regular_file(program, error) || !std::filesystem::is_regular_file(model, error))
					return no("Could not write the stand-in files in " + ToUtf8(folder) + ". Check that the folder can be written.");
				static const std::shared_ptr<FakeLlamaServer> stand = std::make_shared<FakeLlamaServer>();
				LocalModelManager::Shared().UseBackend([] { return MakeFakeLlamaBackend(stand); }, MakeFakeLlamaTransport(stand));
				bridge.SaveLocalModelSettings({ { "program", ToUtf8(program) }, { "model", ToUtf8(model) }, { "use_gpu", true }, { "context", 8192 }, { "threads", 0 },
					{ "port", 18080 }, { "sha256", "" }, { "host", "127.0.0.1" } });
				settings.ReloadLocalModel();
				RedSquirrelCapabilities::SetMode(ModelMode::Connected);
				return done("Stand-in model server ready; Settings > Local model has " + name);
			} });
		hub.Register({ "model.crash", "Crash the local model", "Test hook: the running model server ends as a crash would; the manager restarts it once.", {}, UiActionClass::Change, {},
			[done, no](const Json&)
			{
				if (LocalModelManager::Shared().State() != LocalModelManager::Status::Ready)
					return no("The local model is not running");
				LocalModelManager::Shared().Crash();
				return done("The model server was killed");
			} });
		hub.Register({ "model.slot", "Choose the model slot", "Which one answers in Ask: the local model (the rules when it is off) or always the rule-based path.",
			{ argument("slot", "choice", true, { "local", "rules" }) }, UiActionClass::Change, {},
			[done](const Json& arguments)
			{
				RedSquirrelCapabilities::SetSetting("model_slot", Text(arguments, "slot"));
				return done("The model slot is " + Text(arguments, "slot"));
			} });
		hub.Register({ "model.eval_seed", "Save an earlier AnswerEval result", "Test hook: saves earlier AnswerEval results as the last run, deterministic, each with one fact fewer than today.",
			{ argument("runs", "text", false) }, UiActionClass::Change, {},
			[done, no](const Json& arguments)
			{
				int runs = 1;
				const std::string text = Text(arguments, "runs");
				if (!text.empty() && (std::from_chars(text.data(), text.data() + text.size(), runs).ec != std::errc() || runs < 1 || runs > 5))
					return no("runs is a number from 1 to 5");
				AnswerEvalService::Shared().SeedLastRun([](const AnswerCase& question, const std::atomic<bool>*)
				{
					AnswerGiven given;
					given.text = FakeLlamaServer::CannedAnswer(question.question);
					given.source = "local";
					given.tokens = static_cast<int>(std::count(given.text.begin(), given.text.end(), ' ')) + 1;
					return given;
				}, runs, 1, 1.2);
				return done("Saved " + std::to_string(runs) + " earlier AnswerEval result" + (runs == 1 ? "" : "s"));
			} });
		hub.Register({ "settings.export", "Export settings", "Write every setting (no key or token) as a JSON file; the default is Exports/settings.json in the data folder.",
			{ argument("path", "text", false) }, UiActionClass::Change, {},
			[this, done](const Json& arguments)
			{
				const std::string path = Text(arguments, "path");
				return done(settings.ExportSettings(path.empty() ? GUI_RedSquirrelSettings::DefaultSettingsFile() : FromUtf8(path)));
			} });
		hub.Register({ "settings.set_ado_replay_folder", "Set the recorded Azure DevOps folder", "Save the folder of recorded Azure DevOps replies (Settings > Connections) and open Azure DevOps again from it; an empty path clears it.",
			{ argument("path", "text", false) }, UiActionClass::Change, {},
			[this, done, no](const Json& arguments)
			{
				const std::string path = Text(arguments, "path");
				const std::string problem = settings.SetAdoReplayFolder(path);
				if (!problem.empty())
					return no(problem);
				return done(path.empty() ? "Recorded Azure DevOps folder cleared" : "Recorded Azure DevOps folder: " + path);
			} });
		hub.Register({ "settings.import", "Import settings", "Read settings from a JSON file; the default is Exports/settings.json in the data folder.",
			{ argument("path", "text", false) }, UiActionClass::Change, {},
			[this, done](const Json& arguments)
			{
				const std::string path = Text(arguments, "path");
				return done(settings.ImportSettings(path.empty() ? GUI_RedSquirrelSettings::DefaultSettingsFile() : FromUtf8(path)));
			} });
#ifdef REDSQUIRREL_WITH_APACE_LINK
		// The APACE link. apace.run is what the Run button of the card does: an action of a person (Approve), never of a tool.
		hub.Register({ "apace.run", "Run a process in APACE", "Start a process in APACE in simulation only, after checking the state of APACE: it answers, the process "
			"exists, somebody is logged in, the licence is valid, global simulation is on (it is switched on when off) and nothing is on hardware.",
			{ argument("process", "text", true) }, UiActionClass::Approve, {},
			[done](const Json& arguments)
			{
				const std::string process = Text(arguments, "process");
				GUI_RedSquirrelApaceLink::Instance().RunProcess(process);
				return done("Asked APACE to run " + process + "; the card and the APACE page show how it goes");
			} });
		// The APACE place's command bar as an action: "run <process>" opens a card, "home" runs the homing process, "axes",
		// "errors" and "reset". An action of a person (Approve): "home" and "reset" act on APACE.
		hub.Register({ "apace.command", "APACE command", "One line for the APACE place's command bar: run <process> (opens its card), home, axes, errors or reset. Simulation only.",
			{ argument("text", "text", true) }, UiActionClass::Approve, {},
			[done](const Json& arguments)
			{
				GUI_RedSquirrelApaceLink::Instance().PlaceCommand(Text(arguments, "text"));
				return done("APACE command: " + Text(arguments, "text"));
			} });
		// Test only (a running script): the stand-in APACE ("SIMULATOR, not APACE") becomes the APACE program, headless, on the port the
		// script names, and the link talks to that port. Nothing else can be set this way.
		hub.Register({ "test.apace_simulator", "Use the APACE simulator", "Test only (a running script): Settings > Run APACE points at the simulator the test build has; "
			"it runs headless on the given port with the given time per node.", { argument("port", "int", true), argument("node_ms", "int", false) },
			UiActionClass::Change, [this] { return (scriptRunning.load()); },
			[this, done, no](const Json& arguments)
			{
#ifdef REDSQUIRREL_APACE_SIMULATOR
				const auto number = [&arguments](const char* name, int fallback)
				{
					return (arguments.contains(name) && arguments[name].is_number_integer() ? arguments[name].get<int>() : fallback);
				};
				const int port = number("port", 0);
				if (port < 1024 || port > 65535)
					return no("port must be 1024 to 65535");
				const auto set = [](const char* name, const std::string& value)
				{
#ifdef _WIN32
					_putenv_s(name, value.c_str());
#else
					setenv(name, value.c_str(), 1);
#endif
				};
				set("APACE_REMOTE_CONTROL_PORT", std::to_string(port));   // the simulator inherits these when Run APACE starts it
				set("APACE_SIMULATOR_HEADLESS", "1");
				set("APACE_SIMULATOR_NODE_MS", std::to_string(number("node_ms", 1000)));
				settings.SetApaceProgram(ToUtf8(FromUtf8(REDSQUIRREL_APACE_SIMULATOR)));
				RedSquirrelCapabilities::SetSetting("apace_port", std::to_string(port));   // the saved port wins, so it is saved too
				GUI_RedSquirrelApaceLink::Instance().UsePort(port);
				return done("The APACE program is the simulator on port " + std::to_string(port));
#else
				(void)arguments;
				return no("This build has no APACE simulator");
#endif
			} });
		// Test only: the Integration tab opens one of the two link sample suites in Link mode ("Link: all pass", "Link: second fails").
		hub.Register({ "test.apace_link_suite", "Open a link test suite", "Test only (a running script): adds the two sample suites that run APACE processes through the link, "
			"opens the named one and switches the Integration tab to Link.", { argument("suite", "text", true) }, UiActionClass::Change, [this] { return (scriptRunning.load()); },
			[this, done, no](const Json& arguments)
			{
				ShowPlace(6);
				testsPlace.SetTab(1);
				const std::string problem = testsPlace.Editor().UseLinkSuite(Text(arguments, "suite"));
				return (problem.empty() ? done("Opened " + Text(arguments, "suite") + " in Link mode") : no(problem));
			} });
		// Test only: flips what the simulator reports (simulation, login, licence, hardware, newverbs, slow), over its own short connection.
		hub.Register({ "test.apace_simulator_set", "Set a simulator switch", "Test only (a running script): what the APACE simulator reports.",
			{ argument("switch", "text", true), argument("value", "int", true) }, UiActionClass::Change, [this] { return (scriptRunning.load()); },
			[done](const Json& arguments)
			{
				const std::string line = "simulator.set " + Text(arguments, "switch") + " " + ((arguments.contains("value") && arguments["value"].is_number_integer() && arguments["value"].get<int>() != 0) ? "1" : "0");
				const int port = GUI_RedSquirrelApaceLink::Instance().Port();
				UiBackground::Instance().Post([line, port] { MakeApaceTcpTransport(port)->Exchange(line, std::chrono::seconds(2)); });
				return done("Sent " + line);
			} });
#endif
		// Test-only actions: enabled only while a --script run drives the app, like test.make_folders, in every build. Outside a script they
		// are not in the action list and a call is refused with a log line (UiActionHub::RunNow). They commit to the open repository, write
		// fixtures or empty stores, so a normal session, a tool call or an AI caller must never reach them.
		for (const char* id : { "agent.stub_task", "agent.stub_review", "agent.stub_tools", "agent.stub_tools_review", "review.eval_seed", "agent.stub_nightly_fail", "agent.stub_mcp_pending", "agent.stub_speed", "agent.stub_executor", "model.fake_server", "model.crash", "model.eval_seed", "bench.stub", "nightly.demo_world" })
		{
			const UiAction* found = hub.Find(id);
			if (found == nullptr)
				continue;
			UiAction guarded = *found;   // a copy: Register replaces the entry of the same id
			guarded.enabled = [this] { return (scriptRunning.load()); };
			hub.Register(std::move(guarded));
		}
		(void)inPlace;
	}
}

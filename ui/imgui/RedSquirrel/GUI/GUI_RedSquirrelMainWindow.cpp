#include "GUI_RedSquirrelMainWindow.h"
#include "RedSquirrelProcess.h"
#include "RedSquirrelFolderPicker.h"
#include "GUI_RedSquirrelAgentBranch.h"
#include "GUI_RedSquirrelAgentCopy.h"
#include "GUI_RedSquirrelAgentCard.h"
#include "GUI_RedSquirrelJobs.h"
#include "RedSquirrelSlowScope.h"
#include <charconv>
#include <thread>
#include "RedSquirrelThreads.h"
#include "RedSquirrelUiBackground.h"
#include "RedSquirrelTaskHub.h"
#include "RedSquirrelFocusHub.h"

#include <algorithm>
#include <vector>
#include <string>
#include <string_view>

#include <map>

#include <chrono>

#include "IconsFontAwesome7.h"
#include "RedSquirrelCapabilities.h"
#include "GUI_RedSquirrelGreyed.h"
#include "GUI_RedSquirrelBadge.h"
#include "GUI_RedSquirrelBlocks.h"
#include "GUI_RedSquirrelIcons.h"
#include "GUI_RedSquirrelMarkdown.h"
#include "GUI_RedSquirrelWidgets.h"
#include "RedSquirrelLog.h"
#include "RedSquirrelPaths.h"
#include "RedSquirrelAppSettings.h"
#include "RedSquirrelSecretStore.h"
#include "RedSquirrelUserData.h"
#include "RedSquirrelWorkState.h"
#include "RSCore.h"
#include "GUI_RedSquirrelMotion.h"
#include "imgui_internal.h"   // DockBuilder for the first-run layout, window scroll for the glide
#include <cfloat>
#include <cmath>
#include <cstdlib>
#include <ctime>

namespace redsquirrel
{
	GUI_RedSquirrelMainWindow::GUI_RedSquirrelMainWindow(RedSquirrelBridge& bridgeToUse)
		: bridge(bridgeToUse), settings(bridgeToUse), chat(bridgeToUse, settings, bridgeToUse.Session()), code(bridgeToUse, chat),
		  navigator(bridgeToUse, chat, code, bridgeToUse.Session(), [this] { settings.Open(); }), atlas(bridgeToUse, chat),
		  flowEditor(bridgeToUse.Session()), reviewPanel(bridgeToUse), testPanel(bridgeToUse), memoryPanel(bridgeToUse)
	{
		testsPlace.Editor().SetSession(&bridgeToUse.Session());   // the Integration editor draws its tests on the flow canvas
	}

	namespace
	{
		// A file of the person's that older versions kept in the start folder: in UserData now, taken over once.
		std::filesystem::path InUserData(const char* name)
		{
			const std::filesystem::path moved = UserDataFolder() / name;
			std::error_code ignored;
			if (!std::filesystem::exists(moved, ignored) && std::filesystem::exists(name, ignored))
			{
				std::filesystem::create_directories(moved.parent_path(), ignored);
				std::filesystem::copy_file(name, moved, ignored);
			}
			return moved;
		}
	}

	GUI_RedSquirrelMainWindow::~GUI_RedSquirrelMainWindow()
	{
		SaveUserData();
	}

	void GUI_RedSquirrelMainWindow::SaveUserData()
	{
		testsPlace.KeepEdits();
		KeepUserData(true);
		// The files are written by the UI background worker, not on the UI thread. UiBackground::Shutdown (called before main
		// returns) runs the queued save first, so closing still waits for it and nothing is lost.
		UiBackground::Instance().Post([]
		{
			UserDataStore::Instance().SaveAll();
		});
	}

	void GUI_RedSquirrelMainWindow::KeepUserData(bool now)
	{
		const ScopedUiArea uiAreaOfEntry("KeepUserData");
		// Once a second: what the panels hold that belongs in UserData, then the autosave of whatever changed (every 30 s).
		const double time = ImGui::GetCurrentContext() != nullptr ? ImGui::GetTime() : 0.0;
		UserDataStore& data = UserDataStore::Instance();
		if (!data.IsOpen())
		{
			if (!userDataSkipLogged)
			{
				userDataSkipLogged = true;   // once: this runs every frame
				Log(LogLevel::Warning, "The user data folder is not open (it could not be created or read?): settings, sessions and prompts are not saved in this run");
			}
			return;
		}
		if (!userDataProblemsShown)
		{
			// A settings or user-data file that could not be read: told once, in the header chip (its tooltip has the words).
			userDataProblemsShown = true;
			const std::vector<std::string> problems = data.TakeOpenProblems();
			if (!problems.empty())
			{
				lastFailure = problems.front() + (problems.size() > 1 ? " " + std::to_string(problems.size() - 1) + " more file(s) were repaired the same way; the log has the list." : std::string());
				lastFailureUntil = time + 30.0;
				lastFailureIsNotice = true;
			}
		}
		if (!settingsSynced && RSCore::Instance().IsRunning())
		{
			// The settings file against the database: a new or lost database gets the person's settings back.
			settingsSynced = true;
			// Every setting is read from the database: on the background worker, the outcome applied on the UI thread.
			UiBackground::Instance().Post([this]
			{
				UserDataStore& store = UserDataStore::Instance();
				std::vector<std::string> restored = SyncSettingsWithUserData(RSCore::Instance().AppConfig(), store);
				if (restored.empty())
					return;
				Log(LogLevel::Info, std::to_string(restored.size()) + " settings restored from " + ToUtf8(store.FileOf("settings")));
				UiBackground::Instance().ToUi([this, restored = std::move(restored)]
				{
					const ModelMode before = RedSquirrelCapabilities::Mode();
					RedSquirrelCapabilities::Load();
					if (RedSquirrelCapabilities::Mode() != before)
						bridge.ApplyModelMode();
					const bool adoRestored = std::any_of(restored.begin(), restored.end(), [](const std::string& key) { return key.rfind("ado_", 0) == 0; });
					if (adoRestored)
						bridge.Session().ReopenAdo();   // the session opened before the settings came back: the replay folder, the mode and the team take effect now
				});
			});
		}
		if (now || time - userDataKeptAt >= 1.0)
		{
			const SlowScope slow("user data keep", SlowKind::Wait);
			userDataKeptAt = time;
			// Only whether a token is set; the token itself stays in the SecretStore.
			data.SetValue("settings", "adoTokenSet", !SecretStore::Hint("ado_pat").empty());
			data.SetValue("settings", "githubTokenSet", !SecretStore::Hint("github_token").empty());
			if (!workRepoId.empty())
				data.SetAt("sessions", { "repositories", workRepoId }, atlas.SessionsState());
			if (WorkState::Instance().IsOpen())
				data.SetValue("prompts", "recent", WorkState::Instance().Prompts());
		}
		{
			const SlowScope slow("user data autosave", SlowKind::Wait);   // starts the write on its own thread (every 30 s)
			data.SaveIfDue();
		}
	}

	void GUI_RedSquirrelMainWindow::Start()
	{
		// The person's data folder first: the sessions, prompts and marks the panels read come from there.
		bridge.WaitForUserData();   // read on its own thread since the bridge was made
		if (!UserDataStore::Instance().IsOpen())
			UserDataStore::Instance().Open(UserDataFolder());   // only when no bridge started it
		RedSquirrelCapabilities::Load();
		lastMode = RedSquirrelCapabilities::Mode();
		gearRecord.Start();
		nightly.SetRepositoryRoot([this] { const RepositoryRow* repository = navigator.CurrentRepository(); return repository != nullptr ? repository->rootPath : std::string(); });
		nightly.Start();
		testsPlace.SetDrawNightly([this](const RedSquirrelTheme& theme) { nightly.DrawSection(theme); });
		{
			GUI_RedSquirrelBench::Hooks benchHooks;
			benchHooks.repositoryRoot = [this] { const RepositoryRow* repository = navigator.CurrentRepository(); return repository != nullptr ? repository->rootPath : std::string(); };
			benchHooks.store = [this] { return nightly.ReportStore(); };
			benchHooks.newestReport = [this] { return nightly.ReportBySeq(0); };
			benchHooks.reportsChanged = [this] { nightly.ReloadReports(); };
			benchHooks.openReport = [this](int seq) { return nightly.OpenReportSeq(seq); };
			benchHooks.triage = [this](int seq) { return nightly.TriageReport(seq); };
			benchHooks.summarize = [this](int seq) { return nightly.SummarizeReport(seq); };
			benchHooks.now = [] { return FormatNightlyTime(NightlyNow()); };
			bench.SetHooks(std::move(benchHooks));
			testsPlace.SetDrawBench([this](const RedSquirrelTheme& theme) { bench.DrawSection(theme); });
		}
		{
			GUI_RedSquirrelActionLogTab::Hooks logHooks;
			logHooks.repositoryRoot = [this] { const RepositoryRow* repository = navigator.CurrentRepository(); return repository != nullptr ? repository->rootPath : std::string(); };
			logHooks.exportFolder = [this] { return testsPlace.ReportsFolder(); };   // the folder the existing report export writes to
			logHooks.exported = [this] { testsPlace.NoteReportsChanged(); };
			logHooks.openNightly = [this] { ShowPlace(6); testsPlace.SetTab(3); };
			logHooks.nightlyLine = [this]
			{
				const HomeNightly card = nightly.HomeCard();
				if (!card.show && !card.running)
					return std::string("No Nightly report yet. The Nightly tab sets the schedule and runs a check.");
				if (card.running)
					return std::string("A Nightly check is running now.");
				return "Last night (" + card.started + "): " + card.overall + ", " + std::to_string(card.failed) + " failed, " + std::to_string(card.flaky) + " flaky.";
			};
			logHooks.runContext = [this]
			{
				MyRunContext context;
				context.repositoryOpen = navigator.RepositoryOpen();
				context.buildPresent = bench.BuildConfigured();
				context.scriptsAllowed = ScriptsAllowed();
				context.apaceProgram = settings.ApaceProgram();
				return context;
			};
			logHooks.runCard = [this](const MyRunCard& card) -> std::string
			{
				switch (card.kind)
				{
				case MyRunKind::TestFilter: return bench.RunPlan({ "My run: " + card.name, card.target, {} });
				case MyRunKind::ClickScript: return bench.RunPlan({ "My run: " + card.name, {}, { card.target } });
				case MyRunKind::Chain:
					OpenPlace("flows");
					return flowEditor.OpenPreset(card.target, 2);
				case MyRunKind::RunApace: return settings.StartApace();
				}
				return {};
			};
			actionLog.SetHooks(std::move(logHooks));
			testsPlace.SetDrawLog([this](const RedSquirrelTheme& theme) { actionLog.DrawSection(theme); });
		}
		if (StartSetupAllowed())
			startSetup.OpenIfAsked();
		navigator.SetReviewBranch([this](const std::string& branchName) { ShowPlace(1); reviewPanel.Review(branchName); });
		reviewPanel.SetOpenName([this](const std::string& name) { ShowPlace(0); atlas.OpenName(name); });
		reviewPanel.SetOpenPreset([this](const std::string& id)
		{
			ShowPlace(5);
			const std::string problem = flowEditor.OpenPreset(id, 0);
			(void)problem;   // the editor shows it in its status line
		});
		reviewPanel.SetOpenFile([this](const std::string& relPath, int line) { ShowPlace(0); atlas.OpenFile(relPath, line); });
		navigator.SetCompanion([this](ImVec2 slot) { if (theme) DrawCompanion(theme->Current(), slot); }, 96.0f);
		navigator.SetGoHome([this] { ShowPlace(4); });
		testsPlace.SetOpenFile([this](const std::string& relPath, int line) { ShowPlace(0); atlas.OpenFile(relPath, line); });
		testsPlace.SetOpenTestBench([this] { showTests = true; });
		testsPlace.SetOpenPlaybook([this](const std::string& name) { ShowPlace(5); flowEditor.OpenFlow(name); });
		// The Code place's Survey sums up the Tests place's newest whole-repository run and sends you there.
		atlas.SetReportsFolder([this] { return testsPlace.ReportsFolder(); });
		reviewPanel.SetReportsFolder([this] { return testsPlace.ReportsFolder(); });
		// The Git place: PR & commit is drawn there and run by the Tests place's engine (its rules, runs and exports); the base
		// picked on Overview is the one it checks against. Update branch › Verify opens the Tests place.
		gitPlace.SetDrawCommitChecks([this](const RedSquirrelTheme& theme) { testsPlace.DrawCommitChecks(theme); });
		gitPlace.SetBaseChanged([this](const std::string& base) { testsPlace.SetPrBase(base); });
		testsPlace.SetPrBaseChanged([this](const std::string& base) { gitPlace.SetBase(base); });
		gitPlace.SetReportsFolder([this] { return testsPlace.ReportsFolder(); });
		gitPlace.SetLaunchTests([this](bool suites)
		{
			ShowPlace(6);
			if (suites)
				testsPlace.SetTab(1);
			else
				testsPlace.RunStatic(1, 1);
		});
		// Overview › Connections: Azure DevOps as Settings › Connections has it; the token only says whether it is set.
		gitPlace.SetAdoStatus([this]
		{
			GUI_RedSquirrelGitPlace::AdoInfo info;
			const std::string organisation = RedSquirrelCapabilities::Setting("ado_organisation");
			const std::string project = RedSquirrelCapabilities::Setting("ado_project");
			info.where = organisation.empty() && project.empty() ? std::string("from the git remote")
				: "dev.azure.com/" + (organisation.empty() ? std::string("<org>") : organisation) + "/" + (project.empty() ? std::string("<project>") : project);
			info.tokenSet = !SecretStore::Hint("ado_pat").empty();
			info.onPrem = bridge.Session().AdoOnPrem();
			if (ado::AdoSync* sync = bridge.Session().Ado(); sync != nullptr)
			{
				info.found = true;
				const ado::AdoSyncStatus status = sync->Status();
				info.available = status.canFetch;
				info.connected = status.fetchedAt > 0 && status.error.empty();
				info.error = status.error;
				info.syncing = status.syncing;
				if (status.fetchedAt > 0)
				{
					const std::int64_t seconds = (std::max)(std::int64_t(0), static_cast<std::int64_t>(std::time(nullptr)) - status.fetchedAt);
					info.lastSync = seconds < 60 ? "just now" : seconds < 3600 ? std::to_string(seconds / 60) + " min ago"
						: seconds < 86400 ? std::to_string(seconds / 3600) + " h ago" : std::to_string(seconds / 86400) + (seconds / 86400 == 1 ? " day ago" : " days ago");
				}
			}
			return info;
		});
		gitPlace.SetOpenConnections([this] { settings.OpenAt(1); });
		gitPlace.SetSyncAdo([this] { return bridge.Session().RefreshAdoOnce(); });
		reviewPanel.SetOpenGit([this](int page)
		{
			gitPlace.SetPage(page);
			ShowPlace(7);
		});
		atlas.SetOpenTests([this](bool run)
		{
			ShowPlace(6);
			testsPlace.ShowStatic(run);
		});
		// One context rail for the Code view and the PR diff: findings from the Tests place's last run (or checked on
		// demand), callers and tests from the Atlas's pages, the story criterion from the review, jumps between the two.
		navigator.SetSessions(&sessions);   // the Ask side bar lists the chats under their session
		code.SetOverlays(&codeOverlays);
		reviewPanel.SetOverlays(&codeOverlays);
		codeOverlays.SetLastRun([this] { return testsPlace.LastRun(); });
		codeOverlays.SetPages([this](const std::string& key) { return atlas.PageFor(key); });
		codeOverlays.SetCriterion([this](const std::string& branchName, const std::string& relPath, const std::string& symbol)
		{
			return reviewPanel.CriterionFor(branchName, relPath, symbol);
		});
		codeOverlays.SetOpenInDiff([this](const std::string& branchName, const std::string& relPath, int line)
		{
			ShowPlace(1);
			reviewPanel.ShowInDiff(branchName, relPath, line);
		});
		codeOverlays.SetOpenAtTip([this](const std::string& relPath, int line)
		{
			ShowPlace(0);
			atlas.OpenFile(relPath, (std::max)(line, 1));   // at a line, so the code shows rather than the summary
		});
		codeOverlays.SetOpenName([this](const std::string& name) { ShowPlace(0); atlas.OpenName(name); });
		sessions.SetOnSwitch([this](const WorkSession& session)
		{
			sessionsRefreshedAt = -10.0;   // the rail and the link rules follow at once
			// The places follow the session: Code shows its tab group; in the PR place its pull request's review opens.
			atlas.UseGroup(session.id, session.kind == WorkSession::Kind::Global ? 0u : ToU32(GUI_RedSquirrelSessions::Colour(session.colour)));
			atlas.SetSessionSource(session.id, session.branch);   // its own pages only for what it changed
			if (frontPanel == 1 && !session.branch.empty())
				reviewPanel.Review(session.branch);
		});
		ShowPlace(4);   // every launch starts at Home
		atlas.SetOpenKey([this](const std::string& key) { OpenKey(key); });
		// After an index run the Atlas drops the pages of what changed; the code panel reads those files again.
		atlas.SetFilesChanged([this](const std::vector<std::string>& files)
		{
			for (const std::string& relPath : files)
				code.Reload(relPath);
		});
		htmlCards.SetOpenLink([this](const std::string& link)
		{
			// A card's link: a repository file opens in the code view, anything else is an Atlas page key. No web.
			if (link.rfind("http:", 0) == 0 || link.rfind("https:", 0) == 0)
				return;
			const std::string relPath = link.substr(0, link.find('#'));
			if (!relPath.empty() && InsideRoot(bridge.Session().Root(), relPath))
			{
				ShowPlace(0);
				atlas.OpenFile(relPath, 0);
			}
			else
				OpenKey(link);
		});
		memoryPanel.SetOpenKey([this](const std::string& key) { OpenKey(key); });
		chat.SetOpenKey([this](const std::string& key) { FollowChatSession(); OpenKey(key); });
		// One selection across the panels: the PR's function on show is the Atlas's page and the side bar's file.
		reviewPanel.SetFollow([this](const std::string& relPath, const std::string& name)
		{
			atlas.FollowKey(name.empty() ? "file:" + relPath : "symbol:" + name);
			navigator.Reveal(relPath);
		});
		// Every copied brief carries the prompt contexts, team and personal, and the context cards between the headers and
		// the brief, so the agent gets them each time.
		AttachAgentCopy(bridge);   // Copy to agent asks the agent_context command through it
		SetBriefWrapper([this](const std::string& brief) { return memoryPanel.Contexts().Apply(WorkState::Instance().ContextBlock() + brief); });
		theme = std::make_unique<GUI_RedSquirrelThemeRuntime>(InUserData("ui.toml"));
		// One reader for files and the Atlas: every file opens as a page of the side panel, drawn by the code panel's
		// summary and code views, with one history per tab.
		code.SetOpenElsewhere([this](const std::string& relPath, int line)
		{
			showAtlas = true;
			atlas.Show();
			atlas.OpenFile(relPath, line);
		});
		code.SetGo([this](const std::string& relPath, const std::string& place) { atlas.GoTo(relPath, place); });
		code.SetWrittenLead([this](const RedSquirrelTheme& current, const std::string& relPath) { return atlas.DrawFileLead(current, relPath); });
		atlas.SetFileRenderer([this](const RedSquirrelTheme& current, const std::string& relPath, const std::string& place)
		{
			code.DrawFile(current, relPath, place);
		});
		chat.SetOpenFile([this](const std::string& relPath, int line)
		{
			FollowChatSession();
			showAtlas = true;
			atlas.Show();
			atlas.OpenFile(relPath, line);
		});
		// A link on an Atlas page (a call site, a flowchart box) moves this tab to that line.
		atlas.SetOpenFile([this](const std::string& relPath, int line)
		{
			atlas.GoTo(relPath, line > 0 ? "code:" + std::to_string(line) : std::string());
		});
		// A code name in the chat (or anywhere Markdown is drawn) opens in the side panel, in its own tab.
		SetInlineCodeAction([this](const std::string& name) { atlas.OpenName(name); });
		// A [link] in any Markdown: an Atlas page key or a repository file opens in the Atlas; a web address is copied.
		SetLinkAction([this](const std::string& target)
		{
			if (target.rfind("http", 0) == 0 || target.rfind("mailto:", 0) == 0)
			{
				ImGui::SetClipboardText(target.c_str());
				return;
			}
			if (target.empty() || target[0] == '#')
				return;
			if (target.rfind("code:", 0) == 0)
			{
				ShowPlace(0);
				atlas.OpenName(target.substr(5));
				return;
			}
			if (target.rfind("file:", 0) == 0 || target.rfind("module:", 0) == 0)
			{
				ShowPlace(0);
				atlas.Open(target.substr(0, target.find(':')), target.substr(target.find(':') + 1));
				return;
			}
			if (target.rfind("note:", 0) == 0 || target.rfind("team:", 0) == 0 || target.rfind("overview:", 0) == 0)
			{
				ShowPlace(0);
				atlas.OpenPage(target);
				return;
			}
			std::string relPath = target.substr(0, target.find('#'));
			if (relPath.rfind("./", 0) == 0)
				relPath = relPath.substr(2);
			ShowPlace(0);
			atlas.Open("file", relPath);
		});
		// A picture line in any Markdown (a note, a chat, an exported page) shows the screenshot as a card.
		SetImageDrawer([this](const RedSquirrelTheme& current, const std::string& path, const std::string& alt, float width)
		{
			// A path in a document is from the repository's root; a screenshot's is whole.
			std::filesystem::path file(path);
			if (file.is_relative() && bridge.Session().IsOpen())
				file = std::filesystem::path(bridge.Session().Root()) / file;
			return screenshots.DrawImage(current, file.generic_string(), alt, width);
		});
		navigator.SetOpenAtlas([this]
		{
			ShowPlace(0);
			atlas.Open("overview", "");
		});
		flowEditor.SetBranches([this]
		{
			// Local branches first, then the server's, each newest first.
			std::vector<std::string> names;
			const GitSnapshot snapshot = bridge.Git().Snapshot();
			for (const GitBranch& branch : snapshot.local)
				names.push_back(branch.name);
			for (const GitBranch& branch : snapshot.remote)
				names.push_back(branch.name);
			return names;
		});
		navigator.SetOpenFlows([this] { ShowPlace(5); });
		navigator.SetHistory([this](int step) { atlas.Step(step); }, [this](int step) { return atlas.CanStep(step); });
		navigator.SetShowInAtlas([this](const std::string& relPath)
		{
			showAtlas = true;
			atlas.Open("file", relPath);
		});
		// The chat's background tray: the index while it runs, the side panel's open question.
		chat.SetBackgroundTasks([this] { return BackgroundTasks(false); });
		chat.SetOpenPicture([this](const std::string& kind, const std::string& target) { atlas.Explain(kind, target); });
		chat.SetOpenDiff([this](const std::string& title, const std::vector<DiffFile>& files) { diffViewer.Show(title, files); });
		// Asking waits while files are parsed (the symbols are not there yet). Linking runs in memory and the links are
		// written in short parts, so from then on questions are answered, with a note that calls may still be missing.
		const auto answering = [this] { const std::string& stage = navigator.Index().stage; return (stage == "resolving" || stage == "graph" || stage == "completed"); };
		chat.SetIndexBusy([this, answering] { return (navigator.Index().running && !answering() ? navigator.Index().Describe() : std::string()); });
		chat.SetIndexNote([this, answering] { return (navigator.Index().running && answering() ? navigator.Index().Describe() : std::string()); });
		chat.SetConversationsChanged([this] {
			navigator.RefreshConversations();
			if (!gitRepoId.empty())
				bridge.GetGitStatus(gitRepoId);   // a finished Build run may have committed a change
		});
		chat.SetOpenTrace([this](const std::string& traceId) {
			tracePanel.Show(traceId);
			LoadTrace(traceId);
		});
		settings.SetAppearanceFile(InUserData("ui.toml"));
		RegisterUiActions();
		// The switches and the session chip run the registered actions, so a click and a tool call take one path.
		const UiCall uiCall = [this](const std::string& id, const Json& arguments) { return RunUiAction(id, arguments).ok; };
		sessions.SetUiCall(uiCall);
		AgentCardSetUiCall(uiCall);
		reviewPanel.SetUiCall(uiCall);
		testsPlace.SetUiCall(uiCall);
		gitPlace.SetUiCall(uiCall);
		guideMe.SetUiCall(uiCall);
		testsPlace.Editor().SetUiCall(uiCall);
		atlas.SetUiCall(uiCall);
		settings.SetUiCall(uiCall);
		settings.SetAdoReplayChanged([this] { bridge.Session().ReopenAdo(); });   // the recorded Azure DevOps folder: read again now
		settings.SetRepositoryFolder([this] { const RepositoryRow* repository = navigator.CurrentRepository(); return (repository != nullptr ? repository->rootPath : std::string()); });
		settings.SetRulesAnswer([this](const std::string& question) { return chat.RulesAnswerText(question); });   // AnswerEval with the model off
		settings.Start();
		navigator.Start();
	}

	void GUI_RedSquirrelMainWindow::PumpEvents()
	{
		if (ado::AdoSync* adoSync = bridge.Session().Ado())   // Auto keeps syncing while someone uses the window
		{
			const ImGuiIO& io = ImGui::GetIO();
			if (io.MouseDelta.x != 0.0f || io.MouseDelta.y != 0.0f || io.MouseWheel != 0.0f || ImGui::IsAnyMouseDown() || io.InputQueueCharacters.Size > 0)
				adoSync->NoteActivity();
		}
		bridge.Session().UiActions().Attach();   // from now on tool calls wait for this window
		{ const SlowScope slow("events ui actions"); bridge.Session().UiActions().Pump(); }
		const SlowScope slowRequests("events ui requests");
		for (const UiRequest& request : bridge.Session().TakeUiRequests())
		{
			if (request.action == "open_file")
			{
				showAtlas = true;
				atlas.Show();
				atlas.OpenFile(request.path, request.line);
			}
			else if (request.action == "pin_file")
				chat.PinFile(request.path);   // with no chat open, a new one starts with the file pinned
			else if (request.action == "show_picture")
				atlas.Explain(request.view, request.target);
			else if (request.action == "show_html")
			{
				std::string problem;
				if (!htmlCards.Show(bridge.Session().Root(), request.view, request.html, request.path, request.target, problem))
					Log(LogLevel::Warning, "show_html: " + problem);
			}
			else if (request.action == "show_place")
			{
				static const std::map<std::string, int> kPlaces = { { "atlas", 0 }, { "pr", 1 }, { "memory", 2 }, { "home", 4 }, { "flows", 5 } };
				if (request.view == "settings")
					settings.Open();
				else if (const auto place = kPlaces.find(request.view); place != kPlaces.end())
					ShowPlace(place->second);
			}
			else if (request.action == "open_page")
				OpenKey(request.target);
			else if (request.action == "screenshot")
				screenshots.Ask(request.view, request.target, request.path);
		}
		for (const Event& event : bridge.PollEvents())
		{
			// A request that threw comes back as a failed Health event no panel waits for: say it, so it is not lost.
			if (event.type == EventType::Health && !event.ok)
			{
				lastFailure = event.error;
				lastFailureIsNotice = false;
				lastFailureUntil = ImGui::GetTime() + 12.0;
			}
			{ const SlowScope slow("event agent copy"); AgentCopyOnEvent(event); }
			{ const SlowScope slow("event settings"); settings.OnEvent(event); }
			{ const SlowScope slow("event chat"); chat.OnEvent(event); }
			{ const SlowScope slow("event navigator"); navigator.OnEvent(event); }
			{ const SlowScope slow("event code"); code.OnEvent(event); }
			{ const SlowScope slow("event review"); reviewPanel.OnEvent(event); }
			{ const SlowScope slow("event tests"); testPanel.OnEvent(event); }
			if (event.type == EventType::GitStatus && event.ctxRepo == gitRepoId && event.ok)
			{
				branch = event.payload.value("branch", "");
				uncommitted = event.payload.value("uncommitted", 0);
			}
			const bool workTreeMayHaveChanged = event.type == EventType::Undo || event.type == EventType::Redo;
			if (workTreeMayHaveChanged && !gitRepoId.empty())
				bridge.GetGitStatus(gitRepoId);
			{ const SlowScope slow("event atlas"); atlas.OnEvent(event); }
		}
		AgentCopyPump();   // finishes a clipboard write another program blocked
	}

	void GUI_RedSquirrelMainWindow::LoadTrace(const std::string& traceId)
	{
		const RunTrace* trace = chat.Trace(traceId);
		if (trace == nullptr)
		{
			tracePanel.LoadTokens({});
			tracePanel.Load(traceId, false, "This run's steps were not seen in this session.", {}, {});
			return;
		}
		std::vector<TraceStepRow> steps;
		for (const RunTraceStep& step : trace->steps)
			steps.push_back({ step.kind, step.name, step.input, step.output, step.error, step.durationMs });
		const std::string summary = "Playbook: " + trace->flow + "   Status: " + trace->status + "   Time: " + std::to_string(trace->totalMs) +
			" ms   Tokens: " + std::to_string(trace->usage.input) + " in, " + std::to_string(trace->usage.output) + " out" +
			(trace->usage.cacheRead > 0 ? ", " + std::to_string(trace->usage.cacheRead) + " from cache" : "");
		std::vector<TraceTokenRow> tokens;
		for (const NodeTokens& step : trace->nodeTokens)
			tokens.push_back({ step.name, step.usage.input, step.usage.output, step.usage.cacheRead, step.calls });
		tracePanel.LoadTokens(std::move(tokens));
		tracePanel.Load(traceId, true, {}, steps, summary);
	}

	// The bar across the top, as in the design: the app and the open project with its branch on the left; the index,
	// a View menu and Settings on the right. It replaces Dear ImGui's menu bar and the status strip at the bottom.
	void GUI_RedSquirrelMainWindow::DrawHeaderBar()
	{
		const ScopedUiArea uiAreaOfEntry("Header");
#ifdef IMGUI_HAS_DOCK
		// Three groups with room between them: on the left the way around (Home, back, forward) and where you are;
		// in the middle the places; on the right the mode, the index and the menus. Each item sits on the bar's middle.
		const RedSquirrelTheme& current = theme->Current();
		const ImVec4 muted = ToVec4(current.Get(Token::TextMuted));
		const float segmentPad = current.metrics.Scaled(3.0f);
		const float tallest = ControlHeight(current);   // every control in the header is one control high
		const float height = tallest + GridUnit(current) * 3.0f;   // 6 px above and below: the bar stays on the grid
		ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(current.metrics.Scaled(14.0f), 0.0f));
		ImGui::PushStyleColor(ImGuiCol_WindowBg, ToVec4(current.Get(Token::Surface0)));
		const ImGuiWindowFlags flags = ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoScrollWithMouse;
		const bool open = ImGui::BeginViewportSideBar("##RedSquirrelHeader", ImGui::GetMainViewport(), ImGuiDir_Up, height, flags);
		ImGui::PopStyleColor();
		ImGui::PopStyleVar();
		if (open)
		{
			const StyleScope style(current);
			const float frameY = (height - ImGui::GetFrameHeight()) * 0.5f;   // where a button or text line starts
			const float gap = current.metrics.Scaled(10.0f);
			const float groupGap = current.metrics.Scaled(22.0f);
			const ImVec2 windowPos = ImGui::GetWindowPos();
			ImDrawList* drawList = ImGui::GetWindowDrawList();
			const auto divider = [&]
			{
				ImGui::SameLine(0.0f, groupGap * 0.5f);
				const float x = ImGui::GetCursorScreenPos().x;
				drawList->AddLine(ImVec2(x, windowPos.y + height * 0.28f), ImVec2(x, windowPos.y + height * 0.72f), ToU32(current.Get(Token::Border)));
				ImGui::Dummy(ImVec2(1.0f, 1.0f));   // the line is an item, so the second half of the gap comes after it
				ImGui::SameLine(0.0f, groupGap * 0.5f);
			};

			// Left: Home, back, forward, then the app and where you are.
			ImGui::SetCursorPosY(frameY);
			// One see-through capsule holding back and forward (Home is the rail's first place); each arrow sits in a round
			// hover spot, and the capsule is as tall as the other buttons on the bar.
			{
				const float side = ImGui::GetFrameHeight();
				const float slot = side * 1.12f;
				const float inset = side * 0.08f;
				const ImVec2 pillMin(ImGui::GetCursorScreenPos().x, windowPos.y + frameY);
				const ImVec2 pillMax(pillMin.x + slot * 2.0f + inset * 2.0f, pillMin.y + side);
				const Rgba surface = current.Get(Token::Surface2);
				const Rgba line = current.Get(Token::Border);
				drawList->AddRectFilled(pillMin, pillMax, ToU32(Rgba{ surface.red, surface.green, surface.blue, 0.55f }), side * 0.5f);
				drawList->AddRect(pillMin, pillMax, ToU32(Rgba{ line.red, line.green, line.blue, 0.7f }), side * 0.5f);
				struct Segment { const char* icon; const char* id; const char* tip; bool enabled; };
				const Segment segments[] = {
					{ ICON_FA_ARROW_LEFT, "back", "Back (Alt+Left)", reviewPanel.CanGoBack() || atlas.CanStep(-1) },
					{ ICON_FA_ARROW_RIGHT, "forward", "Forward (Alt+Right)", atlas.CanStep(1) },
				};
				for (int index = 0; index < 2; ++index)   // back and forward; Home lives in the rail
				{
					const Segment& segment = segments[index];
					const ImVec2 at(pillMin.x + inset + slot * static_cast<float>(index), pillMin.y);
					ImGui::SetCursorScreenPos(at);
					ImGui::PushID(segment.id);
					ImGui::BeginDisabled(!segment.enabled);
					const bool pressed = ImGui::InvisibleButton("##segment", ImVec2(slot, side));
					ImGui::EndDisabled();
					ImGui::PopID();
					const bool hovered = ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled);
					if (hovered || (ImGui::GetIO().NavVisible && ImGui::IsItemFocused()))
						ImGui::SetTooltip("%s", segment.tip);
					const ImVec2 centre(at.x + slot * 0.5f, at.y + side * 0.5f);
					const float radius = side * 0.40f;
					ImU32 ink = ToU32(current.Get(segment.enabled ? Token::Text : Token::TextMuted));
					if (hovered && segment.enabled)
						drawList->AddCircleFilled(centre, radius, ToU32(current.Get(Token::Surface1)), 24);
					const ImVec2 iconSize = ImGui::CalcTextSize(segment.icon);
					DrawLoggedText(drawList, ImVec2(centre.x - iconSize.x * 0.5f, centre.y - iconSize.y * 0.5f), ink, segment.icon);
					if (pressed && segment.enabled)
					{
						if (index == 0 && reviewPanel.CanGoBack())
						{
							ShowPlace(1);
							reviewPanel.GoBack();   // a PR page leaves to its list before the Atlas steps
						}
						else
						{
							ShowPlace(0);
							atlas.Step(index == 0 ? -1 : 1);
						}
					}
				}
				ImGui::SetCursorScreenPos(ImVec2(pillMax.x, pillMin.y));
				ImGui::Dummy(ImVec2(0.0f, side));
			}
			divider();
			ImGui::SetCursorPosY(frameY);
			ImGui::AlignTextToFramePadding();
			// The names on the left end where the chips on the right begin (as measured last frame): in a narrow
			// window or at a large scale they are cut there instead of being drawn under the chips.
			static float rightGroupLeft = 0.0f;
			const bool cutLeftNames = rightGroupLeft > ImGui::GetCursorScreenPos().x;
			// "Clear focus" is drawn right before the chips when the text is cut; the names stop before it, so the two never overlap.
			const float clearReserve = (cutLeftNames && RedSquirrelFocusHub::Instance().Brief().kind != FocusKind::Repo)
				? (ImGui::CalcTextSize("Clear focus").x + ImGui::GetStyle().FramePadding.x * 2.0f + gap) : 0.0f;
			const float namesLeftX = ImGui::GetCursorScreenPos().x;
			if (cutLeftNames)
				ImGui::PushClipRect(ImVec2(namesLeftX, ImGui::GetWindowPos().y),
					ImVec2(rightGroupLeft - gap - clearReserve, ImGui::GetWindowPos().y + ImGui::GetWindowHeight()), true);
			ImGui::TextUnformatted("RedSquirrel");
			const RepositoryRow* repository = navigator.CurrentRepository();
			ImGui::SameLine(0.0f, gap);
			ImGui::SetCursorPosY(frameY);
			ImGui::AlignTextToFramePadding();
			if (repository == nullptr)
				TextColoredWrapped(muted, "No project open");
			else if (!branch.empty() && uncommitted > 0 && current.Crisp())
			{
				// The crisp look colours only what needs a look: the count. The repository and the branch stay quiet.
				TextColoredWrapped(muted, "%s  ·  %s  ·", repository->name.c_str(), branch.c_str());
				ImGui::SameLine(0.0f, ImGui::CalcTextSize("  ").x);
				ImGui::SetCursorPosY(frameY);
				ImGui::AlignTextToFramePadding();
				TextColoredWrapped(ToVec4(current.Get(Token::Warning)), "%d uncommitted", uncommitted);
			}
			else if (!branch.empty() && uncommitted > 0)
				TextColoredWrapped(ToVec4(current.Get(Token::Warning)), "%s  ·  %s  ·  %d uncommitted", repository->name.c_str(), branch.c_str(), uncommitted);
			else
				TextColoredWrapped(muted, "%s%s%s", repository->name.c_str(), branch.empty() ? "" : "  ·  ", branch.c_str());
			ImGui::SameLine(0.0f, gap * 1.4f);
			ImGui::SetCursorPosY(frameY);
			float namesWantedEnd = 0.0f;   // where the names would end with the focus text drawn (screen x)
			// The focus chip: what is selected right now, app-wide. The session chip stays in the code but is not drawn.
			{
				const FocusBrief focus = RedSquirrelFocusHub::Instance().Brief();
				std::string focusText = "Focus: repository";
				if (focus.kind == FocusKind::Branch)
					focusText = "Focus: " + focus.branch;
				else if (focus.kind == FocusKind::PullRequest)
					focusText = "Focus: !" + std::to_string(focus.pullRequest) + " " + focus.branch;
				// When the chips on the right leave no room, the focus text goes first; "Clear focus" stays, whole and
				// clickable, and is never under the chips: with no room at all it sits right before them.
				const bool clearable = focus.kind != FocusKind::Repo;
				const float clearWidth = clearable ? ImGui::CalcTextSize("Clear focus").x + ImGui::GetStyle().FramePadding.x * 2.0f : 0.0f;
				const float namesEnd = cutLeftNames ? rightGroupLeft - gap : FLT_MAX;
				const float focusStart = ImGui::GetCursorScreenPos().x;
				namesWantedEnd = focusStart + ImGui::CalcTextSize(focusText.c_str()).x + (clearable ? gap * 0.6f + clearWidth : 0.0f);
				const bool focusFits = namesWantedEnd <= namesEnd;
				if (cutLeftNames)
				{
					// The focus part may use the room up to the chips: widen the clip the names were drawn in.
					ImGui::PopClipRect();
					ImGui::PushClipRect(ImVec2(namesLeftX, ImGui::GetWindowPos().y),
						ImVec2(rightGroupLeft - gap, ImGui::GetWindowPos().y + ImGui::GetWindowHeight()), true);
				}
				ImGui::AlignTextToFramePadding();   // also for the button alone: it keeps the height of the text line
				if (focusFits)
					ImGui::TextUnformatted(focusText.c_str());
				if (clearable)
				{
					if (focusFits)
						ImGui::SameLine(0.0f, gap * 0.6f);
					else if (focusStart + clearWidth > namesEnd)
						ImGui::SetCursorScreenPos(ImVec2(namesEnd - clearWidth, ImGui::GetCursorScreenPos().y));
					if (ImGui::SmallButton("Clear focus"))
						RedSquirrelFocusHub::Instance().Clear();
					if (!focusFits && ImGui::IsItemHovered())
						ImGui::SetTooltip("%s", focusText.c_str());
				}
			}
			const float leftEnd = ImGui::GetItemRectMax().x - windowPos.x;
			if (cutLeftNames)
				ImGui::PopClipRect();

			// Right: the mode chip, what the index holds, Flows, the menu, Settings.
			std::string status;
			// While indexing the chip still says "symbols" (the count so far), so a script's click "symbols" and a person's eye find the same chip.
			if (repository != nullptr)
				status = navigator.Index().running ? navigator.Index().Describe() + "  ·  " + std::to_string(repository->symbols) + " symbols"
					: std::to_string(repository->files) + (repository->files == 1 ? " file" : " files") + "  ·  " + std::to_string(repository->symbols) + " symbols";
			const bool failing = !lastFailure.empty() && ImGui::GetTime() < lastFailureUntil;
			if (failing)
				status = lastFailureIsNotice ? ICON_FA_TRIANGLE_EXCLAMATION "  A file was repaired" : ICON_FA_TRIANGLE_EXCLAMATION "  A request failed";
			const bool offline = RedSquirrelCapabilities::Mode() == ModelMode::Offline;
			const char* modeLabel = offline ? ICON_FA_PLUG_CIRCLE_XMARK "  No AI" : ICON_FA_PLUG "  Connected";
			// Measured last frame: icon widths and padding differ by font.
			const float rightWidth = headerRightWidth > 0.0f ? headerRightWidth : current.metrics.Scaled(520.0f);
			ImGui::SameLine(ImGui::GetWindowWidth() - ImGui::GetStyle().WindowPadding.x - rightWidth);
			const float rightStart = ImGui::GetCursorScreenPos().x;
			rightGroupLeft = rightStart;
			// How far the right group reaches into the names on the left (0 when it does not).
			// Measured against the names with the focus text, drawn or not: the reserved room of the count chip is
			// handed back before the focus text is dropped, not after.
			const float overlapsNames = (std::max)(0.0f, (std::max)(windowPos.x + leftEnd, namesWantedEnd) + gap - rightStart);
			ImGui::SetCursorPosY(frameY);
			// Offline, the chip explains itself (the same words as Home); connected, it opens the mode's settings.
#ifdef REDSQUIRREL_WITH_APACE_LINK
			// APACE's state at a glance, only in a build with the link; a click opens Settings > Run APACE.
			GUI_RedSquirrelApaceLink::Instance().SetOpenSection([this] { settings.OpenAt(GUI_RedSquirrelSettings::kRunApaceSection); });
			GUI_RedSquirrelApaceLink::Instance().SetOpenPlace([this] { ShowPlace(9); });
			GUI_RedSquirrelApaceLink::Instance().SetOpenReports([this] { ShowPlace(6); testsPlace.SetTab(2); });
			GUI_RedSquirrelApaceLink::Instance().DrawStatusChip(current);
			ImGui::SameLine();
#endif
			if (StatusChip(current, modeLabel, offline ? Token::Success : Token::Accent))
			{
				if (offline)
					ImGui::OpenPopup("##offlineExplained");
				else
					settings.OpenAt(GUI_RedSquirrelSettings::kModeSection);
			}
			if (ImGui::IsItemHovered() || (ImGui::GetIO().NavVisible && ImGui::IsItemFocused()))
				ImGui::SetTooltip("%s", offline ? "No AI model is used. Git fetch and Azure DevOps reads still use the network." : "Connected: the chat and playbooks use the models in Settings.");
			ImGui::SetNextWindowPos(ImVec2(ImGui::GetItemRectMin().x, ImGui::GetItemRectMax().y + current.metrics.Scaled(6.0f)), ImGuiCond_Appearing);
			ImGui::SetNextWindowSize(ImVec2(current.metrics.Scaled(420.0f), 0.0f));
			if (ImGui::BeginPopup("##offlineExplained"))
			{
				ImGui::TextUnformatted(ICON_FA_PLUG_CIRCLE_XMARK "  How RedSquirrel runs");
				ImGui::Spacing();
				ImGui::PushTextWrapPos(0.0f);
				TextColoredWrapped(ToVec4(current.Get(Token::TextSecondary)), "%s", kOfflineExplained);
				ImGui::PopTextWrapPos();
				ImGui::Spacing();
				if (ChipButton(current, ICON_FA_GEAR "  Mode settings##offlineModeSettings"))
				{
					settings.OpenAt(GUI_RedSquirrelSettings::kModeSection);
					ImGui::CloseCurrentPopup();
				}
				ImGui::EndPopup();
			}
			{
				// The status chip: the index, a fetch, a review or a flow at a glance; a click opens the Activity drawer.
				int runningCount = 0;
				for (const auto& task : BackgroundTasks(false))
					runningCount += task.state != MascotHead::Done ? 1 : 0;
				std::string chip = status.empty() ? std::string(ICON_FA_CIRCLE_CHECK "  All quiet") : (failing ? status : std::string(ICON_FA_SIGNAL "  ") + status);
				const bool hubPaused = TaskHub::Instance().Paused();
				if (hubPaused && !failing)
					chip = std::string(ICON_FA_PAUSE "  Paused") + (runningCount > 0 ? "  ·  " + std::to_string(runningCount) + " waiting" : std::string());
				else if (runningCount > 1 && !failing)
					chip += "  ·  " + std::to_string(runningCount) + " running";
				ImGui::SameLine(0.0f, gap);
				ImGui::SetCursorPosY(frameY);
				if (StatusChip(current, (chip + "##activity").c_str(), failing ? Token::Error : hubPaused ? Token::Warning : runningCount > 0 ? Token::Accent : Token::TextMuted))
					activityOpen = !activityOpen;
				if (ImGui::IsItemHovered() || (ImGui::GetIO().NavVisible && ImGui::IsItemFocused()))
					ImGui::SetTooltip(failing ? "%s\nThe log has the details. Click for Activity." : "Activity: what runs in the background. Click to open.", lastFailure.c_str());
				{
					// A slot of steady width for the chip: room for the widest usual text, and never narrower than it has
					// been. The chip keeps its left edge, so while the index counts up nothing in the top bar moves.
					static float widestSlot = 0.0f;
					static float slotGivenUp = 0.0f;   // the part of the reserved room handed back because the names need it
					slotGivenUp = (std::max)(0.0f, slotGivenUp + overlapsNames);
					const float chipWidth = ImGui::GetItemRectSize().x;
					const float chrome = chipWidth - ImGui::CalcTextSize(chip.c_str()).x;   // the padding (and dot) around the words
					const float usual = ImGui::CalcTextSize(ICON_FA_SIGNAL "  99999 files  \xC2\xB7  999999 symbols").x + chrome;
					widestSlot = (std::max)(widestSlot, (std::max)(usual, chipWidth));
					// The reserve is a comfort, not a claim: it shrinks before the chips would cover the names.
					const float spare = (std::max)(0.0f, widestSlot - chipWidth - slotGivenUp);
					slotGivenUp = (std::min)(slotGivenUp, (std::max)(0.0f, widestSlot - chipWidth));
					if (spare >= 1.0f)
					{
						ImGui::SameLine(0.0f, 0.0f);
						ImGui::Dummy(ImVec2(spare, 0.0f));
					}
				}
			}
			divider();
			ImGui::SetCursorPosY(frameY);
			// Record what you do (standalone only, like the camera: it saves a picture of each click), then the camera.
			if (screenshots.Available())
			{
				gearRecord.DrawHeaderControls(current);
				ImGui::SameLine(0.0f, gap * 0.6f);
				ImGui::SetCursorPosY(frameY);
			}
			// The camera first: a round lens the height of the buttons; on hover, what to take and when.
			if (screenshots.Available())
			{
				// The lens wears the accent of the place in front, the one it takes.
				const Place lensPlace = homeActive ? Place::Home : frontPanel == 1 ? Place::Review : frontPanel == 2 ? Place::Memory
					: frontPanel == 5 ? Place::Flows : Place::Atlas;
				screenshots.DrawButton(current, PlaceTheme(current, lensPlace, settings.Appearance().placeColours), ImGui::GetFrameHeight());
				ImGui::SameLine(0.0f, gap * 0.6f);
				ImGui::SetCursorPosY(frameY);
			}
			if (MotionButton(ICON_FA_BARS "  View"))
				ImGui::OpenPopup("##viewMenu");
			if (ImGui::BeginPopup("##viewMenu"))
			{
				DrawMenuContents();
				ImGui::Separator();
				if (ImGui::MenuItem("Exit", "Alt+F4"))
				{
					quitRequested = true;
					WorkState::Instance().SaveNow();
				}
				ImGui::EndPopup();
			}
			headerRightWidth = ImGui::GetItemRectMax().x - rightStart;
			drawList->AddLine(ImVec2(windowPos.x, windowPos.y + height - 1.0f), ImVec2(windowPos.x + ImGui::GetWindowWidth(), windowPos.y + height - 1.0f),
				ToU32(current.Get(Token::Border)));
		}
		ImGui::End();
#endif
	}

	bool GUI_RedSquirrelMainWindow::SeparateChat() const
	{
		return (RedSquirrelCapabilities::Setting("chat_layout") != "beside");
	}

	void GUI_RedSquirrelMainWindow::ShowChatView()
	{
		ShowPlace(0);
		homeActive = false;
		showChat = true;
		chatFront = true;
		flowsInCentre = false;
	}

	void GUI_RedSquirrelMainWindow::DrawMenuContents()
	{
		if (RedSquirrelCapabilities::ChatPanel())
			ImGui::MenuItem(ICON_FA_COMMENTS "  Chat", nullptr, &showChat);
		ImGui::MenuItem(ICON_FA_FOLDER_TREE "  Navigator", nullptr, &showNavigator);
		if (ImGui::MenuItem(ICON_FA_MAP "  Side panel (files and Atlas)", nullptr, atlas.Visible()))
		{
			if (atlas.Visible())
				atlas.Hide();
			else
				atlas.Show();
		}
		ImGui::MenuItem(ICON_FA_CODE_PULL_REQUEST "  PR review", nullptr, &showReview);
#ifdef REDSQUIRREL_WITH_TESTBENCH
		ImGui::MenuItem(ICON_FA_FLASK "  Tests", nullptr, &showTests);
#endif
		if (ImGui::MenuItem(ICON_FA_PLUG "  Start setup (mode and git)"))
			startSetup.Open();
		if (ImGui::MenuItem(ICON_FA_TABLE_COLUMNS "  Reset layout"))
			resetLayout = true;
		if (RedSquirrelCapabilities::ChatPanel())
		{
			bool beside = !SeparateChat();
			if (ImGui::MenuItem(ICON_FA_TABLE_COLUMNS "  Chat beside the Atlas", nullptr, &beside))
				RedSquirrelCapabilities::SetSetting("chat_layout", beside ? "beside" : "separate");   // the layout follows next frame
		}
		if (RedSquirrelCapabilities::Flows())
			if (ImGui::MenuItem(ICON_FA_DIAGRAM_PROJECT "  Playbooks", nullptr, frontPanel == 5 && showFlows))
				ShowPlace(5);
		{
			ImGui::Separator();
			const FeatureState modelChat = RedSquirrelCapabilities::Check(Feature::Chat);
			const bool canUndo = modelChat.allowed && chat.CanUndo();
			if (ImGui::MenuItem(ICON_FA_ROTATE_LEFT "  Undo last step", "Ctrl+Z", false, canUndo) && canUndo)
				chat.Undo();
			if (!modelChat.allowed && ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
				ImGui::SetTooltip("%s", modelChat.reason);
			if (ImGui::MenuItem(ICON_FA_ROTATE_RIGHT "  Redo step", "Ctrl+Y", false, canUndo) && canUndo)
				chat.Redo();
			if (!modelChat.allowed && ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
				ImGui::SetTooltip("%s", modelChat.reason);
		}
		ImGui::Separator();
		if (ImGui::MenuItem(ICON_FA_GEAR "  Settings..."))
			settings.Open();
	}

	void GUI_RedSquirrelMainWindow::DrawWindows()
	{
		const ScopedUiArea uiAreaOfEntry("Window");
		{ const SlowScope slow("windows ui background"); UiBackground::Instance().PumpUi(); }   // what the background queue has to tell the screen (a save that failed)
		PumpEvents();
		WaitingSetIndexProgress(navigator.Index().running, navigator.Index().done, navigator.Index().total);   // for the waits that name the index
		// A new mode shows a different set of windows: arrange them again.
		if (RedSquirrelCapabilities::Mode() != lastMode)
		{
			lastMode = RedSquirrelCapabilities::Mode();
			resetLayout = true;
		}
		{ const SlowScope slow("windows theme refresh", SlowKind::Wait); theme->Refresh(); }
		const RedSquirrelTheme& current = theme->Current();
		// Back and forward: Alt+Left / Alt+Right and the mouse's side buttons. Standalone, from anywhere; inside
		// a host only while a RedSquirrel window has the focus or the mouse, so APACE's own panels keep those keys.
		const ImGuiIO& io = ImGui::GetIO();
		const auto ours = [](const ImGuiWindow* window)
		{
			return (window != nullptr && window->RootWindow != nullptr && std::string_view(window->RootWindow->Name).find("###RedSquirrel/") != std::string_view::npos);
		};
		const bool forUs = standalone || ours(GImGui->NavWindow) || ours(GImGui->HoveredWindow);

		// Momentum: a quick turn of the wheel keeps the panel gliding and slowing down, like a free-spinning
		// wheel. ImGui has already scrolled one step for this frame's turn; the glide adds to it.
		{
			ImGuiWindow* hovered = GImGui->HoveredWindow;
			// Ctrl+wheel zooms a figure (it owns the wheel then): no glide for the page under it.
			if (io.MouseWheel != 0.0f && !io.KeyCtrl && ours(hovered))
			{
				ImGuiWindow* target = hovered;
				while (target != nullptr && target->ScrollMax.y <= 0.0f && (target->Flags & ImGuiWindowFlags_ChildWindow) != 0)
					target = target->ParentWindow;
				if (target != nullptr && target->ScrollMax.y > 0.0f)
				{
					if (target->ID != glideWindow || glideVelocity * -io.MouseWheel < 0.0f)
						glideVelocity = 0.0f;
					glideWindow = target->ID;
					glideVelocity += -io.MouseWheel * ImGui::GetFontSize() * 14.0f;
				}
			}
			if (glideVelocity != 0.0f)
			{
				ImGuiWindow* window = ImGui::FindWindowByID(glideWindow);
				if (window == nullptr || std::fabs(glideVelocity) < 8.0f)
					glideVelocity = 0.0f;
				else
				{
					const float moved = window->Scroll.y + glideVelocity * io.DeltaTime;
					window->Scroll.y = moved < 0.0f ? 0.0f : moved > window->ScrollMax.y ? window->ScrollMax.y : moved;
					window->ScrollTarget.y = FLT_MAX;
					if (window->Scroll.y <= 0.0f || window->Scroll.y >= window->ScrollMax.y)
						glideVelocity = 0.0f;
					glideVelocity *= std::exp(-io.DeltaTime * 6.0f);
				}
			}
		}
		if (forUs && ((io.KeyAlt && ImGui::IsKeyPressed(ImGuiKey_LeftArrow, false)) || ImGui::IsKeyPressed(ImGuiKey_MouseX1, false)))
		{
			if (reviewPanel.CanGoBack())
				reviewPanel.GoBack();
			else
				atlas.Step(-1);
		}
		if (forUs && ((io.KeyAlt && ImGui::IsKeyPressed(ImGuiKey_RightArrow, false)) || ImGui::IsKeyPressed(ImGuiKey_MouseX2, false)))
			atlas.Step(1);
		const StyleScope style(current);   // the RedSquirrel look for its own windows only
		// A panel that takes long to draw is named in the log, at most once a second each: a frozen window shows where.
		const auto timed = [](const char* panel, const auto& draw)
		{
			static std::map<std::string, double> lastReported;
			const ScopedUiArea uiArea(panel);   // thread-check violations name the panel that asked for the IO
			const auto started = std::chrono::steady_clock::now();
			{
				const std::string scopeName = std::string("draw ") + panel;
				const SlowScope slow(scopeName);
				draw();
			}
			const double seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - started).count();
			if (seconds > 0.25 && ImGui::GetTime() - lastReported[panel] > 1.0)
			{
				lastReported[panel] = ImGui::GetTime();
				Log(LogLevel::Warning, std::string("Slow frame: ") + panel + " took " + std::to_string(seconds).substr(0, 5) + " s");
			}
		};
		// The standalone app's panels show no dock tabs at all: the side bar, the chat and the reader are places, not tabs.
		// Inside a host the panels first open side by side over its window: the side bar, the chat, the reader.
		// After that the host's saved layout (its .ini) places them.
		const auto plainPanel = [this](float from, float to)
		{
			if (!standalone)
			{
				const ImGuiViewport* viewport = ImGui::GetMainViewport();
				const float gap = 8.0f;
				// On the very first frame the host's menu bar is not yet taken off the work area.
				const float top = (viewport->WorkPos.y > viewport->Pos.y ? 0.0f : ImGui::GetFrameHeight()) + gap;
				ImGui::SetNextWindowPos(ImVec2(viewport->WorkPos.x + viewport->WorkSize.x * from + gap, viewport->WorkPos.y + top), ImGuiCond_FirstUseEver);
				ImGui::SetNextWindowSize(ImVec2(viewport->WorkSize.x * (to - from) - 2 * gap, viewport->WorkSize.y - top - gap), ImGuiCond_FirstUseEver);
				return;
			}
#ifdef IMGUI_HAS_DOCK
			ImGuiWindowClass panel;
			panel.DockNodeFlagsOverrideSet = ImGuiDockNodeFlags_NoTabBar;
			ImGui::SetNextWindowClass(&panel);
#endif
		};
		chat.TakeSessionOpened();   // the repository opens on the session's thread; swap it in every frame, whichever place is shown
		navigator.PollIndex();   // Home and the other places show the index status, and the side bar is not drawn there
		// The repository tree belongs to Code (and the chat list to Ask): the other places work by session and get the width.
		if (showNavigator && (!standalone || (!homeActive && frontPanel == 0 && !(flowsInCentre && showFlows))))
		{
			plainPanel(0.0f, 0.2f);
			// The squirrel lives in the rail now, as the Activity badge; the side bar keeps no corner for it.
			navigator.SetCompanionHeight(standalone ? 0.0f : settings.Appearance().showMascot ? current.metrics.Scaled(52.0f + 52.0f * companionGrowth) : 0.0f);
			navigator.SetPlaceMode(!standalone ? 0 : SeparateChat() && RedSquirrelCapabilities::ChatPanel() && chatFront ? 2 : 1);
			timed("Explorer", [&] { navigator.Draw(current); });
		}
		// The autosave follows the repository: open its work, then let the panels take back what they had.
		if (navigator.RepositoryId() != workRepoId)
		{
			workRepoId = navigator.RepositoryId();
			// The reports follow the repository whichever place is in front: the Survey and the Tests place read the same folder.
			if (const RepositoryRow* shownRepository = navigator.CurrentRepository(); shownRepository != nullptr)
				testsPlace.SetReportsRepository(shownRepository->id, shownRepository->name);
			testPanel.SetRepository(workRepoId);
			WorkState::Instance().Open(workRepoId.empty() ? std::filesystem::path() : DefaultDataFolder() / "Autosave" / workRepoId);
			atlas.SetRepository(workRepoId);
			atlas.RestoreWork();
			atlas.RestoreSessionsState(UserDataStore::Instance().At("sessions", { "repositories", workRepoId }));
			atlasOpened = atlas.Opened();   // restoring tabs is not a reason to leave Home
		}
		{ const SlowScope slow("windows work state", SlowKind::Wait); WorkState::Instance().SaveIfDue(); }   // hands the write to the background worker
		KeepUserData(false);
		// The Atlas page on show picks the side bar's file: opened from the tree, a card, the chat or a link alike.
		navigator.Reveal(atlas.CurrentPath());
		// Anything opened in the Atlas (a file from the tree, a name from the chat, a card) brings it to the front.
		if (atlas.Opened() != atlasOpened)
		{
			atlasOpened = atlas.Opened();
			if (frontPanel != 0 || homeActive)
				ShowPlace(0);
		}
		atlas.SetRepository(navigator.RepositoryId());
		reviewPanel.SetRepository(navigator.RepositoryId());
		if (const RepositoryRow* repository = navigator.CurrentRepository(); repository != nullptr)
		{
			reviewPanel.SetRepositoryRoot(FromUtf8(repository->rootPath));
			codeOverlays.SetRoot(FromUtf8(repository->rootPath));
		}
		else
		{
			// No repository open (the last one was removed): no folder of the old one stays behind in the review and overlay panels.
			reviewPanel.SetRepositoryRoot(std::filesystem::path());
			codeOverlays.SetRoot(std::filesystem::path());
		}
		memoryPanel.SetRepository(navigator.RepositoryId());
		if (const std::string picked = startSetup.TakeContinue(); !picked.empty())
			OpenKey(picked);
		{
			std::string openSession;
			std::string openKey;
			if (atlas.TakeSessionOpen(openSession, openKey))
				OpenInSession(openSession, openKey);
			GUI_RedSquirrelReviewPanel::Marks marks = reviewPanel.CurrentMarks();
			atlas.SetReviewMarks(marks.branch, std::move(marks.files), std::move(marks.functions),
				[this](const std::string& branchName) { ShowPlace(1); reviewPanel.Review(branchName); });
		}
		// Branches and fetch follow the open repository; the watcher reads git on its own thread.
		if (bridge.Session().IsOpen() && bridge.Session().Root() != gitRoot)
		{
			gitRoot = bridge.Session().Root();
			bridge.Git().Start(gitRoot);
			ApplyGitSettings(bridge.Git());
		}
		if (navigator.RepositoryId() != gitRepoId)
		{
			gitRepoId = navigator.RepositoryId();
			branch.clear();
			uncommitted = 0;
			if (!gitRepoId.empty())
				bridge.GetGitStatus(gitRepoId);
		}
		timed("Diff", [&] { diffViewer.Draw(current); });
		// What shows follows RedSquirrelCapabilities: offline, the chat, run traces and flows are not drawn at all,
		// and the reader takes the chat's place.
		const bool withChat = RedSquirrelCapabilities::ChatPanel();
		const bool placeColours = settings.Appearance().placeColours;   // each place in its own accent
		if (withChat)
			tracePanel.Draw(current);
		// Standalone, the Atlas and the PR panel share the reader's place and only the chosen one is drawn;
		// inside a host they are windows of their own.
		// Connected, PR, Memory and Settings take the chat's centre instead, so the Atlas stays beside them.
		const bool separate = SeparateChat() && withChat;
		// The saved layout was built for one arrangement; a different one (switched in View, or a layout saved by an
		// older version, side by side) is built again once.
		const char* const arrangement = separate ? "separate" : "beside";
		if (separate != layoutSeparate || RedSquirrelCapabilities::Setting("layout_built_for") != arrangement)
		{
			layoutSeparate = separate;
			RedSquirrelCapabilities::SetSetting("layout_built_for", arrangement);
			resetLayout = true;
		}
		const bool pageInCentre = withChat && !separate && standalone && !homeActive && frontPanel >= 1 && frontPanel <= 3;
		// Separate, the chat and the Atlas share the centre: only the one in front is drawn, each at full width.
		const bool chatShownSeparately = separate && standalone && frontPanel == 0 && chatFront && !homeActive;
		const bool drawAtlas = (!standalone || frontPanel == 0 || pageInCentre) && !chatShownSeparately;
		const bool drawReview = showReview && (!standalone || frontPanel == 1);
		const bool drawMemory = showMemory && (!standalone || frontPanel == 2);
		if (showAtlas && drawAtlas)
		{
			if (atlas.Visible())
				plainPanel(withChat ? 0.55f : 0.2f, 1.0f);
			timed("Atlas", [&] { const RedSquirrelTheme placeTheme = PlaceTheme(current, Place::Atlas, placeColours); const PlaceColours placeScope(placeTheme); atlas.Draw(placeTheme); });
		}
		if (withChat && chat.ShowRequested())
		{
			showChat = true;
			homeActive = false;   // a chat opened from the list or a question: back to the panels
			flowsInCentre = false;
			if (separate)
			{
				frontPanel = 0;
				chatFront = true;
			}
		}
		// Connected, Home is the centre panel's start page, where the chat goes; offline it is the reader's.
		const bool drawChat = separate ? (!standalone || chatShownSeparately) && !(flowsInCentre && showFlows)
			: !(flowsInCentre && showFlows) && !pageInCentre;
		if (withChat && showChat && drawChat)
		{
			// The Ask view's context panel: only where the chat has the centre to itself.
			chat.SetContextPanelAllowed(separate);
			chat.SetSession(sessions.Active().name, sessions.Active().detail, sessions.Active().id);
			plainPanel(0.2f, 0.55f);
			timed("Chat", [&] { chat.Draw(current); });
		}
		const bool flowsHere = withChat ? flowsInCentre : frontPanel == 5;
		if (RedSquirrelCapabilities::Flows() && showFlows && (!standalone || flowsHere))
		{
			// Offline in the reader's place; connected over the chat and the reader together, right of the side bar, so the
			// canvas has the room it needs.
			if (withChat)
			{
				const ImGuiViewport* viewport = ImGui::GetMainViewport();
				float left = viewport->WorkPos.x;
				if (const ImGuiWindow* side = ImGui::FindWindowByID(ImHashStr("###RedSquirrel/Navigator")); side != nullptr && showNavigator && side->Active)
					left = side->Pos.x + side->Size.x;
				flowEditor.SetOverlay(ImVec2(left, viewport->WorkPos.y), ImVec2(viewport->WorkPos.x + viewport->WorkSize.x - left, viewport->WorkSize.y));
			}
			else if (const ImGuiWindow* place = ImGui::FindWindowByID(ImHashStr("###RedSquirrel/Atlas")); place != nullptr)
				flowEditor.SetDockTarget(place->DockId);
			plainPanel(0.2f, withChat ? 0.55f : 1.0f);
			{ const ScopedUiArea uiArea("Flows"); const RedSquirrelTheme placeTheme = PlaceTheme(current, Place::Flows, placeColours); const PlaceColours placeScope(placeTheme); flowEditor.Draw(placeTheme, &showFlows); }
			if (!showFlows)
			{
				flowsInCentre = false;
				if (frontPanel == 5)
					ShowPlace(0);   // closed: back to the Atlas
			}
		}
		// Where PR, Memory and Settings open: the reader's place offline; connected, the chat's wide centre, since the reader
		// beside it is a narrow column. Each covers it while it is the place shown; the Atlas place brings the chat back.
		ImGuiID pageDock = 0;
		if (const ImGuiWindow* host = ImGui::FindWindowByID(ImHashStr(withChat && showChat ? "###RedSquirrel/Chat" : "###RedSquirrel/Atlas")); host != nullptr)
			pageDock = host->DockId;
#ifdef IMGUI_HAS_DOCK
		// The host not docked yet (shown for the first time, or the chat never drawn): the dockspace's centre instead.
		if (pageDock == 0 && standalone && dockspace != 0)
			if (const ImGuiDockNode* centre = ImGui::DockBuilderGetCentralNode(dockspace); centre != nullptr)
				pageDock = centre->ID;
#endif
		if (drawReview)
		{
			plainPanel(withChat ? 0.55f : 0.2f, 1.0f);
			if (standalone && withChat && !separate)
			{
				// Over the chat and the reader together, right of the side bar, like Flows: the diff needs the width.
				const ImGuiViewport* viewport = ImGui::GetMainViewport();
				float left = viewport->WorkPos.x;
				if (const ImGuiWindow* side = ImGui::FindWindowByID(ImHashStr("###RedSquirrel/Navigator")); side != nullptr && showNavigator && side->Active)
					left = side->Pos.x + side->Size.x;
				reviewPanel.SetOverlay(ImVec2(left, viewport->WorkPos.y), ImVec2(viewport->WorkPos.x + viewport->WorkSize.x - left, viewport->WorkSize.y));
			}
			else
			{
				reviewPanel.ClearOverlay();
				if (standalone && pageDock != 0)
					ImGui::SetNextWindowDockID(pageDock, ImGuiCond_Always);
			}
			timed("PR", [&] { const RedSquirrelTheme placeTheme = PlaceTheme(current, Place::Review, placeColours); const PlaceColours placeScope(placeTheme); reviewPanel.Draw(placeTheme, &showReview); });
		}
		if (drawMemory)
		{
			plainPanel(withChat ? 0.55f : 0.2f, 1.0f);
			if (standalone && pageDock != 0)
				ImGui::SetNextWindowDockID(pageDock, ImGuiCond_Always);
			timed("Memory", [&] { const RedSquirrelTheme placeTheme = PlaceTheme(current, Place::Memory, placeColours); const PlaceColours placeScope(placeTheme); memoryPanel.Draw(placeTheme, &showMemory); });
		}
		if (standalone && frontPanel == 6 && !homeActive)
		{
			// The Tests place: Static, Integration and Reports, over the work area right of the rail.
			if (const RepositoryRow* repository = navigator.CurrentRepository(); repository != nullptr)
				testsPlace.SetRepository(repository->name, FromUtf8(repository->rootPath));
			testsPlace.SetBranch(branch, [this] { return reviewPanel.ChangedFiles(branch); });
			const ScopedUiArea uiArea("Tests");
			const RedSquirrelTheme placeTheme = PlaceTheme(current, Place::Tests, placeColours);
			const PlaceColours placeScope(placeTheme);
			testsPlace.Draw(placeTheme, pageDock);
		}
		if (standalone && frontPanel == 7 && !homeActive)
		{
			// The Git place: Overview, Update branch, PR & commit, History and Branches, over the work area right of the rail.
			if (const RepositoryRow* repository = navigator.CurrentRepository(); repository != nullptr)
			{
				gitPlace.SetRepository(FromUtf8(repository->rootPath));
				testsPlace.SetRepository(repository->name, FromUtf8(repository->rootPath));   // PR & commit's engine
			}
			gitPlace.SetBranch(branch);
			testsPlace.SetBranch(branch, [this] { return reviewPanel.ChangedFiles(branch); });
			const ScopedUiArea uiArea("Git");
			const RedSquirrelTheme placeTheme = PlaceTheme(current, Place::Git, placeColours);
			const PlaceColours placeScope(placeTheme);
			gitPlace.Draw(placeTheme);
		}
		if (standalone && frontPanel == 8 && !homeActive)
		{
			// The Jobs place: Running and Past agent jobs, one job's budgets, journal and cards, over the work area right of the rail.
			const ScopedUiArea uiArea("Jobs");
			const RedSquirrelTheme placeTheme = PlaceTheme(current, Place::Jobs, placeColours);
			const PlaceColours placeScope(placeTheme);
			JobsDraw(placeTheme);
		}
#ifdef REDSQUIRREL_WITH_APACE_LINK
		if (standalone && frontPanel == 9 && !homeActive)
		{
			// The APACE place (only in a build with the APACE link): over the work area right of the rail, like Jobs.
			const ScopedUiArea uiArea("APACE");
			GUI_RedSquirrelApaceLink::Instance().DrawPlace(current);
		}
#endif
		if (focusPlace >= 0)
		{
			if (!standalone)
				ImGui::SetWindowFocus(focusPlace == 1 ? "###RedSquirrel/PR" : focusPlace == 2 ? "###RedSquirrel/Memory"
					: focusPlace == 3 ? "###RedSquirrel/Settings" : focusPlace == 4 ? "###RedSquirrel/Home" : focusPlace == 5 ? "###RedSquirrel/Flows"
					: "###RedSquirrel/Atlas");
			focusPlace = -1;
		}
		// Settings is a page of the reader's place: opening it brings it to the front there; closing it goes back.
		if (settings.IsOpen() && !settingsWasOpen)
		{
			placeBeforeSettings = frontPanel < 3 ? frontPanel : 0;
			frontPanel = 3;
			homeActive = false;
			focusPlace = 3;
		}
		else if (!settings.IsOpen() && settingsWasOpen && frontPanel == 3)
			ShowPlace(placeBeforeSettings);
		settingsWasOpen = settings.IsOpen();
		if (pageDock != 0)
			settings.SetDockTarget(pageDock);
		if (!standalone || frontPanel == 3)
			{ const ScopedUiArea uiArea("Settings"); const RedSquirrelTheme placeTheme = PlaceTheme(current, Place::Settings, placeColours); const PlaceColours placeScope(placeTheme); settings.Draw(placeTheme); }
			if (showTests)
			{
				const ScopedUiArea uiArea("TestPanel");
				testPanel.Draw(current, &showTests);
			}
			{
				const ScopedUiArea uiArea("HtmlCards");
				htmlCards.Draw(current);
			}
		if (showHome && homeActive)
		{
			// The start page: on every launch and from the Home button. The Atlas, PR and Memory keep their own first views.
			const ScopedUiArea uiArea("Home");
			HomeData data;
			const IndexStatusView& index = navigator.Index();
			for (const RepositoryRow& row : navigator.Repositories())
			{
				HomeRepository repository;
				repository.id = row.id;
				repository.name = row.name;
				repository.detail = std::to_string(row.files) + (row.files == 1 ? " file" : " files")
					+ (row.lastIndexed.size() < 16 ? std::string() : " · indexed " + row.lastIndexed.substr(0, 10) + " " + row.lastIndexed.substr(11, 5));
				repository.current = row.id == navigator.RepositoryId();
				if (repository.current)
				{
					data.root = FromUtf8(row.rootPath);
					repository.branch = gitRepoId == row.id ? branch : std::string();
					repository.indexing = index.running;
					repository.progress = index.Fraction();
					repository.indexFailed = !index.error.empty();
					repository.indexState = index.running ? index.Describe() : !index.error.empty() ? index.error
						: "Index ready \xC2\xB7 " + std::to_string(row.files) + (row.files == 1 ? " file" : " files");
				}
				else
					repository.indexState = row.lastIndexed.empty() ? std::string("Not indexed yet") : "Indexed " + row.lastIndexed.substr(0, 10);
				data.repositories.push_back(std::move(repository));
			}
			data.repositoryId = navigator.RepositoryId();
			// The start page's numbers and cards come from the Atlas's overview page (read once by the core; null until then)
			// and from the focus snapshot (a copy under a lock).
			data.overview = data.repositoryId.empty() ? nullptr : atlas.PageFor("overview:");
			for (const RepositoryRow& row : navigator.Repositories())
				if (row.id == data.repositoryId && row.lastIndexed.size() >= 16)
					data.indexedAt = row.lastIndexed.substr(0, 10) + " " + row.lastIndexed.substr(11, 5);
			if (!data.repositoryId.empty() && gitRepoId == data.repositoryId)
			{
				const FocusBrief focus = RedSquirrelFocusHub::Instance().Brief();
				if (focus.repoRoot == data.root)
				{
					data.branchSha = focus.branchSha;
					data.ownCommits = static_cast<int>(focus.commitCount);
				}
			}
			// Continue: the active session, the pages its tabs show and what was opened last.
			const WorkSession& active = sessions.Active();
			data.resume.sessionId = active.id;
			data.resume.sessionName = active.name;
			data.resume.sessionDetail = active.detail;
			data.resume.colour = GUI_RedSquirrelSessions::Colour(active.colour);
			data.resume.tabs = atlas.TabKeys();
			data.resume.recent = WorkState::Instance().Recent({}, 4);
			for (const WorkSession& session : sessions.All())
			{
				data.myPullRequests += session.kind == WorkSession::Kind::Mine ? 1 : 0;
				data.reviews += session.kind == WorkSession::Kind::Review ? 1 : 0;
			}
			if (const std::shared_ptr<const StaticRun> run = testsPlace.LastRun())
			{
				data.checks.run = true;
				data.checks.started = run->started;
				data.checks.scope = run->scope;
				data.checks.findings = run->findings.size();
				if (const std::optional<BaselineComparison> against = testsPlace.LastRunAgainstBaseline())
				{
					data.checks.baseline = true;
					data.checks.added = against->added.size();
					data.checks.fixed = against->fixed.size();
				}
			}
			data.nightly = nightly.HomeCard();
			data.agentWaiting = AgentBranchWaiting();   // commits of finished agent jobs that nobody reviewed yet
			data.agentBranch = AgentBranchWaitingName();
			data.agentHasJobs = AgentBranchHasJobs();
			for (const GUI_RedSquirrelGuideMe::Resumable& left : guideMe.Resumables())
				data.guide.push_back({ left.id, left.title, left.progress });
			data.recentFlows = flowEditor.PresetLibrary().RecentCards(3);
			data.suggestedFlows = flowEditor.PresetLibrary().SuggestedCards(3);
			HomeActions actions;
			actions.find = [this](const std::string& name) { ShowPlace(0); atlas.Open("find", name); };   // every match, to pick from
			actions.openRepository = [this](const std::string& id) { navigator.Open(id); ShowPlace(0); };
			actions.openKey = [this](const std::string& key) { OpenKey(key); };
			actions.openAtlas = [this] { ShowPlace(0); };
			actions.drawLayers = [this](const RedSquirrelTheme& theme, const AtlasPage& page) { return atlas.DrawLayersFor(theme, page); };
			actions.addRepository = [this] { navigator.AskForRepository(); };
			actions.resumeSession = [this](const std::string& id) { if (id != sessions.Active().id) sessions.Activate(id); ShowPlace(0); };
			actions.run = [this](const std::string& id, const Json& arguments) { return RunUiAction(id, arguments).ok; };
			actions.openAgentWork = [this] { AgentBranchSelectWaiting(); ShowPlace(1); reviewPanel.ShowAgentBranch(); };
			// The whole window under the header, in front of every panel.
			const ImGuiViewport* viewport = ImGui::GetMainViewport();
			ImGui::SetNextWindowPos(viewport->WorkPos);
			ImGui::SetNextWindowSize(viewport->WorkSize);
			ImGui::SetNextWindowViewport(viewport->ID);
			if (showHome)
			{
				homeScreen.Draw(current, data, actions, &showHome);
			}
		}
		const ScopedUiArea setupArea("StartSetup");
		startSetup.Draw(current, bridge.Git(), [this] { bridge.ApplyModelMode(); });
	}

	void GUI_RedSquirrelMainWindow::ShowPlace(int place)
	{
		if (place != 3 && (frontPanel == 3 || settings.IsOpen()))
		{
			// Leaving the Settings page closes it, whichever place comes next (Home and Flows included), so the next Settings request opens
			// it again and brings it to the front. Left open it kept frontPanel at 3: a later settings.open found it open and did nothing.
			if (frontPanel == 3)
				frontPanel = placeBeforeSettings;
			settings.Close();
			settingsWasOpen = false;
		}
		if (place == 5 && RedSquirrelCapabilities::ChatPanel())
		{
			// Connected, the reader is a narrow column beside the chat: Flows takes the centre instead, the Atlas stays.
			if (frontPanel >= 6 && frontPanel <= 9)
				frontPanel = 0;   // leaving Tests, Git, Jobs or APACE: its full page would stay over Flows
			showFlows = true;
			flowsInCentre = true;
			homeActive = false;
			focusPlace = 5;
			return;
		}
		if (place == 4)
		{
			// Home covers the whole window, over every panel; the panels keep what they show underneath.
			showHome = true;
			homeActive = true;
			return;
		}
		homeActive = false;
		flowsInCentre = false;   // any other place takes the centre from Flows
		if (place == 0)
			chatFront = false;   // separate: the Atlas comes in front of the chat
		frontPanel = place;
		if (place == 1)
			showReview = true;
		else if (place == 2)
			showMemory = true;
		else if (place == 4)
			showHome = true;
		else if (place == 5)
			showFlows = true;
		else if (place == 6)
		{
			flowsInCentre = false;   // Tests takes the centre; Flows stays open behind it
			testsPlace.Focus();
		}
		else if (place == 7)
		{
			flowsInCentre = false;   // Git takes the centre like Tests
			gitPlace.Focus();
		}
		else if (place == 8)
		{
			flowsInCentre = false;   // Jobs takes the centre like Tests; it opens on its list
			JobsShowList();
		}
		else
		{
			showAtlas = true;
			atlas.Show();
		}
		focusPlace = place;
	}

	void GUI_RedSquirrelMainWindow::BuildDefaultLayout(unsigned int dockspaceId)
	{
#ifdef IMGUI_HAS_DOCK
		ImGuiDockNode* node = ImGui::DockBuilderGetNode(dockspaceId);
		if (node != nullptr && node->IsSplitNode() && !resetLayout)
			return;   // the person's saved layout wins, until they ask for the default again
		resetLayout = false;
		ImGui::DockBuilderRemoveNode(dockspaceId);
		ImGui::DockBuilderAddNode(dockspaceId, ImGuiDockNodeFlags_DockSpace);
		ImGui::DockBuilderSetNodeSize(dockspaceId, ImGui::GetMainViewport()->WorkSize);
		// Explorer on the left, the chat in the middle, the reader on the right; offline the reader takes the rest.
		ImGuiID chatNode = dockspaceId;
		const ImGuiID leftNode = ImGui::DockBuilderSplitNode(chatNode, ImGuiDir_Left, 0.20f, nullptr, &chatNode);
		ImGui::DockBuilderDockWindow("###RedSquirrel/Navigator", leftNode);
		if (RedSquirrelCapabilities::ChatPanel() && SeparateChat())
		{
			// The chat and the Atlas take turns in one wide centre (Ask and Atlas in the header).
			ImGui::DockBuilderDockWindow("###RedSquirrel/Chat", chatNode);
			ImGui::DockBuilderDockWindow("###RedSquirrel/PR", chatNode);
			ImGui::DockBuilderDockWindow("###RedSquirrel/Memory", chatNode);
			ImGui::DockBuilderDockWindow("###RedSquirrel/Atlas", chatNode);
		}
		else if (RedSquirrelCapabilities::ChatPanel())
		{
			const ImGuiID sideNode = ImGui::DockBuilderSplitNode(chatNode, ImGuiDir_Right, 0.45f, nullptr, &chatNode);
			ImGui::DockBuilderDockWindow("###RedSquirrel/Chat", chatNode);
			ImGui::DockBuilderDockWindow("###RedSquirrel/PR", sideNode);
			ImGui::DockBuilderDockWindow("###RedSquirrel/Memory", sideNode);
			ImGui::DockBuilderDockWindow("###RedSquirrel/Atlas", sideNode);   // docked last, so it is in front
		}
		else
		{
			ImGui::DockBuilderDockWindow("###RedSquirrel/PR", chatNode);
			ImGui::DockBuilderDockWindow("###RedSquirrel/Memory", chatNode);
			ImGui::DockBuilderDockWindow("###RedSquirrel/Atlas", chatNode);
		}
		ImGui::DockBuilderFinish(dockspaceId);
#else
		(void)dockspaceId;
#endif
	}

	void GUI_RedSquirrelMainWindow::Frame()
	{
		standalone = true;
		// Dark or light, as chosen under Settings > Appearance; the theme follows the window colour it sees.
		if (settings.Appearance().lightTheme == darkStyle)
		{
			darkStyle = !settings.Appearance().lightTheme;
			if (darkStyle)
				ImGui::StyleColorsDark();
			else
				ImGui::StyleColorsLight();
			theme->Refresh();
		}
		ApplyAppChrome(theme->Current());   // the app is its own host: no blue frame around the panels
		{
			const SlowScope slow("frame sessions");
			RefreshSessions();
		}
		{
			const SlowScope slow("frame focus tick");
			RedSquirrelFocusHub::Instance().Tick(ImGui::GetTime());
		}
		// Every frame, drawn or not: a chat or a flow run started now is kept under the session in front.
		chat.SetSession(sessions.Active().name, sessions.Active().detail, sessions.Active().id);
		flowEditor.SetSessionId(sessions.Active().id);
		{
			const SlowScope slow("frame rail");
			DrawPlaceRail();    // first: the rail takes the full height, the header starts right of it
		}
		{
			const SlowScope slow("frame header");
			DrawHeaderBar();
		}
#ifdef IMGUI_HAS_DOCK
		// Guide me's drawer sits over this strip: reserving it as a right side bar keeps the places (and what they hold) beside it.
		// The Activity drawer takes the same strip: open, it pushes the page instead of covering it. One strip for both
		// (they sit on the same edge), as wide as the wider one.
		if (const float drawer = (std::max)(guideMe.DrawerWidth(theme->Current()), activityOpen ? theme->Current().metrics.Scaled(400.0f) : 0.0f); drawer > 0.0f)
		{
			const ImGuiWindowFlags room = ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoBackground
				| ImGuiWindowFlags_NoInputs | ImGuiWindowFlags_NoNav;
			ImGui::BeginViewportSideBar("##RedSquirrelGuideRoom", ImGui::GetMainViewport(), ImGuiDir_Right, drawer, room);
			ImGui::End();
		}
		const ImGuiID dockspaceId = ImGui::GetID("RedSquirrel/Dockspace");
		dockspace = dockspaceId;
		if (!layoutChecked || resetLayout)
		{
			layoutChecked = true;
			{ const SlowScope slowLayout("frame layout"); BuildDefaultLayout(dockspaceId); }
		}
		// A panel alone in its place shows no tab: the side bar and the chat read as panels, not as tabs.
		// In the theme's ground: a panel shown for the first time is hidden for one frame while ImGui sizes it, and the
		// space under it must not flash in ImGui's own colours when switching places.
		const RedSquirrelTheme& ground = theme->Current();
		// The bright flash on switching places: a dock node whose window is hidden for a frame (a place shown for the
		// first time) is painted in the node's last window colour, which ImGui starts as white. Start it as our ground.
		for (int index = 0; index < GImGui->DockContext.Nodes.Data.Size; ++index)
			if (auto* node = static_cast<ImGuiDockNode*>(GImGui->DockContext.Nodes.Data[index].val_p); node != nullptr && node->LastBgColor == IM_COL32_WHITE)
				node->LastBgColor = ToU32(ground.Get(Token::Surface0));
		ImGui::PushStyleColor(ImGuiCol_WindowBg, ToVec4(ground.Get(Token::Surface0)));
		ImGui::PushStyleColor(ImGuiCol_DockingEmptyBg, ToVec4(ground.Get(Token::Surface0)));
		{ const SlowScope slowDock("frame dockspace"); ImGui::DockSpaceOverViewport(dockspaceId, ImGui::GetMainViewport(), ImGuiDockNodeFlags_AutoHideTabBar); }
		ImGui::PopStyleColor(2);
#endif
		guideMe.SetRepository(navigator.RepositoryId());
		{ const SlowScope slow("frame guide me tick"); guideMe.Frame(theme->Current()); }   // the app events of the last frame tick the open route; the target control is outlined while it draws
		if (!failedPlace.empty() && failedPlace != CurrentPlace())
			failedPlace.clear();
		if (!failedPlace.empty())
		{
			const SlowScope slow("frame page error");
			DrawPageErrorCard();
		}
		else
		{
			const SlowScope slow("frame windows");
			DrawWindows();
		}
		windowsDrawn = true;
		{
			const SlowScope slow("frame activity");
			DrawActivityDrawer();
		}
		{
			// After every window: the page arrives when the place changed, and open popups ease in with their shadow.
			const ImGuiViewport* viewport = ImGui::GetMainViewport();
			motion::PageArrives(theme->Current(), CurrentPlace().c_str(), viewport->WorkPos,
				ImVec2(viewport->WorkPos.x + viewport->WorkSize.x, viewport->WorkPos.y + viewport->WorkSize.y));
			motion::PopupsArrive(theme->Current());
		}
		{ const SlowScope slow("frame nightly"); nightly.Frame(); }   // a finished run, the timer
		{ const SlowScope slow("frame bench"); bench.Frame(); }     // a finished Bench run
		{ const SlowScope slow("frame action log"); actionLog.Frame(); }   // a new copy of the log when it changed
		{ const SlowScope slow("frame nightly report"); nightly.DrawReport(theme->Current()); }
		{ const SlowScope slow("frame guide me"); guideMe.Draw(theme->Current()); }
		gearRecord.DrawSavedCard(theme->Current(), [this](const std::string& path, ImVec2 largest) { return screenshots.DrawThumbnail(path, largest); });
		// After the windows: their rectangles are this frame's, so a panel shot crops the right place.
		{
			const SlowScope slow("frame screenshots");
			screenshots.Tick(chat.IsBusy(), navigator.Index().running, homeActive ? 4 : frontPanel);
		}
#ifdef IMGUI_HAS_DOCK
		// The panels have no tabs, so two of them in one place would hide one for good (a layout saved before the
		// tabs went): put them back side by side.
		const char* panels[] = { "###RedSquirrel/Navigator", "###RedSquirrel/Chat", "###RedSquirrel/Atlas" };
		std::vector<ImGuiID> places;
		for (const char* name : panels)
		{
			const ImGuiWindow* window = ImGui::FindWindowByName(name);
			if (window == nullptr || window->DockId == 0)
				continue;
			if (std::find(places.begin(), places.end(), window->DockId) != places.end())
				resetLayout = true;
			places.push_back(window->DockId);
		}
#endif
	}

	void GUI_RedSquirrelMainWindow::DrawPageErrorCard()
	{
		const RedSquirrelTheme& current = theme->Current();
		const ImGuiViewport* viewport = ImGui::GetMainViewport();
		ImGui::SetNextWindowPos(viewport->WorkPos);
		ImGui::SetNextWindowSize(viewport->WorkSize);
		ImGui::PushStyleColor(ImGuiCol_WindowBg, ToVec4(current.Get(Token::Surface0)));
		const ImGuiWindowFlags flags = ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoDocking | ImGuiWindowFlags_NoBringToFrontOnFocus;
		if (ImGui::Begin("###RedSquirrel/PageError", nullptr, flags) && current.Crisp())
		{
			// The crisp look: the same sentence, in a card of reading width in the upper middle of the page, with the
			// look's own type and spacing. The sentence is one text item, as before, so it is found the same way.
			const StyleScope style(current);
			const float cardWidth = (std::max)(1.0f, (std::min)(current.metrics.Scaled(640.0f), viewport->WorkSize.x - current.metrics.Scaled(48.0f)));
			ImGui::SetCursorPos(ImVec2(std::floor((viewport->WorkSize.x - cardWidth) * 0.5f), current.metrics.Scaled(72.0f)));
			if (ImGui::BeginChild("##pageErrorWrap", ImVec2(cardWidth, 0.0f), ImGuiChildFlags_AutoResizeY, ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoBackground))
			{
				if (BeginSectionCard(current, "##pageErrorCard", "This page stopped", {}, ICON_FA_TRIANGLE_EXCLAMATION))
				{
					ImGui::PushStyleColor(ImGuiCol_Text, ToVec4(current.Get(Token::Error)));
					ImGui::TextWrapped("This page stopped: %s. Switch page to retry.", failedText.c_str());
					ImGui::PopStyleColor();
				}
				EndSectionCard();
			}
			ImGui::EndChild();
		}
		else if (!current.Crisp())
		{
			ImGui::Dummy(ImVec2(0.0f, current.metrics.Scaled(24.0f)));
			ImGui::Indent(current.metrics.Scaled(24.0f));
			ImGui::PushStyleColor(ImGuiCol_Text, ToVec4(current.Get(Token::Error)));
			ImGui::TextWrapped("This page stopped: %s. Switch page to retry.", failedText.c_str());
			ImGui::PopStyleColor();
			ImGui::Unindent(current.metrics.Scaled(24.0f));
		}
		ImGui::End();
		ImGui::PopStyleColor();
	}

	void GUI_RedSquirrelMainWindow::OpenKey(const std::string& key)
	{
		homeActive = false;
		const std::size_t colon = key.find(':');
		const std::string kind = key.substr(0, colon);
		const std::string name = colon == std::string::npos ? std::string() : key.substr(colon + 1);
		if (kind == "review")
		{
			ShowPlace(1);
			reviewPanel.Review(name);
		}
		else if (kind == "chat" && RedSquirrelCapabilities::ChatPanel())
		{
			chat.OpenConversation(name);   // the Ask panel shows that chat, not only itself
			showChat = true;
		}
		else if (kind == "chat" || kind == "context" || kind == "fact")
			ShowPlace(2);
		else if (kind == "file")
		{
			ShowPlace(0);
			atlas.OpenFile(name, 0);
		}
		else
		{
			ShowPlace(0);
			atlas.OpenPage(key);
		}
	}

	std::vector<GUI_RedSquirrelChat::BackgroundTask> GUI_RedSquirrelMainWindow::BackgroundTasks(bool withIdle)
	{
		std::vector<GUI_RedSquirrelChat::BackgroundTask> tasks;
		// The task hub first: indexing, fetches, flow runs and static checks are listed there, each with its progress and
		// Stop; a click opens the place that shows that kind of work.
		const TaskSnapshot& hub = HubSnapshot();
		bool indexing = false;
		bool fetching = false;
		bool flowing = false;
		for (const TaskInfo& info : hub.active)
		{
			if (info.title.rfind("Save click picture", 0) == 0)
				continue;   // the script's own screenshot save is not work to show: its row would move the controls a script is about to click
			indexing = indexing || info.kind == TaskKind::Index;
			fetching = fetching || info.kind == TaskKind::Git;
			flowing = flowing || info.kind == TaskKind::Flow;
			GUI_RedSquirrelChat::BackgroundTask task;
			task.label = info.title;
			task.state = info.state == TaskState::Queued || hub.paused ? MascotHead::Waiting : info.kind == TaskKind::Flow ? MascotHead::Agent : MascotHead::Working;
			task.open = [this, kind = info.kind] { OpenTaskPlace(kind); };
			if (info.cancellable)
				task.cancel = [id = info.id] { TaskHub::Instance().Cancel(id); };
			task.taskId = info.id;
			task.background = info.lane == TaskLane::Background;
			task.stalled = info.stalled;
			task.progress = info.total > 0 ? static_cast<float>(info.done) / static_cast<float>(info.total) : -1.0f;
			task.detail = info.state == TaskState::Queued ? (hub.paused ? std::string("paused, waits to start") : std::string("waiting for a free thread"))
				: hub.paused ? "paused" + (info.message.empty() ? std::string() : " · " + info.message) : info.message;
			tasks.push_back(std::move(task));
		}
		const RepositoryRow* repository = navigator.CurrentRepository();
		if (repository != nullptr && navigator.Index().running && !indexing)
			tasks.push_back({ "Indexing " + repository->name + " · " + navigator.Index().Describe(), MascotHead::Working, [this] { ShowPlace(0); },
				[this, id = repository->id] { bridge.CancelIndex(id); } });
		else if (withIdle && repository != nullptr && !navigator.Index().running)
			tasks.push_back({ "Index · " + std::to_string(repository->files) + (repository->files == 1 ? " file" : " files") + ", up to date", MascotHead::Done, {} });
		GitWatcher& git = bridge.Git();
		if (git.Fetching() && !fetching)
			tasks.push_back({ "Fetching the remote branches", MascotHead::Reading, [this] { ShowPlace(1); } });
		else if (const std::string error = git.LastError(); !error.empty() && !git.Fetching())
			tasks.push_back({ "Fetch failed · " + error, MascotHead::Failed, [this] { ShowPlace(1); } });
		else if (withIdle && !gitRoot.empty() && !git.Fetching())
		{
			const std::string fetched = git.LastFetch();
			tasks.push_back({ fetched.empty() ? "Not fetched yet" : "Fetched " + fetched, MascotHead::Done, [this] { ShowPlace(1); } });
		}
		if (const std::string branchName = reviewPanel.BuildingBranch(); !branchName.empty())
			tasks.push_back({ "Reviewing " + branchName, MascotHead::Working, [this] { ShowPlace(1); } });
		if (!flowing && bridge.Session().IsOpen() && bridge.Session().Chat().AnyRunning())
			tasks.push_back({ "A playbook is running", MascotHead::Agent, [this]
			{
				if (RedSquirrelCapabilities::ChatPanel())
					showChat = true;
				else
					ShowPlace(2);   // offline the run's result lands in Memory, under Chats
			} });
		if (atlas.Writing())
			tasks.push_back({ "Writing the Atlas with the model", MascotHead::Thinking, [this] { ShowPlace(0); } });
		if (showFlows)
			tasks.push_back({ "Playbook editor open", MascotHead::Done, [this] { ShowPlace(5); } });   // open, not working
		if (withIdle && WorkState::Instance().IsOpen())
			tasks.push_back({ "Autosave · " + WorkState::Instance().LastSaved(), MascotHead::Done, [this] { ShowPlace(2); } });
		return tasks;
	}

	// One copy of the hub's state per frame for the chip, the drawer, its history and the companion: taken again only when
	// the frame moved on and the hub's revision changed.
	const TaskSnapshot& GUI_RedSquirrelMainWindow::HubSnapshot()
	{
		const int frame = ImGui::GetCurrentContext() != nullptr ? ImGui::GetFrameCount() : -1;
		if (frame != hubSnapshotFrame)
		{
			hubSnapshotFrame = frame;
			if (TaskHub::Instance().Revision() != hubSnapshot.revision || frame < 0)
				hubSnapshot = TaskHub::Instance().Snapshot();
		}
		return hubSnapshot;
	}

	// Where a kind of hub work shows: the Code place for the index and the Atlas, PR for git and Azure DevOps, Tests for
	// the checks, Flows for a flow run, Memory for an export.
	void GUI_RedSquirrelMainWindow::OpenTaskPlace(TaskKind kind)
	{
		switch (kind)
		{
		case TaskKind::Index: case TaskKind::Atlas: ShowPlace(0); break;
		case TaskKind::Ado: ShowPlace(1); break;
		case TaskKind::Git: ShowPlace(7); break;
		case TaskKind::Checks: ShowPlace(6); break;
		case TaskKind::Flow: ShowPlace(5); break;
		case TaskKind::Export: ShowPlace(2); break;
		case TaskKind::Model: settings.OpenAt(2); break;
		}
	}

	// Settings › Performance drives the hub: threads, priority and history apply as soon as they change.
	void GUI_RedSquirrelMainWindow::ApplyTaskHubSettings()
	{
		const auto setting = [](const char* key, const std::string& fallback)
		{
			const std::string value = RedSquirrelCapabilities::Setting(key);
			return (value.empty() ? fallback : value);
		};
		const std::string threads = setting("background_threads", "3");
		const std::string priority = setting("background_priority", "below_normal");
		const std::string history = setting("activity_history", "25");
		const std::string pause = setting("pause_when_apace_busy", "on");
		const std::string applied = threads + "|" + priority + "|" + history + "|" + pause;
		if (applied == hubSettingsApplied)
			return;
		hubSettingsApplied = applied;
		TaskHubSettings next;
		next.backgroundThreads = (std::clamp)(std::atoi(threads.c_str()), 1, 4);
		next.belowNormalPriority = priority != "normal";
		next.historyLimit = (std::max)(1, std::atoi(history.c_str()));
		next.pauseWhenApaceBusy = pause == "on";
		TaskHub::Instance().Configure(next);
	}

	void GUI_RedSquirrelMainWindow::DrawCompanion(const RedSquirrelTheme& look, ImVec2 slot)
	{
		if (slot.y < 1.0f)
			return;   // turned off in Settings › Appearance
		// The companion: the squirrel in the side bar's free corner, on every view. Its light and chip say at a glance
		// whether all is well, work goes on, something failed or it needs you. A click lists what runs in the
		// background, each opening where it shows.
		const std::vector<GUI_RedSquirrelChat::BackgroundTask> running = BackgroundTasks(false);
		bool working = false;
		bool failed = false;
		bool waiting = false;
		for (const auto& task : running)
		{
			failed = failed || task.state == MascotHead::Failed;
			waiting = waiting || task.state == MascotHead::Waiting;
			working = working || task.state == MascotHead::Working || task.state == MascotHead::Agent || task.state == MascotHead::Reading;
		}
		const double now = ImGui::GetTime();
		// The chat's answer comes first (thinking, planning, building, needs you); then the background work.
		const MascotMood chatMood = RedSquirrelCapabilities::ChatPanel() ? chat.Mood() : MascotMood::Idle;
		const MascotMood mood = chatMood != MascotMood::Idle && chatMood != MascotMood::Done ? chatMood
			: failed ? MascotMood::Failed : waiting ? MascotMood::Waiting : working ? MascotMood::Building
			: companionWasBusy || chatMood == MascotMood::Done ? MascotMood::Done
			: companion.Mood() == MascotMood::Done && now - companionDoneAt < 2.5 ? MascotMood::Done : MascotMood::Idle;
		if (companionWasBusy && !working)
			companionDoneAt = now;
		companionWasBusy = working;
		companion.SetMood(mood, now);

		// Its home: the free corner of the side bar. Full, the animated figure with its chip beside it; as a pill, a
		// small capsule with the head and the phase in the same place. It eases between the two, never jumps.
		const bool pill = RedSquirrelCapabilities::Setting("companion") == "pill";
		const float growthTarget = pill ? 0.0f : 1.0f;
		companionGrowth += (growthTarget - companionGrowth) * (1.0f - std::exp(-ImGui::GetIO().DeltaTime * (look.metrics.reduceMotion ? 1000.0f : 12.0f)));
		const ImVec2 slotTop = ImGui::GetCursorScreenPos();
		ImDrawList* drawList = ImGui::GetWindowDrawList();
		const bool lasting = mood != MascotMood::Idle && mood != MascotMood::Done;
		bool hovered = false;
		if (companionGrowth > 0.5f)
		{
			const float size = (std::min)(slot.y - look.metrics.Scaled(8.0f), look.metrics.Scaled(72.0f) * companionGrowth);
			const ImVec2 topLeft(slotTop.x + look.metrics.Scaled(14.0f), slotTop.y + (slot.y - size) * 0.5f);
			ImGui::SetCursorScreenPos(topLeft);
			if (ImGui::InvisibleButton("##companion", ImVec2(size, size)) || std::exchange(openActivityTray, false))
				ImGui::OpenPopup("##activityTray");
			hovered = ImGui::IsItemHovered();
			companion.SetLabelBeside(true);
			drawList->PushClipRect(slotTop, ImVec2(slotTop.x + slot.x, slotTop.y + slot.y), true);   // its light stays in its corner, off the tree above
			companion.Draw(drawList, topLeft, size, look, now, lasting || hovered || companion.SinceMood(now) < 4.0);
			drawList->PopClipRect();
		}
		else
		{
			// The pill: a capsule with the head (its own small motion) and the phase's words, in the chip's colours.
			const float height = look.metrics.Scaled(30.0f);
			const char* words = GUI_RedSquirrelMascot::PhaseName(mood);
			const std::string label = words[0] == '\0' ? std::string("Ready") : std::string(words);
			const float width = height + ImGui::CalcTextSize(label.c_str()).x + look.metrics.Scaled(22.0f);
			const ImVec2 min(slotTop.x + look.metrics.Scaled(10.0f), slotTop.y + (slot.y - height) * 0.5f);
			ImGui::SetCursorScreenPos(min);
			if (ImGui::InvisibleButton("##companionPill", ImVec2(width, height)) || std::exchange(openActivityTray, false))
				ImGui::OpenPopup("##activityTray");
			hovered = ImGui::IsItemHovered();
			const Token tone = mood == MascotMood::Failed ? Token::Error : mood == MascotMood::Waiting ? Token::Warning
				: mood == MascotMood::Idle || mood == MascotMood::Done ? Token::Success : mood == MascotMood::Building ? Token::Accent : Token::Info;
			drawList->AddRectFilled(min, ImVec2(min.x + width, min.y + height),
				ToU32(Mix(look.Get(Token::Surface1), look.Get(tone), hovered ? 0.28f : 0.18f)), height * 0.5f);
			const MascotHead head = mood == MascotMood::Failed ? MascotHead::Failed : mood == MascotMood::Waiting ? MascotHead::Waiting
				: mood == MascotMood::Thinking || mood == MascotMood::Planning ? MascotHead::Thinking : mood == MascotMood::Review ? MascotHead::Reading
				: mood == MascotMood::Building ? MascotHead::Working : mood == MascotMood::Paused ? MascotHead::Paused : MascotHead::Done;
			GUI_RedSquirrelMascot::DrawHead(drawList, ImVec2(min.x + look.metrics.Scaled(4.0f), min.y + look.metrics.Scaled(3.0f)), height - look.metrics.Scaled(6.0f), head, look, now);
			DrawFittedText(drawList, ImVec2(min.x + height + look.metrics.Scaled(6.0f), min.y + (height - ImGui::GetTextLineHeight()) * 0.5f), ImVec2(min.x + width - height * 0.3f, min.y + height),
				label, ToU32(look.Get(tone)));
		}
		if (hovered)
			ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
		// A small switch at the corner's right edge: shrink to the pill, or grow back to the figure.
		{
			const float button = GridUnit(look) * 5.0f;   // 20 px, a corner switch
			ImGui::SetCursorScreenPos(ImVec2(slotTop.x + slot.x - button - look.metrics.Scaled(6.0f), slotTop.y + (slot.y - button) * 0.5f));
			ImGui::PushStyleColor(ImGuiCol_Button, ToVec4(look.Get(Token::Surface1)));
			ImGui::PushStyleColor(ImGuiCol_Text, ToVec4(look.Get(Token::TextMuted)));
			ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, button * 0.5f);
			ImGui::SetWindowFontScale(0.8f);   // a small glyph in a small round switch, centred
			if (IconOnlyButton(pill ? ICON_FA_UP_RIGHT_AND_DOWN_LEFT_FROM_CENTER "##grow" : ICON_FA_DOWN_LEFT_AND_UP_RIGHT_TO_CENTER "##shrink", ImVec2(button, button)))
				RedSquirrelCapabilities::SetSetting("companion", pill ? "full" : "pill");
			ImGui::SetWindowFontScale(1.0f);
			ImGui::PopStyleVar();
			ImGui::PopStyleColor(2);
			if (ImGui::IsItemHovered() || (ImGui::GetIO().NavVisible && ImGui::IsItemFocused()))
				ImGui::SetTooltip(pill ? "Show the squirrel" : "Make the squirrel a small pill");
		}
		if (hovered && !ImGui::IsPopupOpen("##activityTray"))
			ImGui::SetTooltip("%s", running.empty() ? "All quiet. Click to see what ran." : (std::to_string(running.size()) + " running. Click to see them.").c_str());
		{
			// The list opens above the squirrel, from the side bar's left edge.
			ImGui::SetNextWindowPos(ImVec2(slotTop.x, slotTop.y - look.metrics.Scaled(4.0f)), ImGuiCond_Always, ImVec2(0.0f, 1.0f));
			ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(look.metrics.Scaled(14.0f), look.metrics.Scaled(12.0f)));
			if (ImGui::BeginPopup("##activityTray"))
			{
				TitleText(look, "Running in the background");
				TextDisabledWrapped("Click one to open where it shows.");
				ImGui::Spacing();
				const float headSize = ImGui::GetTextLineHeight() * 1.6f;
				for (const auto& task : BackgroundTasks(true))
				{
					ImGui::PushID(task.label.c_str());
					const ImVec2 rowStart = ImGui::GetCursorScreenPos();
					const float rowHeight = headSize + look.metrics.Scaled(10.0f);
					const float rowWidth = (std::max)(look.metrics.Scaled(380.0f), ImGui::CalcTextSize(task.label.c_str()).x + headSize + look.metrics.Scaled(32.0f));
					if (ImGui::InvisibleButton("##task", ImVec2(rowWidth, rowHeight)) && task.open)
					{
						task.open();
						ImGui::CloseCurrentPopup();
					}
					ImDrawList* rowList = ImGui::GetWindowDrawList();
					if (ImGui::IsItemHovered() && task.open)
						rowList->AddRectFilled(rowStart, ImVec2(rowStart.x + rowWidth, rowStart.y + rowHeight), ToU32(look.Get(Token::Surface2)), look.metrics.Scaled(8.0f));
					GUI_RedSquirrelMascot::DrawHead(rowList, ImVec2(rowStart.x + look.metrics.Scaled(6.0f), rowStart.y + (rowHeight - headSize) * 0.5f), headSize,
						task.state, look, now);
					DrawFittedText(rowList, ImVec2(rowStart.x + headSize + look.metrics.Scaled(18.0f), rowStart.y + (rowHeight - ImGui::GetTextLineHeight()) * 0.5f),
						ImVec2(rowStart.x + rowWidth - look.metrics.Scaled(8.0f), rowStart.y + rowHeight), task.label,
						ToU32(look.Get(task.state == MascotHead::Done ? Token::TextSecondary : Token::Text)));
					ImGui::PopID();
				}
				ImGui::EndPopup();
			}
			ImGui::PopStyleVar();
		}
		ImGui::SetCursorScreenPos(slotTop);
		ImGui::Dummy(ImVec2(slot.x, slot.y - ImGui::GetStyle().ItemSpacing.y));   // the slot's height, exactly
	}

	void GUI_RedSquirrelMainWindow::RefreshSessions()
	{
		const double now = ImGui::GetTime();
		if (now - sessionsRefreshedAt < 1.0)
			return;   // once a second is plenty: the sync and git change far slower
		sessionsRefreshedAt = now;
		ApplyTaskHubSettings();
		std::vector<std::string> active;
		if (!gitRoot.empty())
		{
			const GitSnapshot snapshot = bridge.Git().Snapshot();
			if (!snapshot.branch.empty() && snapshot.branch != snapshot.base)
				active.push_back(snapshot.branch);
			for (const GitBranch& local : snapshot.local)
				if (!local.remote && local.ahead > 0 && local.name != snapshot.base && active.size() < 5
					&& std::find(active.begin(), active.end(), local.name) == active.end())
					active.push_back(local.name);
		}
		sessions.Refresh(reviewPanel.SessionSeeds(), active);
		// What each session's built review changes, for the Atlas's link rules (the chip and the banner).
		std::vector<GUI_RedSquirrelAtlas::SessionChanges> changes;
		for (const WorkSession& session : sessions.All())
		{
			if (session.kind == WorkSession::Kind::Global || session.branch.empty() || !reviewPanel.ReviewBuilt(session.branch))
				continue;
			GUI_RedSquirrelReviewPanel::Marks marks = reviewPanel.MarksFor(session.branch);
			const GUI_RedSquirrelPrChecks::Summary checks = reviewPanel.Checks().SummaryFor(session.branch);
			changes.push_back({ session.id, session.pullRequest > 0 ? "!" + std::to_string(session.pullRequest) : session.branch,
				ToU32(GUI_RedSquirrelSessions::Colour(session.colour)), std::move(marks.files), std::move(marks.functions),
				checks.found > checks.hidden ? checks.found - checks.hidden : 0, checks.ran });
		}
		// The rail's session: its label and changed files when its review is built.
		GUI_RedSquirrelCodeOverlays::Session railSession;
		const WorkSession& inFront = sessions.Active();
		for (const GUI_RedSquirrelAtlas::SessionChanges& change : changes)
			if (change.id == inFront.id)
				railSession = { change.label, inFront.branch, change.files, inFront.pullRequest > 0 };
		codeOverlays.SetSession(std::move(railSession));
		atlas.SetSessionChanges(std::move(changes));
	}

	// A link or snippet from a chat opens in the session the chat belongs to; a chat with none kept stays in the active one.
	void GUI_RedSquirrelMainWindow::FollowChatSession()
	{
		const std::string from = GUI_RedSquirrelSessions::ChatSession(chat.ConversationId());
		if (from.empty() || from == sessions.Active().id)
			return;
		sessions.Activate(sessions.Known(from) ? from : std::string("global"));   // a session that is gone: its chats are Global's
	}

	// The Global page's "Open in !1174": switch the session, then show the same page in its tab group.
	void GUI_RedSquirrelMainWindow::OpenInSession(const std::string& sessionId, const std::string& key)
	{
		if (!sessions.Known(sessionId))
			return;
		sessions.Activate(sessionId);
		ShowPlace(0);
		if (!key.empty())
			atlas.OpenPage(key);
	}

	void GUI_RedSquirrelMainWindow::DrawPlaceRail()
	{
		const ScopedUiArea uiAreaOfEntry("PlaceRail");
#ifdef IMGUI_HAS_DOCK
		// The places, top to bottom, with Settings at the foot. Each is an icon over a short name; the one in front
		// wears its place colour, with a bar on its left edge.
		const RedSquirrelTheme& current = theme->Current();
		const float width = current.metrics.Scaled(68.0f);
		ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0.0f, current.metrics.Scaled(8.0f)));
		// A slightly grey tint, so the rail reads as its own column from the top of the window to the bottom.
		ImGui::PushStyleColor(ImGuiCol_WindowBg, ToVec4(Mix(current.Get(Token::Surface0), current.Get(Token::Surface2), 0.45f)));
		const ImGuiWindowFlags flags = ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoScrollWithMouse;
		const bool open = ImGui::BeginViewportSideBar("##RedSquirrelRail", ImGui::GetMainViewport(), ImGuiDir_Left, width, flags);
		ImGui::PopStyleColor();
		ImGui::PopStyleVar();
		if (open)
		{
			const bool separate = SeparateChat() && RedSquirrelCapabilities::ChatPanel();
			const bool atHome = showHome && homeActive;
			const bool flowsFront = (frontPanel == 5 || flowsInCentre) && showFlows && !atHome;
			int active = -1;   // index into the items below
			struct Item { const char* icon; const char* name; Place place; const char* tip; bool shown; };
			const Item items[] = {
				{ ICON_FA_HOUSE, "Home", Place::Home, "Home: repositories, search and where you left off", true },
				{ ICON_FA_COMMENTS, "Ask", Place::Chat, "Ask: chats with offline cards or the model", separate },
				{ ICON_FA_MAP, "Code", Place::Atlas, "Code: Atlas, Walkthrough, Code view, Survey, Wiki", true },
				{ ICON_FA_CODE_PULL_REQUEST, "PR", Place::Review, "PR: Home, My PRs and Reviews", true },
				{ ICON_FA_CODE_BRANCH, "Git", Place::Git, "Git: overview, update branch, PR & commit, history and branches", true },
				{ ICON_FA_FLASK, "Tests", Place::Tests, "Tests: static checks, integration tests and reports", true },
				{ ICON_FA_LIST_CHECK, "Jobs", Place::Jobs, "Jobs: agent jobs running and past, with budgets and journals", true },
				{ ICON_FA_DIAGRAM_PROJECT, "Playbooks", Place::Flows, "Playbooks: the editor, the library and runs", true },
				{ ICON_FA_BRAIN, "Memory", Place::Memory, "Memory: notes, chats and cards kept", true },
				{ ICON_FA_GEAR, "Settings", Place::Settings, "Settings", true },
#ifdef REDSQUIRREL_WITH_APACE_LINK
				// Only in a build with the APACE link: drawn above Settings, with APACE's own picture.
				{ ICON_FA_GEARS, "APACE", Place::Settings, "APACE: processes, runs in simulation, axes and log", true },
#endif
			};
			if (atHome)
				active = 0;
			else if (settings.IsOpen() && frontPanel == 3)
				active = 9;
			else if (flowsFront)
				active = 7;
			else if (frontPanel == 8)
				active = 6;
#ifdef REDSQUIRREL_WITH_APACE_LINK
			else if (frontPanel == 9)
				active = 10;
#endif
			else if (frontPanel == 7)
				active = 4;
			else if (frontPanel == 6)
				active = 5;
			else if (frontPanel == 0)
				active = separate && chatFront ? 1 : 2;
			else if (frontPanel == 1)
				active = 3;
			else if (frontPanel == 2)
				active = 8;
			ImDrawList* drawList = ImGui::GetWindowDrawList();
			const ImVec2 windowPos = ImGui::GetWindowPos();
			const float itemHeight = current.metrics.Scaled(54.0f);
			const float inset = current.metrics.Scaled(8.0f);
			const float labelSize = RoleSize(current, TextRole::Caption) - 1.0f;   // the caption, a hair smaller to sit under a rail icon
#ifdef REDSQUIRREL_WITH_APACE_LINK
			static const int kRailOrder[] = { 0, 1, 2, 3, 4, 5, 6, 7, 8, 10, 9 };   // APACE sits above the foot
#else
			static const int kRailOrder[] = { 0, 1, 2, 3, 4, 5, 6, 7, 8, 9 };
#endif
			for (const int index : kRailOrder)
			{
				const Item& item = items[index];
				if (!item.shown)
					continue;
				if (index == 9)   // the Activity badge, then Settings, at the foot
				{
					const float badgeRoom = current.metrics.Scaled(56.0f);
					ImGui::SetCursorPosY((std::max)(ImGui::GetCursorPosY(), ImGui::GetWindowHeight() - itemHeight - badgeRoom - current.metrics.Scaled(10.0f)));
					DrawActivityBadge(width, badgeRoom);
				}
				ImGui::SetCursorPosX(0.0f);
				const ImVec2 at = ImGui::GetCursorScreenPos();
				const bool pressed = ImGui::InvisibleButton((std::string(item.name) + "##rail").c_str(), ImVec2(width, itemHeight));
				const bool hovered = ImGui::IsItemHovered();
				const float hoverAmount = HoverAmount(current, hovered);   // right after the item: 0 or 1 in the classic look
				const bool navFocused = ImGui::GetIO().NavVisible && ImGui::IsItemFocused();   // reached by keyboard
				if (hovered || navFocused)
					ImGui::SetTooltip("%s", item.tip);
				if (hovered)
					ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
				const Rgba accent = PlaceTheme(current, item.place, settings.Appearance().placeColours).Get(Token::Accent);
				const ImVec2 boxMin(at.x + inset, at.y + current.metrics.Scaled(2.0f));
				const ImVec2 boxMax(at.x + width - inset, at.y + itemHeight - current.metrics.Scaled(2.0f));
				const float rounding = current.metrics.Scaled(10.0f);
				if (index == active)
				{
					drawList->AddRectFilled(boxMin, boxMax, ToU32(Mix(current.Get(Token::Surface1), accent, 0.22f)), rounding);
					if (!current.Crisp())   // the crisp look marks the place with the tile alone, no bar at the edge
						drawList->AddRectFilled(ImVec2(at.x, boxMin.y + rounding * 0.6f), ImVec2(at.x + current.metrics.Scaled(3.0f), boxMax.y - rounding * 0.6f),
							ToU32(accent), current.metrics.Scaled(1.5f));
				}
				else if (hoverAmount > 0.0f)
				{
					Rgba fill = current.Get(Token::Surface2);
					fill.alpha *= hoverAmount;
					drawList->AddRectFilled(boxMin, boxMax, ToU32(fill), rounding);
				}
				if (navFocused)   // the keyboard ring: an InvisibleButton draws none of its own
					drawList->AddRect(boxMin, boxMax, ToU32(accent), rounding, 0, (std::max)(1.5f, current.metrics.Scaled(2.0f)));
				const ImU32 ink = ToU32(index == active ? accent : current.Get(hovered ? Token::Text : Token::TextSecondary));
				const ImVec2 iconSize = ImGui::CalcTextSize(item.icon);
				const float iconY = at.y + itemHeight * 0.30f - iconSize.y * 0.5f;
#ifdef REDSQUIRREL_WITH_APACE_LINK
				const float pictureSize = current.metrics.Scaled(22.0f);
				if (index != 10 || !GUI_RedSquirrelApaceLink::Instance().DrawPlaceIcon(drawList,
					ImVec2(at.x + (width - pictureSize) * 0.5f, at.y + itemHeight * 0.30f - pictureSize * 0.5f), pictureSize))
#endif
				DrawLoggedText(drawList, ImVec2(at.x + (width - iconSize.x) * 0.5f, iconY), ink, item.icon);
				const ImVec2 nameSize = ImGui::GetFont()->CalcTextSizeA(labelSize, FLT_MAX, 0.0f, item.name);
				DrawLoggedText(drawList, ImGui::GetFont(), labelSize, ImVec2(at.x + (width - nameSize.x) * 0.5f, at.y + itemHeight * 0.66f - nameSize.y * 0.5f), ToU32(index == active ? current.Get(Token::Text) : current.Get(Token::TextMuted)), item.name);
				if (pressed)
				{
					static const char* const placeIds[] = { "home", "ask", "code", "pr", "git", "tests", "jobs", "flows", "memory", "settings", "apace" };
					RunUiAction("place.open", { { "place", placeIds[index] } });   // the same path as the tool
				}
			}
			drawList->AddLine(ImVec2(windowPos.x + width - 1.0f, windowPos.y), ImVec2(windowPos.x + width - 1.0f, windowPos.y + ImGui::GetWindowHeight()),
				ToU32(current.Get(Token::Border)));
		}
		ImGui::End();
#endif
	}

	void GUI_RedSquirrelMainWindow::DrawActivityBadge(float railWidth, float room)
	{
		// The squirrel's face in a small round badge: black on the dark theme, white on the light one. Its ring says how
		// things are (green all quiet, a turning orange arc while work runs, amber waiting, red failed); a click opens Activity.
		const RedSquirrelTheme& look = theme->Current();
		bool working = false;
		bool failed = false;
		bool waiting = false;
		for (const auto& task : BackgroundTasks(false))
		{
			failed = failed || task.state == MascotHead::Failed;
			waiting = waiting || task.state == MascotHead::Waiting;
			working = working || task.state == MascotHead::Working || task.state == MascotHead::Agent || task.state == MascotHead::Reading;
		}
		const MascotMood chatMood = RedSquirrelCapabilities::ChatPanel() ? chat.Mood() : MascotMood::Idle;
		working = working || (chatMood != MascotMood::Idle && chatMood != MascotMood::Done && chatMood != MascotMood::Failed && chatMood != MascotMood::Waiting);
		failed = failed || chatMood == MascotMood::Failed;
		waiting = waiting || chatMood == MascotMood::Waiting;
		const double now = ImGui::GetTime();
		// The picture's own 32 px at 1x, 64 at 2x. The crisp look draws the mark as lines, and at 32 its ears and eye close
		// up, so it gets a little more room.
		const float diameter = look.metrics.Scaled(look.Crisp() ? 38.0f : 32.0f);
		const ImVec2 slot = ImGui::GetCursorScreenPos();
		// Whole pixels at the centre, so the circle edges stay crisp at 1x and 2x.
		const ImVec2 centre(std::floor(slot.x + railWidth * 0.5f) + 0.5f, std::floor(slot.y + room * 0.5f) + 0.5f);
		const BadgeState state = failed ? BadgeState::Failed : waiting ? BadgeState::Waiting : working ? BadgeState::Working
			: !navigator.RepositoryId().empty() ? BadgeState::Idle : BadgeState::Offline;   // grey: no repository to work on
		ImGui::SetCursorScreenPos(ImVec2(centre.x - diameter * 0.5f, centre.y - diameter * 0.5f));
		if (ImGui::InvisibleButton("Activity##badge", ImVec2(diameter, diameter)))
		{
			if (activityOpen)
				RunUiAction("activity.close", Json::object());
			else
				RunUiAction("activity.open", Json::object());
		}
		const bool hovered = ImGui::IsItemHovered();
		ImDrawList* list = ImGui::GetWindowDrawList();
		if (DrawRailBadge(list, ImVec2(std::floor(centre.x - diameter * 0.5f), std::floor(centre.y - diameter * 0.5f)), diameter, state, look, now))
		{
			if (hovered)
				list->AddCircle(centre, diameter * 0.5f, ToU32(Mix(look.Get(Token::Border), look.Get(Token::Text), 0.3f)), 48, 1.0f);
		}
		else
		{
		// The picture could not be made into a texture: the drawn badge, a dark disc with the head and the same dot.
		const float radius = diameter * 0.5f;
		const Rgba disc = darkStyle ? Rgba{ 0.15f, 0.15f, 0.16f, 1.0f } : Rgba{ 0.17f, 0.17f, 0.185f, 1.0f };   // a step above the dark rail
		const int segments = 48;
		list->AddCircleFilled(centre, radius, ToU32(hovered ? Mix(disc, look.Get(Token::Text), 0.08f) : disc), segments);
		list->AddCircle(centre, radius - 0.5f, ToU32(Mix(look.Get(Token::Border), look.Get(Token::Text), hovered ? 0.25f : 0.0f)), segments, 1.0f);
		// The head's drawing is a little taller than wide and its ear leans left: centred by eye, not by its box.
		const float headSize = diameter * 0.62f;
		GUI_RedSquirrelMascot::DrawHead(list, ImVec2(centre.x - headSize * 0.47f, centre.y - headSize * 0.6f), headSize, MascotHead::Plain, look, now);
		const Token tone = failed ? Token::Error : waiting ? Token::Warning : working ? Token::Accent : Token::Success;
		if (working && !look.metrics.reduceMotion)
		{
			// Work running: a thin arc turning just outside the disc.
			const float start = static_cast<float>(std::fmod(now * 3.2, 6.2831853));
			list->PathArcTo(centre, radius + look.metrics.Scaled(2.0f), start, start + 1.9f, segments);
			list->PathStroke(ToU32(look.Get(tone)), ImDrawFlags_None, look.metrics.Scaled(1.4f));
		}
		const float dotRadius = (std::max)(2.5f, diameter * 0.12f);
		const ImVec2 dot(centre.x + radius * 0.74f, centre.y + radius * 0.74f);
		list->AddCircleFilled(dot, dotRadius + look.metrics.Scaled(2.0f), ToU32(Mix(look.Get(Token::Surface0), look.Get(Token::Surface2), 0.45f)), 24);   // the rail behind it
		list->AddCircleFilled(dot, dotRadius, ToU32(look.Get(tone)), 24);
		}
		if (hovered)
		{
			ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
			ImGui::SetTooltip("%s", failed ? "Something failed. Click for Activity." : waiting ? "Waiting for you. Click for Activity."
				: working ? "Working in the background. Click for Activity." : "All quiet. Click for Activity.");
		}
		ImGui::SetCursorScreenPos(ImVec2(slot.x, slot.y + room));
	}

	void GUI_RedSquirrelMainWindow::DrawActivityDrawer()
	{
		const ScopedUiArea uiAreaOfEntry("ActivityDrawer");
		if (!activityOpen)
			return;
		// A drawer on the right edge, over the panels: running work first, then what finished, each opening where it
		// shows; indexing can be stopped here. The limits live in Settings, not here.
		const RedSquirrelTheme& look = theme->Current();
		const ImGuiViewport* viewport = ImGui::GetMainViewport();
		const float width = look.metrics.Scaled(400.0f);
		// On the viewport's own right edge: the work area now ends where the drawer begins (its strip is reserved in Frame).
		ImGui::SetNextWindowPos(ImVec2(viewport->Pos.x + viewport->Size.x - width, viewport->WorkPos.y), ImGuiCond_Always);
		ImGui::SetNextWindowSize(ImVec2(width, viewport->WorkSize.y), ImGuiCond_Always);
		ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(look.metrics.Scaled(16.0f), look.metrics.Scaled(14.0f)));
		ImGui::PushStyleColor(ImGuiCol_WindowBg, ToVec4(look.Get(Token::Surface1)));
		const ImGuiWindowFlags flags = ImGuiWindowFlags_NoDocking | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoCollapse
			| ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoTitleBar;
		if (ImGui::Begin("Activity###RedSquirrel/Activity", nullptr, flags))
		{
			const StyleScope style(look);
			if (ImGui::IsWindowAppearing())
				ImGui::SetWindowFocus();
			// Over the docked panels every frame, as a drawer should be, so a click on it never lands on the page below.
			if (!ImGui::IsPopupOpen("", ImGuiPopupFlags_AnyPopupId))
				ImGui::BringWindowToDisplayFront(ImGui::GetCurrentWindow());
			const ImVec2 edge = ImGui::GetWindowPos();
			ImGui::GetWindowDrawList()->AddLine(edge, ImVec2(edge.x, edge.y + ImGui::GetWindowHeight()), ToU32(look.Get(Token::Border)));
			TitleText(look, "Activity");
			ImGui::SameLine(ImGui::GetContentRegionMax().x - ImGui::GetFrameHeight());
			if (IconOnlyButton(ICON_FA_XMARK "##closeActivity", ImVec2(ImGui::GetFrameHeight(), ImGui::GetFrameHeight())) || (ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows) && !ImGui::GetIO().WantTextInput && !ImGui::IsPopupOpen("", ImGuiPopupFlags_AnyPopupId)
					&& ImGui::IsKeyPressed(ImGuiKey_Escape)))   // Esc closes the drawer only while it has focus, never from a text box or a popup
				activityOpen = false;
			if (ImGui::IsItemHovered())
				ImGui::SetTooltip("Close (Esc)");
			ImGui::TextColored(ToVec4(look.Get(Token::TextMuted)), "%s", icons::Note);
			ImGui::SameLine(0.0f, look.metrics.Space(2));
			TextDisabledWrapped("What runs in the background. Open one where it shows, or stop it.");
			ImGui::Spacing();
			if (ChipButton(look, ICON_FA_TIMELINE "  Action log##activityActionLog"))
			{
				// Everything RedSquirrel did outward or took as an action, with times: the Log tab of Tests.
				activityOpen = false;
				ShowPlace(6);
				testsPlace.SetTab(6);
			}
			if (ImGui::IsItemHovered())
				ImGui::SetTooltip("Opens Tests > Log: the timeline of what RedSquirrel did, kept on this PC.");
			ImGui::Spacing();
			{
				// Pause holds the queued work and lets running work stop at its next safe point; Resume lets it all go on.
				TaskHub& hub = TaskHub::Instance();
				const bool paused = hub.Paused();
				// Pause is the warning colour, Resume the ok colour, Stop the error colour: a tinted fill, words in the colour.
				PillStyle pauseStyle = TintedPill(look, paused ? Token::Success : Token::Warning, 0.2f);
				pauseStyle.height = ChipHeight(look);
				if (DrawPill(look, paused ? ICON_FA_PLAY "  Resume background work##hubPause" : ICON_FA_PAUSE "  Pause background work##hubPause", pauseStyle))
				{
					if (paused)
						hub.Resume();
					else
						hub.Pause();
				}
				if (ImGui::IsItemHovered())
					ImGui::SetTooltip(paused ? "Let the waiting work start and the paused work go on." : "Queued work waits; running work stops at its next file or step.");
				ImGui::SameLine();
				ImGui::BeginDisabled(HubSnapshot().active.empty());
				PillStyle stopAllStyle = TintedPill(look, Token::Error, 0.2f);
				stopAllStyle.height = ChipHeight(look);
				if (DrawPill(look, ICON_FA_STOP "  Stop all##hubStopAll", stopAllStyle))
					hub.CancelAll();
				ImGui::EndDisabled();
				if (paused)
					TextColoredWrapped(ToVec4(look.Get(Token::Warning)), "Paused: nothing new starts until you resume.");
			}
			const std::vector<GUI_RedSquirrelChat::BackgroundTask> tasks = BackgroundTasks(true);
			const double now = ImGui::GetTime();
			const float headSize = ImGui::GetTextLineHeight() * 1.5f;
			// Settings › Performance: how many finished items are listed.
			const std::string history = RedSquirrelCapabilities::Setting("activity_history");
			int historyLength = 25;   // a hand-edited, non-numeric setting keeps the default instead of throwing every frame
			if (!history.empty())
				std::from_chars(history.data(), history.data() + history.size(), historyLength);
			// Running and failed work gets one line each: icon, name, state chip, progress, stop. Finished and idle work is
			// folded into one summary line ("3 done · 1 idle ›") that opens on a click.
			const auto stateWord = [](MascotHead state) -> const char*
			{
				switch (state)
				{
				case MascotHead::Thinking: return "Thinking";
				case MascotHead::Reading: return "Reading";
				case MascotHead::Working: return "Working";
				case MascotHead::Agent: return "Agent";
				case MascotHead::Waiting: return "Waiting";
				case MascotHead::Done: return "Done";
				case MascotHead::Failed: return "Failed";
				case MascotHead::Paused: return "Paused";
				case MascotHead::Queued: return "Queued";
				default: return "Idle";
				}
			};
			const auto stateTone = [](MascotHead state) -> Token
			{
				switch (state)
				{
				case MascotHead::Failed: return Token::Error;
				case MascotHead::Waiting: case MascotHead::Paused: return Token::Warning;
				case MascotHead::Done: return Token::Success;
				case MascotHead::Plain: case MascotHead::Queued: return Token::TextMuted;
				default: return Token::Accent;
				}
			};
			// The state's icon, drawn left of its chip: running work, done, failed, paused or waiting.
			const auto stateIcon = [](MascotHead state) -> const char*
			{
				switch (state)
				{
				case MascotHead::Failed: return icons::Failed;
				case MascotHead::Done: return icons::Ok;
				case MascotHead::Waiting: case MascotHead::Paused: return icons::Warning;
				case MascotHead::Plain: case MascotHead::Queued: return icons::Note;
				default: return icons::Running;
				}
			};
			const auto isFolded = [](const GUI_RedSquirrelChat::BackgroundTask& task) { return task.state == MascotHead::Done || task.state == MascotHead::Plain || task.state == MascotHead::Paused; };
			const float rowHeight = RowHeight(look);
			const auto drawRow = [&](const GUI_RedSquirrelChat::BackgroundTask& task)
			{
				ImGui::PushID((task.label + "#" + std::to_string(task.taskId)).c_str());   // two tasks may share a label
				ImDrawList* list = ImGui::GetWindowDrawList();
				const ImVec2 start = ImGui::GetCursorScreenPos();
				const float full = ImGui::GetContentRegionAvail().x;
				const float gap = look.metrics.Scaled(8.0f);
				list->AddRectFilled(start, ImVec2(start.x + full, start.y + rowHeight), ToU32(look.Get(task.state == MascotHead::Done ? Token::Surface0 : Token::Surface2)), look.metrics.Scaled(8.0f));
				const float iconSize = rowHeight - look.metrics.Scaled(10.0f);
				GUI_RedSquirrelMascot::DrawHead(list, ImVec2(start.x + gap, start.y + (rowHeight - iconSize) * 0.5f), iconSize, task.state, look, now);
				// Right side, from the edge inwards: stop, progress, state chip; the name takes what is left.
				const bool stoppable = static_cast<bool>(task.cancel) && task.state != MascotHead::Done && task.state != MascotHead::Failed && task.state != MascotHead::Plain
					&& task.state != MascotHead::Paused;   // a Stop only where stopping does something
				PillStyle chipStyle = TintedPill(look, stateTone(task.state), 0.2f);
				chipStyle.height = ChipHeight(look);
				const float chipWidth = ImGui::CalcTextSize(stateWord(task.state)).x + look.metrics.Scaled(20.0f);
				const float stopWidth = stoppable ? ChipHeight(look) + gap : 0.0f;
				const float barWidth = task.progress >= 0.0f ? look.metrics.Scaled(56.0f) + gap : 0.0f;
				const float labelX = start.x + gap + iconSize + gap;
				const float iconRoom = ImGui::GetFontSize() + gap * 0.5f;
				const float labelWidth = (std::max)(look.metrics.Scaled(40.0f), start.x + full - gap - stopWidth - barWidth - chipWidth - gap - iconRoom - labelX);
				ImGui::SetCursorScreenPos(ImVec2(labelX, start.y));
				ImGui::InvisibleButton("##open", ImVec2(labelWidth, rowHeight));
				const bool labelHovered = ImGui::IsItemHovered();
				const bool labelClicked = ImGui::IsItemClicked();
				const ImVec2 textAt(labelX, start.y + (rowHeight - ImGui::GetTextLineHeight()) * 0.5f);
				const ImVec4 clip(labelX, start.y, labelX + labelWidth, start.y + rowHeight);
				DrawLoggedText(list, ImGui::GetFont(), ImGui::GetFontSize(), textAt, ToU32(look.Get(Token::Text)), task.label.c_str(), nullptr, 0.0f, &clip);
				if (labelHovered)
				{
					if (task.open)
						ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
					ImGui::SetTooltip("%s", task.detail.empty() ? task.label.c_str() : (task.label + "\n" + task.detail).c_str());
				}
				if (labelClicked && task.open)
				{
					task.open();
					activityOpen = false;
				}
				DrawLoggedText(list, ImVec2(labelX + labelWidth + gap, textAt.y), ToU32(look.Get(stateTone(task.state))), stateIcon(task.state));
				ImGui::SetCursorScreenPos(ImVec2(labelX + labelWidth + gap + iconRoom, start.y + (rowHeight - ChipHeight(look)) * 0.5f));
				DrawPill(look, (std::string(stateWord(task.state)) + "##state").c_str(), chipStyle, chipWidth);
				if (task.progress >= 0.0f)
				{
					ImGui::SetCursorScreenPos(ImVec2(labelX + labelWidth + gap + iconRoom + chipWidth + gap, start.y + (rowHeight - look.metrics.Scaled(6.0f)) * 0.5f));
					ImGui::PushItemWidth(look.metrics.Scaled(56.0f));
					ThinProgress(look, task.progress, "");
					ImGui::PopItemWidth();
				}
				if (stoppable)
				{
					ImGui::SetCursorScreenPos(ImVec2(start.x + full - gap - ChipHeight(look), start.y + (rowHeight - ChipHeight(look)) * 0.5f));
					PillStyle stopStyle = TintedPill(look, Token::Error, 0.2f);
					stopStyle.height = ChipHeight(look);
					if (DrawPill(look, ICON_FA_STOP "##stop", stopStyle, ChipHeight(look)))
						task.cancel();
					if (ImGui::IsItemHovered())
						ImGui::SetTooltip("Stop this task");
				}
				ImGui::SetCursorScreenPos(ImVec2(start.x, start.y + rowHeight));
				if (task.background || task.stalled)
				{
					// A line of chips under the row: background work is muted, work that went silent is a warning.
					ImGui::SetCursorScreenPos(ImVec2(start.x + gap, start.y + rowHeight + look.metrics.Scaled(2.0f)));
					if (task.background)
						StateChip(look, "background", ChipState::Neutral);
					if (task.stalled)
					{
						if (task.background)
							ImGui::SameLine();
						StateChip(look, "stalled", ChipState::Warn, icons::Warning);
					}
				}
				ImGui::Dummy(ImVec2(full, look.metrics.Scaled(4.0f)));
				ImGui::PopID();
			};
			int visible = 0;
			int foldedDone = 0;
			int foldedIdle = 0;
			for (const auto& task : tasks)
			{
				if (!isFolded(task))
				{
					if (visible++ == 0)
					{
						ImGui::Spacing();
						IconLabel(look, icons::Running, Token::TextMuted, "RUNNING");
					}
					drawRow(task);
				}
				else if (task.state == MascotHead::Done)
					++foldedDone;
				else
					++foldedIdle;
			}
			if (visible == 0)
			{
				ImGui::Spacing();
				EmptyState(look, icons::Ok, "Nothing running.");
				if (foldedDone + foldedIdle == 0 && HubSnapshot().history.empty())
					TextDisabledWrapped("Indexing, reviews, agent runs and other long jobs appear here while they work, with a Stop button.");
			}
			if (foldedDone + foldedIdle > 0)
			{
				ImGui::Spacing();
				ImGuiStorage* storage = ImGui::GetStateStorage();
				const ImGuiID foldedId = ImGui::GetID("activityFolded");
				const bool expanded = storage->GetBool(foldedId, false);
				std::string summary;
				if (foldedDone > 0)
					summary += std::to_string(foldedDone) + " done";
				if (foldedIdle > 0)
					summary += std::string(summary.empty() ? "" : " · ") + std::to_string(foldedIdle) + " idle";
				summary += expanded ? "  › less" : "  ›";
				if (ChipButton(look, (summary + "##foldedTasks").c_str()))
					storage->SetBool(foldedId, !expanded);
				if (expanded)
				{
					int doneShown = 0;
					for (const auto& task : tasks)
					{
						if (!isFolded(task))
							continue;
						if (task.state == MascotHead::Done && doneShown++ >= historyLength)
							continue;
						drawRow(task);
					}
				}
			}
			{
				// What the hub finished lately, newest first: done, failed or stopped, with its last word.
				const TaskSnapshot& snapshot = HubSnapshot();
				if (!snapshot.history.empty())
				{
					ImGui::Spacing();
					IconLabel(look, icons::History, Token::TextMuted, "HISTORY");
					const double wallNow = static_cast<double>(std::time(nullptr));
					for (const TaskInfo& info : snapshot.history)
					{
						ImGui::PushID(static_cast<int>(info.id));
						const Token tone = info.state == TaskState::Failed ? Token::Error : info.state == TaskState::Cancelled ? Token::Warning : Token::Success;
						const char* icon = info.state == TaskState::Failed ? icons::Failed : info.state == TaskState::Cancelled ? icons::Warning : icons::Ok;
						ImGui::TextColored(ToVec4(look.Get(tone)), "%s", icon);
						ImGui::SameLine();
						const float historyTextX = ImGui::GetCursorPosX();   // the state line sits under the title, not under the icon
						ImGui::PushTextWrapPos(0.0f);
						ImGui::TextUnformatted(info.title.c_str());
						const int ago = info.finishedAt > 0.0 ? static_cast<int>(wallNow - info.finishedAt) : -1;
						const std::string when = ago < 0 ? std::string() : ago < 60 ? "just now" : ago < 3600 ? std::to_string(ago / 60) + " min ago"
							: ago < 86400 ? std::to_string(ago / 3600) + " h ago" : std::to_string(ago / 86400) + (ago < 172800 ? " day ago" : " days ago");
						ImGui::SetCursorPosX(historyTextX);
						TextColoredWrapped(ToVec4(look.Get(Token::TextMuted)), "%s%s%s", TaskStateName(info.state), when.empty() ? "" : (" · " + when).c_str(),
							info.message.empty() ? "" : (" · " + info.message).c_str());
						ImGui::PopTextWrapPos();
						ImGui::PopID();
					}
				}
			}
			// The settings entry: one gear in the bottom-right corner of the drawer.
			{
				const float button = ImGui::GetFrameHeight();
				const ImVec2 corner(ImGui::GetWindowPos().x + ImGui::GetWindowWidth() - look.metrics.Scaled(16.0f) - button,
					ImGui::GetWindowPos().y + ImGui::GetWindowHeight() - look.metrics.Scaled(14.0f) - button);
				ImGui::SetCursorScreenPos(corner);
				if (IconOnlyButton(ICON_FA_GEAR "##activitySettings", ImVec2(button, button)))
				{
					settings.OpenAt(GUI_RedSquirrelSettings::kPerformanceSection);
					activityOpen = false;
				}
				if (ImGui::IsItemHovered())
					ImGui::SetTooltip("Threads, limits and priority: Settings › Performance");
			}
		}
		ImGui::End();
		ImGui::PopStyleColor();
		ImGui::PopStyleVar();
	}
}

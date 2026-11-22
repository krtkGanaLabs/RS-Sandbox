#pragma once

#include <atomic>
#include "RedSquirrelCapabilities.h"

#include <vector>

#include <optional>

#include <memory>

#include "GUI_RedSquirrelFlowEditor.h"
#include "GUI_RedSquirrelGearRecord.h"
#include "GUI_RedSquirrelActionLogTab.h"
#include "GUI_RedSquirrelBench.h"
#include "GUI_RedSquirrelNightly.h"
#include "GUI_RedSquirrelAtlas.h"
#include "GUI_RedSquirrelChat.h"
#include "GUI_RedSquirrelSettings.h"
#include "GUI_RedSquirrelCodeViewer.h"
#include "GUI_RedSquirrelCodeOverlays.h"
#include "GUI_RedSquirrelDiffViewer.h"
#include "GUI_RedSquirrelGuideMe.h"
#include "GUI_RedSquirrelHomeScreen.h"
#include "GUI_RedSquirrelHtmlCards.h"
#include "GUI_RedSquirrelMemoryPanel.h"
#include "GUI_RedSquirrelNavigator.h"
#include "GUI_RedSquirrelReviewKit.h"
#include "GUI_RedSquirrelReviewPanel.h"
#include "GUI_RedSquirrelTestPanel.h"
#include "GUI_RedSquirrelScreenshots.h"
#include "GUI_RedSquirrelSessions.h"
#include "GUI_RedSquirrelGitPlace.h"
#include "GUI_RedSquirrelTestsPlace.h"
#include "GUI_RedSquirrelThemeRuntime.h"
#include "RedSquirrelBridge.h"
#include "RedSquirrelTaskHub.h"
#include "RedSquirrelUiActions.h"

namespace redsquirrel
{
	// The whole RedSquirrel UI. Standalone it owns the dockspace and menu bar;
	// inside a host (APACE) the host calls DrawWindows() and adds DrawMenuContents()
	// to its own menu. UI thread only.
	class GUI_RedSquirrelMainWindow
	{
	public:
		explicit GUI_RedSquirrelMainWindow(RedSquirrelBridge& bridge);
		~GUI_RedSquirrelMainWindow();   // saves what changed since the last autosave
		// Everything the panels hold into UserData and onto the disk now (closing, before anything can hang).
		void SaveUserData();

		void Start();                 // once, after the ImGui context exists
		void Frame();                 // standalone: dockspace, menu bar and all windows
		void DrawWindows();           // hosted: only the RedSquirrel windows
		// The standalone window can read its own frame: the camera and ui/screenshot work only then.
		void SetCanCapture(bool can) { screenshots.SetAvailable(can); }
		// RedSquirrelApp --script: the test-only actions (test.make_folders) exist only while a script runs.
		void SetScriptRunning(bool running) { scriptRunning = running; SetScriptRunActive(running); }
		// A screenshot to take at the end of this frame (the camera, an agent, a timer or an event).
		std::optional<GUI_RedSquirrelScreenshots::Request> TakeScreenshot() { return screenshots.TakeRequest(); }
		// GEAR Record (the top bar's Record button, gear.start / gear.stop): while it records, the standalone loop hands
		// each drawn frame's items over and saves the picture it asks for (a marked click) on a worker thread.
		bool GearRecording() const { return gearRecord.Recording(); }
		std::optional<std::filesystem::path> GearAfterFrame(const std::vector<GearItem>& items) { return gearRecord.AfterFrame(items); }
		void DrawMenuContents();      // items for a "RedSquirrel" menu, inside the caller's BeginMenu
		bool WantQuit() const { return quitRequested; }
		// A frame threw while this page was in front: the page is replaced by an error card until the person leaves it.
		// Returns true the first time for that page (the caller logs once).
		bool MarkPageFailed(const std::string& text)
		{
			const std::string place = CurrentPlace();
			const bool firstTime = (place != failedPlace);
			failedPlace = place;
			failedText = text;
			return firstTime;
		}
		// The tour (RedSquirrelApp --tour): the scenes it shows, one after another, and what each one opens.
		// GUI_RedSquirrelTour.cpp. A scene that has nothing to show (no recent page, no branch) shows its place empty.
		static const std::vector<std::string>& TourScenes();
		void ShowTourScene(const std::string& scene);
		// Before the first scene: a repository open and its index run finished. With none open, the fallback
		// folder (the RedSquirrel sources the tour runs from) is opened once, so the pictures are never empty.
		bool TourReady(const std::string& fallbackRepository);
		void EndTour();   // puts back what the tour changed (the companion's size, the theme)
		// A script's `place` step (RedSquirrelApp --script): ask, atlas, pr, memory, home or flows to the front.
		void ShowScriptPlace(const std::string& place);
		// The UI actions (GUI_RedSquirrelMainWindowActions.cpp): the hub lives in the core session; a script's `do` step runs them.
		UiActionHub& Actions() { return bridge.Session().UiActions(); }
		std::pair<bool, std::string> RunScriptAction(const std::string& id, const std::vector<std::pair<std::string, std::string>>& arguments, bool person);
		std::string UiStateText() { return bridge.Session().UiActions().StateText(std::size_t(1) << 20); }   // a script's `expect state` sees every key, not the 4 KB MCP cut
		void SetCodeFont(ImFont* font) { chat.SetCodeFont(font); code.SetCodeFont(font); diffViewer.SetCodeFont(font); atlas.SetCodeFont(font); htmlCards.SetCodeFont(font); gitPlace.SetCodeFont(font); }

	private:
		std::atomic<bool> scriptRunning{ false };
		std::shared_ptr<std::atomic<int>> testFolderState = std::make_shared<std::atomic<int>>(0);   // test.make_folders: 0 not asked, 1 writing, 2 ready, 3 failed
		void PumpEvents();
		void RegisterUiActions();
		std::string CurrentPlace() const;               // home, ask, code, pr, tests, flows, memory or settings
		bool OpenPlace(const std::string& name);        // the rail's buttons and place.open
		UiActionResult RunUiAction(const std::string& id, const Json& arguments);   // a click, as a person
		Json UiStateJson();
		void BuildDefaultLayout(unsigned int dockspaceId);
		void DrawHeaderBar();
		// The places down the left edge (Home, Ask, Code, PR, Flows, Memory, Settings); standalone only.
		void DrawPlaceRail();
		// What runs in the background, from the header's status chip: open each where it shows, or cancel it.
		void DrawActivityDrawer();
		void DrawActivityBadge(float railWidth, float room);   // the squirrel face above Settings in the rail
		bool activityOpen = false;
		std::string failedPlace;   // the page whose drawing threw, until the person switches page
		std::string failedText;
		void DrawPageErrorCard();
		unsigned int dockspace = 0;   // the standalone dockspace, for pages whose host panel is not docked yet
		GUI_RedSquirrelTestsPlace testsPlace;   // the Tests place (frontPanel 6)
		GUI_RedSquirrelGitPlace gitPlace;       // the Git place (frontPanel 7)
		GUI_RedSquirrelSessions sessions;   // Global, pull requests, branches, by hand: each its own tab group
		double sessionsRefreshedAt = -10.0;
		void RefreshSessions();
		void OpenTaskPlace(TaskKind kind);
		void ApplyTaskHubSettings();
		const TaskSnapshot& HubSnapshot();
		TaskSnapshot hubSnapshot;
		int hubSnapshotFrame = -2;
		std::string hubSettingsApplied;
		void FollowChatSession();
		void OpenInSession(const std::string& sessionId, const std::string& key);
		void ShowPlace(int place);   // the Atlas (0), the PR panel (1) or Memory (2) to the front
		void OpenKey(const std::string& key);
		// What keeps going in the background (index, fetch, a review, a flow run, autosave): the chat's tray and the
		// header's activity chip read the same list. idle: also the finished ones, for the popover.
		std::vector<GUI_RedSquirrelChat::BackgroundTask> BackgroundTasks(bool withIdle);
		void DrawCompanion(const RedSquirrelTheme& theme, ImVec2 slot);   // a recent item from any first view, to the place that shows it

		void LoadTrace(const std::string& traceId);

		RedSquirrelBridge& bridge;
		std::unique_ptr<GUI_RedSquirrelThemeRuntime> theme;
		GUI_RedSquirrelSettings settings;
		GUI_RedSquirrelHtmlCards htmlCards;   // pages agents send with ui/show_html
		GUI_RedSquirrelChat chat;
		GUI_RedSquirrelCodeViewer code;
		GUI_RedSquirrelNavigator navigator;
		GUI_RedSquirrelAtlas atlas;
		GUI_RedSquirrelFlowEditor flowEditor;
		GUI_RedSquirrelDiffViewer diffViewer;
		GUI_RedSquirrelTracePanel tracePanel;
		GUI_RedSquirrelReviewPanel reviewPanel;
		GUI_RedSquirrelCodeOverlays codeOverlays;   // the context rail and gutter marks of the Code view and the PR diff
		GUI_RedSquirrelTestPanel testPanel;   // TestBench suites, runs and statistics
		GUI_RedSquirrelStartSetup startSetup;
		GUI_RedSquirrelMemoryPanel memoryPanel;
		GUI_RedSquirrelHomeScreen homeScreen;
		GUI_RedSquirrelGuideMe guideMe;   // routes through the app: the picker, the side panel, the summary (docs/plans/guideme.md)
		bool showHome = true;
		bool homeActive = false;
		bool flowsInCentre = false;   // connected: Flows shows in the chat's place   // Home covers the window; any place, file or chat opened leaves it
		std::uint64_t atlasOpened = 0;
		bool showMemory = true;
		bool settingsWasOpen = false;
		bool openActivityTray = false;   // opens the activity popover on the next frame
		GUI_RedSquirrelMascot companion;   // bottom right of every view
		bool companionWasBusy = false;
		double companionDoneAt = -10.0;
		float companionGrowth = 1.0f;   // 1 the full figure, 0 the pill; eases between them
		int placeBeforeSettings = 0;
		std::string workRepoId;   // the repository the autosave belongs to
		// UserData (settings, sessions, prompts, ...): what the panels hold, handed over once a second and saved every 30 s.
		void KeepUserData(bool now);
		bool settingsSynced = false;
		bool userDataSkipLogged = false;   // the "user data is not open, nothing is saved" line is written once
		double userDataKeptAt = -10.0;
		std::filesystem::path gitRoot;   // the folder the git watcher reads
		bool showReview = true;
		bool showTests = false;
		int frontPanel = 0;    // 0 the Atlas, 1 the PR panel, 2 Memory, 3 Settings, 5 Flows, 6 Tests, 7 Git, 8 Jobs, in the reader's place (Home covers all)
		int focusPlace = -1;
		unsigned int glideWindow = 0;   // the window the wheel glide moves
		float glideVelocity = 0.0f;     // pixels a second, slowing down   // brought to front once, after the windows are drawn
		std::string gitRepoId;        // the repository the branch below belongs to
		std::string branch;
		std::string lastFailure;     // a request that failed outright (an exception in the core): shown in the header a while
		double lastFailureUntil = 0.0;
		bool lastFailureIsNotice = false;   // lastFailure is a start-up notice (an unreadable file was repaired), not a failed request
		bool userDataProblemsShown = false;
		int uncommitted = 0;
		bool showChat = true;
		bool showNavigator = true;
		bool showCode = true;
		bool showAtlas = true;
		bool showFlows = false;
		float headerRightWidth = 0.0f;   // status, View and Settings as drawn last frame
		GUI_RedSquirrelScreenshots screenshots;
		GUI_RedSquirrelBench bench;   // Bench: parallel build and test, its Tests tab (docs/plans/bench.md)
		GUI_RedSquirrelActionLogTab actionLog;   // the Log tab: the action log timeline, the Nightly summary and My runs
		GUI_RedSquirrelNightly nightly;   // the Nightly check: its Tests section, the Morning report card on Home and the report page
		GUI_RedSquirrelGearRecord gearRecord;   // the Record control, the recorder and the "Recording saved" card
		bool windowsDrawn = false;   // the main window has drawn a frame (app_ready in the screen state)
		bool standalone = false;   // set by Frame(): the app is its own window, not inside a host
		bool darkStyle = true;
		bool layoutChecked = false;
		ModelMode lastMode = ModelMode::Offline;   // the mode the layout was built for
		bool resetLayout = false;       // View > Reset layout: build the default arrangement again
		// The chat and the Atlas as two full-width views of the centre (the default), or side by side ("chat_layout" =
		// "beside"). Separate, chatFront says which of the two is shown.
		bool SeparateChat() const;
		void ShowChatView();
		bool chatFront = true;
		bool layoutSeparate = true;     // what the current dock layout was built for
		bool quitRequested = false;
	};
}

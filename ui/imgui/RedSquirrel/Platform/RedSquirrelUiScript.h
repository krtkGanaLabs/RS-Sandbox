#pragma once

#include <cstdint>
#include <filesystem>
#include <functional>
#include <optional>
#include <string>
#include <vector>

#include "RedSquirrelThreads.h"

namespace redsquirrel
{
	struct GearItem;

	// RedSquirrelApp --script <file.rsui> --shots <folder>: clicks through the app the way a person does and checks what
	// appears. Every button, field and pill reports its label and place while it is drawn (ImGui's test-engine hooks,
	// IMGUI_ENABLE_TEST_ENGINE on the app only); the script finds an item by its label, moves the mouse to its middle and
	// clicks. Text drawn in the frame is captured too, so a step can expect words on the screen. A failed step is
	// written down and the script goes on with the next one, so one dead button does not hide the rest.
	//
	// One step per line; # starts a comment. Words in quotes may hold spaces.
	//   click "Ask"                    click "Copy" in "Pull request description"     click "##adoRefresh" (an id)
	//   scroll down|up [steps]     hover "PR"     type "who calls main"     press Enter|Escape|Tab|Down|Up     wait 1.5
	//   expect text "is called by"     expect no text "Error"     expect window "Settings"
	//   expect item "Draft PR description"     expect no item "##path"     expect clipboard "#1145"
	//   expect screenshot "home" [tolerance=0.5] [mask=x,y,w,h;x,y,w,h]
	//        takes the frame like `screenshot` and, when the script is over, compares it with golden/<script>/<name>.png next to the
	//        script file (see RedSquirrelGolden.h); a change or a missing golden fails the step and is listed in the report.
	//   screenshot ask-answer     place ask|atlas|pr|memory|home|flows     scene <tour scene>     dump
	//   (every script first waits, up to 90 s, for app_ready=yes; step 1 fails with the state when it never comes)
	//   wait ready [index]   waits (up to 90 s) until the app has drawn, listed its repositories and has one open; with `index`
	//                        also until no index run is active and the repository has an index (ui_state app_ready, repo_open, index_ready)
	//   timeout 8   (seconds a step waits for its label or text; 5 by default)
	//   do "pr.view" view=mine page=checks     runs a UI action by its id (see ui_actions), as a person
	//   refuse "settings.export"               passes when an AI caller without approval is refused that action
	//   allow freeze           the next step may freeze the window (a deliberate heavy step); no freeze check runs during it
	//   Freeze watch: while a script runs, a frame over 1000 ms, or over 250 ms with a wait, lock or IO scope on the UI thread
	//   (SlowKind::Wait), is a freeze. Freezes are listed in the report and the script fails, except in the first 10 s and
	//   during a step after `allow freeze`.
	//   expect state place=pr                  the compact state of the screen (ui_state), as name=value words, holds the text
	class RedSquirrelUiScript
	{
	public:
		// What the script asks of the app that has no button: a place to the front, a tour scene (demo data).
		struct Actions
		{
			std::function<void(const std::string& place)> showPlace;
			std::function<void(const std::string& scene)> showScene;
			// `do "id" name=value`: runs a UI action by id, as a person (or, for `refuse`, as an AI caller with no approval).
			// Gives ok and the result text. uiState: the compact screen state, for `expect state`.
			std::function<std::pair<bool, std::string>(const std::string& id, const std::vector<std::pair<std::string, std::string>>& arguments, bool person)> doAction;
			std::function<std::string()> uiState;
			// True while a hook's work runs off the UI thread (PendingWork): a `do` step waits for it before the next step.
			std::function<bool()> actionsPending;
		};

		bool Load(const std::filesystem::path& file, std::string& error);
		void SetShotsFolder(const std::filesystem::path& folder) { shotsFolder = folder; }
		// Right after Load: writes report.md and report.json that say "started, not finished" (0 passed, 1 failed), so a run that dies (a crash,
		// a kill, a hang) leaves a visible trace instead of an empty folder. WriteReport replaces both at the end of the run.
		std::filesystem::path WriteStartedStub() const;
		void SetActions(Actions value) { actions = std::move(value); }
		// Once, after the ImGui context exists: turns the item hooks and the text capture on for every frame.
		// Safe to call again: the hooks are put in once. GEAR Record asks for them when a recording starts.
		static void Install();
		// The labelled items drawn so far in this frame (labels as shown, in their case), for GEAR Record; none before Install.
		static std::vector<GearItem> DrawnItems();

		// What covers what: the top-level windows of a frame, back to front (ImGui's z order). A person sees and clicks only what
		// no window above hides, so the script resolves items and text through this and ignores what is covered.
		struct CoverWindow
		{
			unsigned id = 0;
			float minX = 0.0f, minY = 0.0f, maxX = 0.0f, maxY = 0.0f;   // the window's rect on the screen
			bool noInputs = false;   // lets the mouse through (NoMouseInputs): never covers
			bool tooltip = false;    // a tooltip: never covers
			bool popup = false;      // a popup or menu: drawn above the ordinary windows
			bool modal = false;      // a modal popup: nothing below it can be clicked, wherever it is
			bool opaque = true;      // has a background; a window without one blocks the mouse but not the eye
		};
		// The index of the window that covers the point (x, y) for the item of window `itemWindow`; -1 when that window is the
		// topmost there (or is not in the list at all).
		static int CoveringWindow(const std::vector<CoverWindow>& backToFront, unsigned itemWindow, float x, float y);
		// True when a window above hides the window at `index` completely (its text cannot be read), so it counts as not shown.
		static bool WindowHidden(const std::vector<CoverWindow>& backToFront, std::size_t index);

		// The words a script's old "flow" and "chain" read as now ("playbook"); lower case in, lower case out; "" when none is in them.
		static std::string PlaybookWords(const std::string& lowerWords);
		// Scrolled out of view: a target that lies in a scrollable window but outside what the window shows. A person scrolls to it.
		// True when the vertical range [low, high] overlaps the view [viewLow, viewHigh] (a pixel at least).
		static bool RangeVisible(float low, float high, float viewLow, float viewHigh);
		// The scroll position that brings the range [low, high] (screen coordinates now) into the view [viewLow, viewHigh], from the
		// scroll `scroll` (0 .. scrollMax): the range centred when it fits; a range taller than the view is brought in from its top,
		// and, when its top is in view already, read on by a page. The same `scroll` when the range is in view.
		static float ScrollToReveal(float scroll, float scrollMax, float viewLow, float viewHigh, float low, float high);

		// Before ImGui::NewFrame: this frame's mouse, keys and characters.
		void BeforeNewFrame(double now);
		// After the app drew the frame (before Render): looks at what was drawn and moves on. A file name when this
		// frame should be saved as a screenshot.
		std::optional<std::filesystem::path> AfterFrame(double now);

		// After every frame (the app's SlowFrames measured it): its length, the longest waiting scope in it (empty name for none)
		// and the place that drew slowest. Records a freeze unless the first seconds or an allowed step excuse it.
		void NoteFrame(double now, double frameMilliseconds, const std::string& waitName, double waitMilliseconds, const std::string& place);
		// The script itself took a screenshot in the frame NoteFrame sees next (reading the framebuffer stalls present): that one frame is not a freeze.
		void NoteCapture() { frameCaptured = true; }
		// The frame just drawn was a probe frame (everything unclipped to look for text scrolled away): runner-internal, so never a freeze.
		void NoteProbeFrame() { frameProbed = true; }
		static constexpr double kFreezeAnyMilliseconds = 1000.0;
		static constexpr double kFreezeWaitMilliseconds = 250.0;
		static constexpr double kFreezeGraceSeconds = 10.0;
		struct Freeze
		{
			double at = 0.0;          // seconds after the script started
			double milliseconds = 0.0;
			std::string place;
			std::string waitName;     // empty: slow without a named wait
			double waitMilliseconds = 0.0;
			int line = 0;             // the step running in that frame
		};
		const std::vector<Freeze>& Freezes() const { return freezes; }

		// Dear ImGui's own error recovery (a misused Begin/End, SetCursorPos without an item, a bad ID stack ...) reports through
		// g.ErrorCallback; each message is kept with its window. Any of them fails the script: the person would see the red tooltip.
		struct ImGuiError
		{
			std::string window;
			std::string message;
			int line = 0;       // the step running when it first came
			int count = 0;      // how many frames reported it
		};
		void NoteImGuiError(const std::string& window, const std::string& message);
		const std::vector<ImGuiError>& ImGuiErrors() const { return imguiErrors; }

		// IO that ran on the UI thread (the "thread-check:" lines of the log). At the end of the run it fails the script with one report row
		// naming the first such line and the count. REDSQUIRREL_THREADCHECK_WARN=1 turns the row into a warning (shown, not counted as a
		// failure) for a frozen script that cannot be fixed yet.
		void NoteThreadChecks(const std::vector<ThreadCheckViolation>& violations, bool warnOnly);
		static bool ThreadCheckWarnRequested();
		bool ThreadCheckFailed() const { return (threadCheckCount > 0 && !threadCheckWarnOnly); }
		const std::string& ThreadCheckFirstLine() const { return threadCheckFirst; }
		std::uint64_t ThreadCheckCount() const { return threadCheckCount; }

		bool Done() const { return finished; }
		// True while the step needs the screen's text: ImGui logs it only then, since logging turns clipping off.
		bool WantsText() const { return (!finished && current < steps.size() && (steps[current].verb == "expect text" || steps[current].verb == "dump")); }
		int Passed() const;
		int Failed() const;
		// After the last picture is written (the app waits for its picture tasks): compares every `expect screenshot` with its golden
		// picture and fails the steps that changed. Reads PNG files, so it belongs to the end of the run, not to a frame.
		void CompareScreenshots();
		void SetGoldenFolder(const std::filesystem::path& folder) { goldenFolder = folder; }
		struct ScreenshotChange
		{
			std::string name;
			std::string status;   // "changed", "new" or "error"
			double percent = 0.0;
			std::string detail;
			std::vector<std::string> files;   // in the shots folder
		};
		const std::vector<ScreenshotChange>& ScreenshotChanges() const { return screenshotChanges; }
		std::filesystem::path WriteReport() const;   // report.md and report.json in the shots folder

		struct Step
		{
			int line = 0;
			std::string source;   // the line as written
			std::string verb;
			std::string argument;
			std::string window;   // click/hover ... in "window"
			bool negated = false; // expect no ...
			double seconds = 0.0;
			std::vector<std::string> extra;   // do / refuse: the name=value words
			double tolerance = -1.0;          // expect screenshot: percent of pixels that may differ; below 0: the default
			std::string masks;                // expect screenshot: x,y,w,h;x,y,w,h
		};
		struct Outcome
		{
			int line = 0;
			std::string source;
			bool passed = false;
			std::string detail;
			std::string screenshot;
			double seconds = 0.0;
		};
		const std::vector<Outcome>& Outcomes() const { return outcomes; }
		// How long the script took and where: the wall time from its first frame to the end of its last step (0 while it runs), and the steps
		// that took longest. Both go into report.json (wall_seconds, slowest_steps) and, as one line, into report.md.
		struct SlowStep
		{
			int line = 0;
			std::string source;
			double seconds = 0.0;
		};
		double WallSeconds() const { return ((scriptStartedAt >= 0.0 && scriptEndedAt >= scriptStartedAt) ? (scriptEndedAt - scriptStartedAt) : 0.0); }
		// The `count` slowest outcomes, longest first (the earlier line first on a tie); a step that took no time is left out.
		static std::vector<SlowStep> SlowestSteps(const std::vector<Outcome>& outcomes, std::size_t count);
		// One line: "Time: 12.3 s. Slowest: line 14 `wait 5` 5.0 s; line 3 `click \"Ask\"` 1.2 s".
		static std::string TimingSummary(double wallSeconds, const std::vector<SlowStep>& slowest);
		static bool ParseLine(const std::string& text, int line, Step& step, std::string& error);

	private:
		void Finish(bool passed, const std::string& detail, double now, const std::string& screenshot = {});
		// The step's target was not found on the screen: looks for it where the windows have it scrolled out of view and scrolls
		// there (true while that is going on). Also asks for the "probe" frames (clipping off) that find such targets.
		bool SeekScrolledTarget(const Step& step, bool exactOnly = false);   // exactOnly: only an item named exactly counts (a click that has a partial match in view)
		// An `expect` that had to scroll to look puts the page back afterwards, as a person who only read down the page would.
		bool RestoreScrolls();
		static constexpr int kProbeAfterFrames = 30;   // frames a target must be missing before the runner starts looking around for it
		static constexpr int kProbeEvery = 4;          // then every this many looks one is a probe frame
		int settleFrames = 0;   // after a scroll: frames to wait for it to arrive before the next look
		int lookFrames = 0;     // frames this step has looked for its target in vain
		int probeLooks = 0;
		int exactLooks = 0;     // looks this step took at what is scrolled away for an exact match, while only a partial one is in view
		int restoreFrames = 0;  // after an expect scrolled back: frames to let it arrive before the step ends
		std::vector<std::pair<unsigned, float>> scrolledFrom;   // windows this step scrolled, with their scroll before

		std::vector<Step> steps;
		std::vector<Outcome> outcomes;
		std::filesystem::path scriptFile;
		std::filesystem::path shotsFolder;
		Actions actions;
		std::size_t current = 0;
		double stepStarted = -1.0;
		double scriptStartedAt = -1.0;   // the first frame AfterFrame looked at (the implicit wait for app_ready counts)
		double scriptEndedAt = -1.0;     // when the last step finished
		double stepTimeout = 5.0;
		int phase = 0;          // within a click or a key: mouse moved, button down, button up
		float targetX = 0.0f;
		float targetY = 0.0f;
		unsigned targetId = 0;       // the item a click aims at
		std::string aimNote;         // which item the last click aimed at (label, window, rect), for the step's report line
		bool clickLost = false;      // the item was disabled when the button went down: the click starts again
		bool holdingHover = false;   // after a hover the mouse stays there until the next click or hover, so a tooltip stays open
		bool finished = false;
		bool appReadyChecked = false;   // the implicit wait for app_ready before the first step is over
		std::string pendingShot;
		struct GoldenCheck
		{
			std::size_t outcome = 0;   // index into outcomes
			std::string name;
			double tolerance = -1.0;
			std::string masks;
		};
		std::vector<GoldenCheck> goldenChecks;
		std::vector<ScreenshotChange> screenshotChanges;
		std::filesystem::path goldenFolder;   // empty: golden/<script name> next to the script file
		std::vector<Freeze> freezes;
		std::vector<ImGuiError> imguiErrors;
		std::string threadCheckFirst;          // the first violation, in the words of its log line
		std::uint64_t threadCheckCount = 0;    // all occurrences
		std::size_t threadCheckDistinct = 0;
		bool threadCheckWarnOnly = false;
		double firstFrame = -1.0;
		std::size_t allowedStep = static_cast<std::size_t>(-1);   // the step after `allow freeze`
		bool frameProbed = false;     // the frame being noted was a probe frame
		bool frameCaptured = false;   // the script captured a screenshot in the frame being noted
		bool frameAllowsFreeze = false;   // the step running in this frame is allowed to freeze
		int frameLine = 0;
	};
}

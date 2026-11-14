#pragma once

// GEAR Record in the app: while it runs, every click, double or right click, scroll, key (Enter, Escape, Tab) and typing
// burst becomes a step in walk.jsonl, with the window and the item's label (the test-engine hooks collect them each
// frame, as for .rsui scripts). Commands, flow tasks, warnings and errors join the same timeline. Shortly after a click,
// and at once on an error or a mark, the frame is saved; a fading ring with the step number marks the click spot, so the
// saved picture shows what was pressed.
//
// Typing is masked (only "12 characters") unless the person allows text for this recording; a password field is never
// recorded at all. Nothing is recorded unless Start was called, and the app shows REC while it records.

#include <chrono>
#include <deque>
#include <filesystem>
#include <functional>
#include <atomic>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <vector>

#include "imgui.h"
#include "imgui_internal.h"
#include "RedSquirrelGearWalk.h"

namespace redsquirrel
{
	// One labelled item drawn this frame (from the test-engine hooks).
	struct GearItem
	{
		ImGuiID id = 0;
		std::string label;    // as shown, without ##id
		std::string raw;      // with its ##id
		std::string window;   // the root window's shown name
		ImRect rect;
		int order = 0;        // later drawn: in front
	};

	struct GearOptions
	{
		bool liveMarker = true;        // the ring the person sees; the saved frame gets it either way
		double shotDelaySeconds = 0.3; // after a click, so its result is on the picture
		double shotGapSeconds = 1.0;   // at most one click picture a second
		double markerSeconds = 0.8;
	};

	class RedSquirrelGearRecorder
	{
	public:
		explicit RedSquirrelGearRecorder(std::filesystem::path root, GearOptions options = {});
		~RedSquirrelGearRecorder();
		RedSquirrelGearRecorder(const RedSquirrelGearRecorder&) = delete;
		RedSquirrelGearRecorder& operator=(const RedSquirrelGearRecorder&) = delete;

		// Once, after the ImGui context exists: a hook at the start of each frame keeps the characters typed in it,
		// since a text field takes them out of ImGui's queue while it is drawn.
		void Install();

		// Starts a walk named by the time (20261111-0012); its name, or why not. `startedBy`: "person", "command".
		std::string Start(const std::string& startedBy, Json about = Json::object());
		std::string Stop();                          // its name; nothing happens when none runs
		std::string Mark(const std::string& note);   // a mark with a picture at once
		bool Recording() const;
		std::string Name() const;
		std::string Problem() const;                 // why a walk stopped by itself (the disk)
		void AllowText(bool allowed);                // the person's choice, for this walk only; Start resets it
		// The person's steps so far, and of the last walk after Stop (until the next Start).
		int Steps() const { return steps; }
		// Clicks on an item whose id (the raw label) holds one of these words are not steps: the Record button, the Stop
		// button and the recording chip, so a recording starts and ends with what the person did, not with itself.
		void IgnoreItems(std::vector<std::string> words) { ignoredWords = std::move(words); }
		const std::filesystem::path& Root() const { return root; }

		// From any thread: they are written in order on the UI thread at the next Observe.
		void AddLog(const std::string& level, const std::string& text);
		void AddCommand(const std::string& name, const std::string& area, const std::string& client, const std::string& outcome);
		void AddTask(const std::string& what, const std::string& detail);

		// UI thread, each frame after the app drew and before Render: what the person did this frame.
		void SetPlace(const std::string& place);
		void Observe(const std::vector<GearItem>& items);
		// UI thread, after Observe: the rings (on the foreground draw list) and the file to save this frame as, if any.
		void DrawMarker();
		std::optional<std::filesystem::path> AfterFrame();

		// For tests: the clock in seconds since the walk started; nothing outside tests sets it.
		void SetClockForTests(std::function<double()> clock) { testClock = std::move(clock); }

	private:
		double Now() const;
		long long Ms() const;
		void Write(WalkEvent event);
		void Hold(WalkEvent event, double shotAt);   // a step waiting for its picture
		void Flush();                                // the held step, without a picture
		void FlushTyping();
		const GearItem* ItemAt(const std::vector<GearItem>& items, const ImVec2& point) const;
		bool Ignored(const GearItem* item) const;

		std::filesystem::path root;
		GearOptions options;
		std::unique_ptr<WalkWriter> writer;
		std::atomic<bool> acceptingLogs{ false };   // AddLog's only check, safe from the log thread
		std::string name;
		std::string problem;
		bool allowText = false;
		std::vector<std::string> ignoredWords;
		int steps = 0;
		int shots = 0;
		double lastShot = -100.0;
		std::string place;
		std::chrono::steady_clock::time_point started;
		std::function<double()> testClock;

		std::optional<WalkEvent> held;
		double heldShotAt = 0.0;
		bool shotNow = false;

		ImGuiID typingId = 0;
		std::string typingLabel;
		std::string typingRaw;
		std::string typingWindow;
		std::string typed;
		int typedCount = 0;
		bool typingSecret = false;

		struct Ring
		{
			ImVec2 at;
			double since = 0.0;
			int step = 0;
		};
		std::deque<Ring> rings;
		long long lastScrollMs = -10000;
		std::string lastScrollItem;

		std::vector<unsigned int> frameCharacters;   // typed this frame, kept by the hook
		ImGuiContext* hookedContext = nullptr;
		ImGuiID hookId = 0;

		std::mutex queueMutex;
		std::vector<WalkEvent> queued;   // from other threads
	};
}

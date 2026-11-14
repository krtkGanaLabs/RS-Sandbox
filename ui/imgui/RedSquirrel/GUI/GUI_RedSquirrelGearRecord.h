#pragma once

// GEAR Record in the window: the Record control in the top bar (a red "Recording" chip with the elapsed time and a Stop
// button while it runs), the recorder that turns clicks and key presses into steps with a marked screenshot per click,
// and, after Stop, the "Recording saved" card: the steps as "Clicked <label>" with their pictures and three outputs
// made by RSCore (Draft UI test, Fault report, Walkthrough). The files go under the app data folder; nothing is sent
// anywhere. UI thread only.

#include <atomic>
#include <filesystem>
#include <functional>
#include <optional>
#include <set>
#include <string>
#include <vector>

#include "imgui.h"
#include "RedSquirrelGearRecorder.h"
#include "RedSquirrelTheme.h"

namespace redsquirrel
{
	class GUI_RedSquirrelGearRecord
	{
	public:
		GUI_RedSquirrelGearRecord();
		~GUI_RedSquirrelGearRecord();

		// Once, after the ImGui context exists.
		void Start();
		bool Recording() const { return recorder.Recording(); }
		// The same as the Record and Stop buttons (and the gear.start / gear.stop actions): the walk's name, or why not.
		std::string StartRecording(const std::string& startedBy);
		std::string StopRecording();

		// The top bar: the Record button, or the red chip with the elapsed time and the Stop button.
		void DrawHeaderControls(const RedSquirrelTheme& theme);
		// The "Recording saved" card, over the panels, after a recording ended. drawThumbnail: a saved picture (its path) at most this big.
		void DrawSavedCard(const RedSquirrelTheme& theme, const std::function<bool(const std::string&, ImVec2)>& drawThumbnail);

		// After the app drew the frame, before Render: what the person did; the file to save this frame as, if any.
		std::optional<std::filesystem::path> AfterFrame(const std::vector<GearItem>& items);

		// gear_recording, gear_steps, gear_folder and gear_sent for `ui_state` and `expect state`.
		Json StateJson() const;
		const std::filesystem::path& Root() const { return recorder.Root(); }

	private:
		enum class View { None, Draft, Report, Walkthrough };
		struct SavedStep
		{
			std::string title;                // "Clicked Git"
			std::filesystem::path shot;       // the marked picture of the click; empty when none was taken
		};
		void Open(View view);
		static std::vector<std::string> LastLogLines(std::size_t count);
		bool ThumbnailReady(const std::filesystem::path& shot);
		void DrawViewLines(const RedSquirrelTheme& theme, const std::function<bool(const std::string&, ImVec2)>& drawThumbnail);

		RedSquirrelGearRecorder recorder;
		std::atomic<bool> logging{ false };   // true only while a walk runs: the log tap (any thread) reads it
		double startedAt = 0.0;
		std::filesystem::path lastFolder;   // the last recording's folder, or empty
		bool cardOpen = false;
		View view = View::None;
		std::vector<SavedStep> savedSteps;
		std::vector<std::string> viewLines;
		std::set<std::string> readyThumbnails;   // pictures a worker thread has finished writing
	};
}

#pragma once

#include <filesystem>
#include <functional>
#include <optional>
#include <string>
#include <vector>

namespace redsquirrel
{
	// RedSquirrelApp --script <file.rsui> --shots <folder>: clicks through the app the way a person does and checks what
	// appears. Every button, field and pill reports its label and place while it is drawn (ImGui's test-engine hooks,
	// IMGUI_ENABLE_TEST_ENGINE on the app only); the script finds an item by its label, moves the mouse to its middle and
	// clicks. Text drawn in the frame is captured too, so a step can expect words on the screen. A failed step is
	// written down and the script goes on with the next one, so one dead button does not hide the rest.
	//
	// One step per line; # starts a comment. Words in quotes may hold spaces.
	//   click "Ask"                    click "Copy" in "Pull request description"     click "##adoRefresh" (an id)
	//   hover "PR"     type "who calls main"     press Enter|Escape|Tab|Down|Up     wait 1.5
	//   expect text "is called by"     expect no text "Error"     expect window "Settings"
	//   expect item "Draft PR description"     expect no item "##path"     expect clipboard "#1145"
	//   screenshot ask-answer     place ask|atlas|pr|memory|home|flows     scene <tour scene>     dump
	//   timeout 8   (seconds a step waits for its label or text; 5 by default)
	class RedSquirrelUiScript
	{
	public:
		// What the script asks of the app that has no button: a place to the front, a tour scene (demo data).
		struct Actions
		{
			std::function<void(const std::string& place)> showPlace;
			std::function<void(const std::string& scene)> showScene;
		};

		bool Load(const std::filesystem::path& file, std::string& error);
		void SetShotsFolder(const std::filesystem::path& folder) { shotsFolder = folder; }
		void SetActions(Actions value) { actions = std::move(value); }
		// Once, after the ImGui context exists: turns the item hooks and the text capture on for every frame.
		static void Install();

		// Before ImGui::NewFrame: this frame's mouse, keys and characters.
		void BeforeNewFrame(double now);
		// After the app drew the frame (before Render): looks at what was drawn and moves on. A file name when this
		// frame should be saved as a screenshot.
		std::optional<std::filesystem::path> AfterFrame(double now);

		bool Done() const { return finished; }
		// True while the step needs the screen's text: ImGui logs it only then, since logging turns clipping off.
		bool WantsText() const { return (!finished && current < steps.size() && (steps[current].verb == "expect text" || steps[current].verb == "dump")); }
		int Passed() const;
		int Failed() const;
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
		static bool ParseLine(const std::string& text, int line, Step& step, std::string& error);

	private:
		void Finish(bool passed, const std::string& detail, double now, const std::string& screenshot = {});

		std::vector<Step> steps;
		std::vector<Outcome> outcomes;
		std::filesystem::path scriptFile;
		std::filesystem::path shotsFolder;
		Actions actions;
		std::size_t current = 0;
		double stepStarted = -1.0;
		double stepTimeout = 5.0;
		int phase = 0;          // within a click or a key: mouse moved, button down, button up
		float targetX = 0.0f;
		float targetY = 0.0f;
		bool finished = false;
		std::string pendingShot;
	};
}

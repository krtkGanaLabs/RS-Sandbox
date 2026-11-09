#pragma once

#include <string>

#include "imgui.h"
#include "RedSquirrelTheme.h"

namespace redsquirrel
{
	enum class MascotMood { Idle, Thinking, Planning, Building, Review, Done, Failed, Waiting, Paused };

	// The light at the figure's top right: green all is well, green breathing while it works, red when something
	// failed, red blinking when it needs you, off while paused.
	enum class MascotLed { Green, GreenBreathe, Red, RedBlink, Off };

	// What a 22 px head beside a step says.
	enum class MascotHead { Thinking, Reading, Working, Agent, Waiting, Done, Failed, Paused, Queued };

	// The red squirrel: curves written in C++ (no SVG, no generator), each part turning around its own pivot, moods
	// reached through a small spring so a change of mood never jumps. UI thread only.
	class GUI_RedSquirrelMascot
	{
	public:
		void SetMood(MascotMood mood, double timeSeconds);
		MascotMood Mood() const { return mood; }

		// Draws into the square [topLeft, topLeft + size]; the thought bubble stays inside it.
		// label: the phase's name in a pill above the head ("Thinking", "Done!"); the companion shows it for a moment
		// after each change and while it needs you.
		void Draw(ImDrawList* drawList, ImVec2 topLeft, float size, const RedSquirrelTheme& theme, double timeSeconds, bool label = true);
		double SinceMood(double timeSeconds) const { return timeSeconds - moodStart; }
		void SetLabelRightAligned(bool right) { labelRightAligned = right; }
		void SetLabelBeside(bool beside) { labelBeside = beside; }   // the chip to the right of the figure, at its middle   // in a corner: the chip ends at the figure's right edge
		static const char* PhaseName(MascotMood mood);

		// The head alone, for a step of an answer, an agent of a flow or a background task. `badge` is a letter or
		// two drawn beside it (S, M, L for the model size); empty for none.
		static void DrawHead(ImDrawList* drawList, ImVec2 topLeft, float size, MascotHead state, const RedSquirrelTheme& theme,
			double timeSeconds, const std::string& badge = {});

		static MascotMood MoodForPhase(Phase phase);
		static MascotLed LedFor(MascotMood mood);
		static void DrawLed(ImDrawList* drawList, ImVec2 centre, float radius, MascotLed led, const RedSquirrelTheme& theme, double timeSeconds,
			bool reduceMotion);
		// Where the play / pause button sits for a figure drawn at (topLeft, size), for a click on it.
		static ImVec2 ButtonCentre(ImVec2 topLeft, float size) { return ImVec2(topLeft.x + size * 0.86f, topLeft.y + size * 0.86f); }

	private:
		struct Pose
		{
			float tailAmplitude = 3.0f;   // degrees either way
			float tailHertz = 0.33f;
			float headDegrees = 0.0f;
			float earDegrees = 0.0f;
			float eyeShift = 0.0f;        // drawing units, for reading
			float dim = 0.0f;             // 0 full colour, 1 grey
			float glow = 0.0f;            // amber ring: needs you
		};
		static Pose Target(MascotMood mood);
		void DrawFigure(ImDrawList* drawList, ImVec2 topLeft, float size, const RedSquirrelTheme& theme, double timeSeconds);
		void DrawSignals(ImDrawList* drawList, ImVec2 topLeft, float size, const RedSquirrelTheme& theme, double timeSeconds);
		void DrawAura(ImDrawList* drawList, ImVec2 topLeft, float size, const RedSquirrelTheme& theme, double timeSeconds);
		void DrawPhaseLabel(ImDrawList* drawList, ImVec2 topLeft, float size, const RedSquirrelTheme& theme, double timeSeconds);

		MascotMood mood = MascotMood::Idle;
		double moodStart = 0.0;
		double lastTime = -1.0;
		double frozenAt = 0.0;
		bool labelRightAligned = false;
		bool labelBeside = false;
		Pose pose;   // eases towards Target(mood)
	};
}

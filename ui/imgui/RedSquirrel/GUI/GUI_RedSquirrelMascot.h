#pragma once

#include <string>

#include "imgui.h"
#include "RedSquirrelTheme.h"

namespace redsquirrel
{
	enum class MascotMood { Idle, Thinking, Planning, Building, Review, Done, Failed, Waiting, Paused };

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
		void Draw(ImDrawList* drawList, ImVec2 topLeft, float size, const RedSquirrelTheme& theme, double timeSeconds);

		// The head alone, for a step of an answer, an agent of a flow or a background task. `badge` is a letter or
		// two drawn beside it (S, M, L for the model size); empty for none.
		static void DrawHead(ImDrawList* drawList, ImVec2 topLeft, float size, MascotHead state, const RedSquirrelTheme& theme,
			double timeSeconds, const std::string& badge = {});

		static MascotMood MoodForPhase(Phase phase);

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

		MascotMood mood = MascotMood::Idle;
		double moodStart = 0.0;
		double lastTime = -1.0;
		double frozenAt = 0.0;
		Pose pose;   // eases towards Target(mood)
	};
}

#pragma once

#include <vector>

#include "imgui.h"
#include "RedSquirrelTheme.h"

namespace redsquirrel
{
	enum class MascotMood { Idle, Thinking, Planning, Building, Review, Done, Failed };

	// The red squirrel, drawn from generated shapes and animated per mood.
	// UI thread only.
	class GUI_RedSquirrelMascot
	{
	public:
		void SetMood(MascotMood mood, double timeSeconds);
		MascotMood Mood() const { return mood; }

		// Draws into the square [topLeft, topLeft + size]; the thought bubble stays inside it.
		void Draw(ImDrawList* drawList, ImVec2 topLeft, float size, const RedSquirrelTheme& theme, double timeSeconds);

		static MascotMood MoodForPhase(Phase phase);

	private:
		struct Pose
		{
			float tailDegrees = 0.0f;
			float earDegrees = 0.0f;
			float breathe = 0.0f;   // relative vertical stretch
			float blink = 1.0f;     // 1 open, near 0 closed
			float hop = 0.0f;       // drawing units upwards
			float glow = 0.0f;      // 0..1 brighter tail core
		};

		Pose PoseAt(double seconds, bool reduceMotion) const;
		ImVec2 Place(float x, float y, int part, const Pose& pose, ImVec2 topLeft, float scale) const;
		void DrawBubble(ImDrawList* drawList, const RedSquirrelTheme& theme, ImVec2 topLeft, float scale,
			double seconds, bool reduceMotion) const;

		MascotMood mood = MascotMood::Idle;
		double moodStart = 0.0;
		std::vector<ImVec2> outline;   // reused per frame
	};
}

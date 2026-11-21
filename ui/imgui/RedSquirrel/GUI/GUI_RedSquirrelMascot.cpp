#include "GUI_RedSquirrelMascot.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstring>
#include <string>
#include <cstdlib>
#include <vector>

#include "GUI_RedSquirrelSquirrel.h"
#include "GUI_RedSquirrelThemeRuntime.h"
#include "GUI_RedSquirrelWidgets.h"
#include "IconsFontAwesome7.h"
#include "imgui_internal.h"   // ShadeVertsLinearColorGradientKeepAlpha, for the tail's glow

namespace redsquirrel
{
	namespace
	{
		constexpr float kPi = 3.14159265f;
		// The drawing's frame in its own units: the squirrel plus room above for the thought bubble.
		constexpr float kFrameMinX = -14.0f;
		constexpr float kFrameMinY = -30.0f;
		constexpr float kFrameSize = 244.0f;
		const ImVec2 kTailPivot(92.0f, 200.0f);
		const ImVec2 kHeadPivot(168.0f, 88.0f);
		const ImVec2 kEarPivot(158.0f, 40.0f);
		const ImVec2 kBodyPivot(110.0f, 210.0f);

		// The figure, as SVG path data: M, L, C and Z, absolute. Read once into points and curves.
		constexpr const char* kTail = "M98.0 206.0 C59.7 206.0 18.6 191.2 4.6 152.0 C2.1 145.0 0.6 137.7 0.1 130.3 C-0.5 121.8 0.7 113.6 3.3 105.5 C7.5 92.5 16.8 81.1 26.4 71.5 C31.5 66.4 39.8 60.8 39.5 52.6 C39.3 47.3 34.4 45.7 29.9 46.1 C20.9 47.0 9.9 55.3 1.6 48.4 C-11.4 37.7 1.6 19.0 13.4 14.2 C23.9 9.9 35.6 8.2 46.8 9.3 C55.7 10.2 64.3 12.2 72.4 16.2 C78.2 19.1 83.3 22.8 87.8 27.5 C101.4 41.8 100.4 65.2 91.0 81.5 C78.3 103.5 54.7 118.0 55.6 146.1 C56.4 170.5 98.0 206.0 98.0 206.0 Z";
		constexpr const char* kBody = "M50 160 C46 120 64 104 86 94 C108 84 124 72 140 62 L158 80 C160 94 158 110 156 124 C154 146 152 170 148 190 C142 204 120 208 96 208 C72 208 52 188 50 160 Z";
		constexpr const char* kChest = "M146 92 C156 96 158 120 154 150 C150 168 140 166 138 150 C136 128 138 104 146 92 Z";
		constexpr const char* kLeg = "M84 196 C80 172 96 156 116 156 C136 156 146 172 144 190 C142 204 130 208 112 208 C96 208 86 206 84 196 Z";
		constexpr const char* kFoot = "M118 208 C122 198 148 196 168 200 C178 202 178 210 168 211 L120 211 C116 211 116 209 118 208 Z";
		constexpr const char* kPaw = "M138 102 C152 101 166 108 172 117 C177 124 175 134 168 135 C162 136 160 129 154 127 C149 126 145 129 140 132 C139 120 138 110 138 102 Z";
		constexpr const char* kEar = "M152 42 C144 26 148 8 158 5 C164 12 168 26 166 38 Z";
		constexpr const char* kHead = "M138 64 C136 42 154 30 172 30 C188 30 198 42 200 56 C206 60 208 68 204 74 C200 84 188 90 172 90 C154 90 140 82 138 64 Z";
		constexpr const char* kJaw = "M142 74 C150 86 166 90 180 89 C168 86 152 82 142 74 Z";
		constexpr const char* kSnout = "M184 72 C192 70 200 72 203 74 C200 82 192 86 184 84 C180 80 180 74 184 72 Z";
		constexpr const char* kMouth = "M192 78 C194 80.3 198 80.3 200 78";

		struct Segment
		{
			bool curve = false;
			ImVec2 c1, c2, to;
		};
		struct Shape
		{
			ImVec2 start;
			std::vector<Segment> segments;
			bool closed = false;
		};

		Shape Parse(const char* data)
		{
			Shape shape;
			std::vector<float> numbers;
			char command = 0;
			const auto flush = [&]
			{
				if (command == 'M' && numbers.size() >= 2)
					shape.start = ImVec2(numbers[0], numbers[1]);
				else if (command == 'L')
					for (std::size_t index = 0; index + 1 < numbers.size(); index += 2)
						shape.segments.push_back({ false, {}, {}, ImVec2(numbers[index], numbers[index + 1]) });
				else if (command == 'C')
					for (std::size_t index = 0; index + 5 < numbers.size(); index += 6)
						shape.segments.push_back({ true, ImVec2(numbers[index], numbers[index + 1]), ImVec2(numbers[index + 2], numbers[index + 3]),
							ImVec2(numbers[index + 4], numbers[index + 5]) });
				numbers.clear();
			};
			for (const char* at = data; *at != '\0';)
			{
				if (std::isalpha(static_cast<unsigned char>(*at)))
				{
					flush();
					command = *at;
					if (command == 'Z')
						shape.closed = true;
					++at;
				}
				else if (*at == ' ' || *at == ',')
					++at;
				else
				{
					char* end = nullptr;
					numbers.push_back(std::strtof(at, &end));
					at = end;
				}
			}
			flush();
			return shape;
		}

		// A part's place: turned around a pivot, stretched upwards from a pivot, moved; then into the frame on screen.
		struct Transform
		{
			ImVec2 pivot{ 0.0f, 0.0f };
			float degrees = 0.0f;
			ImVec2 stretchPivot{ 0.0f, 0.0f };
			float stretchY = 1.0f;
			ImVec2 offset{ 0.0f, 0.0f };
			ImVec2 origin{ 0.0f, 0.0f };   // the frame's top left on screen
			ImVec2 frameMin{ kFrameMinX, kFrameMinY };
			float scale = 1.0f;
			const Transform* parent = nullptr;   // applied after this one (the head's turn, for the ear)

			ImVec2 Local(ImVec2 point) const
			{
				point.y = stretchPivot.y + (point.y - stretchPivot.y) * stretchY;
				if (degrees != 0.0f)
				{
					const float radians = degrees * kPi / 180.0f;
					const float dx = point.x - pivot.x;
					const float dy = point.y - pivot.y;
					point = ImVec2(pivot.x + dx * std::cos(radians) - dy * std::sin(radians), pivot.y + dx * std::sin(radians) + dy * std::cos(radians));
				}
				point = ImVec2(point.x + offset.x, point.y + offset.y);
				return parent != nullptr ? parent->Local(point) : point;
			}
			ImVec2 operator()(ImVec2 point) const
			{
				const ImVec2 local = Local(point);
				return ImVec2(origin.x + (local.x - frameMin.x) * scale, origin.y + (local.y - frameMin.y) * scale);
			}
		};

		void Trace(ImDrawList* drawList, const Shape& shape, const Transform& at)
		{
			drawList->PathLineTo(at(shape.start));
			for (const Segment& segment : shape.segments)
			{
				if (segment.curve)
					drawList->PathBezierCubicCurveTo(at(segment.c1), at(segment.c2), at(segment.to));
				else
					drawList->PathLineTo(at(segment.to));
			}
		}

		void Fill(ImDrawList* drawList, const Shape& shape, const Transform& at, ImU32 colour)
		{
			Trace(drawList, shape, at);
			drawList->PathFillConcave(colour);
		}

		void Outline(ImDrawList* drawList, const Shape& shape, const Transform& at, ImU32 colour, float thickness)
		{
			Trace(drawList, shape, at);
			drawList->PathStroke(colour, shape.closed ? ImDrawFlags_Closed : ImDrawFlags_None, thickness);
		}

		struct Figure
		{
			Shape tail = Parse(kTail), body = Parse(kBody), chest = Parse(kChest), leg = Parse(kLeg), foot = Parse(kFoot), paw = Parse(kPaw);
			Shape ear = Parse(kEar), head = Parse(kHead), jaw = Parse(kJaw), snout = Parse(kSnout), mouth = Parse(kMouth);
		};
		const Figure& TheFigure()
		{
			static const Figure figure;
			return figure;
		}

		ImU32 Colour(unsigned int rgb, float dim, float alpha = 1.0f)
		{
			float red = ((rgb >> 16) & 255) / 255.0f, green = ((rgb >> 8) & 255) / 255.0f, blue = (rgb & 255) / 255.0f;
			const float grey = red * 0.3f + green * 0.59f + blue * 0.11f;
			red += (grey - red) * dim;
			green += (grey - green) * dim;
			blue += (grey - blue) * dim;
			return ImGui::ColorConvertFloat4ToU32(ImVec4(red, green, blue, alpha));
		}

		float Ease(float value, float target, float seconds, float rate)
		{
			return (value + (target - value) * (1.0f - std::exp(-seconds * rate)));
		}

		// 0 most of the time, a smooth bump of `length` seconds every `period` seconds.
		float Every(double seconds, float period, float length)
		{
			const float phase = static_cast<float>(std::fmod(seconds, static_cast<double>(period)));
			return (phase < length ? std::sin(kPi * phase / length) : 0.0f);
		}
	}

	MascotMood GUI_RedSquirrelMascot::MoodForPhase(Phase phase)
	{
		switch (phase)
		{
		case Phase::Planning: return MascotMood::Planning;
		case Phase::Building: return MascotMood::Building;
		case Phase::Review:   return MascotMood::Review;
		case Phase::Done:     return MascotMood::Done;
		case Phase::Failed:   return MascotMood::Failed;
		default:              return MascotMood::Thinking;
		}
	}

	GUI_RedSquirrelMascot::Pose GUI_RedSquirrelMascot::Target(MascotMood mood)
	{
		Pose target;
		switch (mood)
		{
		case MascotMood::Thinking:
		case MascotMood::Planning: target.headDegrees = -6.0f; target.tailAmplitude = 2.0f; break;
		case MascotMood::Review:   target.tailAmplitude = 2.0f; target.eyeShift = 1.0f; break;
		case MascotMood::Building: target.tailAmplitude = 7.0f; target.tailHertz = 1.4f; break;
		case MascotMood::Waiting:  target.earDegrees = -10.0f; break;   // ears up; the blinking red light says it needs you
		case MascotMood::Failed:   target.headDegrees = 8.0f; target.tailAmplitude = 0.5f; break;   // head down, tail still; colours stay
		case MascotMood::Paused:   target.tailAmplitude = 0.0f; break;   // frozen in place; the play button says so
		default: break;
		}
		return target;
	}

	void GUI_RedSquirrelMascot::SetMood(MascotMood newMood, double timeSeconds)
	{
		if (newMood == mood)
			return;
		if (newMood == MascotMood::Paused)
			frozenAt = timeSeconds;
		mood = newMood;
		moodStart = timeSeconds;
	}

	namespace
	{
		void SpiralOrbs(ImDrawList* drawList, ImVec2 centre, float radius, ImU32 colour, float clock, bool still, float arrive, bool front);
	}

	void GUI_RedSquirrelMascot::Draw(ImDrawList* drawList, ImVec2 topLeft, float size, const RedSquirrelTheme& theme, double timeSeconds, bool label)
	{
		if (theme.Crisp())
		{
			// The crisp look: the mark itself, and one signal for each state (the figure's own motion, the ring when it
			// needs you). No aura, no orbs, no light; the phase's name still shows when asked for.
			const squirrel::State state = mood == MascotMood::Done ? squirrel::State::Done : mood == MascotMood::Failed ? squirrel::State::Failed
				: mood == MascotMood::Waiting ? squirrel::State::Needs : mood == MascotMood::Building ? squirrel::State::Working
				: mood == MascotMood::Paused ? squirrel::State::Still : mood == MascotMood::Idle ? squirrel::State::Idle : squirrel::State::Reading;
			DrawSquirrel(drawList, topLeft, size, state, theme, timeSeconds, static_cast<float>(timeSeconds - moodStart));
			if (label)
				DrawPhaseLabel(drawList, topLeft, size, theme, timeSeconds);
			return;
		}
		DrawAura(drawList, topLeft, size, theme, timeSeconds);
		DrawFigure(drawList, topLeft, size, theme, timeSeconds);
		if (mood == MascotMood::Thinking || mood == MascotMood::Planning || mood == MascotMood::Review)
		{
			// The near half of the spiral, in front of the squirrel.
			const bool still = theme.metrics.reduceMotion;
			const float clock = static_cast<float>(timeSeconds);
			const float arrive = (std::min)(1.0f, static_cast<float>(timeSeconds - moodStart) / 0.4f);
			SpiralOrbs(drawList, ImVec2(topLeft.x + size * 0.5f, topLeft.y + size * 0.56f), size * 0.6f,
				ToU32(theme.Get(mood == MascotMood::Review ? Token::Success : Token::Text)), mood == MascotMood::Review ? -clock : clock, still, arrive, true);
		}
		DrawSignals(drawList, topLeft, size, theme, timeSeconds);
		if (label)
			DrawPhaseLabel(drawList, topLeft, size, theme, timeSeconds);
	}

	const char* GUI_RedSquirrelMascot::PhaseName(MascotMood mood)
	{
		switch (mood)
		{
		case MascotMood::Thinking: return "Thinking";
		case MascotMood::Planning: return "Planning";
		case MascotMood::Building: return "Working";
		case MascotMood::Review:   return "Reading";
		case MascotMood::Done:     return "Done!";
		case MascotMood::Failed:   return "Something failed";
		case MascotMood::Waiting:  return "Needs you";
		case MascotMood::Paused:   return "Paused";
		default:                   return "";
		}
	}

	namespace
	{
		ImU32 WithAlpha(ImU32 colour, float alpha)
		{
			ImVec4 tone = ImGui::ColorConvertU32ToFloat4(colour);
			tone.w = std::clamp(alpha, 0.0f, 1.0f);
			return ImGui::ColorConvertFloat4ToU32(tone);
		}

		// Orbs on a helix seen from the side, turning: 3 strands of 7. Depth sets size and brightness, so the spiral
		// reads as round; drawn far to near so the near orbs pass in front.
		void SpiralOrbs(ImDrawList* drawList, ImVec2 centre, float radius, ImU32 colour, float clock, bool still, float arrive, bool front)
		{
			struct Orb { ImVec2 at; float depth; };
			std::vector<Orb> orbs;
			constexpr int kStrands = 3;
			constexpr int kPerStrand = 11;
			const float turn = still ? 0.0f : clock * 1.9f;
			for (int strand = 0; strand < kStrands; ++strand)
				for (int step = 0; step < kPerStrand; ++step)
				{
					const float along = static_cast<float>(step) / (kPerStrand - 1);           // bottom to top
					const float angle = turn + strand * (2.0f * kPi / kStrands) + along * kPi * 1.6f;
					const float wobble = still ? 0.0f : 0.06f * std::sin(clock * 3.0f + step);
					const float ring = radius * (0.80f + wobble) * (0.55f + 0.45f * std::sin(along * kPi));   // narrow at the ends
					orbs.push_back({ ImVec2(centre.x + std::cos(angle) * ring, centre.y + (along - 0.5f) * radius * 1.5f + std::sin(angle) * ring * 0.18f),
						std::sin(angle) });
				}
			std::sort(orbs.begin(), orbs.end(), [](const Orb& left, const Orb& right) { return left.depth < right.depth; });
			// The far half goes behind the squirrel, the near half in front: the spiral wraps around it.
			for (const Orb& orb : orbs)
			{
				if ((orb.depth >= 0.0f) != front)
					continue;
				const float near = 0.5f + 0.5f * orb.depth;
				const float size = radius * (0.018f + 0.034f * near);
				drawList->AddCircleFilled(orb.at, size * 2.0f, WithAlpha(colour, 0.10f * near * arrive), 16);   // its halo
				drawList->AddCircleFilled(orb.at, size, WithAlpha(colour, (0.25f + 0.75f * near) * arrive), 16);
			}
		}

		// A soft disc that fades to nothing at its edge: rings drawn from the outside in, each adding a little.
		void Glow(ImDrawList* drawList, ImVec2 centre, float radius, ImU32 colour, float strength)
		{
			constexpr int kRings = 14;
			for (int ring = 0; ring < kRings; ++ring)
			{
				const float part = 1.0f - static_cast<float>(ring) / kRings;
				drawList->AddCircleFilled(centre, radius * part, WithAlpha(colour, strength / kRings * (0.6f + 0.4f * part)), 48);
			}
		}
	}

	void GUI_RedSquirrelMascot::DrawAura(ImDrawList* drawList, ImVec2 topLeft, float size, const RedSquirrelTheme& theme, double timeSeconds)
	{
		// Each phase has a light of its own behind the squirrel, and a motion in it, so the phase reads from across the
		// room before any text: blue sparks circling while it thinks, an orange sweep while it works, a scan line while it
		// reads, a soft green ring when it is done, an amber ripple when it needs you.
		const bool still = theme.metrics.reduceMotion;
		const float clock = static_cast<float>(timeSeconds);
		const float since = static_cast<float>(timeSeconds - moodStart);
		const ImVec2 centre(topLeft.x + size * 0.5f, topLeft.y + size * 0.56f);
		const float radius = size * 0.6f;
		const float arrive = (std::min)(1.0f, since / 0.4f);   // each light fades in rather than switching on
		const auto tone = [&](Token token) { return ToU32(theme.Get(token)); };
		switch (mood)
		{
		case MascotMood::Idle:
			Glow(drawList, centre, radius, tone(Token::TextMuted), 0.10f + (still ? 0.0f : 0.04f * std::sin(clock * 1.6f)));
			break;
		case MascotMood::Thinking:
		case MascotMood::Planning:
		{
			Glow(drawList, centre, radius * (1.0f + (still ? 0.0f : 0.03f * std::sin(clock * 2.0f))), tone(Token::Info), 0.42f * arrive);
			// Orbs on a turning spiral around the squirrel, like a mind at work: the near ones big and bright, the far
			// ones small and faint, in the text colour (white on dark, black on light).
			SpiralOrbs(drawList, centre, radius, ToU32(theme.Get(Token::Text)), clock, still, arrive, false);
			if (mood == MascotMood::Planning)
			{
				// Planning: a dashed ring turning slowly, the steps being laid out.
				for (int dash = 0; dash < 12; ++dash)
				{
					const float start = (still ? 0.0f : clock * 0.8f) + dash * (2.0f * kPi / 12.0f);
					drawList->PathArcTo(centre, radius * 0.92f, start, start + 0.3f, 6);
					drawList->PathStroke(WithAlpha(tone(Token::Info), 0.7f * arrive), ImDrawFlags_None, 2.0f);
				}
			}
			break;
		}
		case MascotMood::Building:
		{
			Glow(drawList, centre, radius, tone(Token::Accent), 0.40f * arrive);
			// A sweep going round: three arcs, brighter at their head.
			for (int arc = 0; arc < 3; ++arc)
			{
				const float start = (still ? 0.0f : clock * 3.0f) + arc * (2.0f * kPi / 3.0f);
				for (int piece = 0; piece < 5; ++piece)
				{
					drawList->PathArcTo(centre, radius * 0.95f, start + piece * 0.14f, start + piece * 0.14f + 0.15f, 4);
					drawList->PathStroke(WithAlpha(tone(Token::Accent), 0.15f + piece * 0.17f), ImDrawFlags_None, 3.0f);
				}
			}
			break;
		}
		case MascotMood::Review:
		{
			Glow(drawList, centre, radius, tone(Token::Info), 0.30f * arrive);
			// Reading or fetching: the same spiral, in green, turning the other way.
			SpiralOrbs(drawList, centre, radius, ToU32(theme.Get(Token::Success)), -clock, still, arrive, false);
			break;
		}
		case MascotMood::Done:
		{
			// Done: a soft green light and one ring opening, then it settles and fades.
			const float settle = (std::max)(0.0f, 1.0f - (std::max)(0.0f, since - 1.2f) / 1.8f);
			Glow(drawList, centre, radius * (1.0f + 0.15f * std::exp(-since * 4.0f)), tone(Token::Success), 0.45f * settle);
			if (!still)
			{
				// One calm ring that opens and fades, like a breath out. No confetti: it should feel finished, not loud.
				const float phase = (std::min)(since / 1.1f, 1.0f);
				const float eased = 1.0f - (1.0f - phase) * (1.0f - phase) * (1.0f - phase);
				if (phase < 1.0f)
					drawList->AddCircle(centre, radius * (0.55f + eased * 0.45f), WithAlpha(tone(Token::Success), 0.55f * (1.0f - phase)), 64, 2.0f);
			}
			break;
		}
		case MascotMood::Failed:
			Glow(drawList, centre, radius, tone(Token::Error), (0.30f + (still ? 0.0f : 0.08f * std::sin(clock * 2.2f))) * arrive);
			break;
		case MascotMood::Waiting:
		{
			Glow(drawList, centre, radius, tone(Token::Warning), 0.32f * arrive);
			// Ripples going out every 1.4 s: look here.
			for (int ripple = 0; ripple < 2 && !still; ++ripple)
			{
				const float phase = std::fmod(clock + ripple * 0.7f, 1.4f) / 1.4f;
				drawList->AddCircle(centre, radius * (0.55f + phase * 0.5f), WithAlpha(tone(Token::Warning), 0.75f * (1.0f - phase)), 48, 2.5f);
			}
			break;
		}
		case MascotMood::Paused:
			Glow(drawList, centre, radius, tone(Token::TextMuted), 0.22f);
			break;
		}
	}

	void GUI_RedSquirrelMascot::DrawPhaseLabel(ImDrawList* drawList, ImVec2 topLeft, float size, const RedSquirrelTheme& theme, double timeSeconds)
	{
		// The phase as a chip above the head, drawn like the Offline / Connected chip: tinted fill, coloured icon and
		// words. It drops in with a little spring when the phase changes; working phases count their dots up.
		const float since = static_cast<float>(timeSeconds - moodStart);
		const bool still = theme.metrics.reduceMotion;
		const float drop = still ? 0.0f : (since < 0.3f ? (1.0f - since / 0.3f) * -12.0f : since < 0.55f ? std::sin((since - 0.3f) / 0.25f * kPi) * 3.0f : 0.0f);
		const float fade = (std::min)(1.0f, since / 0.2f);
		struct Look { const char* icon; const char* words; Token tone; };
		Look look{ ICON_FA_CIRCLE_CHECK, "Ready", Token::Success };
		switch (mood)
		{
		case MascotMood::Thinking: look = { ICON_FA_LIGHTBULB, "Thinking", Token::Info }; break;
		case MascotMood::Planning: look = { ICON_FA_LIST_CHECK, "Planning", Token::Info }; break;
		case MascotMood::Building: look = { ICON_FA_GEAR, "Working", Token::Accent }; break;
		case MascotMood::Review:   look = { ICON_FA_EYE, "Reading", Token::Info }; break;
		case MascotMood::Done:     look = { ICON_FA_CHECK, "Done!", Token::Success }; break;
		case MascotMood::Failed:   look = { ICON_FA_TRIANGLE_EXCLAMATION, "Failed", Token::Error }; break;
		case MascotMood::Waiting:  look = { ICON_FA_HAND, "Needs you", Token::Warning }; break;
		case MascotMood::Paused:   look = { ICON_FA_PAUSE, "Paused", Token::TextSecondary }; break;
		default: break;
		}
		const bool counting = mood == MascotMood::Thinking || mood == MascotMood::Planning || mood == MascotMood::Building || mood == MascotMood::Review;
		std::string text = std::string(look.icon) + "  " + look.words;
		const float fixedWidth = ImGui::CalcTextSize((text + (counting ? "..." : "")).c_str()).x;   // the chip keeps its width while dots count
		if (counting && !still)
			text += std::string(static_cast<std::size_t>(std::fmod(timeSeconds * 2.5, 4.0)), '.');
		const float height = ImGui::GetFrameHeight();
		const float padX = height * 0.55f;
		const float width = fixedWidth + padX * 2.0f;
		const float centreX = topLeft.x + size * 0.5f;
		const ImVec2 min = labelBeside ? ImVec2(topLeft.x + size + 8.0f + drop * -0.5f, topLeft.y + size * 0.5f - height * 0.5f)
			: ImVec2(centreX - width * 0.5f, topLeft.y - height - size * 0.04f + drop);
		const ImVec2 max(min.x + width, min.y + height);
		const Rgba colour = theme.Get(look.tone);
		const ImU32 fill = ToU32(Mix(theme.Get(Token::Surface1), colour, mood == MascotMood::Waiting && !still ? 0.18f + 0.10f * std::sin(static_cast<float>(timeSeconds) * 5.0f) : 0.18f));
		drawList->AddRectFilled(min, max, WithAlpha(fill, fade), height * 0.5f);
		DrawLoggedText(drawList, ImVec2(min.x + padX, min.y + (height - ImGui::GetTextLineHeight()) * 0.5f), WithAlpha(ToU32(colour), fade), text.c_str());
	}

	MascotLed GUI_RedSquirrelMascot::LedFor(MascotMood mood)
	{
		switch (mood)
		{
		case MascotMood::Failed:  return MascotLed::Red;
		case MascotMood::Waiting: return MascotLed::RedBlink;
		case MascotMood::Paused:  return MascotLed::Off;
		case MascotMood::Thinking:
		case MascotMood::Planning:
		case MascotMood::Building:
		case MascotMood::Review:  return MascotLed::GreenBreathe;
		default:                  return MascotLed::Green;
		}
	}

	void GUI_RedSquirrelMascot::DrawLed(ImDrawList* drawList, ImVec2 centre, float radius, MascotLed led, const RedSquirrelTheme& theme, double timeSeconds,
		bool reduceMotion)
	{
		// A small light that reads at a glance from across the screen: red or green, a soft halo, a bright core.
		const float clock = static_cast<float>(timeSeconds);
		float level = 1.0f;
		if (led == MascotLed::GreenBreathe && !reduceMotion)
			level = 0.55f + 0.45f * (0.5f + 0.5f * std::sin(2.0f * kPi * 0.9f * clock));
		if (led == MascotLed::RedBlink && !reduceMotion)
			level = std::fmod(clock, 1.0f) < 0.6f ? 1.0f : 0.25f;
		const ImVec4 off = ImGui::ColorConvertU32ToFloat4(ToU32(theme.Get(Token::TextMuted)));
		const ImVec4 tone = led == MascotLed::Off ? off
			: ImGui::ColorConvertU32ToFloat4(ToU32(theme.Get(led == MascotLed::Red || led == MascotLed::RedBlink ? Token::Error : Token::Success)));
		if (led != MascotLed::Off)
			drawList->AddCircleFilled(centre, radius * 2.2f, ImGui::ColorConvertFloat4ToU32(ImVec4(tone.x, tone.y, tone.z, 0.22f * level)), 24);
		drawList->AddCircleFilled(centre, radius, ImGui::ColorConvertFloat4ToU32(ImVec4(tone.x, tone.y, tone.z, led == MascotLed::Off ? 0.6f : 0.35f + 0.65f * level)), 20);
		drawList->AddCircleFilled(ImVec2(centre.x - radius * 0.3f, centre.y - radius * 0.3f), radius * 0.35f, IM_COL32(255, 255, 255, static_cast<int>(120 * level)), 10);
		drawList->AddCircle(centre, radius, ToU32(theme.Get(Token::Border)), 20, 1.0f);
	}

	void GUI_RedSquirrelMascot::DrawSignals(ImDrawList* drawList, ImVec2 topLeft, float size, const RedSquirrelTheme& theme, double timeSeconds)
	{
		// The figure keeps its colours in every state; what changed is told by the light at the top right and, when
		// there is something to do, a button at the bottom right: play to carry on, pause to stop after this step.
		const bool reduceMotion = theme.metrics.reduceMotion;
		const float sinceMood = static_cast<float>(timeSeconds - moodStart);
		const ImVec2 corner(topLeft.x + size * 0.86f, topLeft.y + size * 0.86f);
		const float radius = (std::max)(7.0f, size * 0.085f);
		const auto button = [&](Token tone, float grow)
		{
			drawList->AddCircleFilled(corner, radius * grow, ToU32(theme.Get(tone)), 24);
			drawList->AddCircle(corner, radius * grow, ToU32(theme.Get(Token::Surface1)), 24, 2.0f);
		};
		// Each mark arrives with a short spring, so it is seen arriving, then holds still.
		const float arrive = reduceMotion ? 1.0f : (std::min)(1.0f, 0.6f + 0.4f * std::sin((std::min)(sinceMood / 0.35f, 1.0f) * kPi * 0.5f) * 1.15f);
		switch (mood)
		{
		case MascotMood::Paused:
		{
			button(Token::Accent, arrive);
			const float r = radius * 0.5f * arrive;
			drawList->AddTriangleFilled(ImVec2(corner.x - r * 0.6f, corner.y - r), ImVec2(corner.x - r * 0.6f, corner.y + r), ImVec2(corner.x + r, corner.y), IM_COL32_WHITE);
			break;
		}
		case MascotMood::Building:
		case MascotMood::Review:
		case MascotMood::Planning:
		{
			button(Token::Surface2, 1.0f);
			const float r = radius * 0.45f;
			drawList->AddRectFilled(ImVec2(corner.x - r, corner.y - r), ImVec2(corner.x - r * 0.25f, corner.y + r), ToU32(theme.Get(Token::Text)));
			drawList->AddRectFilled(ImVec2(corner.x + r * 0.25f, corner.y - r), ImVec2(corner.x + r, corner.y + r), ToU32(theme.Get(Token::Text)));
			// A turning arc around the pause button: work is going on.
			const float start = reduceMotion ? 0.0f : static_cast<float>(timeSeconds) * 4.0f;
			drawList->PathArcTo(corner, radius * 1.3f, start, start + kPi * 1.2f, 20);
			drawList->PathStroke(ToU32(theme.Get(Token::Accent)), ImDrawFlags_None, 2.0f);
			break;
		}
		case MascotMood::Failed:
		{
			button(Token::Error, arrive);
			const float r = radius * 0.42f * arrive;
			drawList->AddLine(ImVec2(corner.x - r, corner.y - r), ImVec2(corner.x + r, corner.y + r), IM_COL32_WHITE, 2.0f);
			drawList->AddLine(ImVec2(corner.x + r, corner.y - r), ImVec2(corner.x - r, corner.y + r), IM_COL32_WHITE, 2.0f);
			break;
		}
		case MascotMood::Done:
			if (sinceMood < 2.5f)
			{
				button(Token::Success, arrive);
				const float r = radius * 0.5f * arrive;
				drawList->AddLine(ImVec2(corner.x - r, corner.y), ImVec2(corner.x - r * 0.2f, corner.y + r * 0.75f), IM_COL32_WHITE, 2.0f);
				drawList->AddLine(ImVec2(corner.x - r * 0.2f, corner.y + r * 0.75f), ImVec2(corner.x + r, corner.y - r * 0.8f), IM_COL32_WHITE, 2.0f);
			}
			break;
		default:
			break;
		}
	}

	void GUI_RedSquirrelMascot::DrawFigure(ImDrawList* drawList, ImVec2 topLeft, float size, const RedSquirrelTheme& theme, double timeSeconds)
	{
		const bool reduceMotion = theme.metrics.reduceMotion;
		const float seconds = lastTime < 0.0 ? 1.0f : static_cast<float>((std::min)(timeSeconds - lastTime, 0.1));
		lastTime = timeSeconds;
		const double clock = mood == MascotMood::Paused ? frozenAt : timeSeconds;
		const Pose target = Target(mood);
		// The spring: every value moves part of the way to its target each frame, so moods blend.
		pose.tailAmplitude = Ease(pose.tailAmplitude, target.tailAmplitude, seconds, 6.0f);
		pose.tailHertz = Ease(pose.tailHertz, target.tailHertz, seconds, 4.0f);
		pose.headDegrees = Ease(pose.headDegrees, target.headDegrees, seconds, 9.0f);
		pose.earDegrees = Ease(pose.earDegrees, target.earDegrees, seconds, 10.0f);
		pose.eyeShift = Ease(pose.eyeShift, target.eyeShift, seconds, 8.0f);
		pose.dim = Ease(pose.dim, target.dim, seconds, 5.0f);
		pose.glow = Ease(pose.glow, target.glow, seconds, 5.0f);

		const float motion = reduceMotion ? 0.0f : 1.0f;
		const float scale = size / kFrameSize;
		const float sinceMood = static_cast<float>(timeSeconds - moodStart);
		const float hop = mood == MascotMood::Done && sinceMood < 0.6f ? std::sin(kPi * sinceMood / 0.6f) * 14.0f * motion : 0.0f;
		const float breathe = 1.0f + 0.0125f * (1.0f + std::sin(2.0f * kPi * 0.25f * static_cast<float>(clock))) * motion;
		const float tailDegrees = pose.tailAmplitude * std::sin(2.0f * kPi * pose.tailHertz * static_cast<float>(clock)) * motion;
		const float thinkingTilt = (mood == MascotMood::Thinking || mood == MascotMood::Planning)
			? 1.5f * std::sin(2.0f * kPi * 0.4f * static_cast<float>(clock)) * motion : 0.0f;
		const float earTwitch = -8.0f * Every(clock + 2.0, 7.0f, 0.25f) * motion;
		const float blink = 1.0f - 0.9f * Every(clock, 4.7f, 0.14f) * motion;
		const float scan = mood == MascotMood::Review ? 3.5f * std::sin(2.0f * kPi * 0.6f * static_cast<float>(clock)) * motion : 0.0f;

		Transform whole;
		whole.origin = topLeft;
		whole.scale = scale;
		whole.offset = ImVec2(0.0f, -hop);
		Transform body = whole;
		body.stretchPivot = kBodyPivot;
		body.stretchY = breathe;
		Transform tail = whole;
		tail.pivot = kTailPivot;
		tail.degrees = tailDegrees;
		Transform head = whole;
		head.pivot = kHeadPivot;
		head.degrees = pose.headDegrees + thinkingTilt;
		head.offset = ImVec2(0.0f, -hop + (breathe - 1.0f) * -120.0f);
		Transform ear;
		ear.pivot = kEarPivot;
		ear.degrees = pose.earDegrees + earTwitch;
		ear.parent = &head;
		ear.origin = topLeft;
		ear.scale = scale;

		const Figure& figure = TheFigure();
		const ImU32 ink = Colour(0x3A140A, pose.dim);
		const float line = (std::max)(1.0f, 2.6f * scale);

		// Needs you: a soft amber ring that breathes behind the squirrel.
		if (pose.glow > 0.02f)
		{
			const float pulse = 0.5f + 0.5f * std::sin(2.0f * kPi * 0.8f * static_cast<float>(timeSeconds));
			const ImU32 amber = ToU32(theme.Get(Token::Warning));
			const ImVec4 tone = ImGui::ColorConvertU32ToFloat4(amber);
			drawList->AddCircleFilled(ImVec2(topLeft.x + size * 0.5f, topLeft.y + size * 0.55f), size * (0.42f + 0.04f * pulse),
				ImGui::ColorConvertFloat4ToU32(ImVec4(tone.x, tone.y, tone.z, 0.10f * pose.glow)), 64);
		}

		// The tail: dark edge, a lighter band, then a glowing core shaded from orange to yellow.
		Fill(drawList, figure.tail, tail, Colour(0xA3301A, pose.dim));
		{
			// Scaled copies towards the curl's centre, as in the drawing.
			const auto scaled = [&](float factor, ImVec2 shift, ImU32 colour, bool gradient)
			{
				const ImVec2 centre(56.0f, 118.0f);
				Shape copy = figure.tail;
				const auto shrink = [&](ImVec2 point) { return ImVec2(centre.x + (point.x - centre.x) * factor + shift.x, centre.y + (point.y - centre.y) * factor + shift.y); };
				copy.start = shrink(copy.start);
				for (Segment& segment : copy.segments)
				{
					segment.c1 = shrink(segment.c1);
					segment.c2 = shrink(segment.c2);
					segment.to = shrink(segment.to);
				}
				const int firstVertex = drawList->VtxBuffer.Size;
				Fill(drawList, copy, tail, colour);
				if (gradient)
				{
					const ImVec2 low = tail(ImVec2(0.0f, 210.0f));
					const ImVec2 high = tail(ImVec2(0.0f, 40.0f));
					ImGui::ShadeVertsLinearColorGradientKeepAlpha(drawList, firstVertex, drawList->VtxBuffer.Size, low, high,
						Colour(0xF59A2C, pose.dim), Colour(0xFFD25E, pose.dim));
				}
			};
			scaled(0.86f, ImVec2(4.0f, 0.0f), Colour(0xE0622A, pose.dim), false);
			scaled(0.62f, ImVec2(2.0f, 4.0f), Colour(0xF59A2C, pose.dim), true);
		}
		Outline(drawList, figure.tail, tail, ink, line);

		// The body, the chest, the hind leg and foot, the front paw.
		Fill(drawList, figure.body, body, Colour(0xC24A25, pose.dim));
		Outline(drawList, figure.body, body, ink, line);
		Fill(drawList, figure.chest, body, Colour(0xF6D9BE, pose.dim));
		Fill(drawList, figure.leg, body, Colour(0xD2552B, pose.dim));
		Outline(drawList, figure.leg, body, ink, line);
		Fill(drawList, figure.foot, whole, Colour(0xD2552B, pose.dim));
		Outline(drawList, figure.foot, whole, ink, line);
		Transform paw = body;
		paw.pivot = ImVec2(140.0f, 104.0f);
		paw.degrees = mood == MascotMood::Building ? 6.0f * std::sin(2.0f * kPi * 2.0f * static_cast<float>(clock)) * motion
			: mood == MascotMood::Waiting ? -14.0f : 0.0f;
		Fill(drawList, figure.paw, paw, Colour(0xD2552B, pose.dim));
		Outline(drawList, figure.paw, paw, ink, line);

		// The head: the far ear, then the near one, both behind it; then face, eye, nose, mouth, cheek.
		Transform farEar = ear;
		farEar.offset = ImVec2(-15.0f, 4.0f);
		farEar.degrees = ear.degrees - 16.0f;
		Fill(drawList, figure.ear, farEar, Colour(0x8E2F17, pose.dim));
		Outline(drawList, figure.ear, farEar, ink, line);
		Fill(drawList, figure.ear, ear, Colour(0xB8431F, pose.dim));
		Outline(drawList, figure.ear, ear, ink, line);
		Fill(drawList, figure.head, head, Colour(0xD2552B, pose.dim));
		Outline(drawList, figure.head, head, ink, line);
		Fill(drawList, figure.jaw, head, Colour(0xA9381C, pose.dim));
		Fill(drawList, figure.snout, head, Colour(0xF6D9BE, pose.dim));
		const ImVec2 eye = head(ImVec2(176.0f + scan + pose.eyeShift, 55.0f));
		drawList->AddEllipseFilled(eye, ImVec2(6.5f * scale, 8.0f * scale * blink), Colour(0x1A0D08, pose.dim));
		if (blink > 0.5f)
			drawList->AddCircleFilled(ImVec2(eye.x + 2.5f * scale, eye.y - 3.5f * scale), 2.4f * scale, IM_COL32(255, 255, 255, 255));
		drawList->AddEllipseFilled(head(ImVec2(204.0f, 67.0f)), ImVec2(3.2f * scale, 3.8f * scale), ink);
		Outline(drawList, figure.mouth, head, ink, (std::max)(1.0f, 2.0f * scale));
		drawList->AddEllipseFilled(head(ImVec2(160.0f, 70.0f)), ImVec2(7.0f * scale, 4.5f * scale), Colour(0xF28B7A, pose.dim, 0.7f));

		// Thinking: three dots rise in a bubble above the head, one after the other.
		if (mood == MascotMood::Thinking || mood == MascotMood::Planning)
		{
			const ImVec2 centre = whole(ImVec2(196.0f, 10.0f));
			const float radius = 18.0f * scale;
			drawList->AddRectFilled(ImVec2(centre.x - radius * 1.6f, centre.y - radius * 0.8f), ImVec2(centre.x + radius * 1.6f, centre.y + radius * 0.8f),
				ToU32(theme.Get(Token::Surface2)), radius);
			for (int dot = 0; dot < 3; ++dot)
			{
				const float rise = reduceMotion ? 0.5f : 0.5f + 0.5f * std::sin(2.0f * kPi * 0.8f * static_cast<float>(timeSeconds) - dot * 0.9f);
				const ImVec4 text = ToVec4(theme.Get(Token::Text));
				drawList->AddCircleFilled(ImVec2(centre.x + (dot - 1) * radius * 0.9f, centre.y - rise * 3.0f * scale), 3.4f * scale,
					ImGui::ColorConvertFloat4ToU32(ImVec4(text.x, text.y, text.z, 0.3f + 0.7f * rise)));
			}
		}
	}

	void GUI_RedSquirrelMascot::DrawHead(ImDrawList* drawList, ImVec2 topLeft, float size, MascotHead state, const RedSquirrelTheme& theme,
		double timeSeconds, const std::string& badge)
	{
		const bool reduceMotion = theme.metrics.reduceMotion;
		const float clock = static_cast<float>(timeSeconds);
		const float dim = state == MascotHead::Queued ? 0.35f : 0.0f;   // only what has not started is pale
		if (theme.Crisp())
		{
			// The crisp look: the whole mark, small. Its tail flicks while something works and the ring opens when it waits
			// for the person; the marks below (done, failed, paused, the dots) stay as they are.
			const squirrel::State shown = state == MascotHead::Waiting ? squirrel::State::Needs : state == MascotHead::Failed ? squirrel::State::Failed
				: state == MascotHead::Working || state == MascotHead::Agent || state == MascotHead::Thinking ? squirrel::State::Working
				: state == MascotHead::Reading ? squirrel::State::Reading : state == MascotHead::Queued || state == MascotHead::Paused ? squirrel::State::Still
				: squirrel::State::Idle;
			DrawSquirrel(drawList, topLeft, size, shown, theme, timeSeconds, 1000.0f);
		}
		else
		{
			// The head's own frame: x 128..214, y 0..96 of the full drawing.
			Transform head;
			head.origin = topLeft;
			head.frameMin = ImVec2(132.0f, 0.0f);   // the head and its ear fill the box
			head.scale = size / 80.0f;
			head.pivot = kHeadPivot;
			head.degrees = state == MascotHead::Thinking && !reduceMotion ? -4.0f + 3.0f * std::sin(2.0f * kPi * 0.6f * clock) : state == MascotHead::Failed ? 8.0f : 0.0f;
			Transform ear = head;
			ear.parent = nullptr;
			ear.pivot = kEarPivot;
			ear.degrees = state == MascotHead::Waiting ? -12.0f : (reduceMotion ? 0.0f : -8.0f * Every(timeSeconds, 3.0f, 0.25f));
			const Figure& figure = TheFigure();
			const ImU32 ink = Colour(0x3A140A, dim);
			const float line = (std::max)(1.0f, 4.0f * head.scale);

			// Rings that say the state at a glance: amber for "needs you", a turning arc for work in progress.
			const ImVec2 centre(topLeft.x + size * 0.5f, topLeft.y + size * 0.55f);
			if (state == MascotHead::Waiting)
			{
				const float pulse = reduceMotion ? 0.5f : 0.5f + 0.5f * std::sin(2.0f * kPi * 1.0f * clock);
				drawList->AddCircle(centre, size * (0.55f + 0.08f * pulse), ToU32(theme.Get(Token::Warning)), 32, 1.5f);
			}
			if (state == MascotHead::Working || state == MascotHead::Agent)
			{
				const float start = reduceMotion ? 0.0f : clock * 4.0f;
				drawList->PathArcTo(centre, size * 0.6f, start, start + kPi * 1.2f, 24);
				drawList->PathStroke(ToU32(theme.Get(Token::Accent)), ImDrawFlags_None, 1.6f);
			}
			Transform farEar = ear;
			farEar.offset = ImVec2(-15.0f, 4.0f);
			farEar.degrees = ear.degrees - 16.0f;
			Fill(drawList, figure.ear, farEar, Colour(0x8E2F17, dim));
			Outline(drawList, figure.ear, farEar, ink, line);
			Fill(drawList, figure.ear, ear, Colour(0xB8431F, dim));
			Outline(drawList, figure.ear, ear, ink, line);
			Fill(drawList, figure.head, head, Colour(0xD2552B, dim));
			Outline(drawList, figure.head, head, ink, line);
			Fill(drawList, figure.snout, head, Colour(0xF6D9BE, dim));
			const float scan = state == MascotHead::Reading && !reduceMotion ? 3.0f * std::sin(2.0f * kPi * 0.8f * clock) : 0.0f;
			const float blink = reduceMotion ? 1.0f : 1.0f - 0.9f * Every(timeSeconds + size, 4.3f, 0.14f);
			drawList->AddEllipseFilled(head(ImVec2(176.0f + scan, 55.0f)), ImVec2(7.5f * head.scale, 9.0f * head.scale * blink), Colour(0x1A0D08, dim));
		}

		// A small mark at the bottom right: done, failed, paused, queued, or the agent's model size.
		const ImVec2 corner(topLeft.x + size * 0.92f, topLeft.y + size * 0.92f);
		const float mark = size * 0.22f;
		const auto disc = [&](Token tone)
		{
			drawList->AddCircleFilled(corner, mark, ToU32(theme.Get(tone)), 16);
		};
		switch (state)
		{
		case MascotHead::Done:
			disc(Token::Success);
			drawList->AddLine(ImVec2(corner.x - mark * 0.5f, corner.y), ImVec2(corner.x - mark * 0.1f, corner.y + mark * 0.4f), IM_COL32_WHITE, 1.5f);
			drawList->AddLine(ImVec2(corner.x - mark * 0.1f, corner.y + mark * 0.4f), ImVec2(corner.x + mark * 0.55f, corner.y - mark * 0.45f), IM_COL32_WHITE, 1.5f);
			break;
		case MascotHead::Failed:
			disc(Token::Error);
			drawList->AddLine(ImVec2(corner.x - mark * 0.45f, corner.y - mark * 0.45f), ImVec2(corner.x + mark * 0.45f, corner.y + mark * 0.45f), IM_COL32_WHITE, 1.5f);
			drawList->AddLine(ImVec2(corner.x + mark * 0.45f, corner.y - mark * 0.45f), ImVec2(corner.x - mark * 0.45f, corner.y + mark * 0.45f), IM_COL32_WHITE, 1.5f);
			break;
		case MascotHead::Paused:
		case MascotHead::Queued:
			disc(state == MascotHead::Paused ? Token::Accent : Token::TextMuted);
			drawList->AddRectFilled(ImVec2(corner.x - mark * 0.45f, corner.y - mark * 0.45f), ImVec2(corner.x - mark * 0.1f, corner.y + mark * 0.45f), IM_COL32_WHITE);
			drawList->AddRectFilled(ImVec2(corner.x + mark * 0.1f, corner.y - mark * 0.45f), ImVec2(corner.x + mark * 0.45f, corner.y + mark * 0.45f), IM_COL32_WHITE);
			break;
		case MascotHead::Thinking:
			for (int dot = 0; dot < 3; ++dot)
			{
				const float rise = reduceMotion ? 0.5f : 0.5f + 0.5f * std::sin(2.0f * kPi * 1.0f * clock - dot * 0.9f);
				drawList->AddCircleFilled(ImVec2(topLeft.x + size * (0.08f + dot * 0.16f), topLeft.y + size * (0.12f - rise * 0.06f)), size * 0.05f,
					ToU32(theme.Get(Token::TextSecondary)));
			}
			break;
		default:
			break;
		}
		if (!badge.empty())
		{
			const ImVec2 text = ImGui::CalcTextSize(badge.c_str());
			const ImVec2 at(topLeft.x + size + 2.0f, topLeft.y + (size - text.y) * 0.5f);
			drawList->AddRect(ImVec2(at.x - 2.0f, at.y - 1.0f), ImVec2(at.x + text.x + 2.0f, at.y + text.y + 1.0f), ToU32(theme.Get(Token::Border)), 3.0f);
			DrawLoggedText(drawList, at, ToU32(theme.Get(Token::TextSecondary)), badge.c_str());
		}
	}
}

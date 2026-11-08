#include "GUI_RedSquirrelMascot.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdlib>
#include <vector>

#include "GUI_RedSquirrelThemeRuntime.h"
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
		case MascotMood::Waiting:  target.earDegrees = -10.0f; target.glow = 1.0f; break;
		case MascotMood::Failed:   target.headDegrees = 8.0f; target.tailAmplitude = 0.5f; target.dim = 0.65f; break;
		case MascotMood::Paused:   target.tailAmplitude = 0.0f; target.dim = 0.3f; break;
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

	void GUI_RedSquirrelMascot::Draw(ImDrawList* drawList, ImVec2 topLeft, float size, const RedSquirrelTheme& theme, double timeSeconds)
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

		// The head: ear first, behind it; then face, eye, nose, mouth, cheek.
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
		const float dim = state == MascotHead::Failed ? 0.7f : state == MascotHead::Paused || state == MascotHead::Queued ? 0.35f : 0.0f;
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
		Fill(drawList, figure.ear, ear, Colour(0xB8431F, dim));
		Outline(drawList, figure.ear, ear, ink, line);
		Fill(drawList, figure.head, head, Colour(0xD2552B, dim));
		Outline(drawList, figure.head, head, ink, line);
		Fill(drawList, figure.snout, head, Colour(0xF6D9BE, dim));
		const float scan = state == MascotHead::Reading && !reduceMotion ? 3.0f * std::sin(2.0f * kPi * 0.8f * clock) : 0.0f;
		const float blink = reduceMotion ? 1.0f : 1.0f - 0.9f * Every(timeSeconds + size, 4.3f, 0.14f);
		drawList->AddEllipseFilled(head(ImVec2(176.0f + scan, 55.0f)), ImVec2(7.5f * head.scale, 9.0f * head.scale * blink), Colour(0x1A0D08, dim));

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
			disc(Token::TextMuted);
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
			drawList->AddText(at, ToU32(theme.Get(Token::TextSecondary)), badge.c_str());
		}
	}
}

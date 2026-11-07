#include "GUI_RedSquirrelMascot.h"

#include <algorithm>
#include <cfloat>
#include <cmath>

#include "GUI_RedSquirrelThemeRuntime.h"
#include "RedSquirrelMascotShapes.h"

namespace redsquirrel
{
	namespace
	{
		constexpr float kPi = 3.14159265f;

		// Frame in drawing units: the squirrel plus room for the thought bubble.
		constexpr float kFrameMinX = -14.0f;
		constexpr float kFrameMinY = -30.0f;
		constexpr float kFrameSize = 244.0f;

		const ImVec2 kTailPivot(90.0f, 200.0f);
		const ImVec2 kEarPivot(158.0f, 40.0f);
		const ImVec2 kEyeCentre(176.0f, 55.0f);
		constexpr float kGroundY = 210.0f;

		float Wave(double seconds, float hertz) { return std::sin(2.0f * kPi * hertz * static_cast<float>(seconds)); }

		// Short bump of `length` seconds every `period` seconds: 0 most of the time, up to 1.
		float Every(double seconds, float period, float length)
		{
			const float phase = static_cast<float>(std::fmod(seconds, static_cast<double>(period)));
			return (phase < length ? std::sin(kPi * phase / length) : 0.0f);
		}

		ImVec2 Rotate(ImVec2 point, ImVec2 pivot, float degrees)
		{
			const float radians = degrees * kPi / 180.0f;
			const float cosine = std::cos(radians);
			const float sine = std::sin(radians);
			const float dx = point.x - pivot.x;
			const float dy = point.y - pivot.y;
			return ImVec2(pivot.x + dx * cosine - dy * sine, pivot.y + dx * sine + dy * cosine);
		}

		ImU32 LerpColor(ImU32 from, ImU32 to, float amount)
		{
			const ImVec4 a = ImGui::ColorConvertU32ToFloat4(from);
			const ImVec4 b = ImGui::ColorConvertU32ToFloat4(to);
			return ImGui::ColorConvertFloat4ToU32(ImVec4(a.x + (b.x - a.x) * amount, a.y + (b.y - a.y) * amount,
				a.z + (b.z - a.z) * amount, a.w + (b.w - a.w) * amount));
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

	void GUI_RedSquirrelMascot::SetMood(MascotMood newMood, double timeSeconds)
	{
		if (newMood == mood)
			return;
		mood = newMood;
		moodStart = timeSeconds;
	}

	GUI_RedSquirrelMascot::Pose GUI_RedSquirrelMascot::PoseAt(double seconds, bool reduceMotion) const
	{
		Pose pose;
		if (mood == MascotMood::Failed)
		{
			pose.tailDegrees = -6.0f;
			pose.earDegrees = -28.0f;
			return pose;
		}
		if (reduceMotion)
			return pose;

		const double sinceMood = seconds - moodStart;
		pose.breathe = 0.012f * Wave(seconds, 0.35f);
		pose.blink = 1.0f - 0.9f * Every(seconds, 4.2f, 0.16f);
		pose.earDegrees = 12.0f * Every(seconds + 1.7, 5.0f, 0.25f);

		switch (mood)
		{
		case MascotMood::Thinking:
		case MascotMood::Planning:
			pose.tailDegrees = 4.0f * Wave(seconds, 0.7f);
			pose.glow = 0.15f + 0.1f * Wave(seconds, 0.7f);
			break;
		case MascotMood::Building:
			pose.tailDegrees = 6.0f * Wave(seconds, 1.6f);
			pose.glow = 0.3f + 0.2f * Wave(seconds, 1.5f);
			break;
		case MascotMood::Review:
			pose.tailDegrees = 2.0f * Wave(seconds, 0.3f);
			break;
		case MascotMood::Done:
			pose.tailDegrees = 3.0f * Wave(seconds, 0.5f);
			if (sinceMood < 0.7)
				pose.hop = 10.0f * std::sin(kPi * static_cast<float>(sinceMood / 0.7));
			break;
		default:
			pose.tailDegrees = 2.0f * Wave(seconds, 0.4f);
			break;
		}
		return pose;
	}

	ImVec2 GUI_RedSquirrelMascot::Place(float x, float y, int part, const Pose& pose, ImVec2 topLeft, float scale) const
	{
		ImVec2 point(x, y);
		switch (static_cast<MascotPart>(part))
		{
		case MascotPart::Tail: point = Rotate(point, kTailPivot, pose.tailDegrees); break;
		case MascotPart::Ear:  point = Rotate(point, kEarPivot, pose.earDegrees); break;
		case MascotPart::Eye:  point.y = kEyeCentre.y + (point.y - kEyeCentre.y) * pose.blink; break;
		default: break;
		}
		point.y = kGroundY + (point.y - kGroundY) * (1.0f + pose.breathe) - pose.hop;
		return ImVec2(topLeft.x + (point.x - kFrameMinX) * scale, topLeft.y + (point.y - kFrameMinY) * scale);
	}

	void GUI_RedSquirrelMascot::Draw(ImDrawList* drawList, ImVec2 topLeft, float size, const RedSquirrelTheme& theme,
		double timeSeconds)
	{
		const bool reduceMotion = theme.metrics.reduceMotion;
		const Pose pose = PoseAt(timeSeconds, reduceMotion);
		const float scale = size / kFrameSize;
		const ImU32 outlineColor = ToU32(theme.Get(Token::SquirrelOutline));
		const ImVec2 whitePixel = ImGui::GetFontTexUvWhitePixel();

		for (const MascotShape& shape : kMascotShapes)
		{
			const int part = static_cast<int>(shape.part);
			if (shape.paint == MascotPaint::Fill || shape.paint == MascotPaint::Glow)
			{
				drawList->PrimReserve(static_cast<int>(shape.indexCount), static_cast<int>(shape.pointCount));
				const ImDrawIdx base = static_cast<ImDrawIdx>(drawList->_VtxCurrentIdx);
				for (uint16_t i = 0; i < shape.pointCount; ++i)
				{
					const float x = kMascotPoints[(shape.firstPoint + i) * 2];
					const float y = kMascotPoints[(shape.firstPoint + i) * 2 + 1];
					ImU32 color = shape.color;
					if (shape.paint == MascotPaint::Glow)
					{
						const float height = (shape.bottom - y) / (shape.bottom - shape.top);
						color = LerpColor(LerpColor(shape.color, shape.colorTop, height), IM_COL32(255, 244, 200, 255), pose.glow);
					}
					drawList->PrimWriteVtx(Place(x, y, part, pose, topLeft, scale), whitePixel, color);
				}
				for (uint32_t i = 0; i < shape.indexCount; ++i)
					drawList->PrimWriteIdx(static_cast<ImDrawIdx>(base + kMascotIndices[shape.firstIndex + i]));
				continue;
			}

			outline.clear();
			for (uint16_t i = 0; i < shape.pointCount; ++i)
				outline.push_back(Place(kMascotPoints[(shape.firstPoint + i) * 2], kMascotPoints[(shape.firstPoint + i) * 2 + 1],
					part, pose, topLeft, scale));
			const ImU32 color = shape.paint == MascotPaint::Outline ? outlineColor : shape.color;
			drawList->AddPolyline(outline.data(), static_cast<int>(outline.size()), color,
				shape.closed ? ImDrawFlags_Closed : ImDrawFlags_None, (std::max)(1.0f, shape.width * scale));
		}

		DrawBubble(drawList, theme, topLeft, scale, timeSeconds, reduceMotion);
	}

	void GUI_RedSquirrelMascot::DrawBubble(ImDrawList* drawList, const RedSquirrelTheme& theme, ImVec2 topLeft, float scale,
		double seconds, bool reduceMotion) const
	{
		if (mood != MascotMood::Thinking && mood != MascotMood::Planning && mood != MascotMood::Review)
			return;

		auto at = [&](float x, float y) { return ImVec2(topLeft.x + (x - kFrameMinX) * scale, topLeft.y + (y - kFrameMinY) * scale); };
		const ImU32 fill = ToU32(theme.Get(Token::Surface0));
		const ImU32 ink = ToU32(theme.Get(Token::SquirrelOutline));
		const float line = (std::max)(1.0f, 2.5f * scale);

		drawList->AddCircleFilled(at(196.0f, 22.0f), 3.0f * scale, fill);
		drawList->AddCircle(at(196.0f, 22.0f), 3.0f * scale, ink, 0, line);
		drawList->AddCircleFilled(at(204.0f, 10.0f), 5.0f * scale, fill);
		drawList->AddCircle(at(204.0f, 10.0f), 5.0f * scale, ink, 0, line);

		const ImVec2 centre = at(198.0f, -12.0f);
#if IMGUI_VERSION_NUM >= 19000
		const ImVec2 radius(26.0f * scale, 15.0f * scale);
		drawList->AddEllipseFilled(centre, radius, fill);
		drawList->AddEllipse(centre, radius, ink, 0.0f, 0, line);
#else
		drawList->AddCircleFilled(centre, 18.0f * scale, fill);
		drawList->AddCircle(centre, 18.0f * scale, ink, 0, line);
#endif

		if (mood == MascotMood::Review)
		{
			const float pulse = reduceMotion ? 1.0f : 0.75f + 0.25f * Wave(seconds, 0.8f);
			const float fontSize = 20.0f * scale * pulse;
			const ImVec2 textSize = ImGui::GetFont()->CalcTextSizeA(fontSize, FLT_MAX, 0.0f, "?");
			drawList->AddText(ImGui::GetFont(), fontSize, ImVec2(centre.x - textSize.x * 0.5f, centre.y - textSize.y * 0.5f), ink, "?");
			return;
		}
		for (int dot = 0; dot < 3; ++dot)
		{
			const float phase = static_cast<float>(std::fmod(seconds * 1.4 - dot * 0.18 + 10.0, 1.0));
			const float lift = reduceMotion ? 0.0f : (phase < 0.3f ? 4.0f * std::sin(kPi * phase / 0.3f) : 0.0f);
			const ImVec2 dotCentre = at(188.0f + dot * 10.0f, -12.0f - lift);
			if (mood == MascotMood::Planning)
				drawList->AddRectFilled(ImVec2(dotCentre.x - 3.0f * scale, dotCentre.y - 1.2f * scale),
					ImVec2(dotCentre.x + 3.0f * scale, dotCentre.y + 1.2f * scale), ink, 1.0f * scale);
			else
				drawList->AddCircleFilled(dotCentre, 3.0f * scale, ink);
		}
	}
}

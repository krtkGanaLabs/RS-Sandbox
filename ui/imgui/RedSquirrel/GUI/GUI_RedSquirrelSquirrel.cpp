#include "GUI_RedSquirrelSquirrel.h"

#include <algorithm>
#include <array>
#include <cmath>

#include "GUI_RedSquirrelThemeRuntime.h"

namespace redsquirrel
{
	namespace
	{
		using squirrel::Point;

		constexpr float kDegreesToRadians = 3.14159265f / 180.0f;
		// The mark's box is 64 x 64; the figure gets room around it for the hop and the tail's swing.
		constexpr float kFrameMinX = -6.0f;
		constexpr float kFrameMinY = -10.0f;
		constexpr float kFrameWidth = 76.0f;
		constexpr float kFrameHeight = 78.0f;
		constexpr Point kFeet{ 38.0f, 58.0f };       // the whole figure scales about the middle of its feet
		constexpr Point kNeck{ 42.0f, 32.0f };       // the head turns here
		constexpr Point kEarRoot{ 44.0f, 16.0f };
		constexpr Point kEye{ 51.5f, 22.5f };
		constexpr float kEyeRadius = 2.4f;

		// One closed outline as cubic curves: the start, then three points for each curve.
		constexpr std::array<Point, 13> kBody{ { { 35.0f, 58.0f },
			{ 31.0f, 47.0f }, { 34.0f, 36.0f }, { 43.0f, 31.0f },
			{ 52.0f, 31.0f }, { 59.0f, 38.0f }, { 58.0f, 46.0f },
			{ 57.0f, 53.0f }, { 50.0f, 58.0f }, { 35.0f, 58.0f },
			{ 35.0f, 58.0f }, { 35.0f, 58.0f }, { 35.0f, 58.0f } } };
		constexpr std::array<Point, 19> kHead{ { { 36.5f, 25.0f },
			{ 36.5f, 17.5f }, { 42.5f, 13.5f }, { 49.5f, 14.0f },
			{ 55.5f, 14.5f }, { 60.0f, 18.5f }, { 61.8f, 23.5f },
			{ 62.6f, 26.0f }, { 61.5f, 28.6f }, { 59.0f, 29.8f },
			{ 56.5f, 33.0f }, { 51.0f, 35.2f }, { 46.0f, 34.8f },
			{ 40.5f, 34.3f }, { 36.5f, 30.5f }, { 36.5f, 25.0f },
			{ 36.5f, 25.0f }, { 36.5f, 25.0f }, { 36.5f, 25.0f } } };
		constexpr std::array<Point, 3> kNearEar{ { { 38.5f, 19.0f }, { 40.5f, 8.0f }, { 46.5f, 15.0f } } };
		constexpr std::array<Point, 3> kFarEar{ { { 46.0f, 15.0f }, { 49.0f, 8.5f }, { 52.5f, 15.0f } } };

		Point Turned(const Point& point, const Point& pivot, float degrees)
		{
			const float radians = degrees * kDegreesToRadians;
			const float cosine = std::cos(radians);
			const float sine = std::sin(radians);
			const float offsetX = point.x - pivot.x;
			const float offsetY = point.y - pivot.y;
			return { pivot.x + offsetX * cosine - offsetY * sine, pivot.y + offsetX * sine + offsetY * cosine };
		}

		// From the figure's own numbers to the screen: the hop and the squash about the feet, then the box on the window.
		struct Placement
		{
			ImVec2 origin;
			float scale = 1.0f;
			squirrel::Pose pose;

			ImVec2 operator()(const Point& point) const
			{
				const float x = kFeet.x + (point.x - kFeet.x) * pose.scaleX;
				const float y = kFeet.y + (point.y - kFeet.y) * pose.scaleY + pose.liftY;
				return ImVec2(origin.x + (x - kFrameMinX) * scale, origin.y + (y - kFrameMinY) * scale);
			}
		};

		template <std::size_t Count, typename Change>
		void FillOutline(ImDrawList* drawList, const std::array<Point, Count>& outline, const Placement& place, const Change& change, ImU32 colour)
		{
			constexpr int steps = 8;
			drawList->PathLineTo(place(change(outline[0])));
			for (std::size_t first = 1; first + 2 < Count; first += 3)
			{
				const Point& start = outline[first - 1];
				for (int step = 1; step <= steps; ++step)
				{
					const float along = static_cast<float>(step) / static_cast<float>(steps);
					const float back = 1.0f - along;
					const float weightStart = back * back * back;
					const float weightOne = 3.0f * back * back * along;
					const float weightTwo = 3.0f * back * along * along;
					const float weightEnd = along * along * along;
					const Point on{ weightStart * start.x + weightOne * outline[first].x + weightTwo * outline[first + 1].x + weightEnd * outline[first + 2].x,
						weightStart * start.y + weightOne * outline[first].y + weightTwo * outline[first + 1].y + weightEnd * outline[first + 2].y };
					drawList->PathLineTo(place(change(on)));
				}
			}
			drawList->PathFillConcave(colour);
		}
	}

	void DrawSquirrel(ImDrawList* drawList, ImVec2 topLeft, float size, squirrel::State state, const RedSquirrelTheme& theme, double timeSeconds,
		float sinceState)
	{
		const bool reduceMotion = theme.metrics.reduceMotion;
		Placement place;
		place.scale = size / kFrameHeight;
		place.origin = ImVec2(topLeft.x + (size - kFrameWidth * place.scale) * 0.5f, topLeft.y);
		place.pose = squirrel::BodyPose(state, timeSeconds, sinceState, reduceMotion);
		const squirrel::Pose& pose = place.pose;

		// One colour for the whole figure. A faded figure is mixed towards the surface, not made see-through: the tail's
		// segments overlap, and see-through shapes would show every overlap.
		const Rgba fur = Mix(theme.Get(Token::SquirrelTail), theme.Get(Token::Surface1), pose.fade);
		const ImU32 colour = ToU32(fur);

		// The ground shadow, only where there is room for it to read, and the ring that asks for the person.
		Placement ground = place;
		ground.pose = squirrel::Pose();
		if (size >= 96.0f)
		{
			const ImVec2 centre = ground({ kFeet.x, 60.5f });
			drawList->AddEllipseFilled(centre, ImVec2(26.0f * place.scale * pose.shadow, 2.6f * place.scale * pose.shadow),
				ImGui::ColorConvertFloat4ToU32(ImVec4(0.0f, 0.0f, 0.0f, 0.30f * pose.shadow)));
		}
		if (pose.ring >= 0.0f && pose.ring < 0.7f)
		{
			const float along = pose.ring / 0.7f;
			Rgba ring = theme.Get(Token::Warning);
			ring.alpha *= 0.55f * (1.0f - along);
			drawList->AddCircle(ground({ 34.0f, 32.0f }), 34.0f * place.scale * (0.7f + 0.45f * along), ToU32(ring), 48, (std::max)(1.0f, 2.0f * place.scale));
		}

		// The tail: a thick line through the chain's points, with a disc at every joint so the bends stay round.
		const std::array<Point, squirrel::kTailPoints> tail = squirrel::TailPose(state, timeSeconds, sinceState, reduceMotion);
		const float width = squirrel::kTailWidth * place.scale * (pose.scaleX + pose.scaleY) * 0.5f;
		for (std::size_t joint = 0; joint < tail.size(); ++joint)
		{
			const ImVec2 at = place(tail[joint]);
			drawList->AddCircleFilled(at, width * 0.5f, colour, 20);
			if (joint + 1 < tail.size())
				drawList->AddLine(at, place(tail[joint + 1]), colour, width);
		}

		// The body breathes about its foot; the head turns about the neck and carries the ears and the eye.
		const auto body = [&pose](const Point& point) { return Point{ point.x, kFeet.y + (point.y - kFeet.y) * pose.bodyScaleY }; };
		FillOutline(drawList, kBody, place, body, colour);
		const float neckLift = (pose.bodyScaleY - 1.0f) * (kNeck.y - kFeet.y);   // the head rides on the breathing body
		const auto head = [&pose, neckLift](const Point& point)
		{
			const Point turned = Turned(point, kNeck, pose.headDegrees);
			return Point{ turned.x, turned.y + neckLift };
		};
		const auto ear = [&pose, &head](const Point& point) { return head(Turned(point, kEarRoot, pose.earDegrees)); };
		for (const std::array<Point, 3>* outline : { &kFarEar, &kNearEar })
			drawList->AddTriangleFilled(place(ear((*outline)[0])), place(ear((*outline)[1])), place(ear((*outline)[2])), colour);
		FillOutline(drawList, kHead, place, head, colour);

		// The eye is the dark of the mark's cut-out; it shuts by getting flat.
		const ImVec2 eye = place(head({ kEye.x + pose.eyeShiftX, kEye.y }));
		Rgba pupil{ 0.078f, 0.051f, 0.043f, 1.0f };
		pupil = Mix(pupil, theme.Get(Token::Surface1), pose.fade * 0.5f);
		drawList->AddEllipseFilled(eye, ImVec2(kEyeRadius * place.scale * pose.scaleX, kEyeRadius * place.scale * pose.scaleY * pose.eyeOpen), ToU32(pupil),
			pose.headDegrees * kDegreesToRadians);
	}
}

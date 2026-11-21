#pragma once
// The crisp look's squirrel as numbers: the mark's curves and how they move, with no drawing code and no Dear ImGui,
// so the motion is unit tested. The figure lives in a 64 x 64 box (the mark's own), x to the right, y down.
//
// The tail is a chain: 15 points along its centre line. Each joint turns a little, the tip more than the base, and each
// joint hears a change a moment after the one before it, so a sway or a flick travels from base to tip. Everything else
// is a part turned, moved or scaled about a pivot. Every curve is a short list of keys read with a smooth step.
#include <array>
#include <cmath>
#include <cstddef>

namespace redsquirrel::squirrel
{
	struct Point
	{
		float x = 0.0f;
		float y = 0.0f;
	};

	// What the figure is doing. Done plays once (a hop) and then looks like Idle; Still does not move at all.
	enum class State { Idle, Reading, Working, Done, Needs, Failed, Still };

	struct Key
	{
		float at = 0.0f;      // 0..1 of the curve's period
		float value = 0.0f;
	};

	// The value of a curve at `phase` (0..1): a smooth step between the two keys around it. Keys are in rising order.
	template <std::size_t Count>
	float Sample(const std::array<Key, Count>& keys, float phase)
	{
		if (phase <= keys.front().at)
			return keys.front().value;
		for (std::size_t index = 1; index < Count; ++index)
		{
			const Key& before = keys[index - 1];
			const Key& after = keys[index];
			if (phase <= after.at)
			{
				const float span = after.at - before.at;
				const float part = span > 0.0f ? (phase - before.at) / span : 1.0f;
				const float smooth = part * part * (3.0f - 2.0f * part);
				return (before.value + (after.value - before.value) * smooth);
			}
		}
		return keys.back().value;
	}

	// 0..1 of a period that repeats; negative times count as 0.
	inline float PhaseOf(double seconds, float period)
	{
		if (seconds <= 0.0 || period <= 0.0f)
			return 0.0f;
		return static_cast<float>(std::fmod(seconds, static_cast<double>(period)) / static_cast<double>(period));
	}

	inline constexpr int kTailPoints = 15;
	inline constexpr float kTailWidth = 11.0f;
	inline constexpr float kJointDelaySeconds = 0.04f;   // how much later each joint hears a change
	inline constexpr std::array<Point, kTailPoints> kTailRest{ { { 26.00f, 56.00f }, { 20.57f, 54.59f }, { 16.14f, 51.85f }, { 12.72f, 48.05f }, { 10.29f, 43.48f }, { 8.84f, 38.39f }, { 8.37f, 33.07f }, { 8.87f, 27.77f }, { 10.50f, 22.35f }, { 13.00f, 18.00f }, { 17.06f, 13.80f }, { 21.45f, 12.00f }, { 25.31f, 12.60f }, { 27.78f, 15.60f }, { 28.00f, 21.00f } } };
	// Degrees a joint turns for a curl of 1: small at the base, large at the tip.
	inline constexpr std::array<float, kTailPoints - 1> kJointTurn{ { 0.15f, 0.22f, 0.33f, 0.45f, 0.58f, 0.73f, 0.88f, 1.04f, 1.21f, 1.39f, 1.57f, 1.76f, 1.95f, 2.15f } };

	inline constexpr float kHopSeconds = 0.8f;
	inline constexpr float kDroopSeconds = 0.9f;
	inline constexpr float kSettleSeconds = 0.25f;   // how long a held pose (head up, head down) takes to arrive

	// How far the tail is curled at one joint's own time: 0 is the mark, below 0 it opens and lifts, above 0 it curls in.
	inline float TailCurl(State state, double seconds, float sinceState, bool reduceMotion)
	{
		static constexpr std::array<Key, 6> sway{ { { 0.0f, 0.0f }, { 0.48f, 0.0f }, { 0.60f, -1.5f }, { 0.74f, 0.9f }, { 0.87f, -0.35f }, { 1.0f, 0.0f } } };
		static constexpr std::array<Key, 6> flick{ { { 0.0f, 0.0f }, { 0.58f, 0.0f }, { 0.68f, -2.3f }, { 0.79f, 1.3f }, { 0.90f, -0.5f }, { 1.0f, 0.0f } } };
		static constexpr std::array<Key, 6> hop{ { { 0.0f, 0.0f }, { 0.16f, 0.9f }, { 0.46f, -2.4f }, { 0.72f, 1.7f }, { 0.88f, -0.5f }, { 1.0f, 0.0f } } };
		static constexpr std::array<Key, 3> raise{ { { 0.0f, -1.2f }, { 0.5f, -1.8f }, { 1.0f, -1.2f } } };
		switch (state)
		{
		case State::Idle:
			return (reduceMotion ? 0.0f : Sample(sway, PhaseOf(seconds, 6.0f)));
		case State::Working:
			return (reduceMotion ? 0.0f : Sample(flick, PhaseOf(seconds, 2.4f)));
		case State::Done:
			if (reduceMotion || sinceState >= kHopSeconds)
				return 0.0f;
			return Sample(hop, sinceState <= 0.0f ? 0.0f : sinceState / kHopSeconds);
		case State::Needs:
			return (reduceMotion ? -1.2f : Sample(raise, PhaseOf(seconds, 3.0f)));
		case State::Failed:
		{
			const float part = reduceMotion ? 1.0f : (sinceState <= 0.0f ? 0.0f : sinceState >= kDroopSeconds ? 1.0f : sinceState / kDroopSeconds);
			return (1.5f * part * part * (3.0f - 2.0f * part));
		}
		default:
			return 0.0f;
		}
	}

	// The tail's centre line for a state at a time. The base never moves; every joint turns by its own share of the
	// curl it hears, and the turns add up along the chain.
	inline std::array<Point, kTailPoints> TailPose(State state, double seconds, float sinceState, bool reduceMotion)
	{
		constexpr float degreesToRadians = 3.14159265f / 180.0f;
		std::array<Point, kTailPoints> pose{};
		pose[0] = kTailRest[0];
		float turned = 0.0f;
		for (int joint = 0; joint < kTailPoints - 1; ++joint)
		{
			const float delay = kJointDelaySeconds * static_cast<float>(joint);
			turned += kJointTurn[static_cast<std::size_t>(joint)] * TailCurl(state, seconds - static_cast<double>(delay), sinceState - delay, reduceMotion) * degreesToRadians;
			const Point& from = kTailRest[static_cast<std::size_t>(joint)];
			const Point& to = kTailRest[static_cast<std::size_t>(joint) + 1];
			const float alongX = to.x - from.x;
			const float alongY = to.y - from.y;
			const float cosine = std::cos(turned);
			const float sine = std::sin(turned);
			const Point& start = pose[static_cast<std::size_t>(joint)];
			pose[static_cast<std::size_t>(joint) + 1] = { start.x + alongX * cosine - alongY * sine, start.y + alongX * sine + alongY * cosine };
		}
		return pose;
	}

	// Everything but the tail.
	struct Pose
	{
		float liftY = 0.0f;        // the whole figure, up is negative
		float scaleX = 1.0f;       // the whole figure, about the middle of its feet
		float scaleY = 1.0f;
		float bodyScaleY = 1.0f;   // breathing, about the body's foot
		float headDegrees = 0.0f;  // about the neck; below 0 looks up
		float earDegrees = 0.0f;   // about the ears' root
		float eyeOpen = 1.0f;      // 1 open, 0.1 shut
		float eyeShiftX = 0.0f;
		float ring = -1.0f;        // 0..1 through one ring that opens and fades; below 0: none
		float fade = 0.0f;         // 0 full colour, towards 1 the surface behind
		float shadow = 1.0f;       // the ground shadow's size; smaller in the air
	};

	inline Pose BodyPose(State state, double seconds, float sinceState, bool reduceMotion)
	{
		static constexpr std::array<Key, 5> hopLift{ { { 0.0f, 0.0f }, { 0.16f, 0.0f }, { 0.46f, -13.0f }, { 0.72f, 0.0f }, { 1.0f, 0.0f } } };
		static constexpr std::array<Key, 6> hopWide{ { { 0.0f, 1.0f }, { 0.16f, 1.07f }, { 0.46f, 0.95f }, { 0.72f, 1.08f }, { 0.88f, 0.99f }, { 1.0f, 1.0f } } };
		static constexpr std::array<Key, 6> hopTall{ { { 0.0f, 1.0f }, { 0.16f, 0.88f }, { 0.46f, 1.07f }, { 0.72f, 0.89f }, { 0.88f, 1.02f }, { 1.0f, 1.0f } } };
		static constexpr std::array<Key, 6> twitch{ { { 0.0f, 0.0f }, { 0.70f, 0.0f }, { 0.72f, -14.0f }, { 0.74f, 5.0f }, { 0.76f, 0.0f }, { 1.0f, 0.0f } } };
		static constexpr std::array<Key, 5> nod{ { { 0.0f, 0.0f }, { 0.58f, 0.0f }, { 0.70f, 5.0f }, { 0.82f, -1.5f }, { 1.0f, 0.0f } } };
		// Three blinks in 7.3 seconds, at uneven gaps, so it never reads as a loop.
		static constexpr std::array<float, 3> blinks{ { 0.45f, 0.825f, 0.86f } };
		constexpr float twoPi = 6.2831853f;

		Pose pose;
		const float arrived = reduceMotion ? 1.0f : (sinceState <= 0.0f ? 0.0f : sinceState >= kSettleSeconds ? 1.0f : sinceState / kSettleSeconds);
		const float settle = arrived * arrived * (3.0f - 2.0f * arrived);
		const State shown = (state == State::Done && (reduceMotion || sinceState >= kHopSeconds)) ? State::Idle : state;
		if (shown == State::Still)
		{
			pose.fade = 0.45f;
			return pose;
		}
		if (!reduceMotion && shown != State::Failed)
		{
			const float blinkPhase = PhaseOf(seconds, 7.3f);
			for (const float centre : blinks)
			{
				const float away = std::fabs(blinkPhase - centre) / 0.012f;
				if (away < 1.0f)
					pose.eyeOpen = 0.1f + 0.9f * away;
			}
		}
		switch (shown)
		{
		case State::Idle:
			if (!reduceMotion)
			{
				pose.bodyScaleY = 1.0f + 0.0125f * (1.0f - std::cos(twoPi * PhaseOf(seconds, 4.2f)));
				pose.earDegrees = Sample(twitch, PhaseOf(seconds, 5.3f));
			}
			break;
		case State::Reading:
			pose.headDegrees = 4.0f * settle;
			if (!reduceMotion)
			{
				pose.bodyScaleY = 1.0f + 0.0125f * (1.0f - std::cos(twoPi * PhaseOf(seconds, 4.2f)));
				pose.eyeShiftX = 0.9f * std::sin(twoPi * PhaseOf(seconds, 1.8f));
			}
			break;
		case State::Working:
			if (!reduceMotion)
				pose.headDegrees = Sample(nod, PhaseOf(seconds, 2.4f));
			break;
		case State::Done:
		{
			const float phase = sinceState <= 0.0f ? 0.0f : sinceState / kHopSeconds;
			pose.liftY = Sample(hopLift, phase);
			pose.scaleX = Sample(hopWide, phase);
			pose.scaleY = Sample(hopTall, phase);
			pose.shadow = 1.0f + pose.liftY / 13.0f * 0.4f;   // 0.6 at the top of the hop
			break;
		}
		case State::Needs:
			pose.headDegrees = -9.0f * settle;
			pose.earDegrees = -12.0f * settle;
			pose.ring = reduceMotion ? 0.35f : PhaseOf(seconds, 3.0f);
			break;
		case State::Failed:
		{
			const float part = reduceMotion ? 1.0f : (sinceState <= 0.0f ? 0.0f : sinceState >= kDroopSeconds ? 1.0f : sinceState / kDroopSeconds);
			const float eased = part * part * (3.0f - 2.0f * part);
			pose.headDegrees = 9.0f * eased;
			pose.eyeOpen = 1.0f - 0.55f * eased;
			pose.fade = 0.5f * eased;
			break;
		}
		default:
			break;
		}
		return pose;
	}
}

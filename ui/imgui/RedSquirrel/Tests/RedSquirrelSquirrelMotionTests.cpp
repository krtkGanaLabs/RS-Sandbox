#include <gtest/gtest.h>

#include <cmath>

#include "RedSquirrelSquirrelMotion.h"

using namespace redsquirrel::squirrel;

namespace
{
	float Distance(const Point& first, const Point& second)
	{
		return std::hypot(first.x - second.x, first.y - second.y);
	}
}

TEST(SquirrelMotion, CurvesAreReadWithASmoothStepAndHoldTheirEnds)
{
	const std::array<Key, 3> keys{ { { 0.2f, 1.0f }, { 0.6f, 3.0f }, { 0.8f, -1.0f } } };
	EXPECT_FLOAT_EQ(Sample(keys, 0.0f), 1.0f);    // before the first key
	EXPECT_FLOAT_EQ(Sample(keys, 0.2f), 1.0f);
	EXPECT_FLOAT_EQ(Sample(keys, 0.4f), 2.0f);    // half way is half way
	EXPECT_FLOAT_EQ(Sample(keys, 0.6f), 3.0f);
	EXPECT_FLOAT_EQ(Sample(keys, 1.0f), -1.0f);   // after the last key
	EXPECT_LT(Sample(keys, 0.25f), 1.0f + (3.0f - 1.0f) * 0.125f);   // slower than a straight line near a key
}

TEST(SquirrelMotion, TheTailAtRestIsTheMarkAndKeepsItsLength)
{
	const auto rest = TailPose(State::Still, 12.3, 5.0f, false);
	for (int point = 0; point < kTailPoints; ++point)
		EXPECT_NEAR(Distance(rest[static_cast<std::size_t>(point)], kTailRest[static_cast<std::size_t>(point)]), 0.0f, 0.0001f);
	// However it bends, every segment keeps its length: the tail turns at its joints, it does not stretch.
	for (const State state : { State::Idle, State::Working, State::Done, State::Needs, State::Failed })
		for (const double seconds : { 0.4, 1.7, 3.75, 5.2 })
		{
			const auto pose = TailPose(state, seconds, 0.4f, false);
			EXPECT_NEAR(Distance(pose[0], kTailRest[0]), 0.0f, 0.0001f);   // the base stays on the body
			for (int joint = 0; joint + 1 < kTailPoints; ++joint)
				EXPECT_NEAR(Distance(pose[static_cast<std::size_t>(joint)], pose[static_cast<std::size_t>(joint) + 1]),
					Distance(kTailRest[static_cast<std::size_t>(joint)], kTailRest[static_cast<std::size_t>(joint) + 1]), 0.001f);
		}
}

TEST(SquirrelMotion, AFlickTravelsFromTheBaseToTheTip)
{
	// Early in the flick the base has started to turn and the tip has not heard of it yet.
	const double early = 2.4 * 0.58 + 0.03;
	EXPECT_NE(TailCurl(State::Working, early, 10.0f, false), 0.0f);
	const float tipDelay = kJointDelaySeconds * static_cast<float>(kTailPoints - 2);
	EXPECT_FLOAT_EQ(TailCurl(State::Working, early - static_cast<double>(tipDelay), 10.0f, false), 0.0f);
	// The tip moves further than the middle of the tail.
	const auto pose = TailPose(State::Working, 2.4 * 0.72, 10.0f, false);
	EXPECT_GT(Distance(pose[kTailPoints - 1], kTailRest[kTailPoints - 1]), Distance(pose[kTailPoints / 2], kTailRest[kTailPoints / 2]));
}

TEST(SquirrelMotion, IdleRestsForHalfOfItsCycle)
{
	for (const double seconds : { 0.0, 1.0, 2.0, 2.5 })
		EXPECT_FLOAT_EQ(TailCurl(State::Idle, seconds, 10.0f, false), 0.0f) << seconds;
	EXPECT_LT(TailCurl(State::Idle, 3.6, 10.0f, false), -1.0f);   // the sway
}

TEST(SquirrelMotion, DoneHopsOnceAndThenIsIdle)
{
	const Pose crouch = BodyPose(State::Done, 5.0, kHopSeconds * 0.16f, false);
	EXPECT_NEAR(crouch.liftY, 0.0f, 0.01f);
	EXPECT_LT(crouch.scaleY, 0.9f);       // it gathers itself first
	const Pose air = BodyPose(State::Done, 5.0, kHopSeconds * 0.46f, false);
	EXPECT_LT(air.liftY, -12.0f);
	EXPECT_GT(air.scaleY, 1.0f);      // long in the air
	EXPECT_LT(air.shadow, 0.7f);
	const Pose landing = BodyPose(State::Done, 5.0, kHopSeconds * 0.72f, false);
	EXPECT_NEAR(landing.liftY, 0.0f, 0.01f);
	EXPECT_LT(landing.scaleY, 0.9f);  // and squashes when it lands
	const Pose after = BodyPose(State::Done, 5.0, kHopSeconds + 0.5f, false);
	EXPECT_FLOAT_EQ(after.liftY, 0.0f);
	EXPECT_FLOAT_EQ(after.scaleX, 1.0f);
	EXPECT_FLOAT_EQ(TailCurl(State::Done, 5.0, kHopSeconds + 0.5f, false), 0.0f);
}

TEST(SquirrelMotion, NeedsYouAndFailedSayItWithThePose)
{
	const Pose needs = BodyPose(State::Needs, 1.0, 5.0f, false);
	EXPECT_LT(needs.headDegrees, -8.0f);   // looks up
	EXPECT_GE(needs.ring, 0.0f);
	EXPECT_LT(TailCurl(State::Needs, 1.0, 5.0f, false), -1.0f);   // tail up
	const Pose failed = BodyPose(State::Failed, 1.0, 5.0f, false);
	EXPECT_GT(failed.headDegrees, 8.0f);   // head down
	EXPECT_GT(failed.fade, 0.4f);
	EXPECT_LT(failed.ring, 0.0f);
	EXPECT_FLOAT_EQ(TailCurl(State::Failed, 1.0, 5.0f, false), 1.5f);
	// A pose arrives; it does not jump.
	EXPECT_GT(BodyPose(State::Needs, 1.0, 0.05f, false).headDegrees, -3.0f);
}

TEST(SquirrelMotion, ReducedMotionHoldsEveryStatesPose)
{
	for (const State state : { State::Idle, State::Reading, State::Working, State::Done, State::Needs, State::Failed, State::Still })
	{
		const Pose first = BodyPose(state, 0.3, 0.1f, true);
		const Pose later = BodyPose(state, 4.9, 0.1f, true);
		EXPECT_FLOAT_EQ(first.liftY, 0.0f);
		EXPECT_FLOAT_EQ(first.scaleY, 1.0f);
		EXPECT_FLOAT_EQ(first.eyeOpen, later.eyeOpen);
		EXPECT_FLOAT_EQ(first.headDegrees, later.headDegrees);
		EXPECT_FLOAT_EQ(first.ring, later.ring);
		EXPECT_FLOAT_EQ(TailCurl(state, 0.3, 0.1f, true), TailCurl(state, 4.9, 0.1f, true));
	}
	EXPECT_FLOAT_EQ(BodyPose(State::Needs, 0.0, 0.0f, true).headDegrees, -9.0f);   // the pose itself is kept
}

TEST(SquirrelMotion, BlinksComeAtUnevenGaps)
{
	int shut = 0;
	bool wasShut = false;
	std::array<double, 3> at{};
	for (int tick = 0; tick < 7300; ++tick)
	{
		const double seconds = static_cast<double>(tick) / 1000.0;
		const bool isShut = BodyPose(State::Idle, seconds, 10.0f, false).eyeOpen < 0.5f;
		if (isShut && !wasShut && shut < 3)
			at[static_cast<std::size_t>(shut++)] = seconds;
		wasShut = isShut;
	}
	ASSERT_EQ(shut, 3);
	EXPECT_GT(std::fabs((at[1] - at[0]) - (at[2] - at[1])), 1.0);   // not a metronome
}

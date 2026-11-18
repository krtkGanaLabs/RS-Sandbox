#include <gtest/gtest.h>

#include <string>

#include "RedSquirrelCapabilities.h"

using namespace redsquirrel;

namespace
{
	// The mode is process-wide state: every test puts back what it found.
	class ModeGuard
	{
	public:
		ModeGuard() : saved(RedSquirrelCapabilities::Mode()) {}
		~ModeGuard() { RedSquirrelCapabilities::SetMode(saved); }

	private:
		ModelMode saved;
	};

	const Feature kModelFeatures[] = { Feature::Chat, Feature::ModelChains, Feature::ModelSettings, Feature::AskModelSlot,
		Feature::ReviewWithModel, Feature::AgentModelJobs, Feature::PrDraftModel, Feature::RemoteProviders };
}

TEST(RedSquirrelCapabilities, OfflineEveryModelOrRemoteFeatureIsOffWithTheReason)
{
	ModeGuard guard;
	RedSquirrelCapabilities::SetMode(ModelMode::Offline);
	for (const Feature feature : kModelFeatures)
	{
		const FeatureState state = RedSquirrelCapabilities::Check(feature);
		EXPECT_FALSE(state.allowed) << static_cast<int>(feature);
		EXPECT_EQ(std::string(state.reason), "Off in Phase 1: waits for IT approval") << static_cast<int>(feature);
	}
}

TEST(RedSquirrelCapabilities, OfflineKeepsTheWorkThatNeedsNoModel)
{
	ModeGuard guard;
	RedSquirrelCapabilities::SetMode(ModelMode::Offline);
	EXPECT_TRUE(RedSquirrelCapabilities::Handoff());      // Copy to agent
	EXPECT_TRUE(RedSquirrelCapabilities::ChatPanel());    // Ask from the index
	EXPECT_TRUE(RedSquirrelCapabilities::Flows());        // chains without a model step
	EXPECT_FALSE(RedSquirrelCapabilities::Chat());
	EXPECT_TRUE(RedSquirrelCapabilities::ModelFlows());   // listed, only their Run is greyed
	EXPECT_TRUE(RedSquirrelCapabilities::ModelSettings());
}

TEST(RedSquirrelCapabilities, ConnectedFollowsTheBuildSwitches)
{
	ModeGuard guard;
	RedSquirrelCapabilities::SetMode(ModelMode::Connected);
	for (const Feature feature : kModelFeatures)
	{
		const FeatureState state = RedSquirrelCapabilities::Check(feature);
		const bool inBuild = (feature == Feature::RemoteProviders ? (kBuildModels && kBuildRemote) : kBuildModels);
		EXPECT_EQ(state.allowed, inBuild) << static_cast<int>(feature);
		EXPECT_EQ(std::string(state.reason), inBuild ? std::string() : std::string("Not in this build")) << static_cast<int>(feature);
	}
	EXPECT_FALSE(RedSquirrelCapabilities::Handoff());
}

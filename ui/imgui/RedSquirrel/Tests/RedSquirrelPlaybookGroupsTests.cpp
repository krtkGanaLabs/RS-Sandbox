#include <gtest/gtest.h>

#include <set>

#include "RedSquirrelPlaybookGroups.h"

using namespace redsquirrel;

namespace
{
	PlaybookFacts Facts(const std::string& key, const std::string& section, const std::string& rawSection, const std::string& status = "beta",
		const std::string& lastRun = std::string(), std::vector<std::string> tags = {})
	{
		PlaybookFacts facts;
		facts.key = key;
		facts.section = section;
		facts.rawSection = rawSection;
		facts.status = status;
		facts.lastRun = lastRun;
		facts.tags = std::move(tags);
		return facts;
	}
}

TEST(PlaybookGroups, TheNineGroupsInTheOrderThePageListsThem)
{
	const std::vector<std::string> expected = { "Pinned", "Mine", "Verified", "PR", "Tests", "Git", "Code", "Agent jobs", "Hidden" };
	EXPECT_EQ(PlaybookGroupNames(), expected);
}

TEST(PlaybookGroups, HiddenBeatsPinnedBeatsTheRest)
{
	const PlaybookFacts mine = Facts("flow:Brake checks", "Mine & Team", "Mine & Team", "mine");
	EXPECT_EQ(PlaybookGroupOf(mine, false, false), "Mine");
	EXPECT_EQ(PlaybookGroupOf(mine, true, false), "Pinned");
	EXPECT_EQ(PlaybookGroupOf(mine, true, true), "Hidden");
	EXPECT_EQ(PlaybookGroupOf(mine, false, true), "Hidden");
}

TEST(PlaybookGroups, VerifiedByTagOrByAReadyPassedRun)
{
	EXPECT_EQ(PlaybookGroupOf(Facts("preset:a", "PR", "PR", "beta", "", { "verified" }), false, false), "Verified");
	EXPECT_EQ(PlaybookGroupOf(Facts("preset:b", "PR", "PR", "ready", "passed"), false, false), "Verified");
	// Ready but never run, or run and failed, is listed by its section.
	EXPECT_EQ(PlaybookGroupOf(Facts("preset:c", "PR", "PR", "ready"), false, false), "PR");
	EXPECT_EQ(PlaybookGroupOf(Facts("preset:d", "PR", "PR", "ready", "failed"), false, false), "PR");
	// Beta with a passed run is not verified yet.
	EXPECT_EQ(PlaybookGroupOf(Facts("preset:e", "Tests", "Tests", "beta", "passed"), false, false), "Tests");
}

TEST(PlaybookGroups, ASectionMapsToItsGroup)
{
	EXPECT_EQ(PlaybookGroupOf(Facts("preset:pr-blast", "PR", "PR"), false, false), "PR");
	EXPECT_EQ(PlaybookGroupOf(Facts("preset:pack-r17", "Flow pack", "Flow pack: PR"), false, false), "PR");
	EXPECT_EQ(PlaybookGroupOf(Facts("preset:tests-impacted", "Tests", "Tests"), false, false), "Tests");
	EXPECT_EQ(PlaybookGroupOf(Facts("preset:pack-t22", "Flow pack", "Flow pack: Tests"), false, false), "Tests");
	EXPECT_EQ(PlaybookGroupOf(Facts("preset:pack-t18", "Flow pack", "Flow pack: Integration"), false, false), "Tests");
	EXPECT_EQ(PlaybookGroupOf(Facts("preset:ask-where-used", "Ask & Atlas", "Ask and Atlas"), false, false), "Code");
	EXPECT_EQ(PlaybookGroupOf(Facts("preset:analysis-hotspots", "Code analysis", "Code analysis"), false, false), "Code");
	EXPECT_EQ(PlaybookGroupOf(Facts("preset:pack-a01", "Flow pack", "Flow pack: Code"), false, false), "Code");
	EXPECT_EQ(PlaybookGroupOf(Facts("flow:Review", "Built in", "Built in", "built in"), false, false), "Code");
}

TEST(PlaybookGroups, ProcessPlaybooksSplitBetweenGitAndPr)
{
	EXPECT_EQ(PlaybookGroupOf(Facts("preset:process-commit-check", "Process", "Process"), false, false), "Git");
	EXPECT_EQ(PlaybookGroupOf(Facts("preset:process-working-copy", "Process", "Process"), false, false), "Git");
	EXPECT_EQ(PlaybookGroupOf(Facts("preset:process-pr-hygiene", "Process", "Process"), false, false), "PR");
	EXPECT_EQ(PlaybookGroupOf(Facts("preset:process-story-check", "Process", "Process"), false, false), "PR");
}

TEST(PlaybookGroups, AgentJobsAndGitTagsWinOverTheSection)
{
	EXPECT_EQ(PlaybookGroupOf(Facts("preset:agent-review-pr", "Agent", "Agent", "beta", "", { "beta", "agent" }), false, false), "Agent jobs");
	EXPECT_EQ(PlaybookGroupOf(Facts("preset:pr-x", "PR", "PR", "beta", "", { "phase2" }), false, false), "Agent jobs");
	EXPECT_EQ(PlaybookGroupOf(Facts("preset:pack-t22", "Flow pack", "Flow pack: Tests", "beta", "", { "git" }), false, false), "Git");
	EXPECT_EQ(PlaybookGroupOf(Facts("preset:pack-x", "Flow pack", "Flow pack: PR", "beta", "", { "commits" }), false, false), "Git");
	EXPECT_EQ(PlaybookGroupOf(Facts("preset:pack-t22-regression-bisect", "Flow pack", "Flow pack: Tests"), false, false), "Git");
	EXPECT_EQ(PlaybookGroupOf(Facts("preset:pack-r14-cherry-pick-port-review", "Flow pack", "Flow pack: PR"), false, false), "Git");
}

TEST(PlaybookGroups, EveryPlaybookLandsInExactlyOneKnownGroup)
{
	const std::set<std::string> known(PlaybookGroupNames().begin(), PlaybookGroupNames().end());
	const std::vector<PlaybookFacts> samples = { Facts("", "", ""), Facts("preset:x", "Unknown", "Unknown"), Facts("flow:y", "Mine & Team", ""), Facts("preset:z", "PR", "", "ready", "passed") };
	for (const PlaybookFacts& facts : samples)
		for (const bool pinned : { false, true })
			for (const bool hidden : { false, true })
				EXPECT_EQ(known.count(PlaybookGroupOf(facts, pinned, hidden)), 1u);
}

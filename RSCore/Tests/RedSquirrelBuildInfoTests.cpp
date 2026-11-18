#include <gtest/gtest.h>

#include <string>

#include "RedSquirrelBuildInfo.h"

using namespace redsquirrel;

TEST(RedSquirrelBuildInfo, ListsEveryBuildOptionAndTheRuntimeState)
{
	const std::string text = BuildFeaturesText("Offline", false);
	EXPECT_EQ(text.rfind("Build features\n", 0), 0u);
	EXPECT_NE(text.find("REDSQUIRREL_WITH_MCP_SERVER: "), std::string::npos);
	EXPECT_NE(text.find("REDSQUIRREL_WITH_ADO_READER: "), std::string::npos);
	EXPECT_NE(text.find("REDSQUIRREL_BUILD_MODELS: "), std::string::npos);
	EXPECT_NE(text.find("REDSQUIRREL_BUILD_REMOTE: "), std::string::npos);
	EXPECT_NE(text.find("Runtime mode: Offline\n"), std::string::npos);
	EXPECT_NE(text.find("Allow scripts: off\n"), std::string::npos);
	EXPECT_NE(text.find("Listening ports: none (RedSquirrel opens no port; MCP, when built in, uses standard input/output)"), std::string::npos);
	EXPECT_NE(text.back(), '\n');
}

TEST(RedSquirrelBuildInfo, FollowsAllowScriptsAndTheMode)
{
	const std::string text = BuildFeaturesText("Connected", true);
	EXPECT_NE(text.find("Runtime mode: Connected\n"), std::string::npos);
	EXPECT_NE(text.find("Allow scripts: on\n"), std::string::npos);
}

TEST(RedSquirrelBuildInfo, McpValueMatchesTheBuild)
{
	const std::string text = BuildFeaturesText("Offline", false);
#ifdef REDSQUIRREL_WITH_MCP_SERVER
	EXPECT_NE(text.find("REDSQUIRREL_WITH_MCP_SERVER: ON\n"), std::string::npos);
#else
	EXPECT_NE(text.find("REDSQUIRREL_WITH_MCP_SERVER: OFF\n"), std::string::npos);
#endif
}

#include <gtest/gtest.h>

#include <chrono>
#include <fstream>
#include <thread>

#include "RedSquirrelCoreSession.h"
#include "RedSquirrelProvider.h"

using namespace redsquirrel;

TEST(RedSquirrelCoreSession, AMessageRunsTheChosenFlowAgainstTheOpenRepository)
{
	const std::filesystem::path folder = std::filesystem::temp_directory_path() / "redsquirrel_core_session";
	std::filesystem::remove_all(folder);
	std::filesystem::create_directories(folder / "repo");
	std::ofstream(folder / "repo" / "Axis.cpp") << "void Home() {}\n";

	CoreSettings settings;
	settings.storage.databaseFile = folder / "data" / "redsquirrel.db";
	settings.providers.front().apiKeyEnv = "REDSQUIRREL_TEST_KEY_THAT_IS_NOT_SET";
	{
		RedSquirrelCoreSession session;
		std::string error;
		EXPECT_FALSE(session.Open(folder / "missing", error, settings));
		EXPECT_NE(error, "");
		ASSERT_TRUE(session.Open(folder / "repo", error, settings)) << error;
		EXPECT_EQ(session.Flows().size(), 2u);
		EXPECT_EQ(session.ProviderNames(), std::vector<std::string>{ "Claude" });
		EXPECT_EQ(session.Commands().List("code").size(), 9u);
		EXPECT_EQ(session.Quick(), nullptr);   // no quick model until one is chosen
		session.SetQuickModel("Claude");
		ASSERT_NE(session.Quick(), nullptr);
		EXPECT_EQ(session.Quick()->Name(), "Claude");
		EXPECT_EQ(session.QuickModelName(), "Claude");   // kept in the app config
		session.SetQuickModel("No such model");
		EXPECT_EQ(session.Quick(), nullptr);
		session.SetQuickModel("");

		const std::string conversation = session.Conversations().Create(session.RepositoryId(), "Homing").id;
		ASSERT_EQ(session.Chat().Send(conversation, "Ask", "Where is Home?"), SendOutcome::Started);
		// No key in this test, so the agent's model call fails and the run pauses with the reason.
		std::string reason;
		const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
		while (reason.empty() && std::chrono::steady_clock::now() < deadline)
		{
			for (const ChatEvent& event : session.Chat().TakeEvents())
				if (event.kind == ChatEventKind::Paused)
					reason = event.text;
			std::this_thread::sleep_for(std::chrono::milliseconds(2));
		}
		EXPECT_NE(reason.find("REDSQUIRREL_TEST_KEY_THAT_IS_NOT_SET"), std::string::npos) << reason;
	}
	EXPECT_FALSE(RSCore::Instance().IsRunning());   // the session started the core, so it stopped it
	std::filesystem::remove_all(folder);
}

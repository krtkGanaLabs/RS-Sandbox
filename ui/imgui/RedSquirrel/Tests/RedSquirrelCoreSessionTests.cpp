#include <gtest/gtest.h>

#include "RedSquirrelDefaultFlows.h"

#include <chrono>
#include <fstream>
#include <thread>

#include "RedSquirrelCapabilities.h"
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
		RedSquirrelCapabilities::SetMode(ModelMode::Connected);   // the model paths below exist only when connected
		session.ApplyModelMode();
		EXPECT_EQ(session.Flows().size(), MakeBuiltInFlows(session.FlowFiles().Registry()).size());   // the built-in and ready-made flows
		EXPECT_EQ(session.Flows()[0].name, "Ask");
		EXPECT_EQ(session.ProviderNames(), std::vector<std::string>{ "Claude" });
		EXPECT_EQ(session.Commands().List("code").size(), 12u);   // users, "ask" and "answer_cards" included
		EXPECT_EQ(session.Quick(), nullptr);   // no quick model until one is chosen
		session.SetQuickModel("Claude");
		ASSERT_NE(session.Quick(), nullptr);
		EXPECT_EQ(session.Quick()->Name(), "Claude");
		EXPECT_EQ(session.QuickModelName(), "Claude");   // kept in the app config
		session.SetQuickModel("No such model");
		EXPECT_EQ(session.Quick(), nullptr);
		session.SetQuickModel("");

		// The app's own commands only queue what to show; the window takes it on the UI thread.
		const CommandCaller agent{ "agent", CommandTier::Navigate, {}, {} };
		EXPECT_EQ(session.Commands().Run("open_file", { { "path", "Axis.cpp" }, { "line", 1 } }, agent).error, "");
		EXPECT_NE(session.Commands().Run("open_file", { { "path", "../outside.cpp" } }, agent).error, "");
		EXPECT_EQ(session.Commands().Run("show_picture", { { "view", "call_flow" }, { "target", "Home" } }, agent).error, "");
		EXPECT_EQ(session.Commands().Run("pin_file", { { "path", "Axis.cpp" } }, agent).error, "");
		EXPECT_EQ(session.Commands().Run("show_html", { { "title", "Picture" }, { "html", "<p>Hi</p><svg viewBox='0 0 4 4'></svg>" } }, agent).error, "");
		EXPECT_NE(session.Commands().Run("show_html", { { "title", "Nothing" } }, agent).error, "");
		EXPECT_NE(session.Commands().Run("show_html", { { "title", "Outside" }, { "file", "../outside.html" } }, agent).error, "");
		const std::vector<UiRequest> requests = session.TakeUiRequests();
		ASSERT_EQ(requests.size(), 4u);
		EXPECT_EQ(requests[0].path, "Axis.cpp");
		EXPECT_EQ(requests[1].target, "Home");
		EXPECT_EQ(requests[2].action, "pin_file");
		EXPECT_EQ(requests[3].action, "show_html");
		EXPECT_EQ(requests[3].view, "Picture");
		EXPECT_EQ(requests[3].target, "agent");
		EXPECT_TRUE(session.TakeUiRequests().empty());
		session.SetLogDetail(ActivityDetail::Full);
		EXPECT_EQ(RSCore::Instance().AppConfig().Get("log_detail").value_or(""), "full");
		session.SetLogDetail(ActivityDetail::Summary);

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

// IT check: a default offline configuration has no remote provider registered or active, and the capability table says why.
TEST(RedSquirrelCoreSession, OfflineByDefaultNoProviderIsActiveAndEveryModelFeatureIsDenied)
{
	const ModelMode savedMode = RedSquirrelCapabilities::Mode();
	RedSquirrelCapabilities::SetMode(ModelMode::Offline);

	const std::filesystem::path folder = std::filesystem::temp_directory_path() / "redsquirrel_core_session_offline";
	std::filesystem::remove_all(folder);
	std::filesystem::create_directories(folder / "repo");
	std::ofstream(folder / "repo" / "Axis.cpp") << "void Home() {}\n";

	CoreSettings settings;   // the defaults: the standard providers are only configured, never built while offline
	settings.storage.databaseFile = folder / "data" / "redsquirrel.db";
	{
		RedSquirrelCoreSession session;
		std::string error;
		ASSERT_TRUE(session.Open(folder / "repo", error, settings)) << error;
		session.ApplyModelMode();
		EXPECT_EQ(session.WriterProvider(), nullptr);   // no provider object exists, so nothing can reach a remote host
		EXPECT_EQ(session.Quick(), nullptr);
		EXPECT_EQ(session.QuickModelName(), "");
	}
	static const Feature kEveryModelFeature[] = { Feature::Chat, Feature::ModelChains, Feature::ModelSettings, Feature::AskModelSlot,
		Feature::ReviewWithModel, Feature::AgentModelJobs, Feature::PrDraftModel, Feature::RemoteProviders };
	for (const Feature feature : kEveryModelFeature)
	{
		const FeatureState state = RedSquirrelCapabilities::Check(feature);
		EXPECT_FALSE(state.allowed) << static_cast<int>(feature);
		EXPECT_EQ(std::string(state.reason), std::string(kReasonPhaseOne)) << static_cast<int>(feature);
	}
	EXPECT_EQ(std::string(RedSquirrelCapabilities::Name(RedSquirrelCapabilities::Mode())), "offline");   // the mode key, as settings store it
	std::filesystem::remove_all(folder);
	RedSquirrelCapabilities::SetMode(savedMode);
}

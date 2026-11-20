#include <gtest/gtest.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <thread>

#include "RedSquirrelUiActions.h"

using namespace redsquirrel;

namespace
{
	// A window stand-in: pumps the hub like the UI thread does once a frame.
	struct FakeWindow
	{
		explicit FakeWindow(UiActionHub& hub) : hub(hub)
		{
			hub.Attach();
			thread = std::thread([this] { while (!stop) { this->hub.Pump(); std::this_thread::sleep_for(std::chrono::milliseconds(2)); } });
		}
		~FakeWindow() { stop = true; thread.join(); }
		UiActionHub& hub;
		std::atomic<bool> stop{ false };
		std::thread thread;
	};

	void AddSample(UiActionHub& hub, int& changed)
	{
		hub.Register({ "sample.look", "Look", "Reads.", {}, UiActionClass::Read, {}, [](const Json&) { return UiActionResult::Done("seen"); } });
		hub.Register({ "sample.go", "Go", "Navigates.", { { "where", "choice", true, { "a", "b" } } }, UiActionClass::Navigate, {},
			[](const Json& arguments) { return UiActionResult::Done("at " + arguments["where"].get<std::string>()); } });
		hub.Register({ "sample.save", "Save", "Changes.", {}, UiActionClass::Change, {}, [&changed](const Json&) { ++changed; return UiActionResult::Done("saved"); } });
		hub.Register({ "sample.decide", "Decide", "Approves.", {}, UiActionClass::Approve, {}, [](const Json&) { return UiActionResult::Done("decided"); } });
		hub.Register({ "sample.hidden", "Hidden", "Disabled now.", {}, UiActionClass::Read, [] { return false; }, [](const Json&) { return UiActionResult::Done("x"); } });
	}
}

TEST(UiActions, ListsEveryRegisteredIdAndOnlyTheEnabledOnes)
{
	int changed = 0;
	UiActionHub hub;
	AddSample(hub, changed);
	const std::vector<std::string> ids = hub.Ids();
	for (const char* id : { "ui.list", "sample.look", "sample.go", "sample.save", "sample.decide", "sample.hidden" })
		EXPECT_NE(std::find(ids.begin(), ids.end(), id), ids.end()) << id;

	CommandRegistry registry({ "repo", {} }, nullptr);
	AddUiActionCommands(registry, std::shared_ptr<UiActionHub>(&hub, [](UiActionHub*) {}));
	const CommandCaller mcp{ "mcp", CommandTier::Change, {}, {} };
	EXPECT_NE(registry.Run("ui_actions", Json::object(), mcp).error.find("needs the app"), std::string::npos);   // no window: the CLI

	FakeWindow window(hub);
	const CommandResult listed = registry.Run("ui_actions", Json::object(), mcp);
	ASSERT_EQ(listed.error, "");
	for (const char* id : { "sample.look", "sample.go", "sample.save", "sample.decide", "ui.list" })
		EXPECT_NE(listed.text.find(id), std::string::npos) << id;
	EXPECT_EQ(listed.text.find("sample.hidden"), std::string::npos);
}

TEST(UiActions, AScriptOnlyActionIsRefusedAndUnlistedOutsideAScriptRun)
{
	bool ran = false;
	UiActionHub hub;
	hub.Register({ "test.only", "Test only", "Runs only during a script.", {}, UiActionClass::Change, [] { return ScriptRunActive(); },
		[&ran](const Json&) { ran = true; return UiActionResult::Done("ran"); } });
	SetScriptRunActive(false);
	const UiCaller person{ true, true };
	EXPECT_FALSE(hub.RunNow("test.only", Json::object(), person).ok);
	EXPECT_FALSE(ran);
	SetScriptRunActive(true);
	EXPECT_TRUE(hub.RunNow("test.only", Json::object(), person).ok);
	EXPECT_TRUE(ran);
	SetScriptRunActive(false);
}

TEST(UiActions, AnAiCallerIsRefusedChangesWithoutApproval)
{
	int changed = 0;
	UiActionHub hub;
	AddSample(hub, changed);
	FakeWindow window(hub);
	CommandRegistry registry({ "repo", {} }, nullptr);
	AddUiActionCommands(registry, std::shared_ptr<UiActionHub>(&hub, [](UiActionHub*) {}));
	const CommandCaller agent{ "agent", CommandTier::Navigate, {}, {} };
	const CommandCaller mcp{ "mcp", CommandTier::Change, {}, {} };
	const CommandCaller person{ "ui", CommandTier::Approve, {}, {} };

	EXPECT_EQ(registry.Run("ui_do", { { "id", "sample.look" } }, agent).text, "seen");
	EXPECT_EQ(registry.Run("ui_do", { { "id", "sample.go" }, { "args", "{\"where\":\"b\"}" } }, agent).text, "at b");
	EXPECT_NE(registry.Run("ui_do", { { "id", "sample.go" }, { "args", "{\"where\":\"z\"}" } }, agent).error, "");   // not a choice
	EXPECT_NE(registry.Run("ui_do", { { "id", "sample.save" } }, agent).error, "");
	EXPECT_NE(registry.Run("ui_do", { { "id", "sample.save" } }, mcp).error, "");
	EXPECT_NE(registry.Run("ui_do", { { "id", "sample.decide" } }, mcp).error, "");
	EXPECT_NE(registry.Run("ui_do_approved", { { "id", "sample.save" } }, agent).error, "");   // the tool itself needs a person
	EXPECT_NE(registry.Run("ui_do_approved", { { "id", "sample.save" } }, mcp).error, "");
	EXPECT_EQ(changed, 0);
	EXPECT_EQ(registry.Run("ui_do_approved", { { "id", "sample.save" } }, person).text, "saved");
	EXPECT_EQ(changed, 1);
	EXPECT_NE(registry.Run("ui_do", { { "id", "sample.hidden" } }, agent).error, "");   // not enabled on this screen

	// The rule itself: a person may change and approve, an approved run may change but never approve.
	EXPECT_NE(UiActionHub::Refusal(*hub.Find("sample.save"), { false, false }), "");
	EXPECT_EQ(UiActionHub::Refusal(*hub.Find("sample.save"), { false, true }), "");
	EXPECT_NE(UiActionHub::Refusal(*hub.Find("sample.decide"), { false, true }), "");
	EXPECT_EQ(UiActionHub::Refusal(*hub.Find("sample.decide"), { true, true }), "");
}

TEST(UiActions, NoActionTakesASecretAndTheStateIsCapped)
{
	UiActionHub hub;
	hub.Register({ "bad.key", "Key", "Takes a key.", { { "api_key", "text", true, {} } }, UiActionClass::Change, {}, [](const Json&) { return UiActionResult::Done("x"); } });
	hub.Register({ "bad.token", "Token", "Takes a token.", { { "token", "text", false, {} } }, UiActionClass::Change, {}, [](const Json&) { return UiActionResult::Done("x"); } });
	EXPECT_EQ(hub.Find("bad.key"), nullptr);
	EXPECT_EQ(hub.Find("bad.token"), nullptr);

	for (int number = 0; number < 400; ++number)
		hub.Register({ "many.action_number_" + std::to_string(number), "Many", "Many.", {}, UiActionClass::Read, {}, [](const Json&) { return UiActionResult::Done("x"); } });
	hub.SetStateProvider([] { return Json{ { "place", "pr" } }; });
	const std::string state = hub.StateText();
	EXPECT_LE(state.size(), 4096u);
	EXPECT_NE(state.find("\"place\":\"pr\""), std::string::npos);
}

TEST(UiActions, ACallWithNoWindowSaysItNeedsTheApp)
{
	UiActionHub hub;
	const UiActionResult result = hub.Call("ui.list", Json::object(), { true, true }, 200);
	EXPECT_FALSE(result.ok);
	EXPECT_NE(result.text.find("needs the app"), std::string::npos);
}

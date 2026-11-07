#include <gtest/gtest.h>

#include "RedSquirrelQuickModel.h"
#include "RedSquirrelRecordedTransport.h"

using namespace redsquirrel;

namespace
{
	std::string Reply(const std::string& text)
	{
		return Json{ { "choices", Json::array({ { { "message", { { "role", "assistant" }, { "content", text } } }, { "finish_reason", "stop" } } }) },
			{ "usage", { { "prompt_tokens", 10 }, { "completion_tokens", 5 } } } }.dump();
	}

	ProviderSettings Local()
	{
		ProviderSettings settings;
		settings.name = "Local";
		settings.kind = ProviderKind::ChatCompletions;
		settings.baseUrl = "http://127.0.0.1:8080/v1";
		settings.model = "local";
		settings.apiKeyEnv.clear();
		return settings;
	}
}

TEST(RedSquirrelQuickModel, GoodAnswersAreUsedAndEverythingElseFallsBack)
{
	auto transport = std::make_shared<RecordedTransport>();
	const QuickModel quick(Local(), transport);
	transport->Queue({ 200, Reply("\"Who calls Axis::Home\""), {}, {} });
	EXPECT_EQ(quick.Title("who calls Axis::Home and why does it clamp?"), "Who calls Axis::Home");

	transport->Queue({ 200, Reply("fix(motion): clamp the target before driving"), {}, {} });
	EXPECT_EQ(quick.CommitMessage("Clamp the target", { "motion/Axis.cpp" }), "fix(motion): clamp the target before driving");
	transport->Queue({ 200, Reply("Clamped it, hope that helps!"), {}, {} });   // not the team format: not used
	EXPECT_EQ(quick.CommitMessage("Clamp the target", { "motion/Axis.cpp" }), "chore: apply reviewed change to motion/Axis.cpp");
	const std::size_t before = transport->Requests().size();
	EXPECT_EQ(quick.CommitMessage("fix(motion): clamp", { "a.cpp" }), "fix(motion): clamp");   // already right: no model call
	EXPECT_EQ(transport->Requests().size(), before);

	transport->Queue({ 200, Reply("Build."), {}, {} });
	EXPECT_EQ(quick.ChooseFlow("the target needs clamping"), "Build");
	transport->Queue({ 200, Reply("Maybe"), {}, {} });
	EXPECT_EQ(quick.ChooseFlow("Add a limit check to Move"), "Build");   // keyword rule
	transport->Queue({ 503, R"({"error":{"message":"busy"}})", {}, {} });
	EXPECT_EQ(quick.ChooseFlow("Who calls Move?"), "Ask");               // failed: keyword rule

	const Json sent = Json::parse(transport->Requests().front().body);
	EXPECT_FALSE(sent.contains("tools"));
	EXPECT_FALSE(sent.value("stream", false));   // not streamed: one short answer
}

TEST(RedSquirrelQuickModel, FallbacksNeedNoModel)
{
	EXPECT_EQ(TitleFallback("Who calls Move?\nmore text"), "Who calls Move?");
	EXPECT_LE(TitleFallback(std::string(200, 'x')).size(), 60u);
	EXPECT_EQ(FlowByKeywords("Fix the homing order"), "Build");
	EXPECT_EQ(FlowByKeywords("Why does homing fail?"), "Ask");
	QuickModelHolder holder;
	EXPECT_EQ(holder.Get(), nullptr);
	holder.Set(std::make_shared<QuickModel>(Local(), std::make_shared<RecordedTransport>()));
	EXPECT_EQ(holder.Get()->Name(), "Local");
}

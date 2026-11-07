#include <gtest/gtest.h>

#include <algorithm>
#include <cstdlib>
#include <memory>

#include "RedSquirrelAnthropic.h"
#include "RedSquirrelChatCompletions.h"
#include "RedSquirrelProvider.h"
#include "RedSquirrelProviderConfig.h"
#include "RedSquirrelRecordedTransport.h"

using namespace redsquirrel;

namespace
{
	void SetEnvironment(const char* name, const char* value)
	{
#ifdef _WIN32
		_putenv_s(name, value);
#else
		setenv(name, value, 1);
#endif
	}

	ChatRequest ToolConversation()
	{
		ChatRequest request;
		request.system = "You answer questions about C++ code.";
		request.messages.push_back({ ChatRole::User, "Who calls Clamp?", {}, {}, false });
		request.messages.push_back({ ChatRole::Assistant, "Looking.",
			{ { "call_1", "callers", { { "symbol", "Clamp" } } }, { "call_2", "search", { { "text", "Clamp" } } } }, {}, false });
		request.messages.push_back({ ChatRole::Tool, "Move()", {}, "call_1", false });
		request.messages.push_back({ ChatRole::Tool, "no match", {}, "call_2", true });
		request.tools.push_back({ "callers", "Who calls a symbol", { { "type", "object" } } });
		request.tools.push_back({ "search", "Find text", { { "type", "object" } } });
		return request;
	}

	std::string Event(const Json& data)
	{
		return ("data: " + data.dump() + "\n\n");
	}

	ProviderSettings TestSettings(ProviderKind kind, bool stream)
	{
		ProviderSettings settings;
		settings.name = "Test";
		settings.kind = kind;
		settings.baseUrl = "https://models.example/v1/";
		settings.model = "test-model";
		settings.apiKeyEnv = "REDSQUIRREL_TEST_KEY";
		settings.stream = stream;
		settings.maxRetries = 0;
		SetEnvironment("REDSQUIRREL_TEST_KEY", "secret");
		return settings;
	}
}

TEST(RedSquirrelLlm, SseReaderJoinsEventsSplitAcrossChunks)
{
	SseReader reader;
	std::vector<std::string> payloads;
	const auto collect = [&](std::string_view data) { payloads.emplace_back(data); };
	reader.Feed("event: ping\r\ndata: {\"a\"", collect);
	reader.Feed(":1}\r\n\r\ndata: two\n\ndata: [DONE]\n", collect);
	ASSERT_EQ(payloads.size(), 2u);
	EXPECT_EQ(payloads[0], "{\"a\":1}");
	EXPECT_EQ(payloads[1], "two");
}

TEST(RedSquirrelLlm, OverloadIsRetriedWithGrowingDelays)
{
	RecordedTransport transport;
	transport.Queue({ 529, "overloaded", {}, {} });
	transport.Queue({ 0, {}, {}, "could not connect" });
	transport.Queue({ 200, "ok", {}, {} });
	std::vector<double> delays;
	const HttpResponse response = PostWithRetries(transport, {}, nullptr, nullptr, { 3, 1.0 }, [&](double seconds) { delays.push_back(seconds); });
	EXPECT_EQ(response.status, 200);
	EXPECT_EQ(response.body, "ok");
	EXPECT_EQ(delays, (std::vector<double>{ 1.0, 2.0 }));
}

TEST(RedSquirrelLlm, ABadRequestIsNotRetried)
{
	RecordedTransport transport;
	transport.Queue({ 400, "bad", {}, {} });
	const HttpResponse response = PostWithRetries(transport, {}, nullptr, nullptr, { 3, 1.0 }, [](double) {});
	EXPECT_EQ(response.status, 400);
	EXPECT_EQ(transport.Requests().size(), 1u);
}

TEST(RedSquirrelLlm, AnthropicBodyCachesThePrefixAndGroupsToolResults)
{
	const Json body = AnthropicFormat::Body(ToolConversation(), TestSettings(ProviderKind::Anthropic, true));
	EXPECT_EQ(body["model"], "test-model");
	EXPECT_EQ(body["system"][0]["cache_control"]["type"], "ephemeral");
	EXPECT_FALSE(body["tools"][0].contains("cache_control"));
	EXPECT_EQ(body["tools"][1]["cache_control"]["type"], "ephemeral");
	EXPECT_EQ(body["tools"][1]["input_schema"]["type"], "object");

	const Json& messages = body["messages"];
	ASSERT_EQ(messages.size(), 3u);   // user, assistant, one user message with both results
	EXPECT_EQ(messages[1]["content"][1]["type"], "tool_use");
	EXPECT_EQ(messages[1]["content"][1]["input"]["symbol"], "Clamp");
	ASSERT_EQ(messages[2]["content"].size(), 2u);
	EXPECT_EQ(messages[2]["content"][0]["tool_use_id"], "call_1");
	EXPECT_EQ(messages[2]["content"][1]["is_error"], true);
	EXPECT_EQ(body["stream"], true);
}

TEST(RedSquirrelLlm, AnthropicStreamGivesTextToolCallsAndUsage)
{
	auto transport = std::make_shared<RecordedTransport>();
	const std::string stream =
		Event({ { "type", "message_start" }, { "message", { { "usage", { { "input_tokens", 120 }, { "cache_read_input_tokens", 900 }, { "output_tokens", 1 } } } } } }) +
		Event({ { "type", "content_block_start" }, { "index", 0 }, { "content_block", { { "type", "text" }, { "text", "" } } } }) +
		Event({ { "type", "content_block_delta" }, { "index", 0 }, { "delta", { { "type", "text_delta" }, { "text", "Let me " } } } }) +
		Event({ { "type", "content_block_delta" }, { "index", 0 }, { "delta", { { "type", "text_delta" }, { "text", "check." } } } }) +
		Event({ { "type", "content_block_start" }, { "index", 1 }, { "content_block", { { "type", "tool_use" }, { "id", "toolu_1" }, { "name", "callers" }, { "input", Json::object() } } } }) +
		Event({ { "type", "content_block_delta" }, { "index", 1 }, { "delta", { { "type", "input_json_delta" }, { "partial_json", "{\"symbol\": \"Cl" } } } }) +
		Event({ { "type", "content_block_delta" }, { "index", 1 }, { "delta", { { "type", "input_json_delta" }, { "partial_json", "amp\"}" } } } }) +
		Event({ { "type", "content_block_stop" }, { "index", 1 } }) +
		Event({ { "type", "message_delta" }, { "delta", { { "stop_reason", "tool_use" } } }, { "usage", { { "output_tokens", 42 } } } }) +
		Event({ { "type", "message_stop" } });
	// Split in odd places, as the network does.
	transport->Queue({ 200, {}, { stream.substr(0, 37), stream.substr(37, 400), stream.substr(437) }, {} });

	const ChatProvider provider(TestSettings(ProviderKind::Anthropic, true), transport);
	std::string streamed;
	const ModelTurn turn = provider.Complete(ToolConversation(), [&](std::string_view text) { streamed += text; });

	EXPECT_EQ(turn.error, "");
	EXPECT_EQ(turn.text, "Let me check.");
	EXPECT_EQ(streamed, "Let me check.");
	ASSERT_EQ(turn.toolCalls.size(), 1u);
	EXPECT_EQ(turn.toolCalls[0].id, "toolu_1");
	EXPECT_EQ(turn.toolCalls[0].arguments["symbol"], "Clamp");
	EXPECT_EQ(turn.stopReason, "tool_use");
	EXPECT_EQ(turn.usage.input, 120);
	EXPECT_EQ(turn.usage.cacheRead, 900);
	EXPECT_EQ(turn.usage.output, 42);

	const HttpRequest sent = transport->Requests().at(0);
	EXPECT_EQ(sent.url, "https://models.example/v1/v1/messages");
	EXPECT_NE(std::find(sent.headers.begin(), sent.headers.end(), std::pair<std::string, std::string>{ "x-api-key", "secret" }), sent.headers.end());
}

TEST(RedSquirrelLlm, AnthropicReplyWithoutStreaming)
{
	auto transport = std::make_shared<RecordedTransport>();
	transport->Queue({ 200, Json{ { "content", { { { "type", "text" }, { "text", "Move calls it." } } } },
		{ "stop_reason", "end_turn" }, { "usage", { { "input_tokens", 10 }, { "output_tokens", 4 } } } }.dump(), {}, {} });
	const ModelTurn turn = ChatProvider(TestSettings(ProviderKind::Anthropic, false), transport).Complete(ToolConversation());
	EXPECT_EQ(turn.error, "");
	EXPECT_EQ(turn.text, "Move calls it.");
	EXPECT_EQ(turn.stopReason, "end_turn");
	EXPECT_EQ(turn.usage.output, 4);
	EXPECT_FALSE(Json::parse(transport->Requests().at(0).body).contains("stream"));
}

TEST(RedSquirrelLlm, ChatCompletionsBodyUsesSystemMessageAndJsonStringArguments)
{
	const Json body = ChatCompletionsFormat::Body(ToolConversation(), TestSettings(ProviderKind::ChatCompletions, true));
	const Json& messages = body["messages"];
	ASSERT_EQ(messages.size(), 5u);   // system, user, assistant, two tool messages
	EXPECT_EQ(messages[0]["role"], "system");
	EXPECT_EQ(messages[2]["tool_calls"][0]["function"]["arguments"], "{\"symbol\":\"Clamp\"}");
	EXPECT_EQ(messages[3]["role"], "tool");
	EXPECT_EQ(messages[3]["tool_call_id"], "call_1");
	EXPECT_EQ(messages[4]["content"], "Error: no match");
	EXPECT_EQ(body["tools"][0]["function"]["name"], "callers");
	EXPECT_EQ(body["stream_options"]["include_usage"], true);
}

TEST(RedSquirrelLlm, ChatCompletionsStreamAssemblesToolCallPieces)
{
	auto transport = std::make_shared<RecordedTransport>();
	const std::string stream =
		Event(Json::parse(R"({"choices":[{"index":0,"delta":{"role":"assistant","content":"Checking"}}]})")) +
		Event(Json::parse(R"({"choices":[{"index":0,"delta":{"tool_calls":[{"index":0,"id":"call_9","type":"function","function":{"name":"callers","arguments":"{\"sym"}}]}}]})")) +
		Event(Json::parse(R"({"choices":[{"index":0,"delta":{"tool_calls":[{"index":0,"function":{"arguments":"bol\":\"Clamp\"}"}}]}}]})")) +
		Event(Json::parse(R"({"choices":[{"index":0,"delta":{},"finish_reason":"tool_calls"}]})")) +
		Event(Json::parse(R"({"choices":[],"usage":{"prompt_tokens":1000,"completion_tokens":20,"prompt_tokens_details":{"cached_tokens":800}}})")) +
		"data: [DONE]\n\n";
	transport->Queue({ 200, {}, { stream }, {} });

	const ModelTurn turn = ChatProvider(TestSettings(ProviderKind::ChatCompletions, true), transport).Complete(ToolConversation());
	EXPECT_EQ(turn.error, "");
	EXPECT_EQ(turn.text, "Checking");
	ASSERT_EQ(turn.toolCalls.size(), 1u);
	EXPECT_EQ(turn.toolCalls[0].id, "call_9");
	EXPECT_EQ(turn.toolCalls[0].arguments["symbol"], "Clamp");
	EXPECT_EQ(turn.stopReason, "tool_calls");
	EXPECT_EQ(turn.usage.input, 200);
	EXPECT_EQ(turn.usage.cacheRead, 800);
	EXPECT_EQ(turn.usage.output, 20);

	const HttpRequest sent = transport->Requests().at(0);
	EXPECT_EQ(sent.url, "https://models.example/v1/chat/completions");
}

TEST(RedSquirrelLlm, ServerErrorsAndMissingKeysBecomeReadableReasons)
{
	auto transport = std::make_shared<RecordedTransport>();
	transport->Queue({ 400, R"({"type":"error","error":{"type":"invalid_request_error","message":"max_tokens is too large"}})", {}, {} });
	const ModelTurn rejected = ChatProvider(TestSettings(ProviderKind::Anthropic, true), transport).Complete(ToolConversation());
	EXPECT_EQ(rejected.error, "The model server answered 400: max_tokens is too large");

	ProviderSettings noKey = TestSettings(ProviderKind::Anthropic, true);
	noKey.apiKeyEnv = "REDSQUIRREL_KEY_THAT_IS_NOT_SET";
	const ModelTurn missing = ChatProvider(noKey, transport).Complete(ToolConversation());
	EXPECT_NE(missing.error.find("REDSQUIRREL_KEY_THAT_IS_NOT_SET"), std::string::npos);
	EXPECT_EQ(transport->Requests().size(), 1u);   // nothing was sent without a key
}

TEST(RedSquirrelLlm, ALocalServerNeedsNoKey)
{
	auto transport = std::make_shared<RecordedTransport>();
	transport->Queue({ 200, R"({"choices":[{"message":{"content":"hi"},"finish_reason":"stop"}]})", {}, {} });
	ProviderSettings local = TestSettings(ProviderKind::ChatCompletions, false);
	local.apiKeyEnv.clear();
	const ModelTurn turn = ChatProvider(local, transport).Complete(ToolConversation());
	EXPECT_EQ(turn.error, "");
	EXPECT_EQ(turn.text, "hi");
	const std::vector<HttpRequest> sent = transport->Requests();   // a range-for over a temporary's member would dangle
	for (const auto& header : sent.at(0).headers)
		EXPECT_NE(header.first, "authorization");
}

TEST(RedSquirrelLlm, CancelStopsAStreamedReply)
{
	auto transport = std::make_shared<RecordedTransport>();
	const std::string piece = Event(Json::parse(R"({"choices":[{"index":0,"delta":{"content":"word "}}]})"));
	transport->Queue({ 200, {}, { piece, piece, piece }, {} });
	std::atomic<bool> cancel{ false };
	int pieces = 0;
	const ModelTurn turn = ChatProvider(TestSettings(ProviderKind::ChatCompletions, true), transport).Complete(ToolConversation(),
		[&](std::string_view) { if (++pieces == 1) cancel.store(true, std::memory_order_release); }, &cancel);
	EXPECT_EQ(turn.error, "Cancelled");
	EXPECT_EQ(pieces, 1);
}

TEST(RedSquirrelLlm, TheModelListRoundTripsAndIsChecked)
{
	ProviderSettings local;
	local.name = "Local";
	local.kind = ProviderKind::ChatCompletions;
	local.baseUrl = "http://127.0.0.1:8080/v1";
	local.model = "qwen";
	local.apiKeyEnv.clear();
	const std::vector<ProviderSettings> saved = { ProviderSettings{}, local };

	std::vector<ProviderSettings> read;
	ASSERT_EQ(ProvidersFromJson(ProvidersToJson(saved), read), "");
	ASSERT_EQ(read.size(), 2u);
	EXPECT_EQ(read[0].name, "Claude");
	EXPECT_EQ(read[1].kind, ProviderKind::ChatCompletions);
	EXPECT_EQ(read[1].baseUrl, "http://127.0.0.1:8080/v1");
	EXPECT_TRUE(read[1].apiKeyEnv.empty());

	Json twice = ProvidersToJson(saved);
	twice[1]["name"] = "Claude";
	EXPECT_EQ(ProvidersFromJson(twice, read), "The name Claude is used twice");
	EXPECT_EQ(read.size(), 2u);   // a bad list leaves the old one
	Json badUrl = ProvidersToJson(saved);
	badUrl[1]["base_url"] = "ftp://x";
	EXPECT_NE(ProvidersFromJson(badUrl, read), "");
	EXPECT_EQ(ProvidersFromJson(Json::array(), read), "The model list is empty");
}

TEST(RedSquirrelLlm, M365CopilotStartsAConversationAndAnswersAsText)
{
	ProviderSettings settings = TestSettings(ProviderKind::M365Copilot, false);
	settings.baseUrl = "https://graph.microsoft.com/beta";
	EXPECT_FALSE(settings.UsesTools());   // text only, whatever the tools setting says
	auto transport = std::make_shared<RecordedTransport>();
	transport->Queue({ 201, R"({"id":"conv-1","turnCount":0})", {}, {} });
	transport->Queue({ 200, R"({"id":"conv-1","messages":[{"text":"Summarise the spec"},{"text":"The spec covers **homing**."}]})", {}, {} });
	ChatRequest request;
	request.system = "Answer from the team's documents.";
	request.messages.push_back({ ChatRole::User, "Summarise the spec", {}, {}, false });
	std::string shown;
	const ModelTurn turn = ChatProvider(settings, transport).Complete(request, [&](std::string_view text) { shown += text; });
	ASSERT_EQ(turn.error, "");
	EXPECT_EQ(turn.text, "The spec covers **homing**.");
	EXPECT_EQ(shown, turn.text);
	const std::vector<HttpRequest> sent = transport->Requests();
	ASSERT_EQ(sent.size(), 2u);
	EXPECT_EQ(sent[0].url, "https://graph.microsoft.com/beta/copilot/conversations");
	EXPECT_EQ(sent[1].url, "https://graph.microsoft.com/beta/copilot/conversations/conv-1/chat");
	const Json body = Json::parse(sent[1].body);
	EXPECT_EQ(body["message"]["text"], "Instructions:\nAnswer from the team's documents.\n\nSummarise the spec");
	EXPECT_TRUE(body["locationHint"].contains("timeZone"));
	EXPECT_NE(std::find(sent[1].headers.begin(), sent[1].headers.end(), std::make_pair(std::string("Authorization"), std::string("Bearer secret"))),
		sent[1].headers.end());

	settings.apiKeyEnv = "REDSQUIRREL_NO_SUCH_TOKEN";
	EXPECT_NE(ChatProvider(settings, transport).Complete(request).error.find("Microsoft Graph access token"), std::string::npos);

	std::vector<ProviderSettings> read;
	EXPECT_EQ(ProvidersFromJson(Json::array({ { { "name", "M365" }, { "kind", "m365-copilot" }, { "base_url", "https://graph.microsoft.com/beta" },
		{ "model", "" }, { "api_key_env", "M365_TOKEN" } } }), read), "");   // no model needed
	ASSERT_EQ(read.size(), 1u);
	EXPECT_EQ(read[0].kind, ProviderKind::M365Copilot);
	EXPECT_EQ(ProvidersToJson(read)[0]["kind"], "m365-copilot");
}

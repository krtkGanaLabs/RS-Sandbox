#include <gtest/gtest.h>

#include <filesystem>
#include <fstream>
#include <sstream>

#include "RedSquirrelAgentExecutor.h"
#include "RedSquirrelCliArguments.h"
#include "RedSquirrelHostSetup.h"
#include "RedSquirrelMcpServer.h"

using namespace redsquirrel;

namespace
{
	Command Lookup()
	{
		return { "code", "lookup", "Looks a symbol up",
			{ { "symbol", ParameterKind::Text, "Name", true, {}, {}, {}, {} },
			  { "limit", ParameterKind::Integer, "At most", false, 5, {}, 1.0, 50.0 },
			  { "kinds", ParameterKind::List, "Which kinds", false, {}, {}, {}, {} } },
			CommandTier::Navigate, [](const Json& arguments)
			{
				CommandResult result;
				result.text = arguments["symbol"].get<std::string>() + " x" + std::to_string(arguments["limit"].get<int>());
				return result;
			} };
	}

	Command Approve()
	{
		return { "flow", "approve", "Approves the waiting plan", {}, CommandTier::Approve, [](const Json&) { return CommandResult{}; } };
	}
}

TEST(RedSquirrelCli, TheCommandLineIsReadIntoOptionsAndArguments)
{
	const CliOptions options = ParseCommandLine({ "--json", "--repo", "/work/apace", "lookup", "Axis::Home", "limit=3", "kinds=function,class" });
	EXPECT_EQ(options.error, "");
	EXPECT_TRUE(options.json);
	EXPECT_EQ(options.repository, std::filesystem::path("/work/apace"));
	EXPECT_EQ(options.command, "lookup");
	EXPECT_EQ(ParseCommandLine({}).command, "help");
	EXPECT_NE(ParseCommandLine({ "--fast", "lookup" }).error, "");

	Json arguments;
	EXPECT_EQ(CliArguments(Lookup(), options.values, arguments), "");
	EXPECT_EQ(arguments, Json({ { "symbol", "Axis::Home" }, { "limit", 3 }, { "kinds", { "function", "class" } } }));
	EXPECT_EQ(CliArguments(Lookup(), { "Home", "limit=3x" }, arguments), "'limit' must be a whole number, not '3x'");
	EXPECT_EQ(CliArguments(Lookup(), { "Home", "Move" }, arguments), "Too many values for lookup; see 'rs help lookup'");
	EXPECT_NE(CommandUsage(Lookup()).find("lookup <symbol> [limit=...] [kinds=...]"), std::string::npos);
}

TEST(RedSquirrelCli, TheMcpServerOffersOnlyWhatTheHostMayRun)
{
	CommandRegistry registry({ "repo", {} }, nullptr);
	registry.Add(Lookup());
	registry.Add(Approve());
	int refreshes = 0;
	McpServer server(registry, [&] { ++refreshes; });

	const Json initialized = *server.Handle({ { "jsonrpc", "2.0" }, { "id", 1 }, { "method", "initialize" },
		{ "params", { { "protocolVersion", "2025-03-26" }, { "clientInfo", { { "name", "claude-code" } } } } } });
	EXPECT_EQ(initialized["result"]["protocolVersion"], "2025-03-26");
	EXPECT_TRUE(initialized["result"]["capabilities"].contains("tools"));
	EXPECT_FALSE(server.Handle({ { "jsonrpc", "2.0" }, { "method", "notifications/initialized" } }).has_value());

	const Json listed = *server.Handle({ { "jsonrpc", "2.0" }, { "id", 2 }, { "method", "tools/list" } });
	ASSERT_EQ(listed["result"]["tools"].size(), 1u);   // approve is for people only
	EXPECT_EQ(listed["result"]["tools"][0]["name"], "lookup");
	EXPECT_EQ(listed["result"]["tools"][0]["inputSchema"]["required"], Json::array({ "symbol" }));

	const Json called = *server.Handle({ { "jsonrpc", "2.0" }, { "id", 3 }, { "method", "tools/call" },
		{ "params", { { "name", "lookup" }, { "arguments", { { "symbol", "Home" } } } } } });
	EXPECT_EQ(called["result"]["content"][0]["text"], "Home x5");
	EXPECT_EQ(called["result"]["isError"], false);
	EXPECT_EQ(refreshes, 1);

	const Json refused = *server.Handle({ { "jsonrpc", "2.0" }, { "id", 4 }, { "method", "tools/call" },
		{ "params", { { "name", "approve" }, { "arguments", Json::object() } } } });
	EXPECT_EQ(refused["result"]["isError"], true);
	EXPECT_NE(refused["result"]["content"][0]["text"].get<std::string>().find("mcp:claude-code does not have"), std::string::npos);
	EXPECT_EQ(refreshes, 1);   // at most once every few seconds

	EXPECT_EQ((*server.Handle({ { "jsonrpc", "2.0" }, { "id", 5 }, { "method", "resources/list" } }))["error"]["code"], -32601);

	std::istringstream input("{\"jsonrpc\":\"2.0\",\"id\":7,\"method\":\"ping\"}\r\nnot json\n");
	std::ostringstream output;
	server.Serve(input, output);
	EXPECT_EQ(output.str(), "{\"id\":7,\"jsonrpc\":\"2.0\",\"result\":{}}\n{\"error\":{\"code\":-32700,\"message\":\"Not valid JSON\"},\"id\":null,\"jsonrpc\":\"2.0\"}\n");
}

TEST(RedSquirrelHostSetup, ConnectsAHostWithoutLosingWhatIsThere)
{
	const std::filesystem::path root = std::filesystem::temp_directory_path() / "redsquirrel_host";
	std::filesystem::remove_all(root);
	std::filesystem::create_directories(root / ".vscode");
	std::ofstream(root / ".vscode" / "mcp.json") << "// mine\n{ \"servers\": { \"other\": { \"type\": \"stdio\", \"command\": \"x\" } } }\n";
	std::ofstream(root / "CLAUDE.md", std::ios::binary) << "# Team notes\n";   // binary: text mode would write \r\n on Windows

	std::string error;
	const std::vector<HostFile> copilot = HostSetupFiles("copilot", root, "/opt/rs", error);
	ASSERT_EQ(error, "");
	ASSERT_EQ(copilot.size(), 2u);
	const Json servers = Json::parse(copilot[0].content)["servers"];
	EXPECT_EQ(servers["other"]["command"], "x");   // kept
	EXPECT_EQ(servers["redsquirrel"]["command"], "/opt/rs");
	EXPECT_EQ(servers["redsquirrel"]["args"].back(), "mcp");
	EXPECT_EQ(copilot[1].relPath, std::filesystem::path(".github") / "copilot-instructions.md");

	const std::vector<HostFile> claude = HostSetupFiles("claude", root, "/opt/rs", error);
	ASSERT_EQ(claude.size(), 2u);
	EXPECT_TRUE(Json::parse(claude[0].content)["mcpServers"].contains("redsquirrel"));
	EXPECT_EQ(claude[1].content.rfind("# Team notes\n", 0), 0u);
	const std::string again = WithInstructions(claude[1].content);
	EXPECT_EQ(again, claude[1].content);   // a second run replaces its section, it does not add one

	std::ofstream(root / ".mcp.json") << "{ broken";
	EXPECT_TRUE(HostSetupFiles("claude", root, "/opt/rs", error).empty());
	EXPECT_NE(error.find("not valid JSON"), std::string::npos);
	HostSetupFiles("cursor", root, "/opt/rs", error);
	EXPECT_NE(error.find("Unknown host"), std::string::npos);
	std::filesystem::remove_all(root);
}

TEST(RedSquirrelHostSetup, TheCopilotCliIsSetUpInTheUsersHome)
{
	std::string error;
	const std::vector<HostFile> files = HostSetupFiles("copilot-cli", std::filesystem::temp_directory_path(), "/opt/rs", error);
	ASSERT_EQ(error, "");
	ASSERT_EQ(files.size(), 2u);
	EXPECT_TRUE(files[0].relPath.is_absolute());
	EXPECT_EQ(files[0].relPath.filename(), "mcp-config.json");
	EXPECT_EQ(Json::parse(files[0].content)["mcpServers"]["redsquirrel"]["type"], "stdio");
}

TEST(RedSquirrelCli, TheMcpServerHintsWhatChangesAndLimitsASession)
{
	CommandRegistry registry({ "repo", {} }, nullptr);
	registry.Add(Lookup());
	int remembered = 0;
	registry.Add({ "memory", "note", "Keeps a note", { { "text", ParameterKind::Text, "The note", true, {}, {}, {}, {} } },
		CommandTier::Change, [&remembered](const Json& arguments)
		{
			++remembered;
			CommandResult result;
			result.text = std::string(100, 'x') + arguments["text"].get<std::string>();
			return result;
		} });
	McpLimits limits;
	limits.changeCallsPerSession = 2;
	limits.callsPerMinute = 5;
	limits.resultCharacters = 50;
	limits.messageBytes = 200;
	McpServer server(registry, nullptr, std::chrono::seconds(5), limits);
	server.Handle({ { "jsonrpc", "2.0" }, { "id", 1 }, { "method", "initialize" }, { "params", { { "clientInfo", { { "name", "claude-code" } } } } } });

	// Hosts ask the person before a call that is not read-only.
	const Json listed = *server.Handle({ { "jsonrpc", "2.0" }, { "id", 2 }, { "method", "tools/list" } });
	ASSERT_EQ(listed["result"]["tools"].size(), 2u);
	for (const Json& tool : listed["result"]["tools"])
		EXPECT_EQ(tool["annotations"]["readOnlyHint"], tool["name"] == "lookup") << tool["name"];

	const auto call = [&server](int id, const std::string& name, const Json& arguments)
	{
		return (*server.Handle({ { "jsonrpc", "2.0" }, { "id", id }, { "method", "tools/call" },
			{ "params", { { "name", name }, { "arguments", arguments } } } }))["result"];
	};
	const Json first = call(3, "note", { { "text", "a" } });
	EXPECT_EQ(first["isError"], false);
	EXPECT_NE(first["content"][0]["text"].get<std::string>().find("(cut at 50 characters"), std::string::npos);
	EXPECT_EQ(call(4, "note", { { "text", "b" } })["isError"], false);
	const Json third = call(5, "note", { { "text", "c" } });
	EXPECT_EQ(third["isError"], true);
	EXPECT_NE(third["content"][0]["text"].get<std::string>().find("has made its 2 changes"), std::string::npos);
	EXPECT_EQ(remembered, 2);

	EXPECT_EQ(call(6, "lookup", { { "symbol", "Home" } })["isError"], false);   // reading goes on
	EXPECT_EQ(call(7, "lookup", { { "symbol", "Home" } })["isError"], false);   // the fifth call within a minute
	const Json tooMany = call(8, "lookup", { { "symbol", "Home" } });
	EXPECT_EQ(tooMany["isError"], true);   // the sixth
	EXPECT_NE(tooMany["content"][0]["text"].get<std::string>().find("at most 5 a minute"), std::string::npos);

	std::istringstream input(std::string("{\"jsonrpc\":\"2.0\",\"id\":9,\"method\":\"ping\",\"pad\":\"") + std::string(300, 'p') + "\"}\n");
	std::ostringstream output;
	server.Serve(input, output);
	EXPECT_NE(output.str().find("Message too large"), std::string::npos);
}

TEST(RedSquirrelCli, HelpFlagsTyposAndWholeNumberLimitsReadClearly)
{
	using namespace redsquirrel;
	EXPECT_EQ(ParseCommandLine({ "--help" }).command, "help");
	EXPECT_EQ(ParseCommandLine({ "-h" }).command, "help");
	Command command{ "code", "search_symbols", "Find", { { "query", ParameterKind::Text, "Words", true, {}, {}, {}, {} },
		{ "limit", ParameterKind::Integer, "At most", false, 20, {}, 1.0, 100.0 } }, CommandTier::Navigate, nullptr };
	Json arguments;
	const std::string typo = CliArguments(command, { "Home", "lmit=5" }, arguments);
	EXPECT_NE(typo.find("no parameter 'lmit'"), std::string::npos) << typo;
	EXPECT_EQ(CliArguments(command, { "query=a=b" }, arguments), "");
	EXPECT_EQ(arguments["query"], "a=b") << "text with '=' goes by name";
	Json checked;
	EXPECT_EQ(CheckArguments(command, { { "query", "x" }, { "limit", 0 } }, checked), "'limit' must be at least 1");
}

TEST(RedSquirrelCli, TheMcpCommandsAreRefusedWhenTheServerIsNotInTheBuild)
{
	for (const char* command : { "mcp", "mcp-agent", "host" })
	{
		EXPECT_TRUE(IsMcpCommand(command)) << command;
		EXPECT_EQ(McpBuildRefusal(false), "MCP server is not in this build");   // the command prints this and exits non-zero
		EXPECT_EQ(McpBuildRefusal(true), "");
	}
	EXPECT_FALSE(IsMcpCommand("static"));
	EXPECT_FALSE(IsMcpCommand("lookup"));
	// Settings > Agents greys the MCP part with the same reason.
	EXPECT_EQ(McpBuildRefusal(false), kMcpNotInBuild);
	// The define only feeds this: the test builds set it on, a default build does not.
#ifdef REDSQUIRREL_WITH_MCP_SERVER
	EXPECT_TRUE(McpServerInThisBuild());
#else
	EXPECT_FALSE(McpServerInThisBuild());
#endif
}

TEST(RedSquirrelCli, TheHostNameInTheLogAndInErrorsIsCleanedAndShort)
{
	CommandRegistry registry({ "repo", {} }, nullptr);
	registry.Add(Approve());
	const auto refusalFor = [&registry](const std::string& hostName)
	{
		McpServer server(registry, nullptr);
		server.Handle({ { "jsonrpc", "2.0" }, { "id", 1 }, { "method", "initialize" }, { "params", { { "clientInfo", { { "name", hostName } } } } } });
		const Json reply = (*server.Handle({ { "jsonrpc", "2.0" }, { "id", 2 }, { "method", "tools/call" }, { "params", { { "name", "approve" }, { "arguments", Json::object() } } } }))["result"];
		return reply["content"][0]["text"].get<std::string>();
	};
	EXPECT_NE(refusalFor("claude-code").find("which mcp:claude-code does not have"), std::string::npos);
	EXPECT_NE(refusalFor("ui\n[x] fake line <b>").find("which mcp:uixfakelineb does not have"), std::string::npos);
	EXPECT_NE(refusalFor(std::string(200, 'a')).find("which mcp:" + std::string(40, 'a') + " does not have"), std::string::npos);
	EXPECT_NE(refusalFor("\n\t ").find("which mcp:client does not have"), std::string::npos);
}

TEST(RedSquirrelCli, ACallTheRateLimitRefusesDoesNotStartAnIndexRefresh)
{
	CommandRegistry registry({ "repo", {} }, nullptr);
	registry.Add(Lookup());
	int refreshes = 0;
	McpLimits limits;
	limits.callsPerMinute = 2;
	McpServer server(registry, [&refreshes] { ++refreshes; }, std::chrono::seconds(0), limits);
	server.Handle({ { "jsonrpc", "2.0" }, { "id", 1 }, { "method", "initialize" }, { "params", { { "clientInfo", { { "name", "claude-code" } } } } } });
	std::vector<bool> refused;
	for (int id = 2; id < 8; ++id)
	{
		const Json reply = (*server.Handle({ { "jsonrpc", "2.0" }, { "id", id }, { "method", "tools/call" },
			{ "params", { { "name", "lookup" }, { "arguments", { { "symbol", "Home" } } } } } }))["result"];
		refused.push_back(reply["isError"].get<bool>());
	}
	EXPECT_EQ(refused, (std::vector<bool>{ false, false, true, true, true, true }));
	EXPECT_EQ(refreshes, 2);
}

TEST(RedSquirrelCli, AChangeCallWithWrongArgumentsDoesNotUseUpTheSessionsChanges)
{
	CommandRegistry registry({ "repo", {} }, nullptr);
	registry.Add({ "memory", "note", "Keeps a note", { { "text", ParameterKind::Text, "The note", true, {}, {}, {}, {} } }, CommandTier::Change,
		[](const Json&) { return CommandResult{}; } });
	McpLimits limits;
	limits.changeCallsPerSession = 1;
	McpServer server(registry, nullptr, std::chrono::seconds(5), limits);
	server.Handle({ { "jsonrpc", "2.0" }, { "id", 1 }, { "method", "initialize" }, { "params", { { "clientInfo", { { "name", "claude-code" } } } } } });
	const auto call = [&server](int id, const Json& arguments)
	{
		return (*server.Handle({ { "jsonrpc", "2.0" }, { "id", id }, { "method", "tools/call" }, { "params", { { "name", "note" }, { "arguments", arguments } } } }))["result"];
	};
	for (int id = 2; id < 6; ++id)
		EXPECT_EQ(call(id, Json::object())["isError"], true);   // the text is missing
	EXPECT_EQ(call(6, { { "text", "a" } })["isError"], false);
	const Json second = call(7, { { "text", "b" } });
	EXPECT_EQ(second["isError"], true);
	EXPECT_NE(second["content"][0]["text"].get<std::string>().find("has made its 1 changes"), std::string::npos);
}

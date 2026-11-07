#include "RedSquirrelMcpServer.h"

#include <algorithm>
#include <array>
#include <istream>
#include <ostream>

namespace redsquirrel
{
	namespace
	{
		constexpr std::array<const char*, 3> kProtocolVersions = { "2025-06-18", "2025-03-26", "2024-11-05" };

		Json Reply(const Json& id, Json result)
		{
			return { { "jsonrpc", "2.0" }, { "id", id }, { "result", std::move(result) } };
		}

		Json Error(const Json& id, int code, const std::string& message)
		{
			return { { "jsonrpc", "2.0" }, { "id", id }, { "error", { { "code", code }, { "message", message } } } };
		}
	}

	McpServer::McpServer(const CommandRegistry& commands, std::function<void()> refresh, std::chrono::seconds refreshEvery)
		: commands(commands), refresh(std::move(refresh)), refreshEvery(refreshEvery)
	{
	}

	Json McpServer::Initialize(const Json& params)
	{
		const std::string clientName = params.value("clientInfo", Json::object()).value("name", std::string("client"));
		caller.client = "mcp:" + clientName;
		caller.maxTier = DefaultMaxTier(caller.client);
		const std::string asked = params.value("protocolVersion", std::string());
		const bool known = std::find(kProtocolVersions.begin(), kProtocolVersions.end(), asked) != kProtocolVersions.end();
		return {
			{ "protocolVersion", known ? asked : std::string(kProtocolVersions.front()) },
			{ "capabilities", { { "tools", { { "listChanged", false } } } } },
			{ "serverInfo", { { "name", "redsquirrel" }, { "version", "0.1" } } },
			{ "instructions", "Exact facts about this C++ code base from RedSquirrel's index: symbols, callers, callees, class trees, "
				"includes, file overviews and text search. Prefer these over reading whole files; results are short on purpose." } };
	}

	Json McpServer::ListTools() const
	{
		Json tools = Json::array();
		for (const Command* command : commands.List())
		{
			if (command->tier > caller.maxTier)
				continue;   // a host never sees what it may not run
			tools.push_back({ { "name", command->name }, { "description", command->summary },
				{ "inputSchema", ParameterSchema(command->parameters) } });
		}
		return { { "tools", std::move(tools) } };
	}

	Json McpServer::CallTool(const Json& params)
	{
		if (refresh && std::chrono::steady_clock::now() - lastRefresh >= refreshEvery)
		{
			refresh();
			lastRefresh = std::chrono::steady_clock::now();
		}
		const CommandResult result = commands.Run(params.value("name", std::string()), params.value("arguments", Json::object()), caller);
		const bool failed = !result.error.empty();
		return { { "content", Json::array({ { { "type", "text" }, { "text", failed ? result.error : result.text } } }) }, { "isError", failed } };
	}

	std::optional<Json> McpServer::Handle(const Json& message)
	{
		if (!message.is_object() || !message.contains("method") || !message["method"].is_string())
			return Error(message.is_object() ? message.value("id", Json()) : Json(), -32600, "Not a JSON-RPC request");
		const std::string method = message["method"].get<std::string>();
		if (!message.contains("id"))
			return std::nullopt;   // a notification, such as notifications/initialized
		const Json& id = message["id"];
		const Json params = message.value("params", Json::object());
		try
		{
			if (method == "initialize")
				return Reply(id, Initialize(params));
			if (method == "ping")
				return Reply(id, Json::object());
			if (method == "tools/list")
				return Reply(id, ListTools());
			if (method == "tools/call")
				return Reply(id, CallTool(params));
		}
		catch (const Json::exception& problem)
		{
			return Error(id, -32602, std::string("Invalid parameters: ") + problem.what());
		}
		return Error(id, -32601, "Unknown method " + method);
	}

	void McpServer::Serve(std::istream& input, std::ostream& output)
	{
		for (std::string line; std::getline(input, line);)
		{
			if (line.empty() || line == "\r")
				continue;
			const Json message = Json::parse(line, nullptr, false);
			const std::optional<Json> reply = message.is_discarded() ? std::optional<Json>(Error(Json(), -32700, "Not valid JSON")) : Handle(message);
			if (reply)
				output << reply->dump(-1, ' ', false, Json::error_handler_t::replace) << '\n' << std::flush;
		}
	}
}

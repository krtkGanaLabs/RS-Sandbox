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

		// What a host calls itself ends up in every log line and error sentence: letters, digits and . _ - only, at most 40 characters.
		std::string SafeClientName(const std::string& name)
		{
			constexpr std::size_t mostCharacters = 40;
			std::string safe;
			for (const char letter : name)
			{
				if (safe.size() >= mostCharacters)
					break;
				const bool allowed = ((letter >= 'a' && letter <= 'z') || (letter >= 'A' && letter <= 'Z') || (letter >= '0' && letter <= '9') || letter == '.' || letter == '_' || letter == '-');
				if (allowed)
					safe.push_back(letter);
			}
			return (safe.empty() ? std::string("client") : safe);
		}

		Json Error(const Json& id, int code, const std::string& message)
		{
			return { { "jsonrpc", "2.0" }, { "id", id }, { "error", { { "code", code }, { "message", message } } } };
		}
	}

	McpServer::McpServer(const CommandRegistry& commands, std::function<void()> refresh, std::chrono::seconds refreshEvery, McpLimits limits)
		: commands(commands), refresh(std::move(refresh)), refreshEvery(refreshEvery), limits(limits)
	{
	}

	void McpServer::SetAgentTools(std::shared_ptr<AgentToolSession> session, bool taskJob)
	{
		agentTools = std::move(session);
		agentTask = taskJob;
	}

	Json McpServer::Initialize(const Json& params)
	{
		const std::string clientName = params.value("clientInfo", Json::object()).value("name", std::string("client"));
		caller.client = "mcp:" + SafeClientName(clientName);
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
			// Hints for the host: it asks the person before a call that is not read-only.
			const bool readOnly = command->tier == CommandTier::Navigate;
			// fetch is area git but talks to the server, so the host is told it reaches the open world.
			tools.push_back({ { "name", command->name }, { "description", command->summary },
				{ "inputSchema", ParameterSchema(command->parameters) },
				{ "annotations", { { "title", command->name }, { "readOnlyHint", readOnly }, { "destructiveHint", !readOnly && command->tier >= CommandTier::Approve },
					{ "idempotentHint", readOnly }, { "openWorldHint", (command->area == "remote" || command->name == "fetch") } } } });
		}
		if (agentTools)
			for (Json& tool : AgentToolsMcpList(agentTask))
				tools.push_back(std::move(tool));
		return { { "tools", std::move(tools) } };
	}

	Json McpServer::CallTool(const Json& params)
	{
		const auto refused = [](const std::string& why)
		{
			return Json{ { "content", Json::array({ { { "type", "text" }, { "text", why } } }) }, { "isError", true } };
		};
		const std::string name = params.value("name", std::string());
		const auto now = std::chrono::steady_clock::now();
		while (!recentCalls.empty() && now - recentCalls.front() >= std::chrono::minutes(1))
			recentCalls.pop_front();
		if (static_cast<int>(recentCalls.size()) >= limits.callsPerMinute)
			return refused("Too many calls: at most " + std::to_string(limits.callsPerMinute) + " a minute. Wait, then go on.");
		recentCalls.push_back(now);
		// Only a call the rate limit let through may start an index refresh: a flood must not.
		if (refresh && std::chrono::steady_clock::now() - lastRefresh >= refreshEvery)
		{
			refresh();
			lastRefresh = std::chrono::steady_clock::now();
		}
		if (agentTools)
		{
			if (const AgentToolSpec* spec = AgentToolFromMcpName(name))
			{
				if (spec->cls == AgentToolClass::Change)
				{
					if (changeCalls >= limits.changeCallsPerSession)
						return refused("This session has made its " + std::to_string(limits.changeCallsPerSession)
							+ " changes. A person can start a new session to allow more.");
					++changeCalls;
				}
				Json reply = AgentToolsMcpCall(*agentTools, *spec, params.value("arguments", Json::object()));
				std::string text = reply["content"][0]["text"].get<std::string>();
				if (text.size() > limits.resultCharacters)
				{
					std::size_t cut = limits.resultCharacters;
					while (cut > 0 && (static_cast<unsigned char>(text[cut]) & 0xC0) == 0x80)
						--cut;
					reply["content"][0]["text"] = text.substr(0, cut) + "\n(cut at " + std::to_string(limits.resultCharacters) + " characters; ask for less)";
				}
				return reply;
			}
		}
		const Command* command = commands.Find(name);
		// A call whose arguments are wrong changes nothing, so it does not use up one of the session's changes.
		Json checkedArguments;
		const bool argumentsFit = (command != nullptr && CheckArguments(*command, params.value("arguments", Json::object()), checkedArguments).empty());
		if (command != nullptr && argumentsFit && command->tier >= CommandTier::Change && command->tier <= caller.maxTier)
		{
			if (changeCalls >= limits.changeCallsPerSession)
				return refused("This session has made its " + std::to_string(limits.changeCallsPerSession)
					+ " changes. A person can start a new session to allow more.");
			++changeCalls;
		}

		const CommandResult result = commands.Run(name, params.value("arguments", Json::object()), caller);
		const bool failed = !result.error.empty();
		std::string text = failed ? result.error : result.text;
		if (text.size() > limits.resultCharacters)
		{
			std::size_t cut = limits.resultCharacters;
			while (cut > 0 && (static_cast<unsigned char>(text[cut]) & 0xC0) == 0x80)
				--cut;   // never in the middle of a UTF-8 character
			text = text.substr(0, cut) + "\n(cut at " + std::to_string(limits.resultCharacters) + " characters; ask for less)";
		}
		return { { "content", Json::array({ { { "type", "text" }, { "text", text } } }) }, { "isError", failed } };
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
			if (line.size() > limits.messageBytes)
			{
				output << Error(Json(), -32600, "Message too large").dump() << '\n' << std::flush;
				continue;
			}
			const Json message = Json::parse(line, nullptr, false);
			const std::optional<Json> reply = message.is_discarded() ? std::optional<Json>(Error(Json(), -32700, "Not valid JSON")) : Handle(message);
			if (reply)
				output << reply->dump(-1, ' ', false, Json::error_handler_t::replace) << '\n' << std::flush;
		}
	}
}

#include "RedSquirrelMcpClient.h"

namespace redsquirrel
{
	bool McpClient::Start(const std::string& command, const std::vector<std::string>& arguments, const std::filesystem::path& folder,
		std::string& error)
	{
		std::scoped_lock lock(mutex);
		if (!process.Start(command, arguments, folder, error))
			return false;
		const Json initialized = Request("initialize", { { "protocolVersion", "2025-06-18" }, { "capabilities", Json::object() },
			{ "clientInfo", { { "name", "RedSquirrel" }, { "version", "1" } } } }, error);
		if (!error.empty())
			return false;
		process.WriteLine(Json{ { "jsonrpc", "2.0" }, { "method", "notifications/initialized" } }.dump());
		const Json listed = Request("tools/list", Json::object(), error);
		if (!error.empty())
			return false;
		tools.clear();
		for (const Json& tool : listed.value("tools", Json::array()))
			if (tool.is_object() && tool.contains("name") && tool["name"].is_string())
				tools.push_back({ tool["name"].get<std::string>(), tool.value("description", ""), tool.value("inputSchema", Json::object()) });
		return true;
	}

	McpCallResult McpClient::Call(const std::string& tool, const Json& arguments)
	{
		std::scoped_lock lock(mutex);
		std::string error;
		const Json result = Request("tools/call", { { "name", tool }, { "arguments", arguments } }, error);
		if (!error.empty())
			return { error, true };
		McpCallResult answer;
		answer.isError = result.value("isError", false);
		for (const Json& part : result.value("content", Json::array()))
			if (part.is_object() && part.value("type", "") == "text")
				answer.text += (answer.text.empty() ? "" : "\n") + part.value("text", "");
		return answer;
	}

	void McpClient::Stop()
	{
		std::scoped_lock lock(mutex);
		process.Stop();
	}

	Json McpClient::Request(const std::string& method, const Json& parameters, std::string& error)
	{
		const int id = nextId++;
		if (!process.WriteLine(Json{ { "jsonrpc", "2.0" }, { "id", id }, { "method", method }, { "params", parameters } }.dump()))
		{
			error = "The server is not running";
			return {};
		}
		const auto deadline = std::chrono::steady_clock::now() + timeout;
		while (std::chrono::steady_clock::now() < deadline)
		{
			const auto left = std::chrono::duration_cast<std::chrono::milliseconds>(deadline - std::chrono::steady_clock::now());
			const std::optional<std::string> line = process.ReadLine(left);
			if (!line)
				break;
			const Json message = Json::parse(*line, nullptr, false);
			if (!message.is_object() || !message.contains("id") || message["id"] != id)
				continue;   // a notification, a log line, or an answer to something else
			if (message.contains("error"))
			{
				const Json& failure = message["error"];
				error = failure.is_object() ? failure.value("message", "the server refused") : "the server refused";
				return {};
			}
			return message.value("result", Json::object());
		}
		error = process.Running() ? "The server did not answer " + method + " in time" : "The server stopped";
		return {};
	}
}

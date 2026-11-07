#pragma once

#include <atomic>
#include <chrono>
#include <filesystem>
#include <mutex>
#include <string>
#include <vector>

#include "RedSquirrelChat.h"
#include "RedSquirrelProcess.h"

namespace redsquirrel
{
	struct McpTool
	{
		std::string name;
		std::string description;
		Json inputSchema;
	};

	struct McpCallResult
	{
		std::string text;    // the text parts of the answer
		bool isError = false;
	};

	// A client of another MCP server over stdio: starts it, lists its tools and calls them. One call at
	// a time (it is a pipe); safe from any thread.
	class McpClient
	{
	public:
		bool Start(const std::string& command, const std::vector<std::string>& arguments, const std::filesystem::path& folder,
			std::string& error);
		const std::vector<McpTool>& Tools() const { return tools; }
		McpCallResult Call(const std::string& tool, const Json& arguments);
		void Stop();

	private:
		// Sends one request and waits for the answer with its id; notifications on the way are skipped.
		Json Request(const std::string& method, const Json& parameters, std::string& error);

		std::mutex mutex;
		ChildProcess process;
		std::vector<McpTool> tools;
		std::atomic<int> nextId{ 1 };
		std::chrono::seconds timeout{ 30 };
	};
}

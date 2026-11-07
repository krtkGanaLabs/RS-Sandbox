#pragma once

#include <chrono>
#include <condition_variable>
#include <deque>
#include <filesystem>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <vector>

namespace redsquirrel
{
	struct ProcessResult
	{
		int exitCode = -1;
		std::string output;   // stdout
		std::string errors;   // stderr, or why the program could not run
		bool timedOut = false;

		bool Succeeded() const { return exitCode == 0 && !timedOut; }
	};

	// Runs a program found on the PATH with these arguments in a folder, hands it the input on
	// stdin and waits for it, at most the timeout (then it is stopped). No shell, no window.
	// Safe on any thread.
	ProcessResult RunProcess(const std::string& program, const std::vector<std::string>& arguments,
		const std::filesystem::path& folder, const std::string& input = {},
		std::chrono::milliseconds timeout = std::chrono::seconds(30));

	// A program that keeps running and talks in lines over stdin and stdout (an MCP server, a model
	// server). stderr goes nowhere, so a chatty program cannot block. Start, WriteLine and Stop one at a
	// time from the owner; ReadLine is safe from any thread. Stop (or the destructor) ends the program.
	class ChildProcess
	{
	public:
		ChildProcess() = default;
		~ChildProcess();
		ChildProcess(const ChildProcess&) = delete;
		ChildProcess& operator=(const ChildProcess&) = delete;

		// mergeErrors: stderr comes with stdout, for programs that report on stderr (llama-server).
		bool Start(const std::string& program, const std::vector<std::string>& arguments, const std::filesystem::path& folder,
			std::string& error, bool mergeErrors = false);
		bool WriteLine(const std::string& line);
		// The next line of output, without its line end; empty when the time is up or the program ended.
		std::optional<std::string> ReadLine(std::chrono::milliseconds timeout);
		bool Running() const;
		void Stop();

	private:
		void ReadOutput();

		mutable std::mutex mutex;
		std::condition_variable lineReady;
		std::deque<std::string> lines;
		bool ended = true;
		std::thread reader;
#ifdef _WIN32
		void* process = nullptr;
		void* input = nullptr;
		void* output = nullptr;
#else
		int processId = -1;
		int input = -1;
		int output = -1;
#endif
	};
}

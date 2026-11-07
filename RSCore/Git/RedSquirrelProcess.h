#pragma once

#include <chrono>
#include <filesystem>
#include <string>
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
}

#pragma once

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <deque>
#include <filesystem>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <utility>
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

	// Scripts policy. While scripts are off, RunProcess and ChildProcess::Start refuse a script interpreter (powershell, pwsh,
	// cmd, wscript, cscript, mshta, bash, sh, wsl) and a .ps1, .cmd, .bat, .vbs, .vbe or .wsf file, and a .cmd or .bat found on
	// the PATH. Programs (.exe) are not scripts. A process starts with scripts allowed so tools and tests that call a shell keep
	// working; the app and rs set it from the Allow scripts setting (default off) when RSCore starts. Any thread.
	bool ScriptsAllowed();
	void SetScriptsAllowed(bool allowed);
	bool IsScriptProgram(const std::string& program);

	// Runs a program found on the PATH with these arguments in a folder, hands it the input on
	// stdin and waits for it, at most the timeout (then it is stopped). No shell, no window.
	// Safe on any thread.
	// environment: variables set (or replaced) for the program only, e.g. LC_ALL=C so git's messages are not translated.
	// cancel: polled while waiting; once it is true the program and its children are killed and the call returns at once.
	using ProcessEnvironment = std::vector<std::pair<std::string, std::string>>;
	ProcessResult RunProcess(const std::string& program, const std::vector<std::string>& arguments,
		const std::filesystem::path& folder, const std::string& input = {},
		std::chrono::milliseconds timeout = std::chrono::seconds(30), const ProcessEnvironment& environment = {},
		const std::atomic<bool>* cancel = nullptr);

	// How many programs RunProcess has started in this process so far (refused ones are not counted). A run reads it before and after
	// to log how many it made; programs other threads start meanwhile count too. Any thread.
	std::size_t ProcessStartCount();

	// Closing the app: every RunProcess that runs is killed with its children and returns at once (exitCode -1, errors "stopped: the
	// app is closing"), and every later one is refused with a log line. Any thread. The Resume form is for tests only.
	void StopAllProcesses();
	void ResumeProcessesForTests();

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
			std::string& error, bool mergeErrors = false, const ProcessEnvironment& environment = {});
		bool WriteLine(const std::string& line);
		// The next line of output, without its line end; empty when the time is up or the program ended.
		std::optional<std::string> ReadLine(std::chrono::milliseconds timeout);
		bool Running() const;
		// Before Start: keep a '\r' that ends a line (for binary output such as git cat-file); the default drops it.
		void KeepCarriageReturns(bool keep) { keepCarriageReturns = keep; }
		void Stop();
		// After Stop: the exit code of a program that ended by itself (-1 when it was stopped or never ran).
		int ExitCode() const { return exitCode; }

	private:
		bool StartPlatform(const std::string& program, const std::vector<std::string>& arguments, const std::filesystem::path& folder,
			std::string& error, bool mergeErrors, const ProcessEnvironment& environment);
		void ReadOutput();

		mutable std::mutex mutex;
		std::condition_variable lineReady;
		std::deque<std::string> lines;
		bool ended = true;
		bool keepCarriageReturns = false;
		int exitCode = -1;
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

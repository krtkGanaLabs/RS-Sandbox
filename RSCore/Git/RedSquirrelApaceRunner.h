#pragma once

#include <atomic>
#include <chrono>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "RedSquirrelProcess.h"

namespace redsquirrel
{
	// Starts and stops the one APACE program (an .exe) that Settings > Run APACE names. Nothing else can be started
	// through it: the path must be an absolute path to an existing .exe file that is not a script interpreter, it is
	// started as it is (no arguments, no shell, no window) in its own folder, and its output (stdout and stderr together)
	// is kept as a short tail for a log view.
	//
	// Threading: Check and Run touch the disk, so they run off the UI thread (UiBackground). A supervising thread of the
	// runner owns the process and its pipes; Stop only raises a flag. State is a cheap copy, safe from any thread, and is
	// what the UI draws.
	class ApaceRunner
	{
	public:
		enum class Phase { Idle, Starting, Running, Exited, Stopped, Failed };

		struct Snapshot
		{
			Phase phase = Phase::Idle;
			int exitCode = -1;                 // of a program that ended by itself (Exited)
			std::string program;
			std::string message;               // why it did not start, or a line about how it ended
			std::vector<std::string> tail;     // the last lines of output, oldest first
			unsigned long long revision = 0;   // grows with every change, so a view knows when to redraw
		};

		static constexpr std::size_t kTailLines = 200;
		static constexpr std::size_t kLineBytes = 2000;

		ApaceRunner() = default;
		~ApaceRunner();
		ApaceRunner(const ApaceRunner&) = delete;
		ApaceRunner& operator=(const ApaceRunner&) = delete;

		// Empty when the path may be run, otherwise the reason. Reads the disk.
		static std::string Check(const std::string& program);

		// Checks the path and starts the program on the runner's own thread; false (with the reason in error) when the
		// path is refused or a run is already going. The program may still fail to start: then the phase becomes Failed.
		bool Run(const std::string& program, std::string& error);

		// Ends the program (it gets a moment to end by itself, then it is terminated). Returns at once.
		void Stop();

		Snapshot State() const;
		unsigned long long Revision() const;   // State().revision without the copy, for a view that redraws only on a change
		bool Active() const;   // Starting or Running

		// Tests and exit: waits until the supervising thread has finished, at most this long.
		bool WaitUntilDone(std::chrono::milliseconds timeout) const;

	private:
		void Supervise(std::string program);
		void Append(const std::string& line);
		void Finish(Phase phase, int exitCode, const std::string& message);

		mutable std::mutex mutex;
		Snapshot snapshot;
		std::thread supervisor;
		std::atomic<bool> stopRequested{ false };
		std::chrono::steady_clock::time_point runStarted;   // for the action log entry that ends the run
	};
}

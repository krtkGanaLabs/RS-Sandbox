#pragma once

#include <filesystem>
#include <functional>
#include <string_view>

namespace redsquirrel
{
	enum class LogLevel { Debug, Info, Warning, Error };

	using LogSink = std::function<void(LogLevel level, std::string_view message)>;

	// Standalone writes to stderr; the APACE plugin forwards to its Logger. Any thread.
	void SetLogSink(LogSink sink);
	// Log() only queues the line (a short lock); one writer thread hands the lines to the sink and the tap, so a slow
	// sink never holds up the caller. Lines keep their order; past 4096 waiting lines the oldest are dropped (and counted).
	void Log(LogLevel level, std::string_view message);

	// Returns once every line logged before the call has reached the sink and the tap. Call it before reading the log
	// back (a file, a custom sink) and before the program ends.
	void LogFlush();

	// Drains the queue and stops the writer thread; later lines are written by the calling thread. Runs by itself at exit.
	void LogShutdown();

	// A second listener beside the sink (GEAR Record copies the app's lines into the walk). Called from the log's writer
	// thread, one line at a time, in order: it must be quick and never log. SetLogTap returns once no call is in flight. An empty function removes it.
	void SetLogTap(LogSink tap);

	// The standalone app has no console: everything goes to this file, one timestamped line each. A file over
	// 5 MB at start moves to <name>.old first, so the log never grows without end.
	void LogToFile(const std::filesystem::path& file);
}

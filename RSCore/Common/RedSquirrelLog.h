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
	void Log(LogLevel level, std::string_view message);

	// A second listener beside the sink (GEAR Record copies the app's lines into the walk). Called from whatever thread
	// logs, under the log's lock: it must be quick and never log. An empty function removes it.
	void SetLogTap(LogSink tap);

	// The standalone app has no console: everything goes to this file, one timestamped line each. A file over
	// 5 MB at start moves to <name>.old first, so the log never grows without end.
	void LogToFile(const std::filesystem::path& file);
}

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

	// The standalone app has no console: everything goes to this file, one timestamped line each. A file over
	// 5 MB at start moves to <name>.old first, so the log never grows without end.
	void LogToFile(const std::filesystem::path& file);
}

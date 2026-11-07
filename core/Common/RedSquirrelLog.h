#pragma once

#include <functional>
#include <string_view>

namespace redsquirrel
{
	enum class LogLevel { Debug, Info, Warning, Error };

	using LogSink = std::function<void(LogLevel level, std::string_view message)>;

	// Standalone writes to stderr; the APACE plugin forwards to its Logger. Any thread.
	void SetLogSink(LogSink sink);
	void Log(LogLevel level, std::string_view message);
}

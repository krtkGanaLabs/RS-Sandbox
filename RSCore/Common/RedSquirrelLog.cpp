#include "RedSquirrelLog.h"

#include <iostream>
#include <mutex>

namespace redsquirrel
{
	namespace
	{
		struct LogState
		{
			std::mutex mutex;
			LogSink sink;
		};

		LogState& State()
		{
			static LogState state;
			return state;
		}

		const char* LevelName(LogLevel level)
		{
			switch (level)
			{
			case LogLevel::Debug: return "DEBUG";
			case LogLevel::Info: return "INFO";
			case LogLevel::Warning: return "WARN";
			case LogLevel::Error: return "ERROR";
			}
			return "INFO";
		}
	}

	void SetLogSink(LogSink sink)
	{
		std::lock_guard<std::mutex> lock(State().mutex);
		State().sink = std::move(sink);
	}

	void Log(LogLevel level, std::string_view message)
	{
		std::lock_guard<std::mutex> lock(State().mutex);
		if (State().sink)
			State().sink(level, message);
		else
			std::cerr << "[RedSquirrel] " << LevelName(level) << ": " << message << '\n';
	}
}

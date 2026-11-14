#include "RedSquirrelLog.h"

#include <chrono>
#include <ctime>
#include <fstream>
#include <iostream>
#include <memory>
#include <mutex>

namespace redsquirrel
{
	namespace
	{
		struct LogState
		{
			std::mutex mutex;
			LogSink sink;
			LogSink tap;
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

	void SetLogTap(LogSink tap)
	{
		std::lock_guard<std::mutex> lock(State().mutex);
		State().tap = std::move(tap);
	}

	void LogToFile(const std::filesystem::path& file)
	{
		std::error_code error;
		std::filesystem::create_directories(file.parent_path(), error);
		if (std::filesystem::exists(file, error) && std::filesystem::file_size(file, error) > 5u * 1024u * 1024u)
			std::filesystem::rename(file, std::filesystem::path(file).concat(".old"), error);
		auto stream = std::make_shared<std::ofstream>(file, std::ios::app);
		SetLogSink([stream](LogLevel level, std::string_view message)
		{
			const std::time_t now = std::chrono::system_clock::to_time_t(std::chrono::system_clock::now());
			std::tm local{};
#ifdef _WIN32
			localtime_s(&local, &now);
#else
			localtime_r(&now, &local);
#endif
			char stamp[32];
			std::strftime(stamp, sizeof(stamp), "%Y-%m-%d %H:%M:%S", &local);
			*stream << stamp << ' ' << LevelName(level) << ' ' << message << '\n';
			stream->flush();   // a crash or a forced stop must not lose the last lines
		});
	}

	void Log(LogLevel level, std::string_view message)
	{
		std::lock_guard<std::mutex> lock(State().mutex);
		if (State().sink)
			State().sink(level, message);
		else
			std::cerr << "[RedSquirrel] " << LevelName(level) << ": " << message << '\n';
		if (State().tap)
			State().tap(level, message);
	}
}

#pragma once

// Usage:
//   RedSquirrelLogger::Init({ logFolder });
//   REDSQUIRREL_LOG_INFO("indexed ", fileCount, " files");
//   RedSquirrelLogger::Shutdown();
// Messages logged before Init() are kept and written once the file opens.

#include <cstdint>
#include <sstream>
#include <string>
#include <vector>

#include "RedSquirrelLogFileWriter.h"
#include "RedSquirrelLogMessage.h"

namespace redsquirrel
{
	class RedSquirrelLogger
	{
	public:
		static constexpr size_t HistoryCapacity = 10000;

		static void Init(const LogFileOptions& options);
		static void Shutdown();

		static void SetMinimumLevel(LogLevel level);
		static LogLevel MinimumLevel();

		static void Write(LogLevel level, std::string text);

		template <typename... Parts>
		static void Log(LogLevel level, const char* caller, const Parts&... parts)
		{
			if (level < MinimumLevel())
				return;
			std::ostringstream text;
			text << caller << "(): ";
			(text << ... << parts);
			Write(level, text.str());
		}

		static std::vector<RedSquirrelLogMessage> Snapshot(size_t maxCount = HistoryCapacity);
		static uint64_t Sequence();
		static void ClearHistory();
		static std::string FilePath();
	};
}

#define REDSQUIRREL_LOG_DEBUG(...) ::redsquirrel::RedSquirrelLogger::Log(::redsquirrel::LogLevel::Debug, __func__, __VA_ARGS__)
#define REDSQUIRREL_LOG_INFO(...)  ::redsquirrel::RedSquirrelLogger::Log(::redsquirrel::LogLevel::Info, __func__, __VA_ARGS__)
#define REDSQUIRREL_LOG_WARN(...)  ::redsquirrel::RedSquirrelLogger::Log(::redsquirrel::LogLevel::Warning, __func__, __VA_ARGS__)
#define REDSQUIRREL_LOG_ERROR(...) ::redsquirrel::RedSquirrelLogger::Log(::redsquirrel::LogLevel::Error, __func__, __VA_ARGS__)

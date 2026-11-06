#pragma once

// Process-wide logger, based on the GEAR logger.
//
//   Logger::Init({ logFolder });            // once, at startup, after the paths are known
//   LOG_INFO("indexed ", fileCount, " files");
//   Logger::Shutdown();                     // once, before exit; flushes the file
//
// Messages logged before Init() are kept in the history and written to the file
// as soon as it opens, so nothing from early startup is lost. Logging is safe from
// any thread and never blocks on disk.

#include <cstdint>
#include <sstream>
#include <string>
#include <string_view>
#include <vector>

#include "LogFileWriter.h"
#include "LogMessage.h"

class Logger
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

	// For the GUI: a copy of the newest messages, oldest first.
	static std::vector<LogMessage> Snapshot(size_t maxCount = HistoryCapacity);
	static uint64_t Sequence();
	static void ClearHistory();

	// Empty until Init() has opened a file.
	static std::string FilePath();
};

#define LOG_DEBUG(...) Logger::Log(LogLevel::Debug, __func__, __VA_ARGS__)
#define LOG_INFO(...)  Logger::Log(LogLevel::Info, __func__, __VA_ARGS__)
#define LOG_WARN(...)  Logger::Log(LogLevel::Warning, __func__, __VA_ARGS__)
#define LOG_ERROR(...) Logger::Log(LogLevel::Error, __func__, __VA_ARGS__)

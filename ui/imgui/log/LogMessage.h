#pragma once

// One log entry. Based on the GEAR logger: minimal data, formatted only when written.

#include <chrono>
#include <cstdio>
#include <ctime>
#include <string>

enum class LogLevel
{
	Debug,
	Info,
	Warning,
	Error
};

struct LogMessage
{
	LogLevel level = LogLevel::Info;
	std::chrono::system_clock::time_point timestamp = std::chrono::system_clock::now();
	std::string text;

	LogMessage() = default;
	LogMessage(LogLevel messageLevel, std::string messageText)
		: level(messageLevel), timestamp(std::chrono::system_clock::now()), text(std::move(messageText))
	{
	}

	const char* LevelName() const
	{
		switch (level)
		{
		case LogLevel::Debug:   return "DEBUG";
		case LogLevel::Info:    return "INFO";
		case LogLevel::Warning: return "WARN";
		case LogLevel::Error:   return "ERROR";
		}
		return "UNKNOWN";
	}

	// "2026-11-06 19:58:01.123" into a caller-provided buffer; no allocation.
	void FormatTimestamp(char* out, size_t outSize) const
	{
		const auto millis = std::chrono::duration_cast<std::chrono::milliseconds>(
			timestamp.time_since_epoch()).count() % 1000;
		const std::time_t seconds = std::chrono::system_clock::to_time_t(timestamp);
		std::tm local{};
#ifdef _WIN32
		localtime_s(&local, &seconds);
#else
		localtime_r(&seconds, &local);
#endif
		char date[32];
		std::strftime(date, sizeof(date), "%Y-%m-%d %H:%M:%S", &local);
		std::snprintf(out, outSize, "%s.%03lld", date, static_cast<long long>(millis));
	}

	std::string ToFileLine() const
	{
		char time[40];
		FormatTimestamp(time, sizeof(time));
		std::string line;
		line.reserve(text.size() + 48);
		line.append(time).append(" [").append(LevelName()).append("] ").append(text);
		return line;
	}
};

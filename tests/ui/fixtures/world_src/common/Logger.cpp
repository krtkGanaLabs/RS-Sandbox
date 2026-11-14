#include "Logger.h"

namespace mach
{
// Messages below the level are dropped.
void Logger::SetLevel(int level)
{
	mLevel = level;
}

// Stores one line of the log.
void Logger::Write(int level, const std::string& text)
{
	if (level < mLevel)
		return;
	const std::lock_guard<std::mutex> lock(mGuard);
	mLines.push_back(text);
}

// Shortcut for a normal message.
void Logger::Info(const std::string& text)
{
	Write(1, text);
}

// Shortcut for an error message.
void Logger::Error(const std::string& text)
{
	Write(3, "error: " + text);
}

// Number of stored lines.
std::size_t Logger::Count() const
{
	const std::lock_guard<std::mutex> lock(mGuard);
	return mLines.size();
}

// Drops all stored lines.
void Logger::Clear()
{
	const std::lock_guard<std::mutex> lock(mGuard);
	mLines.clear();
}
}

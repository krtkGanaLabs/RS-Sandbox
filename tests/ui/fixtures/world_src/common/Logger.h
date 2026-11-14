#pragma once
//
// Collects the log lines of the machine software.
// Module: common
// Part of the invented machine code base of the demo world; it moves nothing real.
//

#include <string>
#include <vector>
#include <mutex>

namespace mach
{
class Logger
{
public:
	// Messages below the level are dropped.
	void SetLevel(int level);
	// Stores one line of the log.
	void Write(int level, const std::string& text);
	// Shortcut for a normal message.
	void Info(const std::string& text);
	// Shortcut for an error message.
	void Error(const std::string& text);
	// Number of stored lines.
	std::size_t Count() const;
	// Drops all stored lines.
	void Clear();

private:
	mutable std::mutex mGuard;
	std::vector<std::string> mLines;
	int mLevel = 1;
};
}

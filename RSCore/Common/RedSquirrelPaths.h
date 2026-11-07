#pragma once

#include <filesystem>
#include <string>
#include <string_view>

namespace redsquirrel
{
	// Paths are stored and passed around as UTF-8 with "/". These two are the only crossings,
	// so names with umlauts survive on Windows, where the narrow path functions use the ANSI code page.
	std::string ToUtf8(const std::filesystem::path& path);
	std::filesystem::path FromUtf8(std::string_view text);

	// Per user, outside any repository or APACE workspace: %LOCALAPPDATA%\RedSquirrel on Windows,
	// $XDG_DATA_HOME/RedSquirrel or ~/.local/share/RedSquirrel elsewhere.
	std::filesystem::path DefaultDataFolder();
}

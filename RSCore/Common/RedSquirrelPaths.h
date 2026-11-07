#pragma once

#include <filesystem>
#include <optional>
#include <string>
#include <string_view>

namespace redsquirrel
{
	// Paths are stored and passed around as UTF-8 with "/". These two are the only crossings,
	// so names with umlauts survive on Windows, where the narrow path functions use the ANSI code page.
	std::string ToUtf8(const std::filesystem::path& path);
	std::filesystem::path FromUtf8(std::string_view text);

	// The file a repository-relative path names, or nothing when it would leave the root ("..",
	// absolute or drive paths). The model chooses paths, so every read checks this again.
	std::optional<std::filesystem::path> InsideRoot(const std::filesystem::path& root, std::string_view relPath);

	// Per user, outside any repository or APACE workspace: %LOCALAPPDATA%\RedSquirrel on Windows,
	// $XDG_DATA_HOME/RedSquirrel or ~/.local/share/RedSquirrel elsewhere.
	std::filesystem::path DefaultDataFolder();
}

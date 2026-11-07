#pragma once

#include <filesystem>
#include <string>

namespace redsquirrel
{
	// Where files for sharing go (Documents/RedSquirrel/Share): a review or a picture the person drags
	// into Copilot, Teams, SharePoint or a pull request. Created when missing.
	std::filesystem::path ShareFolder();

	// Opens a file or folder the way the system would on a double click (browser, Explorer, Finder).
	bool OpenWithSystem(const std::filesystem::path& target, std::string& error);

	// Letters, digits, '-' and '_' only, so any name becomes a file name: "Axis::Home" -> "Axis_Home".
	std::string FileNamePart(const std::string& text);
}

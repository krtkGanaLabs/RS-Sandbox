#pragma once

#include <optional>
#include <string>

namespace redsquirrel
{
	// The system's folder picker (Windows: the Explorer "Select Folder" dialog), modal over the app window.
	// The chosen folder in UTF-8, or nothing when cancelled or when the platform has no picker.
	bool HasFolderPicker();
	std::optional<std::string> PickFolder(const std::string& title);
}

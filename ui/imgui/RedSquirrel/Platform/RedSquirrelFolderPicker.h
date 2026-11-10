#pragma once

#include <optional>
#include <string>

namespace redsquirrel
{
	// The system's folder picker (Windows: the Explorer "Select Folder" dialog), modal over the app window.
	// The chosen folder in UTF-8, or nothing when cancelled or when the platform has no picker.
	bool HasFolderPicker();
	// Scripts (RedSquirrelApp --script) turn the system picker off: a modal dialog would stop the frames. The app's own
	// folder field opens instead.
	void AllowFolderPicker(bool allowed);
	std::optional<std::string> PickFolder(const std::string& title);
}

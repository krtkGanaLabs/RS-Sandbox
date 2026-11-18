#pragma once

#include <string>

namespace redsquirrel
{
	// The "Build features" block IT can read: each build option and its value in this build, the runtime mode, Allow scripts and the
	// listening ports. One source for `rs about` and Settings > About, so the two can never disagree.
	// runtimeMode is "Offline" or "Connected" (the CLI is always "Offline"). Plain text, one fact per line, no trailing newline.
	std::string BuildFeaturesText(const std::string& runtimeMode, bool scriptsAllowed);
}

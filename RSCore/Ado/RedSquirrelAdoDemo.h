#pragma once

// Recorded Azure DevOps replies for tests, the tour and trying the views without a network: the shape of real replies
// (only the fields the parsers read) with invented people, organisation, ids and texts. Compiled in only with the
// CMake option REDSQUIRREL_DEMO_DATA (on for development, off for packages that leave the team).

#include <filesystem>
#include <string>

#include "RedSquirrelAdo.h"

namespace redsquirrel::ado
{
	AdoTarget DemoTarget();          // Contoso-DevOps / Demo / Demo
	AdoFetch DemoFetch();            // answers SyncOnce's addresses for DemoTarget; 404 for anything else
	AdoSnapshot DemoSnapshot();      // SyncOnce over DemoFetch

	// The file that holds the recorded reply of a URL: the last two parts of its path, made readable and cut to 40 characters, "-" and
	// 12 hex digits of a 64-bit FNV-1a hash of the whole URL (at most 53 characters, so paths stay short on Windows).
	// .../_apis/git/repositories/Demo/pullRequests/2101/threads?api-version=7.1  ->  2101_threads-0123456789ab
	std::string RecordedFileName(const std::string& url);
	// Replies read from files in a folder, one file per URL (RecordedFileName); 404 for a URL with no file. For tests and
	// click scripts that need a world of their own (the setting ado_replay_folder); nothing is cached, so files may change.
	AdoFetch RecordedFetch(const std::filesystem::path& folder);
}

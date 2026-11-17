#pragma once

#include <filesystem>
#include <functional>
#include <string>

// Test fixtures built once per process and copied afterwards. Building a git repository from scratch costs a process
// spawn per git command (50-100 ms each on Windows); copying a small folder tree costs a few milliseconds.
namespace redsquirrel::testing_support
{
	// A key for the cache from the text the build depends on (a script's contents, the parameters).
	std::string FixtureKeyOf(const std::string& dependsOn);

	// The first call for a key in this process runs `build` on <TEMP>/rs-fixture-cache/<process>/<key>/ (under a mutex, with a
	// "complete" marker so a build that threw is run again). Every call then copies that tree, .git folders included, into
	// `destination`, and rewrites the template's absolute path inside every .git/config (a clone's remote) to the destination's.
	// Whatever `build` writes must be self-contained under the folder it is given, and must not leave git worktrees behind.
	// Returns the destination.
	std::filesystem::path FixtureCopy(const std::string& key, const std::function<void(const std::filesystem::path&)>& build,
		const std::filesystem::path& destination);

	// A fixture made by `bash <script> <folder>` (tests/ui/fixtures/focus_repo.sh and its kind): run once per process for the script's
	// contents, then copied into `destination`. False when bash is missing or the script fails.
	bool FixtureFromBashScript(const std::filesystem::path& script, const std::filesystem::path& destination);
}

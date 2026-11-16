#pragma once

// The seeded failed night of the click script tests/ui/triage.rsui (do "agent.stub_nightly_fail") and of the tests: five Nightly reports, oldest first, the
// newest failed with 4 failed tests = 2 of one signature (the same test in two suites), 1 other and 1 known flaky. The commits are the caller's (the focus
// fixture's branches, or any two strings for a test). Plan: docs/plans/triage.md.

#include <filesystem>
#include <map>
#include <string>
#include <vector>

#include "RedSquirrelNightly.h"

namespace redsquirrel
{
	struct TriageDemoCommits
	{
		std::string green;     // the commit of the four older reports
		std::string failed;    // the commit of the newest report
	};

	struct TriageDemoReport
	{
		NightlyReport report;                              // seq and folder are given when it is saved
		std::map<std::string, std::string> files;          // relative path -> text (suite logs, a placeholder screenshot)
	};

	// Oldest first: 2026-11-12 Passed, 11-13 Failed (Io.ReadsBackSmall), 11-14 Passed, 11-15 Passed, 11-16 Failed.
	std::vector<TriageDemoReport> TriageDemoReports(const TriageDemoCommits& commits);
	// Writes their files into <storeRoot>/<folder> and saves each report with the store (clears nothing). "" or why not.
	std::string TriageWriteDemoReports(const std::filesystem::path& storeRoot, const TriageDemoCommits& commits);
}

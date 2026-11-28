#pragma once
#include <functional>
#include <string>
#include <vector>

#include "RedSquirrelStaticChecks.h"

namespace redsquirrel
{
	// Findings the team decided to live with, kept in the repository at .redsquirrel/analysis-suppressions.json so they
	// travel through git and every PC hides the same ones. Inline suppressions stay the tools' own (// NOLINT for
	// clang-tidy, #pragma warning(suppress: 6011) for MSVC); this file is for the rest, with a reason each.
	//   { "version": 1, "suppressions": [ { "check": "msvc:C6011", "path": "src/legacy/*", "reason": "...", "by": "...", "added": "2026-11-13" } ] }
	struct AnalysisSuppression
	{
		std::string check;    // a finding's check id ("msvc:C26495", "clang-tidy:bugprone-branch-clone"); "*" after a prefix matches all of it ("cppcheck:*")
		std::string path;     // relative path or glob with * and ** ('/' separators); empty: every path
		int line = 0;         // 0: any line
		std::string reason;   // required: why the team lives with it
		std::string by;
		std::string added;    // yyyy-mm-dd
	};

	struct AnalysisSuppressions
	{
		std::vector<AnalysisSuppression> entries;
		std::vector<std::string> warnings;   // bad entries skipped (no check, no reason), unreadable file
	};

	std::string AnalysisSuppressionsPath(const std::string& root);   // root/.redsquirrel/analysis-suppressions.json
	AnalysisSuppressions ReadAnalysisSuppressions(const std::string& root);
	AnalysisSuppressions ParseAnalysisSuppressions(const std::string& jsonText);
	std::string AnalysisSuppressionsJson(const AnalysisSuppressions& suppressions);
	// Adds one (an existing entry for the same check, path and line is replaced) and writes the file; false when writing failed.
	bool AddAnalysisSuppression(const std::string& root, const AnalysisSuppression& suppression, std::string& error);
	// The same on the background pool, for the UI: done(saved, error) runs on a pool thread once the file is written.
	void AddAnalysisSuppressionAsync(const std::string& root, const AnalysisSuppression& suppression, std::function<void(bool, const std::string&)> done);
	bool SuppressionMatches(const AnalysisSuppression& suppression, const StaticFinding& finding);
	// Splits findings into kept ones and suppressed ones (in order); suppressedOut may be null.
	std::vector<StaticFinding> ApplyAnalysisSuppressions(const AnalysisSuppressions& suppressions, const std::vector<StaticFinding>& findings,
		std::vector<StaticFinding>* suppressedOut);
}

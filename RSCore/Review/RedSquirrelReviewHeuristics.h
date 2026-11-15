#pragma once

// The small extra rules of the PR review job (Phase 3, step 4). Each one is a pure function over the lines and functions a branch changed: no
// files, no git, no index, no model, so each can be tested with a few lines of text. Their findings have the rule id h-..., the source
// "rules" and the confidence "medium". Plan: docs/plans/prreview.md.
//   h-naming-local               a local variable with an underscore inside its name in a changed function
//   h-raw-new                    new / delete / malloc / free in a changed function
//   h-no-test                    a new or changed function that no test calls (severity note)
//   h-callers-changed-signature  a changed signature whose callers were not changed in the same branch

#include <map>
#include <set>
#include <string>
#include <vector>

#include "RedSquirrelReviewFindings.h"

namespace redsquirrel
{
	struct ReviewFunctionSpan
	{
		std::string name;            // Start
		std::string qualifiedName;   // Watcher::Start
		int startLine = 0;           // 1-based, the line of the signature
		int endLine = 0;
		bool isNew = false;          // every line of it came with the branch
		bool signatureChanged = false;
	};

	// One file at the head side, as far as it was read: the lines of the changed functions are enough.
	struct ReviewFileInput
	{
		std::string path;
		std::map<int, std::string> lines;      // line number -> text as written
		std::set<int> changedLines;            // the lines the branch added
		std::vector<ReviewFunctionSpan> functions;   // the changed functions of this file
	};

	std::vector<ReviewFinding> HeuristicNamingLocal(const ReviewFileInput& file);
	std::vector<ReviewFinding> HeuristicRawNew(const ReviewFileInput& file);

	struct ReviewUseCaller
	{
		std::string name;
		std::string path;
		int line = 0;
		bool isTest = false;      // the caller is a test (a test file or a TEST macro)
		bool changedToo = false;  // the caller's line is part of the same branch
	};

	struct ReviewFunctionUse
	{
		std::string path;
		ReviewFunctionSpan function;
		std::vector<ReviewUseCaller> callers;
		int testsReaching = 0;    // tests that reach it through one more caller
		bool inTestFile = false;
	};

	// flagged: "<path>|<qualified name>" of the functions that already carry another finding (one note per function, and none where a warning stands).
	std::vector<ReviewFinding> HeuristicNoTest(const std::vector<ReviewFunctionUse>& uses, const std::set<std::string>& flagged);
	std::vector<ReviewFinding> HeuristicChangedSignature(const std::vector<ReviewFunctionUse>& uses);

	// The line without comments, string and character literals (kept as "" and ''), so a word in them is not code. inBlockComment carries over lines.
	std::string ReviewCodeOnly(const std::string& line, bool& inBlockComment);
	// The functions of a file that the branch changed: the ones with an added line inside; isNew when all their lines are added. removedLines are the
	// old side's removed lines of the file, used to see a changed signature (the same name( on a removed line while the signature line was added).
	std::vector<ReviewFunctionSpan> ReviewChangedFunctions(const std::vector<ReviewFunctionSpan>& allFunctions, const std::set<int>& changedLines,
		const std::vector<std::string>& removedLines, const std::map<int, std::string>& signatureLines);
	std::string ReviewFunctionKey(const std::string& path, const std::string& qualifiedName);
}

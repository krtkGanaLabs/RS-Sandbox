#pragma once

#include <functional>
#include <string>

#include "RedSquirrelChat.h"
#include "RedSquirrelTheme.h"

struct ImFont;

namespace redsquirrel
{
	// The PR review's change set (rs-changeset/1, from review data or change_set), drawn as widgets.
	// openName opens a symbol's Atlas page; it may be empty.
	using OpenSymbol = std::function<void(const std::string& qualifiedName)>;

	// One card per changed symbol: a change chip, the name, file:line, callers, and the signatures before and after.
	// Cards sit side by side and wrap; returns the symbol clicked, else empty.
	std::string DrawChangeCards(const RedSquirrelTheme& theme, const Json& changeSet, ImFont* codeFont, const OpenSymbol& openName);

	// The change set's own checks (watch, thread, info), as rows like the review's checks. Draws nothing without checks.
	void DrawChangeChecks(const RedSquirrelTheme& theme, const Json& changeSet, ImFont* codeFont);

	// The tests at the top of the changed symbols' caller paths, most symbols first: what to run before merging.
	void DrawTestsToRun(const RedSquirrelTheme& theme, const Json& changeSet, ImFont* codeFont, const OpenSymbol& openName);

	// The latest TestBench "windows-check" run for the branch's commit (rs-testrun/1): status, counts, time and
	// each failure with its reason, like a pipeline's JUnit summary. "Not run for this commit" when null.
	void DrawWindowsCheck(const RedSquirrelTheme& theme, const Json& run);
}

#pragma once

#include "RedSquirrelNightlyReal.h"

namespace redsquirrel
{
	// The Static analysis step of the real Nightly check: the same checks as Tests > Static with the Branch scope (the C and C++ files the
	// branch changed against its base, the team's rules of the repository, findings on the changed lines only). The findings go to
	// logs/static.md; the step fails when one of them is an error, and says how many warnings and notes there were. Skipped, with the
	// reason, when the folder is not a git repository or the branch has no base to compare with. Runs in the calling task (Background lane).
	NightlyStepRun MakeNightlyStaticStep(const NightlyConfig& config);
}

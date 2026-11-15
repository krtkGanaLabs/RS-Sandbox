#pragma once

#include <functional>

#include "RedSquirrelNightly.h"

namespace redsquirrel
{
	// The demo suite set of the Nightly acceptance walk (tests/ui/nightly.rsui): five stub suites, no build and no APACE.
	//   stub-core    all pass                      stub-static, stub-merge   all pass
	//   stub-ui      StubUi.SavesLayout always fails
	//   stub-io      StubIo.ReadsBackSmall fails the first time and passes on the rerun (flaky)
	// secondsPerSuite is read when each suite runs (the walk's fast and slow modes); each suite sleeps that long in slices and
	// stops early when cancelled. Every call gives a fresh set, so the flaky test is flaky again on every run.
	NightlyPlan NightlyDemoPlan(std::function<double()> secondsPerSuite);
}

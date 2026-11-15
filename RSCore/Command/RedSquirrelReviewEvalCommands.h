#pragma once

#include <filesystem>

#include "RedSquirrelCommandRegistry.h"

namespace redsquirrel
{
	// review_eval (area "review", Navigate: it reads, it never changes your folder): the PR review evaluation set (tests/eval/reviews.json) run against
	// this repository on the rules, one detached checkout per case, scored as found / missed / invented and compared with the last saved run.
	// `rs review-eval` is the same command. The run is saved under <data>/revieweval. Plan: docs/plans/prreview.md.
	void AddReviewEvalCommands(CommandRegistry& registry, std::filesystem::path root, std::filesystem::path dataFolder);
}

#pragma once

#include <filesystem>
#include <string>

#include "RedSquirrelReviewJob.h"
#include "RedSquirrelTheme.h"
#include "GUI_RedSquirrelUiCall.h"

namespace redsquirrel
{
	// Tests > Review eval (Phase 3 step 4): the known review cases scored (found / missed / invented / time per case), the score line and "vs last
	// run". The run goes through ReviewEvalService on the Background lane; a frame only reads what it left behind. Plan: docs/plans/prreview.md.

	// The explain step of the local slot: one finding's reason and order from the local model. An error (the model is off) keeps the rule text.
	ReviewExplainFn ReviewLocalExplain();
	// "rules" or "local": the review_source setting (rules when empty or unknown).
	std::string ReviewSourceSetting();
	// Starts the evaluation of the shipped cases on this repository. Returns "" or why not.
	std::string ReviewEvalStart(const std::filesystem::path& repoRoot, const std::string& source);
	// The page. repoRoot empty: no repository is open, so the button is disabled with the reason.
	void ReviewEvalDraw(const RedSquirrelTheme& theme, const std::filesystem::path& repoRoot, const UiCall& uiCall);
}

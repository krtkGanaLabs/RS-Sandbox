#pragma once

#include <memory>

#include "RedSquirrelFlowGraph.h"

namespace redsquirrel
{
	// The flows the chat offers before a team adds its own. Built in code so they always exist; the
	// flow editor saves a changed copy as XML.

	// Ask: one agent with the read-only code tools answers the question.
	std::unique_ptr<FlowGraph> MakeAskFlow(const FlowRegistry& registry);

	// Build: an agent writes a plan, a person approves it (or rejects it with a note, and the plan is
	// written again), a second agent writes the change as a unified diff, and a person approves that.
	// Applying the approved diff to the files comes with the git tools.
	std::unique_ptr<FlowGraph> MakeBuildFlow(const FlowRegistry& registry);
	// Review: reads a branch with review_changes (no model), then a strong model writes the review page.
	std::unique_ptr<FlowGraph> MakeReviewFlow(const FlowRegistry& registry);

	// Review, offline: review_changes writes the page itself (diff, checks, callers, diagrams); no model.
	inline constexpr const char* kReviewPageFlowName = "Review page";
	std::unique_ptr<FlowGraph> MakeReviewPageFlow(const FlowRegistry& registry);

	// Replay branch onto the latest master (Git, changes): guided, or with the repository's replay setup.
	inline constexpr const char* kReplayGuidedFlowName = "Replay branch (guided)";
	inline constexpr const char* kReplayWithSetupFlowName = "Replay branch (with setup)";

	// Every built-in flow, each filed in a section of the flow picker: the four above with a model or for reviews,
	// and ready-made flows that run without a model, built from Tool, Value, Approval and Subflow steps:
	// Git, reads and fetch (pull request review, branches, what changed, the working copy, getting up to date),
	// Git, changes (a local review branch for a pull request, after an approval), Search (text only, names,
	// meaning only, and all of them together), Atlas and wiki, Memory, Set up (flows made of other flows) and Checks.
	std::vector<std::unique_ptr<FlowGraph>> MakeBuiltInFlows(const FlowRegistry& registry);
}

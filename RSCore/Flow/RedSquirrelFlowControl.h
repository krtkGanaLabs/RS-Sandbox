#pragma once

// Branches that run one after another (Parallel and Join), the "on error" output (Try/Catch) and what a ForEach does
// when a step of its body fails. Both runners (FlowRun and RunFlowInline) use the helpers here, so a flow behaves the
// same in the run view, in a sub-flow and on the command line.
//
// Parallel runs its branches deterministically, one after another on the run's thread (no threads): its first branch
// at once, the others kept in the value "_deferred" and taken when nothing else is pending or a Join waits. A Join
// counts the branches that reached it ("_parallel" holds one frame per open Parallel, the innermost first) and goes
// on once all of them did. The values a branch writes are seen by the branches after it; the merged text is the same
// as if they had run side by side, because each branch writes values of its own.

#include <deque>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <vector>

#include "RedSquirrelFlowGraph.h"

namespace redsquirrel
{
	void RegisterControlNodes(FlowRegistry& registry);

	inline constexpr const char* kDeferredValue = "_deferred";
	inline constexpr const char* kParallelValue = "_parallel";
	inline constexpr const char* kErrorValue = "error";           // the message of the step that failed, for the on-error steps
	inline constexpr const char* kErrorStepValue = "error.step";  // its name

	// Takes the next deferred branch when nothing else is pending; false when there is none.
	bool PullDeferred(std::map<std::string, std::string>& values, std::deque<NodeId>& pending);

	// Nothing is pending and nothing deferred, but a Parallel is still open: a branch ended without reaching its Join, so
	// the Join and what follows it never ran. The message for that error and the Parallel; empty when none is open.
	std::optional<std::string> OpenBranches(const FlowGraph& flow, const std::map<std::string, std::string>& values, NodeId* parallel = nullptr);

	// Where a failed step goes instead of pausing the run: its on-error links, else the innermost ForEach around it when
	// that one skips the item or breaks the loop. `drop` are the pending steps of the loop body to forget. Empty when the
	// run stops on the error as before, and always for a Placeholder: an unknown step is never caught.
	struct ErrorRoute
	{
		std::vector<NodeId> next;
		std::set<NodeId> drop;
		NodeId loop = 0;    // the ForEach that took the error, 0 for an on-error link
		std::string how;    // "on error", "skip", "break"
	};
	std::optional<ErrorRoute> RouteError(const FlowGraph& flow, const FlowNode& node, const std::string& message, std::map<std::string, std::string>& values);

	// Runs every branch, one after another: Branch 1 first, then 2, ... Link each branch to the same Join.
	class NodeParallel : public FlowNode
	{
	public:
		static constexpr int kMostBranches = 8;
		static constexpr std::string_view typeDescription =
			"Runs each branch, one after another in the order of the outputs (deterministic, on one thread): the same results "
			"as side by side when each branch writes its own values. Link every branch to one Join.";
		static constexpr std::string_view typeSummary = "Runs branches one after another";
		NodeParallel();
		NodeResult Execute(FlowContext& context) override;
		std::vector<PinInfo> OutputPins() const override;
		std::vector<std::string> Problems() const override;
	};

	// Waits until every branch of the Parallel before it arrived, then merges the named values into one text.
	class NodeJoin : public FlowNode
	{
	public:
		static constexpr std::string_view typeDescription =
			"Goes on once every branch of the Parallel before it got here, and writes the listed values one after another "
			"(each under its name) to its output.";
		static constexpr std::string_view typeSummary = "Waits for all branches and merges them";
		NodeJoin();
		NodeResult Execute(FlowContext& context) override;
		// One input per branch ("waysIn", 1 to 8), each taking one link; a run counts the branches, not the inputs.
		std::vector<PinInfo> InputPins() const override;
		std::vector<std::string> Problems() const override;
	};

	// Brings ways that do not run side by side (the two outputs of a Branch) back to one next step: whichever input is
	// reached goes straight on. Unlike a Join it does not wait for the others.
	class NodeMerge : public FlowNode
	{
	public:
		static constexpr std::string_view typeDescription =
			"Brings several ways back to one next step (the Yes and No of a Branch): whichever input a run reaches goes "
			"straight on. Use a Join after a Parallel instead; a Merge does not wait.";
		static constexpr std::string_view typeSummary = "Brings ways back together, without waiting";
		NodeMerge();
		NodeResult Execute(FlowContext& context) override;
		std::vector<PinInfo> InputPins() const override;
		std::vector<std::string> Problems() const override;
	};
}

#pragma once

// PR/GatherContext: the pull request packet builder (the pr_context command) as a flow step, and the PR flows as real
// flow files. A PR flow is Start -> Gather Context -> one Value step per prompt and card -> End; the PR studio reads
// the prompts and the cards that are on from those steps, so a flow file is what its studio page shows.

#include <filesystem>
#include <memory>
#include <optional>
#include <string_view>
#include <vector>

#include "RedSquirrelFlowGraph.h"
#include "RedSquirrelFlowRegistry.h"
#include "RedSquirrelPrContext.h"

namespace redsquirrel
{
	void RegisterPrNodes(FlowRegistry& registry);

	// Builds the packet for a branch or a pull request with the pr_context command: no model. Writes the packet text to
	// its output value, and <output>.id, <output>.tokens, <output>.footer, <output>.extra and <output>.card.<id> for
	// every card. Follows Done, or Failed with the reason in the output.
	class NodeGatherContext : public FlowNode
	{
	public:
		static constexpr std::string_view typeDescription =
			"Builds the pull request packet for a branch or a pull request number: the story, the pull request, the diff, the "
			"Gather Context, the checks and the guidelines, wrapped in the prompts of the named PR playbook. No model. Follows Done, "
			"or Failed with the reason.";
		static constexpr std::string_view typeSummary = "Gathers the context of a pull request";
		NodeGatherContext();
		NodeResult Execute(FlowContext& context) override;
		std::vector<PinInfo> OutputPins() const override { return { { kPin1, "Done" }, { kPin2, "Failed" } }; }
		std::vector<std::string> Problems() const override;
	};

	// A comment, a reply to the threads or the description for the pull request. RedSquirrel never reaches Azure DevOps
	// itself: it puts the text in the outbox (<repo>/.redsquirrel/outbox/pr-<branch>-<kind>.md) and shows it, and a person
	// posts it. It runs only after an Approval, like every step that sends something.
	class NodePostComment : public FlowNode
	{
	public:
		static constexpr std::string_view typeDescription =
			"Puts a comment, a reply or a description for the pull request into the outbox and shows it, for a person to post. "
			"Runs only after an Approval.";
		static constexpr std::string_view typeSummary = "Queues a pull request comment to post";
		NodePostComment();
		NodeResult Execute(FlowContext& context) override;
		bool Posts() const override { return true; }
		std::vector<std::string> Problems() const override;
	};

	// <repo>/.redsquirrel/outbox/pr-<branch>-<kind>.md
	std::filesystem::path OutboxFile(const std::filesystem::path& repoRoot, const std::string& branch, const std::string& kind);

	// The registry the PR flow files are read with (Start, End, Value and the PR step).
	const FlowRegistry& PrFlowRegistry();

	std::unique_ptr<FlowGraph> PrFlowToGraph(const FlowRegistry& registry, const PrFlow& flow);
	std::optional<PrFlow> PrFlowFromGraph(const FlowGraph& graph);
}

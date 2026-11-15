#pragma once

#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

#include "RedSquirrelCommandRegistry.h"
#include "RedSquirrelFlowGraph.h"
#include "RedSquirrelFlowRegistry.h"
#include "RedSquirrelProvider.h"
#include "RedSquirrelTools.h"

namespace redsquirrel
{
	class LocalModelManager;
	struct BenchSession;   // the APACE link and the programs a run started (RedSquirrelBenchNodes.cpp)

	// True for a caller that is an AI (an agent node, an MCP host): it may run a flow, but not answer a person's question
	// or reach the machine.
	bool CallerIsAi(const CommandCaller& caller);

	// Models and tools for the agent nodes of a run. The callbacks are called on the run's thread:
	// the UI queues what it shows and never draws from them.
	struct AgentServices
	{
		std::vector<std::shared_ptr<const ChatProvider>> providers;   // the first is the default
		// Work asks for a size of model, not a vendor: "small", "standard" and "strong" name the provider
		// playing that part (from the settings); a part with no provider of its own falls back to the default.
		std::map<std::string, std::string> roles;
		const ToolRegistry* tools = nullptr;     // offered to the models
		const ToolRegistry* actions = nullptr;   // for Tool nodes only, never offered to a model (applying a diff)
		std::function<void(NodeId node, std::string_view text)> onText;
		std::function<void(NodeId node, const ToolCall& call, const ToolResult& result)> onToolCall;
		std::function<void(NodeId node, const TokenUsage& usage)> onUsage;
		// RedSquirrel's commands for Command nodes, run as `caller` (its tier holds); empty: Command nodes cannot run.
		const CommandRegistry* commands = nullptr;
		CommandCaller caller = {};
		std::filesystem::path root = {};   // the repository, for Script nodes
		// TestBench's data folder (<data>/TestBench: suites, approvals.json, bench.json, runs/) for the Test and APACE nodes.
		std::filesystem::path testData = {};
		// A card from a Human/Show node: title, markdown, and a picture's path (either may be empty). Called on the run's thread.
		std::function<void(NodeId node, const std::string& title, const std::string& markdown, const std::string& image)> onShow;
		// The APACE link and what the run started; made by the first Test or APACE node and kept for the run.
		std::shared_ptr<BenchSession> bench;
		// A fresh copy of a flow by name, for Subflow nodes; empty for an unknown name.
		std::function<std::unique_ptr<FlowGraph>(const std::string& name)> loadFlow;
		// The model on this PC for the Agent loop's "local" slot; empty: the app's (LocalModelManager::Shared). Tests put their own.
		LocalModelManager* localModel = nullptr;

		const ChatProvider* Provider(const std::string& name) const;   // empty: the default; a part name: its provider
	};

	// A model with instructions and a list of tools. It reads named values, works with its tools
	// until it answers, and writes the answer to a value. Notes sent while it works are added
	// before its next model call.
	class NodeAgent : public FlowNode
	{
	public:
		static constexpr std::string_view typeDescription =
			"A model with instructions and tools. It reads the listed values, uses its tools until it can answer, "
			"and writes the answer to the output value.";
		static constexpr std::string_view typeSummary = "Answers with a model and its tools";
		NodeAgent();
		NodeResult Execute(FlowContext& context) override;
		bool NeedsModel() const override { return true; }
		std::vector<std::string> Problems() const override;

	private:
		std::string Prompt(const FlowContext& context) const;
	};

	// Runs one tool without a model, with arguments taken from values: {{question}} in the
	// arguments is replaced by that value.
	class NodeTool : public FlowNode
	{
	public:
		static constexpr std::string_view typeDescription =
			"Runs one tool with fixed arguments, where {{name}} is replaced by a value, and writes its result to the output value.";
		static constexpr std::string_view typeSummary = "Runs a tool";
		NodeTool();
		NodeResult Execute(FlowContext& context) override;
		std::vector<std::string> Problems() const override;
	};

	// Runs another flow inside one step, on the same thread: the values it reads go in, the values it writes come
	// back. Steps inside cannot wait for a person, so approvals belong in the outer flow; sub-flows nest up to 4 deep.
	class NodeSubflow : public FlowNode
	{
	public:
		static constexpr std::string_view typeDescription =
			"Runs another flow as one step: it reads the listed values (all when empty), runs every step of that flow, and "
			"hands the listed values back (all when empty). Approvals belong in the outer flow.";
		static constexpr std::string_view typeSummary = "Runs another flow as one step";
		NodeSubflow();
		NodeResult Execute(FlowContext& context) override;
		std::vector<std::string> Problems() const override;
	};

	// Runs a flow's steps one after another from Start, without waiting: a step that waits for a person ends it.
	NodeResult RunFlowInline(FlowGraph& flow, FlowContext& context);

	void RegisterAgentNodes(FlowRegistry& registry);

	// The arguments text with every {{name}} replaced by that value, escaped for JSON strings.
	std::string FillPlaceholders(const std::string& text, const std::map<std::string, std::string>& values);
}

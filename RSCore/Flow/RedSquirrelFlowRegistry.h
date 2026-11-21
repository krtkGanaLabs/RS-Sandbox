#pragma once

#include <functional>
#include <map>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

#include "RedSquirrelFlowNode.h"

namespace redsquirrel
{
	template <typename T>
	concept FlowNodeType = std::is_base_of_v<FlowNode, T> && requires { T::typeDescription; T::typeSummary; };

	struct NodeTypeEntry
	{
		std::string type;      // "NodeApproval", the key saved in flow files
		std::string path;      // menu path, "Flow/Approval"
		std::string summary;   // one line, starts with a verb
		bool forUser = true;   // Start and End are created by the flow, not by a person
	};

	// Node types by name, like APACE's NodeTypeRegistry: the last part of the path is the class name
	// without "Node", and every type states what it does (typeDescription, typeSummary).
	class FlowRegistry
	{
	public:
		FlowRegistry();   // registers Start, End, Approval, Branch, Value and the logic and loop nodes

		template <FlowNodeType T>
		void Register(const std::string& path, bool forUser = true)
		{
			const std::string type = "Node" + path.substr(path.rfind('/') + 1);
			factories[type] = [type]
			{
				std::unique_ptr<FlowNode> node = std::make_unique<T>();
				Describe(*node, type, std::string(T::typeDescription));
				return node;
			};
			entries.push_back({ type, path, std::string(T::typeSummary), forUser });
		}

		std::unique_ptr<FlowNode> Create(const std::string& type) const;   // nothing for an unknown type
		const std::vector<NodeTypeEntry>& Types() const { return entries; }

	private:
		static void Describe(FlowNode& node, const std::string& type, std::string description);

		std::map<std::string, std::function<std::unique_ptr<FlowNode>()>> factories;
		std::vector<NodeTypeEntry> entries;
	};

	// Where a run starts; exactly one per flow, id 1.
	class NodeStart : public FlowNode
	{
	public:
		static constexpr std::string_view typeDescription = "The run starts here with the question.";
		static constexpr std::string_view typeSummary = "Starts the playbook";
		NodeStart()
		{
			AddProperty({ "asks", "Asks for", PropertyKind::Choice, "question", { "question", "branch", "file" },
				"What the Run box offers: free text, a list of the branches, or a file" });
		}
		NodeResult Execute(FlowContext&) override { return NodeState::Done; }
		std::vector<PinInfo> InputPins() const override { return {}; }
		bool NeedsPredecessor() const override { return false; }
	};

	// Where a run ends; exactly one per flow, id 2.
	class NodeEnd : public FlowNode
	{
	public:
		static constexpr std::string_view typeDescription = "The run is finished when it gets here.";
		static constexpr std::string_view typeSummary = "Ends the playbook";
		NodeResult Execute(FlowContext&) override { return NodeState::Done; }
		std::vector<PinInfo> OutputPins() const override { return {}; }
		bool NeedsSuccessor() const override { return false; }
	};

	// Waits for a person to approve or reject what a value holds (a plan, a diff).
	class NodeApproval : public FlowNode
	{
	public:
		static constexpr std::string_view typeDescription =
			"Shows a value (a plan or a change) and waits until a person approves or rejects it. A rejection note is handed on.";
		static constexpr std::string_view typeSummary = "Waits for a person to approve or reject";
		NodeApproval();
		NodeResult Execute(FlowContext& context) override;
		std::vector<PinInfo> OutputPins() const override { return { { kPin1, "Approved" }, { kPin2, "Rejected" } }; }
	};

	// Writes a value from a text with {{name}} filled in, e.g. a branch name made from the question.
	class NodeValue : public FlowNode
	{
	public:
		static constexpr std::string_view typeDescription =
			"Writes a value: the text, with {{name}} replaced by that value (review/{{question}} makes a branch name from the question).";
		static constexpr std::string_view typeSummary = "Writes a value from a text";
		NodeValue();
		NodeResult Execute(FlowContext& context) override;
	};

	// The text with every {{name}} replaced by that value as it is (no escaping).
	std::string FillValues(const std::string& text, const std::map<std::string, std::string>& values);

	// Follows one pin when a value matches, the other when it does not.
	class NodeBranch : public FlowNode
	{
	public:
		static constexpr std::string_view typeDescription =
			"Compares a value with a text and follows Yes when it matches (or contains it, if chosen), otherwise No.";
		static constexpr std::string_view typeSummary = "Chooses the next step by a value";
		NodeBranch();
		NodeResult Execute(FlowContext& context) override;
		std::vector<PinInfo> OutputPins() const override { return { { kPin1, "Yes" }, { kPin2, "No" } }; }
	};
}

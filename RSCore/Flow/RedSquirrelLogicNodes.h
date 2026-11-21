#pragma once

// Logic and loop nodes: conditions on values (Compare, And, Or, Not, Switch), loops (Repeat, ForEach, While),
// a Counter, Wait and Note. They work on the run's values only, need no model and no tools, and keep a loop's
// place in the values (named "_loop.<node id>"), so a checkpoint resumes a loop where it was.
//
// A loop node's body is the part of the flow its first output leads to that comes back to it. Each node in a body
// may run as often as the loop goes round (FlowGraph::VisitLimit), and every loop has a cap, so a flow still ends.

#include <map>
#include <string>
#include <string_view>
#include <vector>

#include "RedSquirrelFlowRegistry.h"

namespace redsquirrel
{
	// One condition on the values: "<value> <operator> <text>", the text with {{name}} filled in.
	//   ==  !=  <  <=  >  >=   compare as numbers when both sides are numbers (within tolerance), else as text
	//   contains  !contains  startswith  endswith  matches (a regular expression)
	//   exists  empty           need no text: the value is set, or is missing or blank
	// False with why when the line cannot be read.
	bool EvaluateCondition(const std::string& line, const std::map<std::string, std::string>& values, double tolerance, std::string& why);

	// The same comparison with the value and the expected text given apart (Test/Assert uses it). `value` is null when the
	// value is not set. The operators are the ones above.
	bool CompareValues(const std::string* value, const std::string& op, const std::string& expected, double tolerance, std::string& why);
	const std::vector<std::string>& ConditionOperators();
	// The condition syntax in words, for a model or an agent that writes flows.
	std::string ConditionSyntaxHelp();

	void RegisterLogicNodes(FlowRegistry& registry);

	// Follows Yes when one condition holds, else No.
	class NodeCompare : public FlowNode
	{
	public:
		static constexpr std::string_view typeDescription =
			"Checks one value: equal, not equal, less, greater (as numbers within a tolerance when both are numbers), contains, "
			"starts or ends with, matches a pattern, exists or is empty. Follows Yes when it holds, otherwise No.";
		static constexpr std::string_view typeSummary = "Checks a value against an expected one";
		NodeCompare();
		NodeResult Execute(FlowContext& context) override;
		std::vector<PinInfo> OutputPins() const override { return { { kPin1, "Yes" }, { kPin2, "No" } }; }
		std::vector<std::string> Problems() const override;
	};

	// Follows Yes when every condition holds (And) or when one does (Or).
	class NodeAnd : public FlowNode
	{
	public:
		static constexpr std::string_view typeDescription =
			"Follows Yes when every condition holds, otherwise No. One condition per line, e.g. tests == passed.";
		static constexpr std::string_view typeSummary = "Checks that all conditions hold";
		NodeAnd();
		NodeResult Execute(FlowContext& context) override;
		std::vector<PinInfo> OutputPins() const override { return { { kPin1, "Yes" }, { kPin2, "No" } }; }
		std::vector<std::string> Problems() const override;
	};

	class NodeOr : public FlowNode
	{
	public:
		static constexpr std::string_view typeDescription =
			"Follows Yes when at least one condition holds, otherwise No. One condition per line.";
		static constexpr std::string_view typeSummary = "Checks that one of the conditions holds";
		NodeOr();
		NodeResult Execute(FlowContext& context) override;
		std::vector<PinInfo> OutputPins() const override { return { { kPin1, "Yes" }, { kPin2, "No" } }; }
		std::vector<std::string> Problems() const override;
	};

	// Follows Yes when the condition does not hold.
	class NodeNot : public FlowNode
	{
	public:
		static constexpr std::string_view typeDescription = "Follows Yes when the condition does not hold, otherwise No.";
		static constexpr std::string_view typeSummary = "Checks that a condition does not hold";
		NodeNot();
		NodeResult Execute(FlowContext& context) override;
		std::vector<PinInfo> OutputPins() const override { return { { kPin1, "Yes" }, { kPin2, "No" } }; }
		std::vector<std::string> Problems() const override;
	};

	// One output per case, and Other.
	class NodeSwitch : public FlowNode
	{
	public:
		static constexpr int kMostCases = 8;
		static constexpr std::string_view typeDescription =
			"Follows the output of the first case the value equals (or contains, if chosen); Other when none does. Up to 8 cases, one per line.";
		static constexpr std::string_view typeSummary = "Chooses one of several next steps by a value";
		NodeSwitch();
		NodeResult Execute(FlowContext& context) override;
		std::vector<PinInfo> OutputPins() const override;
		std::vector<std::string> Problems() const override;
	};

	// Again (the body) a set number of times, then Done.
	class NodeRepeat : public FlowNode
	{
	public:
		static constexpr std::string_view typeDescription =
			"Runs the steps after Again a number of times, writing the round (1, 2, ...) to a value; link the last step back to "
			"this node. Then follows Done.";
		static constexpr std::string_view typeSummary = "Repeats steps a number of times";
		NodeRepeat();
		NodeResult Execute(FlowContext& context) override;
		std::vector<PinInfo> OutputPins() const override { return { { kPin1, "Again" }, { kPin2, "Done" } }; }
		std::vector<std::string> Problems() const override;
		int Rounds() const override;
	};

	// Each (the body) once per item, then Done.
	class NodeForEach : public FlowNode
	{
	public:
		static constexpr std::string_view typeDescription =
			"Runs the steps after Each once per item, writing the item and its number to values; link the last step back to "
			"this node. The items are its list, or the lines of a value. Then follows Done.";
		static constexpr std::string_view typeSummary = "Runs steps once per item of a list";
		NodeForEach();
		NodeResult Execute(FlowContext& context) override;
		std::vector<PinInfo> OutputPins() const override { return { { kPin1, "Each" }, { kPin2, "Done" } }; }
		std::vector<std::string> Problems() const override;
		int Rounds() const override;

	private:
		std::vector<std::string> Items(const FlowContext& context) const;
	};

	// Again while a condition holds, up to a cap.
	class NodeWhile : public FlowNode
	{
	public:
		static constexpr std::string_view typeDescription =
			"Runs the steps after Again while the condition holds, checking it before each round; link the last step back to "
			"this node. Follows Done when it no longer holds. Stops with an error after the most rounds allowed.";
		static constexpr std::string_view typeSummary = "Repeats steps while a condition holds";
		NodeWhile();
		NodeResult Execute(FlowContext& context) override;
		std::vector<PinInfo> OutputPins() const override { return { { kPin1, "Again" }, { kPin2, "Done" } }; }
		std::vector<std::string> Problems() const override;
		int Rounds() const override;
	};

	// Adds to, sets or resets a number in a value; Reached once it is at its limit.
	class NodeCounter : public FlowNode
	{
	public:
		static constexpr std::string_view typeDescription =
			"Adds a step to a number value (or sets or resets it). Follows Reached when a limit is set and the number is at it "
			"or past it, otherwise Below.";
		static constexpr std::string_view typeSummary = "Counts in a value";
		NodeCounter();
		NodeResult Execute(FlowContext& context) override;
		std::vector<PinInfo> OutputPins() const override { return { { kPin1, "Below" }, { kPin2, "Reached" } }; }
		std::vector<std::string> Problems() const override;
	};

	// Waits a number of seconds; Stop ends the wait at once.
	class NodeWait : public FlowNode
	{
	public:
		static constexpr int kMostSeconds = 3600;
		static constexpr std::string_view typeDescription = "Waits a number of seconds (up to an hour). Stopping the run ends the wait at once.";
		static constexpr std::string_view typeSummary = "Waits a while";
		NodeWait();
		NodeResult Execute(FlowContext& context) override;
	};

	// A note on the canvas; never runs.
	class NodeNote : public FlowNode
	{
	public:
		static constexpr std::string_view typeDescription = "A note on the canvas for people reading the playbook. It is not linked and never runs.";
		static constexpr std::string_view typeSummary = "Adds a note to the playbook";
		NodeNote();
		NodeResult Execute(FlowContext&) override { return NodeState::Done; }
		std::vector<PinInfo> InputPins() const override { return {}; }
		std::vector<PinInfo> OutputPins() const override { return {}; }
		bool NeedsPredecessor() const override { return false; }
		bool NeedsSuccessor() const override { return false; }
	};
}

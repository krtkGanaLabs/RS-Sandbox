#pragma once

#include <optional>

#include <atomic>
#include <map>
#include <string>
#include <vector>

#include "RedSquirrelFlowIds.h"
#include "RedSquirrelMailbox.h"

namespace redsquirrel
{
	struct AgentServices;   // models and tools for agent nodes (Agent/RedSquirrelAgentNodes.h)

	// The states of APACE's NodeBase, with its meaning: Ready waits (here for a person's decision),
	// Done and DoneAlt are the two ways to finish, Error pauses the run.
	enum class NodeState { Idle, Ready, Running, Done, DoneAlt, Error };
	const char* NodeStateName(NodeState state);

	enum class PropertyKind { Text, MultilineText, Number, Toggle, Choice, List };

	// One setting of a node. Saved and drawn generically, so a new setting needs no new UI code.
	struct NodeProperty
	{
		std::string key;
		std::string label;
		PropertyKind kind = PropertyKind::Text;
		std::string value;                  // numbers as text, toggles "true"/"false", lists one item per line
		std::vector<std::string> choices;   // for Choice
		std::string tooltip;
	};

	struct PinInfo
	{
		PinId id = kPin1;
		std::string label;
	};

	struct NodeLink
	{
		PinId outputPin = kPin1;
		NodeId target = 0;
		PinId inputPin = kPin1;
	};

	struct Position
	{
		float x = 0.0f;
		float y = 0.0f;
	};

	// What a node's run gives back, like APACE's ExecutionResult: a state and the output pin to follow.
	struct NodeResult
	{
		NodeState state = NodeState::Error;
		PinId outputPin = kPin1;
		std::string message;   // the error, or why a node waits
		bool logWarning = false;
		bool endsRun = false;   // a person's Stop: the run ends here, linked next steps or not

		NodeResult(NodeState state) : state(state) {}
		NodeResult(const std::string& error) : state(NodeState::Error), message(error) {}
		NodeResult(const char* error) : state(NodeState::Error), message(error) {}
		NodeResult(NodeState state, PinId outputPin, std::string message = {}, bool logWarning = false)
			: state(state), outputPin(outputPin), message(std::move(message)), logWarning(logWarning) {}
	};

	// The value an approval sets when a person approved; steps that change something look for it.
	inline constexpr const char* kApprovedValue = "_approved";

	// What every node of a run shares: the values nodes hand on (question, plan, diff, answer, ...),
	// the decision a person made at an approval, and the stop flag.
	struct FlowContext
	{
		std::map<std::string, std::string> values;
		std::string decision;      // "approved" or "rejected", set before an approval node runs again
		std::string decisionNote;
		const std::atomic<bool>* cancel = nullptr;
		SteeringMailbox* steering = nullptr;   // notes sent while the run works; a long node takes them between steps
		AgentServices* services = nullptr;     // models and tools; flows without agents leave it empty
		int depth = 0;                         // 0 for a run; one more inside each sub-flow
		int stepCap = 0;                       // a nested flow: at most this many steps (its flow's stepCap); 0: no cap
		int stepsDone = 0;                     // steps this nested run has made (Start and End are not counted)
		bool simulate = false;                 // with dryRun: machine steps answer from their own simulated values (the Tests editor's Sim) and asserts really check
		bool dryRun = false;                   // only the logic runs; every other step is skipped and marked as stubbed

		bool Cancelled() const { return cancel != nullptr && cancel->load(std::memory_order_acquire); }
	};

	// One step of a flow. A node holds its settings and runs; how it looks is the UI's business.
	class FlowNode
	{
	public:
		virtual ~FlowNode() = default;

		virtual NodeResult Execute(FlowContext& context) = 0;
		// In a simulation (dryRun and simulate) a step may answer itself instead of being skipped: its result, or nothing to be skipped.
		virtual std::optional<NodeResult> Simulate(FlowContext& context) { (void)context; return std::nullopt; }
		virtual std::vector<PinInfo> InputPins() const { return { { kPin1, "" } }; }
		virtual std::vector<PinInfo> OutputPins() const { return { { kPin1, "" } }; }
		virtual bool NeedsPredecessor() const { return true; }
		virtual bool NeedsSuccessor() const { return true; }
		virtual std::vector<std::string> Problems() const { return {}; }   // the node's own checks
		// A loop node: at most how many rounds one pass makes. The nodes of its body may run that many more times.
		virtual int Rounds() const { return 0; }
		// Asks a model (or a network service), so it runs only when one is connected; an offline dry run skips it.
		virtual bool NeedsModel() const { return false; }
		// Posts or sends something outside RedSquirrel (a pull request comment); a flow needs an Approval before it.
		virtual bool Posts() const { return false; }

		const std::string& Type() const { return type; }
		const std::string& Description() const { return description; }

		NodeId id = 0;
		std::string name;
		Position position;
		std::vector<NodeLink> connections;   // outgoing, kept on the source node as in APACE
		std::vector<NodeProperty> properties;
		int maxVisits = 3;                     // how often one run may pass through, so loops end
		std::string dslStep;                   // the one-line step it was made from ("ts.query:perf"); empty when drawn by hand

		NodeProperty* Property(const std::string& key);
		const NodeProperty* Property(const std::string& key) const;
		std::string Text(const std::string& key) const;
		int Number(const std::string& key, int fallback = 0) const;
		bool Toggle(const std::string& key) const;
		std::vector<std::string> List(const std::string& key) const;

	protected:
		void AddProperty(NodeProperty property) { properties.push_back(std::move(property)); }

	private:
		friend class FlowRegistry;
		std::string type;          // "NodeApproval"; saved in the XML
		std::string description;
	};
}

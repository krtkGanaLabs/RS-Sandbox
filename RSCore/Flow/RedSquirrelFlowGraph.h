#pragma once

#include <memory>
#include <set>
#include <string>
#include <vector>

#include "RedSquirrelFlowRegistry.h"
#include "RedSquirrelFlowSpec.h"

namespace redsquirrel
{
	// A titled rectangle the editor draws behind some nodes (kept in the flow file's layout block).
	struct FlowFrame
	{
		std::string title;
		std::vector<NodeId> nodes;
	};

	// One flow: its nodes and their links. Start (id 1) and End (id 2) always exist.
	class FlowGraph
	{
	public:
		explicit FlowGraph(const FlowRegistry& registry);

		FlowNode* Add(const std::string& type, const std::string& name = {}, Position position = {});   // nothing for an unknown type
		bool AddLoaded(std::unique_ptr<FlowNode> node);   // keeps its id; false for a missing or duplicate id
		bool Remove(NodeId id);                           // Start and End stay
		// A reason when the link is not allowed, empty when it was made.
		std::string Connect(NodeId source, PinId outputPin, NodeId target, PinId inputPin);
		void Disconnect(NodeId source, PinId outputPin, NodeId target, PinId inputPin);

		FlowNode* Find(NodeId id);
		const FlowNode* Find(NodeId id) const;
		const std::vector<std::unique_ptr<FlowNode>>& Nodes() const { return nodes; }
		NodeId NextNodeId() const;
		const FlowRegistry& Registry() const { return registry; }

		// Static checks like APACE's graph problems: dead ends, nodes no run can reach, unlinked outputs.
		std::vector<std::string> Problems() const;
		// How often one run may pass through a node: its maxVisits, times (rounds + 1) of every loop whose body holds it
		// (the steps a loop's first output leads to that come back to it). Nested loops multiply; capped at a million.
		int VisitLimit(NodeId id) const;
		// The body of a loop node: the steps its first output leads to that come back to it (empty for other nodes).
		std::set<NodeId> LoopBody(NodeId loop) const;
		// The loop nodes whose body holds the node, the innermost (smallest body) first.
		std::vector<NodeId> LoopsAround(NodeId id) const;

		// Places the nodes in rows from Start (top) to End (bottom): each node one row below the deepest node that leads
		// to it, side by side in a row in the order of the nodes above, so links run downwards and seldom cross. Links
		// that go back (loops) are left out of the rows. `height` gives each node's drawn height.
		void Arrange(float nodeWidth, float (*height)(const FlowNode&), float columnGap = 60.0f, float rowGap = 70.0f);

		// ---- Data wires (schema 2): a node's output port into another node's input port, checked against the node specs.
		// Making a wire sets both ends' settings (the ports' settingKey) to WireKey(wire), so the run hands the value on.
		// A reason when the wire is not allowed (unknown node or port, types that don't fit, an input already wired, a wire
		// into its own node), empty when it was made.
		std::string ConnectData(NodeId fromNode, const std::string& fromPort, NodeId toNode, const std::string& toPort);
		void DisconnectData(const DataWire& wire);   // the input's setting goes back to empty
		const std::vector<DataWire>& Wires() const { return wires; }
		const NodeSpec* SpecOf(NodeId id) const;     // from BuiltInNodeSpecs(); null for a type without one
		// Problems() also lists required inputs with neither a wire nor a setting, and wires whose types no longer fit.

		std::string name;
		std::string description;
		std::string section;   // where the flow picker files it: "Git, read only", "Search", ...; empty: the team's or yours
		std::vector<std::string> tags;   // for finding a flow in the library: "pr", "offline", "small", ...
		std::string stage;               // "beta" for a preset still being tried out; empty for a finished flow
		int stepCap = 0;                 // Run flow: at most this many steps when this flow runs nested inside another (12 for Merge agent branch); 0: no cap
		std::vector<FlowFrame> frames;   // titled rectangles around nodes; a removed node leaves its frame

	private:
		const FlowRegistry& registry;
		std::vector<std::unique_ptr<FlowNode>> nodes;
		std::vector<DataWire> wires;
	};
}

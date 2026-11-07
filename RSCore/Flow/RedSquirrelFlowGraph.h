#pragma once

#include <memory>
#include <string>
#include <vector>

#include "RedSquirrelFlowRegistry.h"

namespace redsquirrel
{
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

		// Static checks like APACE's graph problems: dead ends, nodes no run can reach, unlinked outputs.
		std::vector<std::string> Problems() const;

		std::string name;
		std::string description;

	private:
		const FlowRegistry& registry;
		std::vector<std::unique_ptr<FlowNode>> nodes;
	};
}

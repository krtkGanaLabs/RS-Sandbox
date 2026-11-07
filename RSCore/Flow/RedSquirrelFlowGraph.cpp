#include "RedSquirrelFlowGraph.h"

#include <algorithm>
#include <set>

namespace redsquirrel
{
	namespace
	{
		bool HasPin(const std::vector<PinInfo>& pins, PinId pin)
		{
			return std::any_of(pins.begin(), pins.end(), [&](const PinInfo& info) { return info.id == pin; });
		}

		std::string Quoted(const FlowNode& node)
		{
			return "\"" + node.name + "\"";
		}
	}

	FlowGraph::FlowGraph(const FlowRegistry& registry)
		: registry(registry)
	{
		std::unique_ptr<FlowNode> start = registry.Create("NodeStart");
		std::unique_ptr<FlowNode> end = registry.Create("NodeEnd");
		start->id = kStartNodeId;
		end->id = kEndNodeId;
		end->position = { 400.0f, 0.0f };
		nodes.push_back(std::move(start));
		nodes.push_back(std::move(end));
	}

	FlowNode* FlowGraph::Add(const std::string& type, const std::string& name, Position position)
	{
		if (type == "NodeStart" || type == "NodeEnd")
			return nullptr;
		std::unique_ptr<FlowNode> node = registry.Create(type);
		if (!node)
			return nullptr;
		node->id = NextNodeId();
		if (!name.empty())
			node->name = name;
		node->position = position;
		nodes.push_back(std::move(node));
		return nodes.back().get();
	}

	bool FlowGraph::AddLoaded(std::unique_ptr<FlowNode> node)
	{
		if (!node || node->id < kFirstCustomNodeId || Find(node->id) != nullptr)
			return false;
		nodes.push_back(std::move(node));
		return true;
	}

	bool FlowGraph::Remove(NodeId id)
	{
		if (id == kStartNodeId || id == kEndNodeId)
			return false;
		const auto found = std::find_if(nodes.begin(), nodes.end(), [&](const auto& node) { return node->id == id; });
		if (found == nodes.end())
			return false;
		nodes.erase(found);
		for (const auto& node : nodes)
			std::erase_if(node->connections, [&](const NodeLink& connection) { return connection.target == id; });
		return true;
	}

	std::string FlowGraph::Connect(NodeId source, PinId outputPin, NodeId target, PinId inputPin)
	{
		FlowNode* from = Find(source);
		const FlowNode* to = Find(target);
		if (from == nullptr || to == nullptr)
			return "unknown node";
		if (source == target)
			return "a node cannot link to itself";
		if (!HasPin(from->OutputPins(), outputPin) || !HasPin(to->InputPins(), inputPin))
			return "no such pin";
		const bool exists = std::any_of(from->connections.begin(), from->connections.end(), [&](const NodeLink& connection)
			{ return connection.outputPin == outputPin && connection.target == target && connection.inputPin == inputPin; });
		if (exists)
			return "already linked";
		from->connections.push_back({ outputPin, target, inputPin });
		std::sort(from->connections.begin(), from->connections.end(), [](const NodeLink& left, const NodeLink& right)
			{ return left.outputPin != right.outputPin ? left.outputPin < right.outputPin : left.target < right.target; });
		return std::string();
	}

	void FlowGraph::Disconnect(NodeId source, PinId outputPin, NodeId target, PinId inputPin)
	{
		if (FlowNode* from = Find(source))
			std::erase_if(from->connections, [&](const NodeLink& connection)
				{ return connection.outputPin == outputPin && connection.target == target && connection.inputPin == inputPin; });
	}

	FlowNode* FlowGraph::Find(NodeId id)
	{
		const auto found = std::find_if(nodes.begin(), nodes.end(), [&](const auto& node) { return node->id == id; });
		return found == nodes.end() ? nullptr : found->get();
	}

	const FlowNode* FlowGraph::Find(NodeId id) const
	{
		return const_cast<FlowGraph*>(this)->Find(id);
	}

	NodeId FlowGraph::NextNodeId() const
	{
		NodeId highest = kEndNodeId;
		for (const auto& node : nodes)
			highest = (std::max)(highest, node->id);
		return (highest + 1);
	}

	std::vector<std::string> FlowGraph::Problems() const
	{
		std::vector<std::string> problems;
		std::set<NodeId> reached;
		std::vector<NodeId> pending = { kStartNodeId };
		while (!pending.empty())
		{
			const NodeId current = pending.back();
			pending.pop_back();
			if (!reached.insert(current).second)
				continue;
			if (const FlowNode* node = Find(current))
				for (const NodeLink& connection : node->connections)
					pending.push_back(connection.target);
		}
		for (const auto& node : nodes)
		{
			if (node->NeedsPredecessor() && reached.count(node->id) == 0)
				problems.push_back("Node " + Quoted(*node) + " cannot be reached from Start");
			if (node->NeedsSuccessor() && node->connections.empty())
				problems.push_back("Dead end at node " + Quoted(*node));
			else if (node->NeedsSuccessor())
				for (const PinInfo& pin : node->OutputPins())
					if (std::none_of(node->connections.begin(), node->connections.end(), [&](const NodeLink& connection) { return connection.outputPin == pin.id; }))
						problems.push_back("Output \"" + pin.label + "\" of node " + Quoted(*node) + " is not linked");
			for (const std::string& own : node->Problems())
				problems.push_back(Quoted(*node) + ": " + own);
		}
		return problems;
	}
}

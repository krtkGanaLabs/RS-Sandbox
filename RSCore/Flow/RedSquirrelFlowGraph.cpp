#include "RedSquirrelFlowGraph.h"

#include <map>

#include <functional>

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

		// The name of the node's setting that holds a port's context key.
		std::string SettingName(const DataPortSpec& port)
		{
			return (port.settingKey.empty() ? port.name : port.settingKey);
		}

		// The wire's target setting goes back to empty.
		void ClearInput(FlowGraph& graph, const DataWire& wire)
		{
			FlowNode* target = graph.Find(wire.toNode);
			const NodeSpec* spec = graph.SpecOf(wire.toNode);
			const DataPortSpec* port = spec != nullptr ? spec->Input(wire.toPort) : nullptr;
			if (target == nullptr || port == nullptr)
				return;
			if (NodeProperty* property = target->Property(SettingName(*port)))
				property->value.clear();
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
		for (FlowFrame& frame : frames)
			std::erase(frame.nodes, id);
		std::erase_if(frames, [](const FlowFrame& frame) { return frame.nodes.empty(); });
		// Wires from the removed node leave their targets without a value.
		for (const DataWire& wire : wires)
			if (wire.fromNode == id && wire.toNode != id)
				ClearInput(*this, wire);
		std::erase_if(wires, [&](const DataWire& wire) { return wire.fromNode == id || wire.toNode == id; });
		for (const auto& node : nodes)
			std::erase_if(node->connections, [&](const NodeLink& connection) { return connection.target == id; });
		return true;
	}

	const NodeSpec* FlowGraph::SpecOf(NodeId id) const
	{
		const FlowNode* node = Find(id);
		return (node == nullptr ? nullptr : BuiltInNodeSpecs().Find(node->Type()));
	}

	std::string FlowGraph::ConnectData(NodeId fromNode, const std::string& fromPort, NodeId toNode, const std::string& toPort)
	{
		FlowNode* from = Find(fromNode);
		FlowNode* to = Find(toNode);
		if (from == nullptr || to == nullptr)
			return "unknown node";
		if (fromNode == toNode)
			return "a node cannot be wired to itself";
		if (fromNode == kStartNodeId || fromNode == kEndNodeId || toNode == kStartNodeId || toNode == kEndNodeId)
			return "Start and End have no data ports";
		const NodeSpec* fromSpec = SpecOf(fromNode);
		const NodeSpec* toSpec = SpecOf(toNode);
		if (fromSpec == nullptr || toSpec == nullptr)
			return "the node type has no spec";
		const DataPortSpec* output = fromSpec->Output(fromPort);
		const DataPortSpec* input = toSpec->Input(toPort);
		if (output == nullptr || input == nullptr)
			return "unknown port";
		std::string why;
		if (!PortsCompatible(output->type, input->type, &why))
			return why;
		const bool inputWired = std::any_of(wires.begin(), wires.end(), [&](const DataWire& wire)
			{ return wire.toNode == toNode && wire.toPort == toPort; });
		if (inputWired)
			return "the input already has a wire";

		const DataWire wire{ fromNode, fromPort, toNode, toPort };
		wires.push_back(wire);
		// An output with no setting of its own writes under its port name; every other output gets the wire's key.
		const std::string key = (output->settingKey.empty() ? output->name : WireKey(wire));
		if (!output->settingKey.empty())
			if (NodeProperty* property = from->Property(output->settingKey))
				property->value = key;
		// Every wire from this output reads the same key.
		for (const DataWire& other : wires)
		{
			if (other.fromNode != fromNode || other.fromPort != fromPort)
				continue;
			const NodeSpec* otherSpec = SpecOf(other.toNode);
			const DataPortSpec* otherInput = otherSpec != nullptr ? otherSpec->Input(other.toPort) : nullptr;
			if (otherInput == nullptr)
				continue;
			if (NodeProperty* property = Find(other.toNode)->Property(SettingName(*otherInput)))
				property->value = key;
		}
		return std::string();
	}

	void FlowGraph::DisconnectData(const DataWire& given)
	{
		const DataWire wire = given;   // a copy: the caller may pass an element of wires, which erase invalidates
		const auto found = std::find(wires.begin(), wires.end(), wire);
		if (found == wires.end())
			return;
		wires.erase(found);
		ClearInput(*this, wire);
	}

	std::string FlowGraph::Connect(NodeId source, PinId outputPin, NodeId target, PinId inputPin)
	{
		FlowNode* from = Find(source);
		const FlowNode* to = Find(target);
		if (from == nullptr || to == nullptr)
			return "unknown node";
		if (source == target)
			return "a node cannot link to itself";
		// The on-error output is there on every step that has outputs at all (Try/Catch).
		const bool errorPin = outputPin == kErrorPin && !from->OutputPins().empty();
		if ((!errorPin && !HasPin(from->OutputPins(), outputPin)) || !HasPin(to->InputPins(), inputPin))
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
		// Two nodes can share a name, so such a node is told apart by its id.
		const auto namedNode = [&](const FlowNode& node)
		{
			const bool nameIsShared = std::any_of(nodes.begin(), nodes.end(), [&](const auto& other) { return other->id != node.id && other->name == node.name; });
			return (nameIsShared ? Quoted(node) + " (#" + std::to_string(node.id) + ")" : Quoted(node));
		};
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
				problems.push_back("Node " + namedNode(*node) + " cannot be reached from Start");
			if (node->NeedsSuccessor() && node->connections.empty())
				problems.push_back("Dead end at node " + namedNode(*node));
			else if (node->NeedsSuccessor())
				for (const PinInfo& pin : node->OutputPins())
					if (std::none_of(node->connections.begin(), node->connections.end(), [&](const NodeLink& connection) { return connection.outputPin == pin.id; }))
						problems.push_back("Output \"" + pin.label + "\" of node " + namedNode(*node) + " is not linked");
			for (const std::string& own : node->Problems())
				problems.push_back(Quoted(*node) + ": " + own);
			// Required inputs that neither a wire nor the setting give a value.
			if (const NodeSpec* spec = SpecOf(node->id))
				for (const DataPortSpec& port : spec->inputs)
				{
					if (!port.required)
						continue;
					const bool wired = std::any_of(wires.begin(), wires.end(), [&](const DataWire& wire)
						{ return wire.toNode == node->id && wire.toPort == port.name; });
					const NodeProperty* property = node->Property(SettingName(port));
					if (!wired && (property == nullptr || property->value.empty()))
						problems.push_back(node->name + ": " + port.label + " has no value (wire it or set it)");
				}
		}
		// Wires whose ends or types no longer fit.
		for (const DataWire& wire : wires)
		{
			const FlowNode* from = Find(wire.fromNode);
			const FlowNode* to = Find(wire.toNode);
			if (from == nullptr || to == nullptr)
				continue;
			const NodeSpec* fromSpec = SpecOf(wire.fromNode);
			const NodeSpec* toSpec = SpecOf(wire.toNode);
			const DataPortSpec* output = fromSpec != nullptr ? fromSpec->Output(wire.fromPort) : nullptr;
			const DataPortSpec* input = toSpec != nullptr ? toSpec->Input(wire.toPort) : nullptr;
			std::string reason;
			if (output == nullptr || input == nullptr)
				reason = "a port of the wire no longer exists";
			else
				PortsCompatible(output->type, input->type, &reason);
			if (!reason.empty())
				problems.push_back(from->name + " -> " + to->name + ": " + reason);
		}
		return problems;
	}

	int FlowGraph::VisitLimit(NodeId id) const
	{
		const FlowNode* node = Find(id);
		if (node == nullptr)
			return 0;
		const auto reaches = [this](NodeId from, NodeId to, NodeId avoid)
		{
			std::set<NodeId> seen;
			std::vector<NodeId> pending = { from };
			while (!pending.empty())
			{
				const NodeId current = pending.back();
				pending.pop_back();
				if (current == to)
					return true;
				if (current == avoid || !seen.insert(current).second)
					continue;
				if (const FlowNode* step = Find(current))
					for (const NodeLink& connection : step->connections)
						pending.push_back(connection.target);
			}
			return false;
		};
		long long limit = std::max(node->maxVisits, 1);
		for (const auto& loop : nodes)
		{
			const int rounds = loop->Rounds();
			if (rounds <= 0)
				continue;
			bool inBody = loop->id == id;
			for (const NodeLink& connection : loop->connections)
				if (!inBody && connection.outputPin == kPin1)
					inBody = reaches(connection.target, id, loop->id) && reaches(id, loop->id, 0);
			if (inBody)
				limit = std::min<long long>(limit * (rounds + 1), 1000000);
		}
		return (static_cast<int>(limit));
	}

	std::set<NodeId> FlowGraph::LoopBody(NodeId loop) const
	{
		std::set<NodeId> body;
		const FlowNode* node = Find(loop);
		if (node == nullptr || node->Rounds() <= 0)
			return body;
		// Forward from the first output without passing the loop, then keep the steps that lead back to it.
		std::set<NodeId> forward;
		std::vector<NodeId> pending;
		for (const NodeLink& connection : node->connections)
			if (connection.outputPin == kPin1)
				pending.push_back(connection.target);
		while (!pending.empty())
		{
			const NodeId current = pending.back();
			pending.pop_back();
			if (current == loop || !forward.insert(current).second)
				continue;
			if (const FlowNode* step = Find(current))
				for (const NodeLink& connection : step->connections)
					pending.push_back(connection.target);
		}
		for (const NodeId candidate : forward)
		{
			std::set<NodeId> seen;
			std::vector<NodeId> walk = { candidate };
			bool back = false;
			while (!walk.empty() && !back)
			{
				const NodeId current = walk.back();
				walk.pop_back();
				if (!seen.insert(current).second)
					continue;
				if (const FlowNode* step = Find(current))
					for (const NodeLink& connection : step->connections)
					{
						if (connection.target == loop)
							back = true;
						else if (forward.count(connection.target) != 0)
							walk.push_back(connection.target);
					}
			}
			if (back)
				body.insert(candidate);
		}
		return body;
	}

	std::vector<NodeId> FlowGraph::LoopsAround(NodeId id) const
	{
		std::vector<std::pair<std::size_t, NodeId>> around;
		for (const auto& node : nodes)
		{
			if (node->id == id || node->Rounds() <= 0)
				continue;
			const std::set<NodeId> body = LoopBody(node->id);
			if (body.count(id) != 0)
				around.push_back({ body.size(), node->id });
		}
		std::sort(around.begin(), around.end());
		std::vector<NodeId> loops;
		for (const auto& [size, loop] : around)
			loops.push_back(loop);
		return loops;
	}

	void FlowGraph::Arrange(float nodeWidth, float (*height)(const FlowNode&), float columnGap, float rowGap)
	{
		std::map<NodeId, const FlowNode*> byId;
		for (const auto& node : nodes)
			byId[node->id] = node.get();
		// Rows by the longest way from Start, walking forward links only (a link to a node on the current path is a loop).
		std::map<NodeId, int> row;
		std::set<NodeId> onPath;
		std::function<void(NodeId, int)> walk = [&](NodeId id, int depth)
		{
			if (onPath.count(id) > 0)
				return;
			const auto known = row.find(id);
			if (known != row.end() && known->second >= depth)
				return;
			row[id] = depth;
			onPath.insert(id);
			if (const auto node = byId.find(id); node != byId.end())
				for (const NodeLink& link : node->second->connections)
					if (byId.count(link.target) > 0)
						walk(link.target, depth + 1);
			onPath.erase(id);
		};
		walk(1, 0);
		int deepest = 0;
		for (const auto& [id, depth] : row)
			deepest = (std::max)(deepest, depth);
		for (const auto& node : nodes)
			if (row.count(node->id) == 0 && node->id != 2)
				row[node->id] = deepest + 1;   // nothing leads to it: below the rest, before End
		for (const auto& [id, depth] : row)
			deepest = (std::max)(deepest, depth);
		row[2] = deepest + 1;   // End at the bottom

		// The order in each row: by where the nodes above that lead to it sit (twice, so it settles).
		std::map<int, std::vector<NodeId>> rows;
		for (const auto& node : nodes)
			rows[row[node->id]].push_back(node->id);
		std::map<NodeId, float> place;
		for (auto& [depth, ids] : rows)
			for (std::size_t index = 0; index < ids.size(); ++index)
				place[ids[index]] = static_cast<float>(index);
		for (int sweep = 0; sweep < 2; ++sweep)
			for (auto& [depth, ids] : rows)
			{
				if (depth == 0)
					continue;
				std::map<NodeId, float> centre;
				for (const NodeId id : ids)
				{
					float sum = 0.0f;
					int count = 0;
					for (const auto& source : nodes)
						for (const NodeLink& link : source->connections)
							if (link.target == id && row[source->id] < depth)
							{
								sum += place[source->id];
								++count;
							}
					centre[id] = count > 0 ? sum / static_cast<float>(count) : place[id];
				}
				std::stable_sort(ids.begin(), ids.end(), [&](NodeId left, NodeId right) { return centre[left] < centre[right]; });
				for (std::size_t index = 0; index < ids.size(); ++index)
					place[ids[index]] = static_cast<float>(index);
			}

		float top = 0.0f;
		for (auto& [depth, ids] : rows)
		{
			float tallest = 0.0f;
			const float rowWidth = static_cast<float>(ids.size()) * nodeWidth + static_cast<float>(ids.size() - 1) * columnGap;
			for (std::size_t index = 0; index < ids.size(); ++index)
			{
				FlowNode* node = Find(ids[index]);
				node->position.x = -rowWidth * 0.5f + static_cast<float>(index) * (nodeWidth + columnGap) + 400.0f;
				node->position.y = top + 20.0f;
				tallest = (std::max)(tallest, height(*node));
			}
			top += tallest + rowGap;
		}
	}
}

#include "RedSquirrelFlowEdit.h"

#include <algorithm>
#include <memory>

#include "RedSquirrelFlowXml.h"

namespace redsquirrel
{
	namespace
	{
		const PinInfo* PinOf(const std::vector<PinInfo>& pins, PinId pin)
		{
			const auto found = std::find_if(pins.begin(), pins.end(), [&](const PinInfo& info) { return (info.id == pin); });
			return (found == pins.end() ? nullptr : &*found);
		}

		std::string Named(const FlowNode& node)
		{
			const std::string kind = node.Type().rfind("Node", 0) == 0 ? node.Type().substr(4) : node.Type();
			return ("\"" + (node.name.empty() ? kind : node.name) + "\"");
		}

		std::string PinName(const PinInfo& pin)
		{
			return (pin.label.empty() ? std::to_string(pin.id) : "\"" + pin.label + "\"");
		}

		// The nodes `from` reaches along normal links (an on-error link is a way out, not a way round), without `ignore`.
		std::set<NodeId> Reached(const FlowGraph& flow, NodeId from, const LinkRef* ignore)
		{
			std::set<NodeId> reached;
			std::vector<NodeId> pending = { from };
			while (!pending.empty())
			{
				const NodeId current = pending.back();
				pending.pop_back();
				if (!reached.insert(current).second)
					continue;
				if (const FlowNode* node = flow.Find(current))
					for (const NodeLink& connection : node->connections)
					{
						const LinkRef link{ current, connection.outputPin, connection.target, connection.inputPin };
						if (connection.outputPin != kErrorPin && (ignore == nullptr || !(link == *ignore)))
							pending.push_back(connection.target);
					}
			}
			return reached;
		}

		void CopyNode(FlowNode& into, const FlowNode& from)
		{
			into.id = from.id;
			into.name = from.name;
			into.position = from.position;
			into.connections = from.connections;
			into.properties = from.properties;
			into.maxVisits = from.maxVisits;
			into.dslStep = from.dslStep;
		}
	}

	bool OneLinkPerInput(const FlowNode& node)
	{
		return (node.Type() == "NodeJoin" || node.Type() == "NodeMerge");
	}

	bool CanLeaveLoop(const FlowNode& node)
	{
		return (node.Type() != "NodeParallel" && node.OutputPins().size() >= 2);
	}

	std::string CheckLink(const FlowGraph& flow, const LinkRef& link, const LinkRef* ignore)
	{
		const FlowNode* from = flow.Find(link.source);
		const FlowNode* to = flow.Find(link.target);
		if (from == nullptr || to == nullptr)
			return "unknown node";
		if (link.source == link.target)
			return "a node cannot link to itself";
		const bool errorPin = link.outputPin == kErrorPin;
		const std::vector<PinInfo> outputs = from->OutputPins();
		const std::vector<PinInfo> inputs = to->InputPins();
		if (outputs.empty())
			return (Named(*from) + " has no outputs");
		if (!errorPin && PinOf(outputs, link.outputPin) == nullptr)
			return ("no such output on " + Named(*from));
		if (inputs.empty())
			return (Named(*to) + " takes no links in");
		const PinInfo* input = PinOf(inputs, link.inputPin);
		if (input == nullptr)
			return ("no such input on " + Named(*to));
		const auto isIgnored = [&](const LinkRef& other) { return (ignore != nullptr && other == *ignore); };
		const std::vector<LinkRef> fromPin = LinksFrom(flow, link.source, link.outputPin);
		if (std::any_of(fromPin.begin(), fromPin.end(), [&](const LinkRef& other) { return (other == link && !isIgnored(other)); }))
			return "already linked";
		if (OneLinkPerInput(*to))
		{
			if (errorPin && to->Type() == "NodeJoin")
				return "an on-error link cannot be a branch of a Join";
			const std::vector<LinkRef> into = LinksInto(flow, link.target, link.inputPin);
			if (std::any_of(into.begin(), into.end(), [&](const LinkRef& other) { return !isIgnored(other); }))
				return ("input " + PinName(*input) + " of " + Named(*to) + " already has a link; use a free input or add one");
		}
		if (!errorPin && from->Type() == "NodeParallel"
			&& std::any_of(fromPin.begin(), fromPin.end(), [&](const LinkRef& other) { return !isIgnored(other); }))
			return (PinName(*PinOf(outputs, link.outputPin)) + " of " + Named(*from) + " already has a link; add a branch instead");
		if (!errorPin)
		{
			// A link back closes a loop: fine when a step on it can leave it (a Branch, an Approval, a loop step).
			const std::set<NodeId> ahead = Reached(flow, link.target, ignore);
			if (ahead.count(link.source) != 0)
			{
				bool leaves = false;
				for (const NodeId id : ahead)
				{
					const FlowNode* node = flow.Find(id);
					if (node != nullptr && CanLeaveLoop(*node) && Reached(flow, id, ignore).count(link.source) != 0)
						leaves = true;
				}
				if (!leaves)
					return "this link makes a loop no step can leave; go round through a Branch, an Approval or a loop step";
			}
		}
		return std::string();
	}

	std::string AddLink(FlowGraph& flow, const LinkRef& link)
	{
		const std::string refused = CheckLink(flow, link);
		if (!refused.empty())
			return refused;
		return flow.Connect(link.source, link.outputPin, link.target, link.inputPin);
	}

	bool RemoveLink(FlowGraph& flow, const LinkRef& link)
	{
		const std::vector<LinkRef> before = LinksFrom(flow, link.source, link.outputPin);
		if (std::find(before.begin(), before.end(), link) == before.end())
			return false;
		flow.Disconnect(link.source, link.outputPin, link.target, link.inputPin);
		return true;
	}

	std::string MoveLink(FlowGraph& flow, const LinkRef& from, const LinkRef& to)
	{
		const std::vector<LinkRef> existing = LinksFrom(flow, from.source, from.outputPin);
		if (std::find(existing.begin(), existing.end(), from) == existing.end())
			return "no such link";
		if (from == to)
			return std::string();
		const std::string refused = CheckLink(flow, to, &from);
		if (!refused.empty())
			return refused;
		flow.Disconnect(from.source, from.outputPin, from.target, from.inputPin);
		const std::string problem = flow.Connect(to.source, to.outputPin, to.target, to.inputPin);
		if (!problem.empty())
			flow.Connect(from.source, from.outputPin, from.target, from.inputPin);
		return problem;
	}

	std::size_t RemoveNodes(FlowGraph& flow, const std::set<NodeId>& ids)
	{
		std::size_t removed = 0;
		for (const NodeId id : ids)
			if (flow.Remove(id))
				++removed;
		return removed;
	}

	std::vector<LinkRef> Links(const FlowGraph& flow)
	{
		std::vector<LinkRef> links;
		for (const auto& node : flow.Nodes())
			for (const NodeLink& connection : node->connections)
				links.push_back({ node->id, connection.outputPin, connection.target, connection.inputPin });
		return links;
	}

	std::vector<LinkRef> LinksInto(const FlowGraph& flow, NodeId target, PinId inputPin)
	{
		std::vector<LinkRef> links = Links(flow);
		std::erase_if(links, [&](const LinkRef& link) { return (link.target != target || link.inputPin != inputPin); });
		return links;
	}

	std::vector<LinkRef> LinksFrom(const FlowGraph& flow, NodeId source, PinId outputPin)
	{
		std::vector<LinkRef> links;
		if (const FlowNode* node = flow.Find(source))
			for (const NodeLink& connection : node->connections)
				if (connection.outputPin == outputPin)
					links.push_back({ source, connection.outputPin, connection.target, connection.inputPin });
		return links;
	}

	PinId FreeInput(const FlowGraph& flow, NodeId target, PinId wanted)
	{
		const FlowNode* node = flow.Find(target);
		if (node == nullptr || !OneLinkPerInput(*node) || LinksInto(flow, target, wanted).empty())
			return wanted;
		for (const PinInfo& pin : node->InputPins())
			if (LinksInto(flow, target, pin.id).empty())
				return pin.id;
		return kNoPin;
	}

	std::string AppendBeforeEnd(FlowGraph& flow, NodeId node)
	{
		const FlowNode* added = flow.Find(node);
		if (added == nullptr || node == kStartNodeId || node == kEndNodeId)
			return "unknown node";
		if (added->InputPins().empty() || added->OutputPins().empty())
			return "the node has no pins to link";
		const std::vector<LinkRef> all = Links(flow);
		if (std::any_of(all.begin(), all.end(), [&](const LinkRef& link) { return (link.source == node || link.target == node); }))
			return std::string();
		const PinId in = added->InputPins().front().id;
		const PinId out = added->OutputPins().front().id;
		const std::vector<LinkRef> intoEnd = LinksInto(flow, kEndNodeId, kPin1);
		if (intoEnd.empty())
		{
			const std::string problem = AddLink(flow, { kStartNodeId, kPin1, node, in });
			return (problem.empty() ? AddLink(flow, { node, out, kEndNodeId, kPin1 }) : problem);
		}
		const LinkRef last = intoEnd.back();
		RemoveLink(flow, last);
		std::string problem = AddLink(flow, { last.source, last.outputPin, node, in });
		if (problem.empty())
			problem = AddLink(flow, { node, out, kEndNodeId, last.inputPin });
		if (!problem.empty())
		{
			RemoveLink(flow, { last.source, last.outputPin, node, in });
			AddLink(flow, last);
		}
		return problem;
	}

	std::string OrderBefore(FlowGraph& flow, NodeId producer, NodeId consumer)
	{
		const FlowNode* first = flow.Find(producer);
		const FlowNode* second = flow.Find(consumer);
		if (first == nullptr || second == nullptr || producer == consumer)
			return std::string();
		if (producer == kStartNodeId || producer == kEndNodeId || consumer == kStartNodeId)
			return std::string();
		if (Reached(flow, producer, nullptr).count(consumer) != 0)
			return std::string();   // already in front
		if (first->InputPins().empty() || first->OutputPins().empty())
			return "the step has no pins to link";
		const PinId producerIn = first->InputPins().front().id;
		const PinId producerOut = first->OutputPins().front().id;
		std::vector<LinkRef> into;
		std::vector<LinkRef> outOf;
		for (const LinkRef& link : Links(flow))
		{
			if (link.target == producer)
				into.push_back(link);
			if (link.source == producer)
				outOf.push_back(link);
		}
		std::vector<LinkRef> intoConsumer;
		for (const LinkRef& link : Links(flow))
			if (link.target == consumer)
				intoConsumer.push_back(link);
		if (intoConsumer.size() != 1 || into.size() > 1 || outOf.size() > 1 || into.size() != outOf.size())
			return "the order of the steps was left as it is (the links are not a plain chain)";
		// Out of its place: its neighbours join up.
		if (!into.empty())
		{
			RemoveLink(flow, into.front());
			RemoveLink(flow, outOf.front());
			AddLink(flow, { into.front().source, into.front().outputPin, outOf.front().target, outOf.front().inputPin });
		}
		// Back in, right before the consumer (its one incoming link is not touched by the step leaving its place).
		const LinkRef current = intoConsumer.front();
		RemoveLink(flow, current);
		std::string problem = AddLink(flow, { current.source, current.outputPin, producer, producerIn });
		if (problem.empty())
			problem = AddLink(flow, { producer, producerOut, consumer, current.inputPin });
		return problem;
	}

	void ReplaceContent(FlowGraph& flow, const FlowGraph& other)
	{
		std::vector<NodeId> custom;
		for (const auto& node : flow.Nodes())
			if (node->id != kStartNodeId && node->id != kEndNodeId)
				custom.push_back(node->id);
		for (const NodeId id : custom)
			flow.Remove(id);
		for (const auto& node : other.Nodes())
		{
			if (node->id == kStartNodeId || node->id == kEndNodeId)
			{
				if (FlowNode* kept = flow.Find(node->id))
					CopyNode(*kept, *node);
				continue;
			}
			std::unique_ptr<FlowNode> copy = flow.Registry().Create(node->Type());
			if (!copy)
				continue;
			CopyNode(*copy, *node);
			flow.AddLoaded(std::move(copy));
		}
		// Data wires and frames come back too (an Undo used to drop them).
		for (const DataWire& wire : other.Wires())
			flow.ConnectData(wire.fromNode, wire.fromPort, wire.toNode, wire.toPort);
		flow.frames = other.frames;
		flow.name = other.name;
		flow.description = other.description;
		flow.section = other.section;
		flow.tags = other.tags;
		flow.stage = other.stage;
		flow.stepCap = other.stepCap;
	}

	void FlowUndo::Reset(const FlowGraph& flow)
	{
		current = FlowToXml(flow);
		undo.clear();
		redo.clear();
	}

	bool FlowUndo::Commit(const FlowGraph& flow)
	{
		std::string now = FlowToXml(flow);
		if (now == current)
			return false;
		undo.push_back(std::move(current));
		if (undo.size() > depth)
			undo.erase(undo.begin());
		redo.clear();
		current = std::move(now);
		return true;
	}

	bool FlowUndo::Undo(FlowGraph& flow)
	{
		if (undo.empty())
			return false;
		redo.push_back(current);
		current = undo.back();
		undo.pop_back();
		return Restore(flow, current);
	}

	bool FlowUndo::Redo(FlowGraph& flow)
	{
		if (redo.empty())
			return false;
		undo.push_back(current);
		current = redo.back();
		redo.pop_back();
		return Restore(flow, current);
	}

	bool FlowUndo::Restore(FlowGraph& flow, const std::string& xml)
	{
		const LoadedFlow loaded = FlowFromXml(flow.Registry(), xml);
		if (!loaded.flow)
			return false;
		ReplaceContent(flow, *loaded.flow);
		return true;
	}
}

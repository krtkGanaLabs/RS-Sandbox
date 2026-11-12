#include "RedSquirrelFlowControl.h"

#include <algorithm>
#include <cstdlib>
#include <sstream>

namespace redsquirrel
{
	namespace
	{
		struct ParallelFrame
		{
			NodeId parallel = 0;
			int expected = 0;
			int arrived = 0;
		};

		std::vector<ParallelFrame> ReadFrames(const std::map<std::string, std::string>& values)
		{
			std::vector<ParallelFrame> frames;
			const auto found = values.find(kParallelValue);
			if (found == values.end())
				return frames;
			std::istringstream lines(found->second);
			for (std::string line; std::getline(lines, line);)
			{
				std::istringstream fields(line);
				ParallelFrame frame;
				if (fields >> frame.parallel >> frame.expected >> frame.arrived)
					frames.push_back(frame);
			}
			return frames;
		}

		void WriteFrames(std::map<std::string, std::string>& values, const std::vector<ParallelFrame>& frames)
		{
			if (frames.empty())
			{
				values.erase(kParallelValue);
				return;
			}
			std::string text;
			for (const ParallelFrame& frame : frames)
				text += std::to_string(frame.parallel) + " " + std::to_string(frame.expected) + " " + std::to_string(frame.arrived) + "\n";
			values[kParallelValue] = text;
		}

		std::vector<NodeId> ReadDeferred(const std::map<std::string, std::string>& values)
		{
			std::vector<NodeId> deferred;
			const auto found = values.find(kDeferredValue);
			if (found == values.end())
				return deferred;
			std::istringstream items(found->second);
			for (std::string item; std::getline(items, item, ',');)
			{
				// A damaged checkpoint must not throw: what does not read as a node id is dropped.
				char* end = nullptr;
				const unsigned long node = std::strtoul(item.c_str(), &end, 10);
				if (!item.empty() && end != nullptr && *end == '\0' && node > 0 && node <= 0xFFFFFFul)
					deferred.push_back(static_cast<NodeId>(node));
			}
			return deferred;
		}

		void WriteDeferred(std::map<std::string, std::string>& values, const std::vector<NodeId>& deferred)
		{
			if (deferred.empty())
			{
				values.erase(kDeferredValue);
				return;
			}
			std::string text;
			for (const NodeId node : deferred)
				text += (text.empty() ? "" : ",") + std::to_string(node);
			values[kDeferredValue] = text;
		}

		std::string LoopKeyOf(NodeId loop)
		{
			return ("_loop." + std::to_string(loop));
		}
	}

	void RegisterControlNodes(FlowRegistry& registry)
	{
		registry.Register<NodeParallel>("Flow/Parallel");
		registry.Register<NodeJoin>("Flow/Join");
		registry.Register<NodeMerge>("Flow/Merge");
	}

	bool PullDeferred(std::map<std::string, std::string>& values, std::deque<NodeId>& pending)
	{
		std::vector<NodeId> deferred = ReadDeferred(values);
		if (deferred.empty())
			return false;
		pending.push_back(deferred.front());
		deferred.erase(deferred.begin());
		WriteDeferred(values, deferred);
		return true;
	}

	std::optional<std::string> OpenBranches(const FlowGraph& flow, const std::map<std::string, std::string>& values, NodeId* parallelId)
	{
		const std::vector<ParallelFrame> frames = ReadFrames(values);
		if (frames.empty())
			return std::nullopt;
		const ParallelFrame& open = frames.front();
		if (parallelId != nullptr)
			*parallelId = open.parallel;
		const FlowNode* parallel = flow.Find(open.parallel);
		const int missing = open.expected - open.arrived;
		return ("The Join after \"" + (parallel != nullptr ? parallel->name : std::string("Parallel")) + "\" waits for " + std::to_string(missing) +
			(missing == 1 ? " branch" : " branches") + " that ended elsewhere; link every branch to the Join");
	}

	std::optional<ErrorRoute> RouteError(const FlowGraph& flow, const FlowNode& node, const std::string& message, std::map<std::string, std::string>& values)
	{
		ErrorRoute route;
		if (node.Type() == "NodePlaceholder")
			return std::nullopt;   // an unknown step is never caught: the run stops on it
		for (const NodeLink& connection : node.connections)
			if (connection.outputPin == kErrorPin)
				route.next.push_back(connection.target);
		if (!route.next.empty())
		{
			values[kErrorValue] = message;
			values[kErrorStepValue] = node.name.empty() ? node.Type() : node.name;
			route.how = "on error";
			return route;
		}
		// The innermost ForEach decides; the other loops around it have no say.
		for (const NodeId loopId : flow.LoopsAround(node.id))
		{
			const FlowNode* loop = flow.Find(loopId);
			if (loop == nullptr || loop->Type() != "NodeForEach")
				continue;
			const std::string onError = loop->Text("onError");
			if (onError != "skip" && onError != "break")
				return std::nullopt;
			route.loop = loopId;
			route.how = onError;
			route.drop = flow.LoopBody(loopId);
			route.next = { loopId };
			const std::string item = loop->Text("itemTo").empty() ? std::string() : values[loop->Text("itemTo")];
			if (const std::string errorsTo = loop->Text("errorsTo"); !errorsTo.empty())
				values[errorsTo] += (item.empty() ? std::string() : item + ": ") + (node.name.empty() ? node.Type() : node.name) + ": " + message + "\n";
			if (onError == "break")
				values[LoopKeyOf(loopId) + ".break"] = "1";
			// Loops and branches inside the body start afresh in the next round.
			for (const NodeId inner : route.drop)
				values.erase(LoopKeyOf(inner));
			std::vector<NodeId> deferred = ReadDeferred(values);
			std::erase_if(deferred, [&](NodeId waiting) { return route.drop.count(waiting) != 0; });
			WriteDeferred(values, deferred);
			std::vector<ParallelFrame> frames = ReadFrames(values);
			std::erase_if(frames, [&](const ParallelFrame& frame) { return route.drop.count(frame.parallel) != 0; });
			WriteFrames(values, frames);
			return route;
		}
		return std::nullopt;
	}

	NodeParallel::NodeParallel()
	{
		AddProperty({ "branches", "Branches", PropertyKind::Number, "2", {}, "How many branches, 2 to 8; they run in this order" });
	}

	std::vector<PinInfo> NodeParallel::OutputPins() const
	{
		std::vector<PinInfo> pins;
		const int count = std::clamp(Number("branches", 2), 2, kMostBranches);
		for (int branch = 1; branch <= count; ++branch)
			pins.push_back({ static_cast<PinId>(branch), "Branch " + std::to_string(branch) });
		return pins;
	}

	NodeResult NodeParallel::Execute(FlowContext& context)
	{
		// Branch 1 runs now (the runner follows its links); the others wait in order, in front of what waited before.
		std::vector<NodeId> later;
		int expected = 0;
		for (const PinInfo& pin : OutputPins())
			for (const NodeLink& connection : connections)
				if (connection.outputPin == pin.id)
				{
					++expected;
					if (pin.id != kPin1)
						later.push_back(connection.target);
				}
		std::vector<NodeId> deferred = ReadDeferred(context.values);
		deferred.insert(deferred.begin(), later.begin(), later.end());
		WriteDeferred(context.values, deferred);
		std::vector<ParallelFrame> frames = ReadFrames(context.values);
		frames.insert(frames.begin(), ParallelFrame{ id, expected, 0 });
		WriteFrames(context.values, frames);
		return { NodeState::Done, kPin1 };
	}

	std::vector<std::string> NodeParallel::Problems() const
	{
		const int count = Number("branches", 2);
		if (count < 2 || count > kMostBranches)
			return { "2 to 8 branches" };
		return {};
	}

	NodeJoin::NodeJoin()
	{
		maxVisits = NodeParallel::kMostBranches + 1;   // one visit per branch
		AddProperty({ "merge", "Merges", PropertyKind::List, "", {}, "Values to put one after another into the output, one per line; empty merges none" });
		AddProperty({ "output", "Writes", PropertyKind::Text, "joined", {}, "The merged text" });
		AddProperty({ "waysIn", "Inputs", PropertyKind::Number, "2", {}, "How many inputs, 1 to 8: one per branch, each takes one link" });
	}

	namespace
	{
		std::vector<PinInfo> NumberedInputs(int count, const std::string& label)
		{
			std::vector<PinInfo> pins;
			for (int input = 1; input <= std::clamp(count, 1, NodeParallel::kMostBranches); ++input)
				pins.push_back({ static_cast<PinId>(input), label + " " + std::to_string(input) });
			return pins;
		}

		std::vector<std::string> InputsProblems(int count)
		{
			if (count < 1 || count > NodeParallel::kMostBranches)
				return { "1 to 8 inputs" };
			return {};
		}
	}

	std::vector<PinInfo> NodeJoin::InputPins() const
	{
		return NumberedInputs(Number("waysIn", 2), "Branch");
	}

	std::vector<std::string> NodeJoin::Problems() const
	{
		return InputsProblems(Number("waysIn", 2));
	}

	NodeMerge::NodeMerge()
	{
		maxVisits = NodeParallel::kMostBranches + 1;   // reached once per way in
		AddProperty({ "waysIn", "Inputs", PropertyKind::Number, "2", {}, "How many ways come in, 1 to 8; each input takes one link" });
	}

	std::vector<PinInfo> NodeMerge::InputPins() const
	{
		return NumberedInputs(Number("waysIn", 2), "In");
	}

	std::vector<std::string> NodeMerge::Problems() const
	{
		return InputsProblems(Number("waysIn", 2));
	}

	NodeResult NodeMerge::Execute(FlowContext& context)
	{
		(void)context;
		return { NodeState::Done, kPin1 };
	}

	NodeResult NodeJoin::Execute(FlowContext& context)
	{
		std::vector<ParallelFrame> frames = ReadFrames(context.values);
		if (!frames.empty())
		{
			ParallelFrame& frame = frames.front();
			++frame.arrived;
			if (frame.arrived < frame.expected)
			{
				const int missing = frame.expected - frame.arrived;
				WriteFrames(context.values, frames);
				return { NodeState::Done, kNoPin, "Waits for " + std::to_string(missing) + (missing == 1 ? " more branch" : " more branches") };
			}
			frames.erase(frames.begin());
			WriteFrames(context.values, frames);
		}
		const std::vector<std::string> merge = List("merge");
		if (!merge.empty() && !Text("output").empty())
		{
			std::string merged;
			for (const std::string& name : merge)
			{
				const auto found = context.values.find(name);
				if (found == context.values.end() || found->second.empty())
					continue;
				merged += "### " + name + "\n\n" + found->second + (found->second.back() == '\n' ? "\n" : "\n\n");
			}
			context.values[Text("output")] = merged;
		}
		return { NodeState::Done, kPin1 };
	}
}

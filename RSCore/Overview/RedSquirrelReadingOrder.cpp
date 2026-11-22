#include "RedSquirrelReadingOrder.h"

#include <algorithm>

namespace redsquirrel
{
	std::vector<std::size_t> ReadingOrder(const std::vector<ReadingNode>& nodes)
	{
		std::vector<std::size_t> order(nodes.size());
		for (std::size_t index = 0; index < order.size(); ++index)
			order[index] = index;
		std::stable_sort(order.begin(), order.end(), [&nodes](std::size_t left, std::size_t right)
		{
			const ReadingNode& first = nodes[left];
			const ReadingNode& second = nodes[right];
			if (first.entryPoint != second.entryPoint)
				return first.entryPoint;
			// Reached nodes by depth, unreached ones after them.
			const int firstDepth = first.depth < 0 ? 1 << 30 : first.depth;
			const int secondDepth = second.depth < 0 ? 1 << 30 : second.depth;
			if (firstDepth != secondDepth)
				return (firstDepth < secondDepth);
			if (first.leanedOn != second.leanedOn)
				return (first.leanedOn > second.leanedOn);
			return (first.size > second.size);
		});
		return order;
	}

	std::vector<int> DepthsFrom(std::size_t count, const std::vector<std::pair<std::size_t, std::size_t>>& edges, const std::vector<std::size_t>& entries)
	{
		std::vector<int> depth(count, -1);
		std::vector<std::vector<std::size_t>> next(count);
		for (const auto& [from, to] : edges)
			if (from < count && to < count)
				next[from].push_back(to);
		std::vector<std::size_t> frontier;
		for (const std::size_t entry : entries)
			if (entry < count && depth[entry] < 0)
			{
				depth[entry] = 0;
				frontier.push_back(entry);
			}
		for (std::size_t at = 0; at < frontier.size(); ++at)
			for (const std::size_t follower : next[frontier[at]])
				if (depth[follower] < 0)
				{
					depth[follower] = depth[frontier[at]] + 1;
					frontier.push_back(follower);
				}
		return depth;
	}

	bool IsEntryPointName(const std::string& name)
	{
		const std::size_t split = name.rfind("::");
		const std::string last = split == std::string::npos ? name : name.substr(split + 2);
		return (last == "main" || last == "wmain" || last == "WinMain" || last == "wWinMain");
	}

	bool TourMain(const std::string& label, const std::string& roleOrMeta)
	{
		return (label != "." && !label.empty() && roleOrMeta.find("tests") == std::string::npos && roleOrMeta.find("tooling") == std::string::npos);
	}

	std::vector<std::size_t> SelectTourSteps(const std::vector<TourCandidate>& candidates, std::size_t most)
	{
		std::vector<std::size_t> steps;
		for (int pass = 0; pass < 2 && steps.size() < most; ++pass)
			for (std::size_t index = 0; index < candidates.size(); ++index)
			{
				const bool taken = std::find(steps.begin(), steps.end(), index) != steps.end();
				if ((pass == 0 ? candidates[index].main : !taken) && steps.size() < most && (pass == 0 || steps.size() < 3))
					steps.push_back(index);
			}
		if (steps.empty() && !candidates.empty())
			steps.push_back(0);
		return steps;
	}

	ReadingNeighbours NeighboursOf(const std::vector<std::string>& names, const std::string& name)
	{
		const auto found = std::find(names.begin(), names.end(), name);
		ReadingNeighbours neighbours{ names.size(), names.size() };
		if (found == names.end())
			return neighbours;
		const std::size_t index = static_cast<std::size_t>(found - names.begin());
		if (index > 0)
			neighbours.previous = index - 1;
		if (index + 1 < names.size())
			neighbours.next = index + 1;
		return neighbours;
	}
}

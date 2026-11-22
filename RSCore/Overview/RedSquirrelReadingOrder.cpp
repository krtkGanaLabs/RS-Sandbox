#include "RedSquirrelReadingOrder.h"

#include <algorithm>

namespace redsquirrel
{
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

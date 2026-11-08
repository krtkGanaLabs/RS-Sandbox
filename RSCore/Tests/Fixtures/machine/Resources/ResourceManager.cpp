#include "ResourceManager.h"

#include "../Plot/PlotBuffer.h"
#include "../Sim/SimClock.h"

namespace machine
{
	namespace
	{
		std::vector<std::shared_ptr<AxisBase>> axes;
		PlotBuffer simulationPlot;
	}

	template <typename Resource>
	std::vector<std::shared_ptr<Resource>> ResourceManager::GetAllResourcesFromType()
	{
		return axes;
	}

	std::vector<std::shared_ptr<AxisBase>> ResourceManager::GetAllAxes()
	{
		return axes;
	}

	void ResourceManager::Add(std::shared_ptr<AxisBase> axis)
	{
		axes.push_back(std::move(axis));
	}

	// Real axes must home again after a switch between simulation and real.
	void ResourceManager::SetGlobalSimulation(bool simulation)
	{
		for (const std::shared_ptr<AxisBase>& axis : GetAllResourcesFromType<AxisBase>())
			axis->SetHomingIsDone(false);
		if (!simulation)
			SimClock::Reset();
		simulationPlot.Reset();
	}
}

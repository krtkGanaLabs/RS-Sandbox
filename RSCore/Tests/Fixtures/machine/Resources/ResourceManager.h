#pragma once

#include <memory>
#include <vector>

#include "../Axis/AxisBase.h"

namespace machine
{
	class ResourceManager
	{
	public:
		template <typename Resource>
		static std::vector<std::shared_ptr<Resource>> GetAllResourcesFromType();
		static std::vector<std::shared_ptr<AxisBase>> GetAllAxes();
		static void SetGlobalSimulation(bool simulation);
		static void Add(std::shared_ptr<AxisBase> axis);
	};
}

#pragma once

#include <memory>

#include "../Axis/AxisBase.h"

namespace machine
{
	class NodeMoveAxis
	{
	public:
		bool Execute();

	private:
		std::shared_ptr<AxisBase> axis;
		double target = 0.0;
		bool retriggerRunning = false;
	};
}

#pragma once

#include <functional>
#include <string>
#include <variant>

namespace machine
{
	namespace AxisCmd
	{
		struct Abs
		{
			double pos = 0.0;
			double vel = 0.0;
			bool retriggerable = false;
			std::function<void(bool)> done;
		};

		struct Rel
		{
			double dist = 0.0;
			double vel = 0.0;
			std::function<void(bool)> done;
		};

		struct Stop
		{
			std::function<void(bool)> done;
		};
	}

	using AxisCommand = std::variant<AxisCmd::Abs, AxisCmd::Rel, AxisCmd::Stop>;
}

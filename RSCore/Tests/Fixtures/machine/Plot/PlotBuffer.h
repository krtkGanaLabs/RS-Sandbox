#pragma once

#include <vector>

namespace machine
{
	class PlotBuffer
	{
	public:
		void Add(double value);
		void Reset();

	private:
		std::vector<double> values;
	};
}

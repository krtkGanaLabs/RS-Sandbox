#include "PlotBuffer.h"

namespace machine
{
	void PlotBuffer::Add(double value)
	{
		values.push_back(value);
	}

	void PlotBuffer::Reset()
	{
		values.clear();
	}
}

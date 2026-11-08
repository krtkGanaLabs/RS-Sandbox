#include "SimClock.h"

namespace machine
{
	namespace
	{
		double elapsed = 0.0;
	}

	void SimClock::Reset()
	{
		elapsed = 0.0;
	}

	double SimClock::Now()
	{
		return elapsed;
	}
}

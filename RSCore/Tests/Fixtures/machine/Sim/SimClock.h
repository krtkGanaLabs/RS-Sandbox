#pragma once

namespace machine
{
	class SimClock
	{
	public:
		static void Reset();
		static double Now();
	};
}

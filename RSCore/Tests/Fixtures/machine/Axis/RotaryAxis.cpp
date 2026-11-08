#include "RotaryAxis.h"

#include "../Common/Macros.h"

namespace machine
{
	std::string RotaryAxis::GetType() const
	{
		return STRINGIZE(RotaryAxis);
	}

	void RotaryAxis::Reset()
	{
		powerOnDone = false;
		AxisBase::Reset();
	}

	bool RotaryAxis::CmdStartAbs(const AxisCmd::Abs& command)
	{
		return command.vel > 0.0;
	}

	bool RotaryAxis::CmdRetrigger(const AxisCmd::Abs& command)
	{
		return command.vel > 0.0;
	}
}

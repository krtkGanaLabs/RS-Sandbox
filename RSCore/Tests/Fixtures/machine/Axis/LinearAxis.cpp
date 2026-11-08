#include "LinearAxis.h"

#include "../Common/Macros.h"

namespace machine
{
	std::string LinearAxis::GetType() const
	{
		return STRINGIZE(LinearAxis);
	}

	void LinearAxis::Reset()
	{
		powerOnDone = false;
		AxisBase::Reset();
	}

	bool LinearAxis::CmdStartAbs(const AxisCmd::Abs& command)
	{
		return command.vel > 0.0;
	}

}

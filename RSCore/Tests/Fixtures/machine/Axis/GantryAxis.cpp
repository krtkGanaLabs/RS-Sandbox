#include "GantryAxis.h"

#include "../Common/Macros.h"

namespace machine
{
	std::string GantryAxis::GetType() const
	{
		return STRINGIZE(GantryAxis);
	}

	void GantryAxis::Reset()
	{
		powerOnDone = false;
		AxisBase::Reset();
	}

	bool GantryAxis::CmdStartAbs(const AxisCmd::Abs& command)
	{
		return command.vel > 0.0;
	}

}

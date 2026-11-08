#pragma once

#include "AxisBase.h"

namespace machine
{
	class RotaryAxis : public AxisBase
	{
	public:
		std::string GetType() const override;
		void Reset() override;

	protected:
		bool CmdStartAbs(const AxisCmd::Abs& command) override;
		bool CmdRetrigger(const AxisCmd::Abs& command) override;
	private:
		bool powerOnDone = false;
	};
}

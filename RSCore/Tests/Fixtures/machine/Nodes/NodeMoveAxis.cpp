#include "NodeMoveAxis.h"

namespace machine
{
	bool NodeMoveAxis::Execute()
	{
		const AxisCmd::Abs command{ .pos = target, .vel = 10.0, .retriggerable = retriggerRunning, .done = {} };
		if (retriggerRunning && axis->Retrigger(command))
			return true;
		return axis->StartAbs(command);
	}
}

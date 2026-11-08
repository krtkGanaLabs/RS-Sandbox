#include "MotionMaster.h"

#include "../Axis/LinearAxis.h"
#include "../Common/Macros.h"
#include "../Resources/ResourceManager.h"

namespace machine
{
	// Releases the motion system: every axis of ours is reset so it powers on and homes again.
	void MotionMaster::Free()
	{
		for (const auto& axis : ResourceManager::GetAllAxes())
		{
			if (axis->GetType() == STRINGIZE(LinearAxis) || axis->GetType() == STRINGIZE(GantryAxis))
				axis->Reset();
		}
		LOG_INFO("motion system free");
	}
}

#pragma once
//
// Displays one axis.
// Module: ui
// Part of the invented machine code base of the demo world; it moves nothing real.
//

#include <string>
#include "../motion/AxisController.h"

namespace mach
{
class AxisPanel
{
public:
	// The axis to display.
	void Show(const AxisController* axis);
	// Name and homing state.
	std::string Title() const;
	// The position with a unit.
	std::string PositionText() const;
	// True when a move may be started.
	bool CanMove() const;
	// True when an axis is shown.
	bool Visible() const;

private:
	const AxisController* mAxis = nullptr;
};
}

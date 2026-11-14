#include "AxisPanel.h"

namespace mach
{
// The axis to display.
void AxisPanel::Show(const AxisController* axis)
{
	mAxis = axis;
}

// Name and homing state.
std::string AxisPanel::Title() const
{
	if (!mAxis)
		return "no axis";
	return (mAxis->IsHomed() ? "homed" : "not homed");
}

// The position with a unit.
std::string AxisPanel::PositionText() const
{
	if (!mAxis)
		return {};
	return std::to_string(mAxis->Position()) + " mm";
}

// True when a move may be started.
bool AxisPanel::CanMove() const
{
	return (mAxis && mAxis->IsHomed());
}

// True when an axis is shown.
bool AxisPanel::Visible() const
{
	return (mAxis != nullptr);
}
}

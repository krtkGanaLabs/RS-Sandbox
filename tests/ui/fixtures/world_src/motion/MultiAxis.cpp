#include "MultiAxis.h"

namespace mach
{
// Adds an axis to the group.
void MultiAxis::Add(AxisController* axis)
{
	mAxes.push_back(axis);
}

// Moves every axis; nothing moves when one target is refused.
bool MultiAxis::MoveAllTo(const std::vector<double>& targets)
{
	if (targets.size() != mAxes.size())
		return false;
	for (std::size_t index = 0; index < mAxes.size(); ++index)
	{
		if (!mAxes[index]->MoveTo(targets[index]))
			return false;
	}
	return true;
}

// Steps all axes.
void MultiAxis::Step(double seconds)
{
	for (AxisController* axis : mAxes)
		axis->Step(seconds);
}

// True when every axis is in position.
bool MultiAxis::AllInPosition() const
{
	for (const AxisController* axis : mAxes)
	{
		if (!axis->InPosition())
			return false;
	}
	return true;
}

// Number of axes in the group.
std::size_t MultiAxis::Count() const
{
	return mAxes.size();
}
}

#pragma once
//
// A group of axes that move together.
// Module: motion
// Part of the invented machine code base of the demo world; it moves nothing real.
//

#include <vector>
#include "AxisController.h"

namespace mach
{
class MultiAxis
{
public:
	// Adds an axis to the group.
	void Add(AxisController* axis);
	// Moves every axis; nothing moves when one target is refused.
	bool MoveAllTo(const std::vector<double>& targets);
	// Steps all axes.
	void Step(double seconds);
	// True when every axis is in position.
	bool AllInPosition() const;
	// Number of axes in the group.
	std::size_t Count() const;

private:
	std::vector<AxisController*> mAxes;
};
}

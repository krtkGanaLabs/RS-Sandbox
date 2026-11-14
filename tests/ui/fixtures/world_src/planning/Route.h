#pragma once
//
// A list of grid cells from start to goal.
// Module: planning
// Part of the invented machine code base of the demo world; it moves nothing real.
//

#include <vector>

namespace mach
{
class Route
{
public:
	// Adds a cell to the route.
	void Append(int cell);
	// Number of cells.
	std::size_t Length() const;
	// True when there is no route.
	bool Empty() const;
	// Cell number at the position.
	int At(std::size_t index) const;
	// Turns the route around.
	void Reverse();
	// Removes all cells.
	void Clear();

private:
	std::vector<int> mCells;
};
}

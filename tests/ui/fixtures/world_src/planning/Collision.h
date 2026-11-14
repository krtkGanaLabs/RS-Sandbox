#pragma once
//
// Collision checks of cells and straight segments.
// Module: planning
// Part of the invented machine code base of the demo world; it moves nothing real.
//

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include "Grid.h"

namespace mach
{
class Collision
{
public:
	// Minimum distance to a blocked cell.
	void SetClearance(double clearance);
	// True when the cell is free.
	bool CellFree(const Grid& grid, int column, int row) const;
	// Walks a straight line over the grid.
	bool SegmentFree(const Grid& grid, int fromColumn, int fromRow, int toColumn, int toRow) const;
	// The clearance.
	double Clearance() const;

private:
	double mClearance = 1.0;
};
}

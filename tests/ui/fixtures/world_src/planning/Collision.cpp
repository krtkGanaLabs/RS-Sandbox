#include "Collision.h"

namespace mach
{
// Minimum distance to a blocked cell.
void Collision::SetClearance(double clearance)
{
	mClearance = clearance;
}

// True when the cell is free.
bool Collision::CellFree(const Grid& grid, int column, int row) const
{
	return grid.IsFree(column, row);
}

// Walks a straight line over the grid.
bool Collision::SegmentFree(const Grid& grid, int fromColumn, int fromRow, int toColumn, int toRow) const
{
	const int steps = std::max(std::abs(toColumn - fromColumn), std::abs(toRow - fromRow));
	for (int step = 0; step <= steps; ++step)
	{
		const double share = (steps == 0 ? 0.0 : static_cast<double>(step) / steps);
		const int column = static_cast<int>(std::lround(fromColumn + share * (toColumn - fromColumn)));
		const int row = static_cast<int>(std::lround(fromRow + share * (toRow - fromRow)));
		if (!CellFree(grid, column, row))
			return false;
	}
	return true;
}

// The clearance.
double Collision::Clearance() const
{
	return mClearance;
}
}

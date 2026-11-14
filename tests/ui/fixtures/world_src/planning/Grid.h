#pragma once
//
// A grid of stations with blocked cells.
// Module: planning
// Part of the invented machine code base of the demo world; it moves nothing real.
//

#include <vector>

namespace mach
{
class Grid
{
public:
	// Sets the size; all cells are free.
	void Resize(int width, int height);
	// True when the cell exists.
	bool Inside(int column, int row) const;
	// Marks a cell as blocked.
	void Block(int column, int row);
	// True for an existing, free cell.
	bool IsFree(int column, int row) const;
	// Columns.
	int Width() const;
	// Rows.
	int Height() const;

private:
	int mWidth = 0;
	int mHeight = 0;
	std::vector<bool> mBlocked;
};
}

#include "Grid.h"

namespace mach
{
// Sets the size; all cells are free.
void Grid::Resize(int width, int height)
{
	mWidth = width;
	mHeight = height;
	mBlocked.assign(static_cast<std::size_t>(width) * height, false);
}

// True when the cell exists.
bool Grid::Inside(int column, int row) const
{
	return (column >= 0 && row >= 0 && column < mWidth && row < mHeight);
}

// Marks a cell as blocked.
void Grid::Block(int column, int row)
{
	if (Inside(column, row))
		mBlocked[static_cast<std::size_t>(row) * mWidth + column] = true;
}

// True for an existing, free cell.
bool Grid::IsFree(int column, int row) const
{
	return (Inside(column, row) && !mBlocked[static_cast<std::size_t>(row) * mWidth + column]);
}

// Columns.
int Grid::Width() const
{
	return mWidth;
}

// Rows.
int Grid::Height() const
{
	return mHeight;
}
}

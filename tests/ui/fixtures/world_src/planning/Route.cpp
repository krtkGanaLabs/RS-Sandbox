#include "Route.h"

namespace mach
{
// Adds a cell to the route.
void Route::Append(int cell)
{
	mCells.push_back(cell);
}

// Number of cells.
std::size_t Route::Length() const
{
	return mCells.size();
}

// True when there is no route.
bool Route::Empty() const
{
	return mCells.empty();
}

// Cell number at the position.
int Route::At(std::size_t index) const
{
	return mCells.at(index);
}

// Turns the route around.
void Route::Reverse()
{
	std::vector<int> turned(mCells.rbegin(), mCells.rend());
	mCells = std::move(turned);
}

// Removes all cells.
void Route::Clear()
{
	mCells.clear();
}
}

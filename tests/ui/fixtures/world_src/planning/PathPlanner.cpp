#include "PathPlanner.h"

namespace mach
{
// The grid to plan on.
void PathPlanner::SetGrid(const Grid* grid)
{
	mGrid = grid;
}

// Breadth-first search between two cells; empty when there is none.
Route PathPlanner::Plan(int fromCell, int toCell)
{
	Route route;
	if (!mGrid)
		return route;
	const int width = mGrid->Width();
	std::vector<int> parent(static_cast<std::size_t>(width) * mGrid->Height(), -2);
	std::queue<int> open;
	parent[fromCell] = -1;
	open.push(fromCell);
	while (!open.empty())
	{
		const int cell = open.front();
		open.pop();
		if (cell == toCell)
			break;
		for (const int next : Neighbours(cell))
		{
			if (parent[next] != -2)
				continue;
			parent[next] = cell;
			open.push(next);
		}
	}
	if (parent[toCell] == -2)
		return route;
	for (int cell = toCell; cell != -1; cell = parent[cell])
		route.Append(cell);
	route.Reverse();
	return route;
}

// The free cells next to a cell.
std::vector<int> PathPlanner::Neighbours(int cell)
{
	std::vector<int> found;
	const int width = mGrid->Width();
	const int column = cell % width;
	const int row = cell / width;
	if (mCollision.CellFree(*mGrid, column + 1, row))
		found.push_back(cell + 1);
	if (mCollision.CellFree(*mGrid, column - 1, row))
		found.push_back(cell - 1);
	if (mCollision.CellFree(*mGrid, column, row + 1))
		found.push_back(cell + width);
	if (mCollision.CellFree(*mGrid, column, row - 1))
		found.push_back(cell - width);
	return found;
}

// Number of steps between two cells, or -1.
int PathPlanner::Cost(int fromCell, int toCell)
{
	const Route route = Plan(fromCell, toCell);
	return (route.Empty() ? -1 : static_cast<int>(route.Length()) - 1);
}
}

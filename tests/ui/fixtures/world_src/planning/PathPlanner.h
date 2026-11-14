#pragma once
//
// Finds the shortest route between two stations.
// Module: planning
// Part of the invented machine code base of the demo world; it moves nothing real.
//

#include <queue>
#include <vector>
#include "Grid.h"
#include "Route.h"
#include "Collision.h"

namespace mach
{
class PathPlanner
{
public:
	// The grid to plan on.
	void SetGrid(const Grid* grid);
	// Breadth-first search between two cells; empty when there is none.
	Route Plan(int fromCell, int toCell);
	// The free cells next to a cell.
	std::vector<int> Neighbours(int cell);
	// Number of steps between two cells, or -1.
	int Cost(int fromCell, int toCell);

private:
	const Grid* mGrid = nullptr;
	Collision mCollision;
};
}

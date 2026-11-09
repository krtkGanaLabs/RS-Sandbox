#pragma once

#include "imgui.h"
#include "RedSquirrelGraphLayout.h"
#include "RedSquirrelTheme.h"

namespace redsquirrel
{
	struct GraphView
	{
		ImVec2 pan{ 0.0f, 0.0f };
		float zoom = 0.0f;        // 0: fit the figure on the next draw
		int dragging = -1;
		bool moved = false;
		int highlighted = -1;   // set by the caller, e.g. the hovered table row
		int clicked = -1;       // the node clicked without moving it, this frame only
		bool elbows = false;    // columns of boxes (flowcharts): links between columns run in right angles through the gaps
	};

	// Wheel zooms, right or middle drag pans, left drag moves a node when `editable`
	// (the node is then pinned). Returns true once when a moved node is let go.
	bool DrawGraphCanvas(const RedSquirrelTheme& theme, GraphFigure& figure, GraphView& view, ImVec2 size, bool editable);

	// A flowchart (rows top to bottom, branches in columns to the right) spaced by the real size of its boxes, so no
	// box covers another: each row as tall as its box plus a gap, each column as wide as its widest box plus a gap.
	void TidyFlowchart(GraphFigure& figure);
}

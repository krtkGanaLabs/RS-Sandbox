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
		// The canvas only grows: to the drawing's own height first, then a step taller per click, or over the whole window.
		int taller = 0;         // steps added by the reader, each half the height the caller gave
		bool full = false;      // drawn over the whole window until closed (Esc)
		float shownHeight = 0.0f;   // the height drawn last time; a change fits the figure again
		std::size_t fittedNodes = 0;   // the boxes there were at the last fit: a figure that arrives or grows is fitted again
	};

	// Wheel zooms, right or middle drag pans, left drag moves a node when `editable`
	// (the node is then pinned). Returns true once when a moved node is let go. `size.y` is the least height: the canvas
	// grows to fit the drawing, and its corner buttons make it taller by steps or open it over the whole window.
	bool DrawGraphCanvas(const RedSquirrelTheme& theme, GraphFigure& figure, GraphView& view, ImVec2 size, bool editable);

	// A flowchart (rows top to bottom, branches in columns to the right) spaced by the real size of its boxes, so no
	// box covers another: each row as tall as its box plus a gap, each column as wide as its widest box plus a gap.
	void TidyFlowchart(GraphFigure& figure);
}

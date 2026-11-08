#pragma once

#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace redsquirrel
{
	struct GraphNode
	{
		std::string id;
		std::string label;
		std::string kind;       // e.g. "module", "focus", "caller", "callee"
		std::string detail;     // shown on hover, e.g. a file path or sizes
		float weight = 1.0f;
		float x = 0.0f;
		float y = 0.0f;
		bool pinned = false;    // placed by the person; layout keeps it
	};

	struct FigureEdge
	{
		size_t from = 0;
		size_t to = 0;
		float weight = 1.0f;
		bool dashed = false;   // inferred by the resolver, not certain, or a hand-over rather than a call
		std::string label{};   // drawn at the middle of the line: "may run", "hands over", "reads" ...
	};

	struct GraphFigure
	{
		std::vector<GraphNode> nodes;
		std::vector<FigureEdge> edges;

		std::optional<size_t> IndexOf(std::string_view id) const;
		// Adds the edge when both ends exist; returns false otherwise.
		bool Connect(std::string_view from, std::string_view to, float weight = 1.0f);
	};

	// Deterministic force layout (same input, same picture). Pinned nodes do not move.
	void LayoutGraph(GraphFigure& figure, int iterations = 250);

	// Positions as plain text, one "id<TAB>x<TAB>y" line per pinned node.
	std::string SaveLayout(const GraphFigure& figure);
	// Applies saved positions to the nodes that still exist and pins them.
	void LoadLayout(GraphFigure& figure, std::string_view saved);

	struct SvgColors
	{
		std::string background = "#FFFFFF";
		std::string node = "#F4E3DA";
		std::string border = "#C9472C";
		std::string text = "#1B1B1F";
		std::string edge = "#8A8F98";
	};

	std::string ExportSvg(const GraphFigure& figure, const SvgColors& colors = {});
}

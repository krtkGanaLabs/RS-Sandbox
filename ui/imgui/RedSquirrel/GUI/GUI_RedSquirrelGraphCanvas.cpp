#include "GUI_RedSquirrelGraphCanvas.h"

#include <algorithm>
#include <cmath>

#include "GUI_RedSquirrelThemeRuntime.h"

namespace redsquirrel
{
	namespace
	{
		Token BorderFor(const std::string& kind)
		{
			if (kind == "focus")
				return Token::Accent;
			if (kind == "caller")
				return Token::Info;
			if (kind == "callee")
				return Token::Success;
			return Token::Border;
		}

		// Boxes keep their screen size at every zoom so labels stay readable; only positions scale.
		ImVec2 NodeHalfSize(const GraphNode& node)
		{
			const ImVec2 text = ImGui::CalcTextSize(node.label.c_str());
			return ImVec2(text.x * 0.5f + 10.0f, text.y * 0.5f + 6.0f);
		}

		void Fit(const GraphFigure& figure, GraphView& view, ImVec2 size)
		{
			float minX = 0.0f, minY = 0.0f, maxX = 0.0f, maxY = 0.0f;
			for (size_t index = 0; index < figure.nodes.size(); ++index)
			{
				const GraphNode& node = figure.nodes[index];
				minX = index == 0 ? node.x : (std::min)(minX, node.x);
				maxX = index == 0 ? node.x : (std::max)(maxX, node.x);
				minY = index == 0 ? node.y : (std::min)(minY, node.y);
				maxY = index == 0 ? node.y : (std::max)(maxY, node.y);
			}
			view.zoom = std::clamp((std::min)(size.x / (maxX - minX + 240.0f), size.y / (maxY - minY + 120.0f)), 0.2f, 1.5f);
			view.pan = ImVec2(-(minX + maxX) * 0.5f, -(minY + maxY) * 0.5f);
		}
	}

	bool DrawGraphCanvas(const RedSquirrelTheme& theme, GraphFigure& figure, GraphView& view, ImVec2 size, bool editable)
	{
		const ImVec2 origin = ImGui::GetCursorScreenPos();
		size.x = (std::max)(size.x, 50.0f);
		size.y = (std::max)(size.y, 50.0f);
		ImGui::InvisibleButton("##graphCanvas", size,
			ImGuiButtonFlags_MouseButtonLeft | ImGuiButtonFlags_MouseButtonRight | ImGuiButtonFlags_MouseButtonMiddle);
		const bool hovered = ImGui::IsItemHovered();
		const ImGuiIO& io = ImGui::GetIO();
		if (view.zoom <= 0.0f)
			Fit(figure, view, size);

		const ImVec2 centre(origin.x + size.x * 0.5f, origin.y + size.y * 0.5f);
		auto toScreen = [&](float x, float y) {
			return ImVec2(centre.x + (x + view.pan.x) * view.zoom, centre.y + (y + view.pan.y) * view.zoom);
		};

		if (hovered && io.MouseWheel != 0.0f)
			view.zoom = std::clamp(view.zoom * std::pow(1.1f, io.MouseWheel), 0.1f, 4.0f);
		if (ImGui::IsItemActive() && (ImGui::IsMouseDragging(ImGuiMouseButton_Right) || ImGui::IsMouseDragging(ImGuiMouseButton_Middle)))
		{
			view.pan.x += io.MouseDelta.x / view.zoom;
			view.pan.y += io.MouseDelta.y / view.zoom;
		}

		int hoveredNode = -1;
		for (size_t index = 0; index < figure.nodes.size(); ++index)
		{
			const GraphNode& node = figure.nodes[index];
			const ImVec2 at = toScreen(node.x, node.y);
			const ImVec2 half = NodeHalfSize(node);
			if (hovered && std::fabs(io.MousePos.x - at.x) <= half.x && std::fabs(io.MousePos.y - at.y) <= half.y)
				hoveredNode = static_cast<int>(index);
		}
		view.clicked = -1;
		if (hoveredNode >= 0 && ImGui::IsMouseReleased(ImGuiMouseButton_Left) && !view.moved && ImGui::IsItemHovered())
			view.clicked = hoveredNode;
		if (editable && hoveredNode >= 0 && ImGui::IsItemClicked(ImGuiMouseButton_Left))
		{
			view.dragging = hoveredNode;
			view.moved = false;
		}
		bool released = false;
		if (view.dragging >= 0)
		{
			if (ImGui::IsMouseDown(ImGuiMouseButton_Left))
			{
				GraphNode& node = figure.nodes[static_cast<size_t>(view.dragging)];
				node.x += io.MouseDelta.x / view.zoom;
				node.y += io.MouseDelta.y / view.zoom;
				if (io.MouseDelta.x != 0.0f || io.MouseDelta.y != 0.0f)
				{
					node.pinned = true;
					view.moved = true;
				}
			}
			else
			{
				released = view.moved;
				view.dragging = -1;
			}
		}

		ImDrawList* drawList = ImGui::GetWindowDrawList();
		drawList->PushClipRect(origin, ImVec2(origin.x + size.x, origin.y + size.y), true);
		drawList->AddRectFilled(origin, ImVec2(origin.x + size.x, origin.y + size.y), ToU32(theme.Get(Token::Surface1)),
			theme.metrics.Scaled(theme.metrics.radiusMedium));

		const ImU32 edgeColor = ToU32(theme.Get(Token::TextMuted));
		for (const FigureEdge& edge : figure.edges)
		{
			const GraphNode& from = figure.nodes[edge.from];
			const GraphNode& to = figure.nodes[edge.to];
			const ImVec2 start = toScreen(from.x, from.y);
			const ImVec2 end = toScreen(to.x, to.y);
			const float dx = end.x - start.x;
			const float dy = end.y - start.y;
			const float length = (std::max)(std::sqrt(dx * dx + dy * dy), 1.0f);
			const ImVec2 half = NodeHalfSize(to);
			const float thickness = (std::min)(1.0f + std::log1p(edge.weight) * 0.5f, 3.0f);
			if (std::fabs(dx) < 40.0f * view.zoom && std::fabs(dy) > 1.0f)
			{
				// Same column: bow out to the left so the line does not cross the boxes between them.
				const ImVec2 fromSide(start.x - NodeHalfSize(from).x, start.y);
				const ImVec2 toSide(end.x - half.x, end.y);
				const ImVec2 bow((std::min)(fromSide.x, toSide.x) - 30.0f - std::fabs(dy) * 0.15f, (start.y + end.y) * 0.5f);
				drawList->AddBezierQuadratic(fromSide, bow, toSide, edgeColor, thickness);
				drawList->AddTriangleFilled(toSide, ImVec2(toSide.x - 8.0f, toSide.y - 4.0f), ImVec2(toSide.x - 8.0f, toSide.y + 4.0f), edgeColor);
				continue;
			}
			// Stop the arrow at the target's box edge.
			const float scale = (std::min)(half.x / (std::fabs(dx) + 0.001f), half.y / (std::fabs(dy) + 0.001f));
			const ImVec2 tip(end.x - dx * (std::min)(scale, 1.0f), end.y - dy * (std::min)(scale, 1.0f));
			if (edge.dashed)   // inferred by the resolver
				for (float at = 0.0f; at < 1.0f; at += 0.08f)
					drawList->AddLine(ImVec2(start.x + (tip.x - start.x) * at, start.y + (tip.y - start.y) * at),
						ImVec2(start.x + (tip.x - start.x) * (std::min)(at + 0.05f, 1.0f), start.y + (tip.y - start.y) * (std::min)(at + 0.05f, 1.0f)),
						edgeColor, thickness);
			else
				drawList->AddLine(start, tip, edgeColor, thickness);
			const ImVec2 back(tip.x - dx / length * 8.0f, tip.y - dy / length * 8.0f);
			const ImVec2 side(-dy / length * 4.0f, dx / length * 4.0f);
			drawList->AddTriangleFilled(tip, ImVec2(back.x + side.x, back.y + side.y), ImVec2(back.x - side.x, back.y - side.y), edgeColor);
			if (!edge.label.empty() && view.zoom > 0.6f)   // "may run", "hands over", "reads": what kind of link this is
			{
				const ImVec2 labelSize = ImGui::CalcTextSize(edge.label.c_str());
				drawList->AddText(ImVec2((start.x + tip.x - labelSize.x) * 0.5f, (start.y + tip.y) * 0.5f - labelSize.y), ToU32(theme.Get(Token::TextMuted)),
					edge.label.c_str());
			}
		}

		const float rounding = theme.metrics.Scaled(theme.metrics.radiusMedium);
		for (size_t index = 0; index < figure.nodes.size(); ++index)
		{
			const GraphNode& node = figure.nodes[index];
			const ImVec2 at = toScreen(node.x, node.y);
			const ImVec2 half = NodeHalfSize(node);
			const ImVec2 min(at.x - half.x, at.y - half.y);
			const ImVec2 max(at.x + half.x, at.y + half.y);
			const bool marked = static_cast<int>(index) == view.highlighted;
			const bool lit = marked || static_cast<int>(index) == hoveredNode || static_cast<int>(index) == view.dragging;
			drawList->AddRectFilled(min, max, ToU32(theme.Get(lit ? Token::CardEnd : Token::Surface2)), rounding);
			drawList->AddRect(min, max, ToU32(theme.Get(marked ? Token::Accent : BorderFor(node.kind))), rounding, 0,
				node.kind == "focus" || marked ? 2.5f : 1.5f);
			drawList->AddText(ImVec2(min.x + 10.0f, min.y + 6.0f), ToU32(theme.Get(Token::Text)), node.label.c_str());
		}
		drawList->PopClipRect();

		if (hoveredNode >= 0 && view.dragging < 0 && !figure.nodes[static_cast<size_t>(hoveredNode)].detail.empty())
			ImGui::SetTooltip("%s", figure.nodes[static_cast<size_t>(hoveredNode)].detail.c_str());
		return released;
	}
}

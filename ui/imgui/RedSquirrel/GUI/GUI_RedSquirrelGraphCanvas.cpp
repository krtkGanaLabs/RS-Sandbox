#include "GUI_RedSquirrelGraphCanvas.h"

#include <cstdint>
#include <string>

#include "IconsFontAwesome7.h"

#include <vector>

#include <algorithm>
#include <cmath>
#include <map>

#include "GUI_RedSquirrelThemeRuntime.h"
#include "GUI_RedSquirrelWidgets.h"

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
			// Flowcharts: where it starts, how it leaves, and the jumps, each in its own colour.
			if (kind == "start")
				return Token::Accent;
			if (kind == "return" || kind == "end")
				return Token::Success;
			if (kind == "jump")
				return Token::Warning;
			return Token::Border;
		}

		// A light wash of the border colour inside the box, so the kinds read at a glance.
		Rgba FillFor(const RedSquirrelTheme& theme, const std::string& kind, bool lit)
		{
			const Rgba base = theme.Get(lit ? Token::CardEnd : Token::Surface2);
			const Token border = BorderFor(kind);
			if (border == Token::Border)
				return base;
			return Mix(base, theme.Get(border), 0.16f);
		}

		// Boxes keep their screen size at every zoom so labels stay readable; only positions scale.
		ImVec2 NodeHalfSize(const GraphNode& node)
		{
			const ImVec2 text = ImGui::CalcTextSize(node.label.c_str());
			return ImVec2(text.x * 0.5f + 10.0f, text.y * 0.5f + 6.0f);
		}

		void Fit(const GraphFigure& figure, GraphView& view, ImVec2 size)
		{
			// The drawing's bounds, boxes included.
			float minX = 0.0f, minY = 0.0f, maxX = 0.0f, maxY = 0.0f;
			for (size_t index = 0; index < figure.nodes.size(); ++index)
			{
				const GraphNode& node = figure.nodes[index];
				const ImVec2 half = NodeHalfSize(node);
				minX = index == 0 ? node.x - half.x : (std::min)(minX, node.x - half.x);
				maxX = index == 0 ? node.x + half.x : (std::max)(maxX, node.x + half.x);
				minY = index == 0 ? node.y - half.y : (std::min)(minY, node.y - half.y);
				maxY = index == 0 ? node.y + half.y : (std::max)(maxY, node.y + half.y);
			}
			const float margin = 24.0f;
			const float fits = (std::min)((size.x - margin * 2.0f) / (std::max)(maxX - minX, 1.0f), (size.y - margin * 2.0f) / (std::max)(maxY - minY, 1.0f));
			// Fitted whole when it stays readable; else as small as still reads, from the top left, drag for the rest.
			constexpr float kSmallestReadable = 0.72f;
			view.zoom = std::clamp(fits, kSmallestReadable, 1.25f);
			const float shownWidth = (maxX - minX) * view.zoom;
			const float shownHeight = (maxY - minY) * view.zoom;
			// The pan puts a figure point at the canvas centre: centre what fits, and pin to the top left what does not.
			const float centreX = shownWidth + margin * 2.0f <= size.x ? (minX + maxX) * 0.5f : minX + (size.x * 0.5f - margin) / view.zoom;
			const float centreY = shownHeight + margin * 2.0f <= size.y ? (minY + maxY) * 0.5f : minY + (size.y * 0.5f - margin) / view.zoom;
			view.pan = ImVec2(-centreX, -centreY);
		}
	}

	void TidyFlowchart(GraphFigure& figure)
	{
		constexpr float kRowGap = 18.0f;
		constexpr float kColumnGap = 48.0f;
		constexpr float kRowStep = 64.0f;      // FigureOfFlow's spacing, used only to read the row and column back
		constexpr float kColumnStep = 300.0f;
		constexpr std::size_t kLongestLabel = 38;   // a side panel holds two columns of these
		std::map<int, float> columnWidth;
		std::map<int, float> rowHeight;
		for (GraphNode& node : figure.nodes)
			if (node.label.size() > kLongestLabel)
			{
				std::size_t cut = kLongestLabel - 3;
				while (cut > 0 && (static_cast<unsigned char>(node.label[cut]) & 0xC0) == 0x80)
					--cut;
				node.label = node.label.substr(0, cut) + "...";
			}
		for (const GraphNode& node : figure.nodes)
		{
			const ImVec2 half = NodeHalfSize(node);
			const int column = static_cast<int>(std::lround(node.x / kColumnStep));
			const int row = static_cast<int>(std::lround(node.y / kRowStep));
			columnWidth[column] = (std::max)(columnWidth[column], half.x * 2.0f);
			rowHeight[row] = (std::max)(rowHeight[row], half.y * 2.0f);
		}
		std::map<int, float> columnX;
		float x = 0.0f;
		for (const auto& [column, width] : columnWidth)
		{
			columnX[column] = x;   // the column's left edge: boxes line up on it
			x += width + kColumnGap;
		}
		std::map<int, float> rowY;
		float y = 0.0f;
		for (const auto& [row, height] : rowHeight)
		{
			rowY[row] = y + height * 0.5f;
			y += height + kRowGap;
		}
		for (GraphNode& node : figure.nodes)
		{
			node.x = columnX[static_cast<int>(std::lround(node.x / kColumnStep))] + NodeHalfSize(node).x;
			node.y = rowY[static_cast<int>(std::lround(node.y / kRowStep))];
		}
	}

	namespace
	{
		bool DrawCanvasBody(const RedSquirrelTheme& theme, GraphFigure& figure, GraphView& view, ImVec2 size, bool editable);

		// How tall the drawing is at full size, with room around it.
		float FigureHeight(const GraphFigure& figure)
		{
			if (figure.nodes.empty())
				return 0.0f;
			float top = figure.nodes.front().y;
			float bottom = top;
			for (const GraphNode& node : figure.nodes)
			{
				top = (std::min)(top, node.y - NodeHalfSize(node).y);
				bottom = (std::max)(bottom, node.y + NodeHalfSize(node).y);
			}
			return (bottom - top + 100.0f);
		}

		// The canvas's corner: taller by a step, back to its own size, or over the whole window.
		void DrawSizeButtons(const RedSquirrelTheme& theme, GraphView& view, ImVec2 origin, ImVec2 size)
		{
			const float button = ImGui::GetFrameHeight();
			const float gap = theme.metrics.Scaled(4.0f);
			ImGui::SetCursorScreenPos(ImVec2(origin.x + size.x - (button + gap) * 3.0f, origin.y + gap));
			ImGui::PushStyleColor(ImGuiCol_Button, ToVec4(theme.Get(Token::Surface2)));
			ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, button * 0.5f);
			if (IconOnlyButton(ICON_FA_ARROWS_UP_DOWN, ImVec2(button, button)) && view.taller < 6)
				++view.taller;
			if (ImGui::IsItemHovered())
				ImGui::SetTooltip("Taller by a step");
			ImGui::SameLine(0.0f, gap);
			ImGui::BeginDisabled(view.taller == 0);
			if (IconOnlyButton(ICON_FA_COMPRESS, ImVec2(button, button)))
			{
				view.taller = 0;
				view.zoom = 0.0f;
			}
			ImGui::EndDisabled();
			if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
				ImGui::SetTooltip("Back to its own size");
			ImGui::SameLine(0.0f, gap);
			if (IconOnlyButton(ICON_FA_EXPAND, ImVec2(button, button)))
			{
				view.full = true;
				view.zoom = 0.0f;
			}
			if (ImGui::IsItemHovered())
				ImGui::SetTooltip("Over the whole window (Esc closes)");
			ImGui::PopStyleVar();
			ImGui::PopStyleColor();
		}
	}

	bool DrawGraphCanvas(const RedSquirrelTheme& theme, GraphFigure& figure, GraphView& view, ImVec2 size, bool editable)
	{
		ImGui::PushID(&view);
		const ImVec2 origin = ImGui::GetCursorScreenPos();
		size.x = (std::max)(size.x, 50.0f);
		size.y = (std::max)(size.y, 50.0f);
		// Grow to the drawing (up to two and a half times what was given), then by the reader's steps.
		const float given = size.y;
		size.y = std::clamp(FigureHeight(figure), given, given * 2.5f) + given * 0.5f * static_cast<float>(view.taller);
		if (std::fabs(size.y - view.shownHeight) > 1.0f && !view.full)
		{
			view.shownHeight = size.y;
			view.zoom = 0.0f;
		}
		bool released = false;
		if (view.full)
		{
			// The whole window: the inline place keeps its size and says where the figure went.
			ImGui::Dummy(size);
			ImGui::GetWindowDrawList()->AddRectFilled(origin, ImVec2(origin.x + size.x, origin.y + size.y), ToU32(theme.Get(Token::Surface1)),
				theme.metrics.Scaled(theme.metrics.radiusMedium));
			ImGui::GetWindowDrawList()->AddText(ImVec2(origin.x + theme.metrics.Space(3), origin.y + theme.metrics.Space(3)), ToU32(theme.Get(Token::TextMuted)),
				"Shown over the whole window");
			const ImGuiViewport* viewport = ImGui::GetMainViewport();
			ImGui::SetNextWindowPos(viewport->WorkPos);
			ImGui::SetNextWindowSize(viewport->WorkSize);
			ImGui::SetNextWindowFocus();
			const std::string name = "##graphFull" + std::to_string(reinterpret_cast<std::uintptr_t>(&view));
			ImGui::PushStyleColor(ImGuiCol_WindowBg, ToVec4(theme.Get(Token::Surface0)));
			if (ImGui::Begin(name.c_str(), nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoDocking
				| ImGuiWindowFlags_NoMove))
			{
				if (ImGui::Button(ICON_FA_XMARK "  Close") || ImGui::IsKeyPressed(ImGuiKey_Escape))
				{
					view.full = false;
					view.zoom = 0.0f;
				}
				ImGui::SameLine();
				ImGui::TextDisabled("Wheel zooms, right drag pans");
				const ImVec2 fullOrigin = ImGui::GetCursorScreenPos();
				const ImVec2 fullSize = ImGui::GetContentRegionAvail();
				ImGui::SetNextItemAllowOverlap();
				released = DrawCanvasBody(theme, figure, view, fullSize, editable);
				(void)fullOrigin;
			}
			ImGui::End();
			ImGui::PopStyleColor();
			ImGui::PopID();
			return released;
		}
		ImGui::SetNextItemAllowOverlap();
		released = DrawCanvasBody(theme, figure, view, size, editable);
		const ImVec2 after = ImGui::GetCursorScreenPos();
		if (ImGui::IsMouseHoveringRect(origin, ImVec2(origin.x + size.x, origin.y + size.y)) || view.taller > 0)
		{
			DrawSizeButtons(theme, view, origin, size);
			ImGui::SetCursorScreenPos(after);
			ImGui::Dummy(ImVec2(0.0f, 0.0f));
		}
		ImGui::PopID();
		return released;
	}

	namespace
	{
	bool DrawCanvasBody(const RedSquirrelTheme& theme, GraphFigure& figure, GraphView& view, ImVec2 size, bool editable)
	{
		const ImVec2 origin = ImGui::GetCursorScreenPos();
		size.x = (std::max)(size.x, 50.0f);
		size.y = (std::max)(size.y, 50.0f);
		ImGui::InvisibleButton("##graphCanvas", size,
			ImGuiButtonFlags_MouseButtonLeft | ImGuiButtonFlags_MouseButtonRight | ImGuiButtonFlags_MouseButtonMiddle);
		const bool hovered = ImGui::IsItemHovered();
		const ImGuiIO& io = ImGui::GetIO();
		// Fit when asked, and when the boxes came after the first fit (a picture filled in the background): fitting
		// an empty figure would leave the boxes off to the side once they arrive.
		if ((view.zoom <= 0.0f || view.fittedNodes != figure.nodes.size()) && !figure.nodes.empty() && view.dragging < 0)
		{
			Fit(figure, view, size);
			view.fittedNodes = figure.nodes.size();
		}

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
			const float fromLeft = start.x - NodeHalfSize(from).x;
			const float toLeft = end.x - half.x;
			const bool sameColumn = view.elbows ? std::fabs(toLeft - fromLeft) < 40.0f * view.zoom : std::fabs(dx) < 40.0f * view.zoom;
			if (view.elbows && sameColumn && dy > 0.0f && dy < (NodeHalfSize(from).y + half.y) * 2.4f)
			{
				// The next box down: a short straight arrow, the flow reads like a list.
				const float x = (std::max)(fromLeft, toLeft) + 18.0f * view.zoom;
				const ImVec2 tipDown(x, end.y - half.y);
				drawList->AddLine(ImVec2(x, start.y + NodeHalfSize(from).y), tipDown, edgeColor, thickness);
				drawList->AddTriangleFilled(tipDown, ImVec2(x - 4.0f, tipDown.y - 7.0f), ImVec2(x + 4.0f, tipDown.y - 7.0f), edgeColor);
				if (!edge.label.empty() && view.zoom > 0.6f)
					drawList->AddText(ImVec2(x + 5.0f, start.y + NodeHalfSize(from).y), ToU32(theme.Get(Token::TextMuted)), edge.label.c_str());
				continue;
			}
			if (sameColumn && std::fabs(dy) > 1.0f)
			{
				// Same column: bow out to the left so the line does not cross the boxes between them.
				const ImVec2 fromSide(start.x - NodeHalfSize(from).x, start.y);
				const ImVec2 toSide(end.x - half.x, end.y);
				const ImVec2 bow((std::min)(fromSide.x, toSide.x) - 30.0f - std::fabs(dy) * 0.15f, (start.y + end.y) * 0.5f);
				drawList->AddBezierQuadratic(fromSide, bow, toSide, edgeColor, thickness);
				drawList->AddTriangleFilled(toSide, ImVec2(toSide.x - 8.0f, toSide.y - 4.0f), ImVec2(toSide.x - 8.0f, toSide.y + 4.0f), edgeColor);
				continue;
			}
			if (view.elbows && !sameColumn)
			{
				// Between columns: out of the box's side, along its row to the gap before the target's column, along
				// the gap to the target's row, then in. Links into one box share the gap, so they meet instead of
				// crossing the boxes on the way. Boxes line up on their left edge, so columns are told by that edge.
				const bool right = toLeft > fromLeft;
				const float sign = right ? 1.0f : -1.0f;
				const ImVec2 fromSide(start.x + sign * NodeHalfSize(from).x, start.y);
				const ImVec2 toSide(end.x - sign * half.x, end.y);
				const float laneX = toSide.x - sign * 16.0f * view.zoom;
				const float corner = (std::min)(8.0f * view.zoom, std::fabs(end.y - start.y) * 0.5f);
				const float down = end.y >= start.y ? 1.0f : -1.0f;
				std::vector<ImVec2> points = { fromSide };
				if (corner > 0.5f)
				{
					points.push_back(ImVec2(laneX - sign * corner, start.y));
					for (int step = 1; step <= 4; ++step)   // the rounded corners, as short pieces
					{
						const float t = static_cast<float>(step) / 4.0f;
						points.push_back(ImVec2(laneX - sign * corner * (1.0f - std::sin(t * 1.5708f)), start.y + down * corner * (1.0f - std::cos(t * 1.5708f))));
					}
					points.push_back(ImVec2(laneX, end.y - down * corner));
					for (int step = 1; step <= 4; ++step)
					{
						const float t = static_cast<float>(step) / 4.0f;
						points.push_back(ImVec2(laneX + sign * corner * (1.0f - std::cos(t * 1.5708f)), end.y - down * corner * (1.0f - std::sin(t * 1.5708f))));
					}
				}
				else
					points.push_back(ImVec2(laneX, start.y));
				points.push_back(toSide);
				if (edge.dashed)
				{
					// Inferred links stay dashed: 6 on, 5 off along the whole path.
					float carried = 0.0f;
					for (std::size_t index = 1; index < points.size(); ++index)
					{
						const ImVec2 a = points[index - 1];
						const ImVec2 b = points[index];
						const float piece = std::sqrt((b.x - a.x) * (b.x - a.x) + (b.y - a.y) * (b.y - a.y));
						for (float along = 0.0f; along < piece; along += 1.0f)
						{
							const float phase = std::fmod(carried + along, 11.0f);
							if (phase < 6.0f)
							{
								const float dashEnd = (std::min)(piece, along + 6.0f - phase);
								drawList->AddLine(ImVec2(a.x + (b.x - a.x) * along / piece, a.y + (b.y - a.y) * along / piece),
									ImVec2(a.x + (b.x - a.x) * dashEnd / piece, a.y + (b.y - a.y) * dashEnd / piece), edgeColor, thickness);
								along = dashEnd;
							}
							else
								along += 10.0f - phase;
						}
						carried += piece;
					}
				}
				else
					drawList->AddPolyline(points.data(), static_cast<int>(points.size()), edgeColor, ImDrawFlags_None, thickness);
				drawList->AddTriangleFilled(toSide, ImVec2(toSide.x - sign * 8.0f, toSide.y - 4.0f), ImVec2(toSide.x - sign * 8.0f, toSide.y + 4.0f), edgeColor);
				if (!edge.label.empty() && view.zoom > 0.6f)
				{
					const ImVec2 labelSize = ImGui::CalcTextSize(edge.label.c_str());
					drawList->AddText(ImVec2(right ? fromSide.x + 6.0f : fromSide.x - 6.0f - labelSize.x, start.y - labelSize.y - 1.0f),
						ToU32(theme.Get(Token::TextMuted)), edge.label.c_str());
				}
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
			drawList->AddRectFilled(min, max, ToU32(FillFor(theme, node.kind, lit)), rounding);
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
}

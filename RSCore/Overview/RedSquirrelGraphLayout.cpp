#include "RedSquirrelGraphLayout.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>

namespace redsquirrel
{
	namespace
	{
		constexpr float kPi = 3.14159265f;
		constexpr float kSpacing = 140.0f;   // preferred distance between linked nodes
		constexpr float kGravity = 0.5f;    // pull toward the middle, so nodes without links stay in the picture

		std::string Escape(std::string_view text)
		{
			std::string escaped;
			for (char character : text)
			{
				switch (character)
				{
				case '<': escaped += "&lt;"; break;
				case '>': escaped += "&gt;"; break;
				case '&': escaped += "&amp;"; break;
				case '"': escaped += "&quot;"; break;
				default:  escaped += character; break;
				}
			}
			return escaped;
		}
	}

	std::optional<size_t> GraphFigure::IndexOf(std::string_view id) const
	{
		for (size_t index = 0; index < nodes.size(); ++index)
			if (nodes[index].id == id)
				return index;
		return std::nullopt;
	}

	bool GraphFigure::Connect(std::string_view from, std::string_view to, float weight)
	{
		const auto fromIndex = IndexOf(from);
		const auto toIndex = IndexOf(to);
		if (!fromIndex || !toIndex || *fromIndex == *toIndex)
			return false;
		edges.push_back({ *fromIndex, *toIndex, weight });
		return true;
	}

	void LayoutGraph(GraphFigure& figure, int iterations)
	{
		const size_t count = figure.nodes.size();
		if (count == 0)
			return;
		const float startRadius = kSpacing * std::sqrt(static_cast<float>(count));
		for (size_t index = 0; index < count; ++index)
		{
			GraphNode& node = figure.nodes[index];
			if (node.pinned)
				continue;
			const float angle = 2.0f * kPi * static_cast<float>(index) / static_cast<float>(count);
			node.x = startRadius * std::cos(angle);
			node.y = startRadius * std::sin(angle);
		}

		std::vector<float> moveX(count);
		std::vector<float> moveY(count);
		for (int step = 0; step < iterations; ++step)
		{
			const float temperature = kSpacing * (1.0f - static_cast<float>(step) / static_cast<float>(iterations)) + 1.0f;
			std::fill(moveX.begin(), moveX.end(), 0.0f);
			std::fill(moveY.begin(), moveY.end(), 0.0f);
			for (size_t first = 0; first < count; ++first)
			{
				for (size_t second = first + 1; second < count; ++second)
				{
					const float dx = figure.nodes[first].x - figure.nodes[second].x;
					const float dy = figure.nodes[first].y - figure.nodes[second].y;
					const float distance = (std::max)(std::sqrt(dx * dx + dy * dy), 0.01f);
					const float push = kSpacing * kSpacing / distance;
					moveX[first] += dx / distance * push;
					moveY[first] += dy / distance * push;
					moveX[second] -= dx / distance * push;
					moveY[second] -= dy / distance * push;
				}
			}
			for (const FigureEdge& edge : figure.edges)
			{
				const float dx = figure.nodes[edge.from].x - figure.nodes[edge.to].x;
				const float dy = figure.nodes[edge.from].y - figure.nodes[edge.to].y;
				const float distance = (std::max)(std::sqrt(dx * dx + dy * dy), 0.01f);
				const float pull = distance * distance / kSpacing * (std::min)(1.0f + std::log1p(edge.weight) * 0.3f, 2.0f);
				moveX[edge.from] -= dx / distance * pull;
				moveY[edge.from] -= dy / distance * pull;
				moveX[edge.to] += dx / distance * pull;
				moveY[edge.to] += dy / distance * pull;
			}
			float middleX = 0.0f;
			float middleY = 0.0f;
			for (const GraphNode& node : figure.nodes)
			{
				middleX += node.x / static_cast<float>(count);
				middleY += node.y / static_cast<float>(count);
			}
			for (size_t index = 0; index < count; ++index)
			{
				moveX[index] -= (figure.nodes[index].x - middleX) * kGravity;
				moveY[index] -= (figure.nodes[index].y - middleY) * kGravity;
			}
			for (size_t index = 0; index < count; ++index)
			{
				GraphNode& node = figure.nodes[index];
				const float length = std::sqrt(moveX[index] * moveX[index] + moveY[index] * moveY[index]);
				if (node.pinned || length < 0.0001f)
					continue;
				const float limited = (std::min)(length, temperature);
				node.x += moveX[index] / length * limited;
				node.y += moveY[index] / length * limited;
			}
		}

		// The forces treat nodes as points, but a box is as wide as its label: push overlapping boxes apart
		// along the axis where they overlap least, a few rounds, pinned ones staying put.
		const auto halfWidth = [&](const GraphNode& node) { return (static_cast<float>(node.label.size()) * 7.0f + 24.0f) * 0.5f + 6.0f; };
		constexpr float kHalfHeight = 22.0f;
		for (int round = 0; round < 40; ++round)
		{
			bool moved = false;
			for (size_t first = 0; first < count; ++first)
				for (size_t second = first + 1; second < count; ++second)
				{
					GraphNode& a = figure.nodes[first];
					GraphNode& b = figure.nodes[second];
					const float overlapX = halfWidth(a) + halfWidth(b) - std::abs(a.x - b.x);
					const float overlapY = kHalfHeight * 2.0f - std::abs(a.y - b.y);
					if (overlapX <= 0.0f || overlapY <= 0.0f || (a.pinned && b.pinned))
						continue;
					const bool alongX = overlapX < overlapY;
					const float push = (alongX ? overlapX : overlapY) * ((a.pinned || b.pinned) ? 1.0f : 0.5f);
					const float direction = (alongX ? a.x - b.x : a.y - b.y) >= 0.0f ? 1.0f : -1.0f;
					float& aAxis = alongX ? a.x : a.y;
					float& bAxis = alongX ? b.x : b.y;
					if (!a.pinned)
						aAxis += direction * push;
					if (!b.pinned)
						bAxis -= direction * push;
					moved = true;
				}
			if (!moved)
				break;
		}

		// Nodes without any link are only pushed away by the others and drift to the edge of the picture,
		// leaving most of it empty. They go in rows just under the linked ones instead.
		std::vector<bool> linked(count, false);
		for (const FigureEdge& edge : figure.edges)
			linked[edge.from] = linked[edge.to] = true;
		float left = 0.0f, right = 0.0f, bottom = 0.0f;
		bool anyLinked = false;
		for (size_t index = 0; index < count; ++index)
		{
			if (!linked[index])
				continue;
			const GraphNode& node = figure.nodes[index];
			left = anyLinked ? (std::min)(left, node.x) : node.x;
			right = anyLinked ? (std::max)(right, node.x) : node.x;
			bottom = anyLinked ? (std::max)(bottom, node.y) : node.y;
			anyLinked = true;
		}
		if (!anyLinked)
			return;   // nothing is linked: the circle the layout started from is as good as any
		const float rowWidth = (std::max)(right - left, kSpacing * 3.0f);
		float x = left;
		float y = bottom + kSpacing;
		for (size_t index = 0; index < count; ++index)
		{
			GraphNode& node = figure.nodes[index];
			if (linked[index] || node.pinned)
				continue;
			if (x > left + rowWidth)
			{
				x = left;
				y += kSpacing * 0.5f;
			}
			node.x = x + halfWidth(node);
			node.y = y;
			x += halfWidth(node) * 2.0f + 12.0f;
		}
	}

	std::string SaveLayout(const GraphFigure& figure)
	{
		std::string saved;
		char numbers[64];
		for (const GraphNode& node : figure.nodes)
		{
			if (!node.pinned)
				continue;
			std::snprintf(numbers, sizeof(numbers), "\t%.1f\t%.1f\n", node.x, node.y);
			saved += node.id + numbers;
		}
		return saved;
	}

	void LoadLayout(GraphFigure& figure, std::string_view saved)
	{
		while (!saved.empty())
		{
			const size_t end = saved.find('\n');
			const std::string_view line = saved.substr(0, end);
			saved = end == std::string_view::npos ? std::string_view() : saved.substr(end + 1);
			const size_t firstTab = line.find('\t');
			const size_t secondTab = line.find('\t', firstTab + 1);
			if (firstTab == std::string_view::npos || secondTab == std::string_view::npos)
				continue;
			const auto index = figure.IndexOf(line.substr(0, firstTab));
			if (!index)
				continue;
			GraphNode& node = figure.nodes[*index];
			node.x = std::strtof(std::string(line.substr(firstTab + 1, secondTab - firstTab - 1)).c_str(), nullptr);
			node.y = std::strtof(std::string(line.substr(secondTab + 1)).c_str(), nullptr);
			node.pinned = true;
		}
	}

	namespace
	{
		// "may run", "hands over": a small word on the line, in the line's colour. The words are fixed, so no escaping.
		std::string EdgeLabel(const std::string& label, float x, float y, const SvgColors& colors)
		{
			if (label.empty())
				return std::string();
			char buffer[256];
			std::snprintf(buffer, sizeof(buffer), "<text x=\"%.1f\" y=\"%.1f\" font-size=\"10\" text-anchor=\"middle\" fill=\"%s\">%s</text>\n",
				x, y, colors.edge.c_str(), label.c_str());
			return buffer;
		}
	}

	std::string ExportSvg(const GraphFigure& figure, const SvgColors& colors)
	{
		constexpr float nodeHeight = 28.0f;
		constexpr float characterWidth = 7.5f;
		float minX = 0.0f, minY = 0.0f, maxX = 0.0f, maxY = 0.0f;
		for (size_t index = 0; index < figure.nodes.size(); ++index)
		{
			const GraphNode& node = figure.nodes[index];
			const float halfWidth = 12.0f + node.label.size() * characterWidth * 0.5f;
			minX = index == 0 ? node.x - halfWidth : (std::min)(minX, node.x - halfWidth);
			maxX = index == 0 ? node.x + halfWidth : (std::max)(maxX, node.x + halfWidth);
			minY = index == 0 ? node.y - nodeHeight : (std::min)(minY, node.y - nodeHeight);
			maxY = index == 0 ? node.y + nodeHeight : (std::max)(maxY, node.y + nodeHeight);
		}
		for (const FigureEdge& edge : figure.edges)   // room for the curves that bow out to the left
		{
			const GraphNode& from = figure.nodes[edge.from];
			const GraphNode& to = figure.nodes[edge.to];
			if (std::fabs(to.x - from.x) < 40.0f && std::fabs(to.y - from.y) > 1.0f)
				minX = (std::min)(minX, (std::min)(from.x - from.label.size() * characterWidth * 0.5f, to.x - to.label.size() * characterWidth * 0.5f) -
					60.0f - std::fabs(to.y - from.y) * 0.15f);
		}
		char buffer[512];
		std::snprintf(buffer, sizeof(buffer),
			"<svg xmlns=\"http://www.w3.org/2000/svg\" viewBox=\"%.0f %.0f %.0f %.0f\" font-family=\"Roboto, Arial, sans-serif\" font-size=\"13\">\n"
			"<rect x=\"%.0f\" y=\"%.0f\" width=\"%.0f\" height=\"%.0f\" fill=\"%s\"/>\n",
			minX - 20, minY - 20, maxX - minX + 40, maxY - minY + 40, minX - 20, minY - 20, maxX - minX + 40, maxY - minY + 40,
			colors.background.c_str());
		std::string svg = buffer;
		std::snprintf(buffer, sizeof(buffer), "<defs><marker id=\"arrow\" viewBox=\"0 0 10 10\" refX=\"10\" refY=\"5\" markerWidth=\"7\" "
			"markerHeight=\"7\" orient=\"auto\"><path d=\"M0,0 L10,5 L0,10 z\" fill=\"%s\"/></marker></defs>\n", colors.edge.c_str());
		svg += buffer;
		for (const FigureEdge& edge : figure.edges)
		{
			const GraphNode& from = figure.nodes[edge.from];
			const GraphNode& to = figure.nodes[edge.to];
			const char* dash = edge.dashed ? " stroke-dasharray=\"5 4\"" : "";
			if (std::fabs(to.x - from.x) < 40.0f && std::fabs(to.y - from.y) > 1.0f)
			{
				// Same column: bow out to the left so the line does not cross the boxes between them.
				const float fromEdge = from.x - (12.0f + from.label.size() * characterWidth * 0.5f);
				const float toEdge = to.x - (12.0f + to.label.size() * characterWidth * 0.5f);
				const float bow = (std::min)(fromEdge, toEdge) - 40.0f - std::fabs(to.y - from.y) * 0.15f;
				std::snprintf(buffer, sizeof(buffer),
					"<path d=\"M%.1f,%.1f Q%.1f,%.1f %.1f,%.1f\" fill=\"none\" stroke=\"%s\" stroke-width=\"1.5\"%s marker-end=\"url(#arrow)\"/>\n",
					fromEdge, from.y, bow, (from.y + to.y) * 0.5f, toEdge, to.y, colors.edge.c_str(), dash);
				svg += buffer;
				svg += EdgeLabel(edge.label, bow, (from.y + to.y) * 0.5f, colors);
				continue;
			}
			// End at the target's box, so the arrow head shows.
			const float dx = to.x - from.x;
			const float dy = to.y - from.y;
			const float halfWidth = 12.0f + to.label.size() * characterWidth * 0.5f;
			const float scale = (std::min)(halfWidth / (std::fabs(dx) + 0.001f), nodeHeight * 0.5f / (std::fabs(dy) + 0.001f));
			const float tipX = to.x - dx * (std::min)(scale, 1.0f);
			const float tipY = to.y - dy * (std::min)(scale, 1.0f);
			std::snprintf(buffer, sizeof(buffer),
				"<line x1=\"%.1f\" y1=\"%.1f\" x2=\"%.1f\" y2=\"%.1f\" stroke=\"%s\" stroke-width=\"1.5\"%s marker-end=\"url(#arrow)\"/>\n",
				from.x, from.y, tipX, tipY, colors.edge.c_str(), dash);
			svg += buffer;
			svg += EdgeLabel(edge.label, (from.x + tipX) * 0.5f, (from.y + tipY) * 0.5f - 4.0f, colors);
		}
		for (const GraphNode& node : figure.nodes)
		{
			const float halfWidth = 12.0f + node.label.size() * characterWidth * 0.5f;
			std::snprintf(buffer, sizeof(buffer),
				"<rect x=\"%.1f\" y=\"%.1f\" width=\"%.1f\" height=\"%.1f\" rx=\"10\" fill=\"%s\" stroke=\"%s\" stroke-width=\"%s\"/>\n",
				node.x - halfWidth, node.y - nodeHeight * 0.5f, halfWidth * 2.0f, nodeHeight, colors.node.c_str(), colors.border.c_str(),
				node.kind == "focus" ? "3" : "1.5");
			svg += buffer;
			std::snprintf(buffer, sizeof(buffer), "<text x=\"%.1f\" y=\"%.1f\" text-anchor=\"middle\" fill=\"%s\">", node.x, node.y + 4.5f,
				colors.text.c_str());
			svg += buffer + Escape(node.label) + "</text>\n";
		}
		return svg + "</svg>\n";
	}
}

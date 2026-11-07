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
		char buffer[512];
		std::snprintf(buffer, sizeof(buffer),
			"<svg xmlns=\"http://www.w3.org/2000/svg\" viewBox=\"%.0f %.0f %.0f %.0f\" font-family=\"Roboto, Arial, sans-serif\" font-size=\"13\">\n"
			"<rect x=\"%.0f\" y=\"%.0f\" width=\"%.0f\" height=\"%.0f\" fill=\"%s\"/>\n",
			minX - 20, minY - 20, maxX - minX + 40, maxY - minY + 40, minX - 20, minY - 20, maxX - minX + 40, maxY - minY + 40,
			colors.background.c_str());
		std::string svg = buffer;
		for (const FigureEdge& edge : figure.edges)
		{
			const GraphNode& from = figure.nodes[edge.from];
			const GraphNode& to = figure.nodes[edge.to];
			std::snprintf(buffer, sizeof(buffer), "<line x1=\"%.1f\" y1=\"%.1f\" x2=\"%.1f\" y2=\"%.1f\" stroke=\"%s\" stroke-width=\"1.5\"/>\n",
				from.x, from.y, to.x, to.y, colors.edge.c_str());
			svg += buffer;
		}
		for (const GraphNode& node : figure.nodes)
		{
			const float halfWidth = 12.0f + node.label.size() * characterWidth * 0.5f;
			std::snprintf(buffer, sizeof(buffer),
				"<rect x=\"%.1f\" y=\"%.1f\" width=\"%.1f\" height=\"%.1f\" rx=\"10\" fill=\"%s\" stroke=\"%s\" stroke-width=\"1.5\"/>\n",
				node.x - halfWidth, node.y - nodeHeight * 0.5f, halfWidth * 2.0f, nodeHeight, colors.node.c_str(), colors.border.c_str());
			svg += buffer;
			std::snprintf(buffer, sizeof(buffer), "<text x=\"%.1f\" y=\"%.1f\" text-anchor=\"middle\" fill=\"%s\">", node.x, node.y + 4.5f,
				colors.text.c_str());
			svg += buffer + Escape(node.label) + "</text>\n";
		}
		return svg + "</svg>\n";
	}
}

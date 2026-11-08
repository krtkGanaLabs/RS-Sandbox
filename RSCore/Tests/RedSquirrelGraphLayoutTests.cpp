#include <gtest/gtest.h>

#include <algorithm>
#include <cmath>
#include <string>

#include "RedSquirrelGraphLayout.h"

using namespace redsquirrel;

namespace
{
	GraphFigure Sample()
	{
		GraphFigure figure;
		for (const char* id : { "core", "ui", "io", "net", "util" })
			figure.nodes.push_back({ id, id, "module", "", 1.0f });
		figure.Connect("ui", "core");
		figure.Connect("io", "core");
		figure.Connect("net", "io");
		figure.Connect("core", "util");
		return figure;
	}

	float Distance(const GraphNode& a, const GraphNode& b) { return std::hypot(a.x - b.x, a.y - b.y); }
}

TEST(RedSquirrelGraphLayout, SameInputGivesTheSamePicture)
{
	GraphFigure first = Sample();
	GraphFigure second = Sample();
	LayoutGraph(first);
	LayoutGraph(second);
	for (size_t index = 0; index < first.nodes.size(); ++index)
	{
		EXPECT_EQ(first.nodes[index].x, second.nodes[index].x);
		EXPECT_EQ(first.nodes[index].y, second.nodes[index].y);
	}
}

TEST(RedSquirrelGraphLayout, NodesKeepApartAndLinksStayClose)
{
	GraphFigure figure = Sample();
	LayoutGraph(figure);
	for (size_t first = 0; first < figure.nodes.size(); ++first)
		for (size_t second = first + 1; second < figure.nodes.size(); ++second)
			EXPECT_TRUE(Distance(figure.nodes[first], figure.nodes[second]) > 60.0f);
	EXPECT_TRUE(Distance(figure.nodes[1], figure.nodes[0]) < Distance(figure.nodes[1], figure.nodes[3]));   // ui-core vs ui-net
}

TEST(RedSquirrelGraphLayout, PinnedNodesStayAndSurviveSaveAndLoad)
{
	GraphFigure figure = Sample();
	figure.nodes[0].x = 500.0f;
	figure.nodes[0].y = -20.0f;
	figure.nodes[0].pinned = true;
	LayoutGraph(figure);
	EXPECT_EQ(figure.nodes[0].x, 500.0f);

	const std::string saved = SaveLayout(figure);
	EXPECT_EQ(saved, "core\t500.0\t-20.0\n");
	GraphFigure fresh = Sample();
	LoadLayout(fresh, saved + "gone\t1\t2\nbroken line\n");
	EXPECT_TRUE(fresh.nodes[0].pinned);
	EXPECT_EQ(fresh.nodes[0].y, -20.0f);
	EXPECT_FALSE(fresh.nodes[1].pinned);
}

TEST(RedSquirrelGraphLayout, ConnectIgnoresUnknownAndSelfLinks)
{
	GraphFigure figure = Sample();
	const size_t before = figure.edges.size();
	EXPECT_FALSE(figure.Connect("ui", "missing"));
	EXPECT_FALSE(figure.Connect("ui", "ui"));
	EXPECT_EQ(figure.edges.size(), before);
}

TEST(RedSquirrelGraphLayout, SvgEscapesLabels)
{
	GraphFigure figure;
	figure.nodes.push_back({ "a", "Map<K, V> & more", "module", "" });
	const std::string svg = ExportSvg(figure);
	EXPECT_TRUE(svg.find("Map&lt;K, V&gt; &amp; more") != std::string::npos);
	EXPECT_TRUE(svg.rfind("</svg>") != std::string::npos);
}

TEST(RedSquirrelGraphLayout, NodesWithoutLinksStayInThePicture)
{
	GraphFigure figure;
	for (int index = 0; index < 30; ++index)
		figure.nodes.push_back({ "m" + std::to_string(index), "m", "module", "", 1.0f });
	for (int index = 1; index < 30; ++index)
		figure.Connect("m" + std::to_string(index), "m" + std::to_string((index - 1) / 3));   // a tree of modules
	for (const char* loose : { ".", "tools" })
		figure.nodes.push_back({ loose, loose, "module", "", 1.0f });
	LayoutGraph(figure);

	float centreX = 0.0f, centreY = 0.0f;
	for (int index = 0; index < 30; ++index)
	{
		centreX += figure.nodes[index].x / 30.0f;
		centreY += figure.nodes[index].y / 30.0f;
	}
	float linkedReach = 0.0f;
	for (int index = 0; index < 30; ++index)
		linkedReach = (std::max)(linkedReach, std::hypot(figure.nodes[index].x - centreX, figure.nodes[index].y - centreY));
	for (size_t index = 30; index < figure.nodes.size(); ++index)
	{
		const float reach = std::hypot(figure.nodes[index].x - centreX, figure.nodes[index].y - centreY);
		EXPECT_LT(reach, linkedReach * 1.5f);   // near the rest, not thousands of units away
	}
	for (size_t first = 0; first < figure.nodes.size(); ++first)
		for (size_t second = first + 1; second < figure.nodes.size(); ++second)
			EXPECT_GT(Distance(figure.nodes[first], figure.nodes[second]), 40.0f);
}

TEST(RedSquirrelGraphLayout, NodesWithoutLinksSitJustUnderTheRest)
{
	GraphFigure figure = Sample();
	for (const char* id : { "docs", "docs/backend", "tools/ui" })
		figure.nodes.push_back({ id, id, "module", "", 1.0f });
	LayoutGraph(figure);
	float bottom = figure.nodes[0].y;
	float left = figure.nodes[0].x;
	for (size_t index = 0; index < 5; ++index)
	{
		bottom = (std::max)(bottom, figure.nodes[index].y);
		left = (std::min)(left, figure.nodes[index].x);
	}
	for (size_t index = 5; index < figure.nodes.size(); ++index)
	{
		EXPECT_GT(figure.nodes[index].y, bottom);            // under the linked ones
		EXPECT_LT(figure.nodes[index].y, bottom + 400.0f);   // but close, not at the edge of the world
		EXPECT_GE(figure.nodes[index].x, left - 1.0f);
	}
}

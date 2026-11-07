#include <gtest/gtest.h>

#include <cmath>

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

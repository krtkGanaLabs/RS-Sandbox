#include <gtest/gtest.h>

#include "RedSquirrelExplorerTree.h"

using namespace redsquirrel;

namespace
{
	ExplorerNode Sample()
	{
		ExplorerProjectInput app{ "APACEApp", "APACEApp/APACEApp.vcxproj", "", {
			{ "APACEApp/src/Axis.cpp", "Source Files/Motion", true },
			{ "APACEApp/src/Axis.h", "Header Files", true },
			{ "APACEApp/README.md", "", false } } };
		ExplorerProjectInput basler{ "BaslerPlugin", "Plugins/Basler/BaslerPlugin.vcxproj", "Plugins/Cameras", {
			{ "Plugins/Basler/Camera.cpp", "", true } } };
		return BuildSolutionTree({ { "APACE", "APACE.sln", { app, basler } } }, { "tools/gen.py" });
	}
}

TEST(RedSquirrelExplorerTree, SolutionFoldersProjectsAndFilters)
{
	const ExplorerNode root = Sample();
	ASSERT_EQ(root.children.size(), 2u);
	const ExplorerNode& solution = root.children[0];
	EXPECT_EQ(solution.kind, ExplorerNodeKind::Solution);
	ASSERT_EQ(solution.children.size(), 2u);
	EXPECT_EQ(solution.children[0].label, "APACEApp");          // project at the root
	EXPECT_EQ(solution.children[1].label, "Plugins");           // solution folder
	EXPECT_EQ(solution.children[1].children[0].children[0].label, "BaslerPlugin");

	const ExplorerNode& app = solution.children[0];
	ASSERT_EQ(app.children.size(), 3u);                         // two filters, then the root file
	EXPECT_EQ(app.children[0].label, "Header Files");
	EXPECT_EQ(app.children[1].label, "Source Files");
	EXPECT_EQ(app.children[2].label, "README.md");
	EXPECT_FALSE(app.children[2].indexed);
	EXPECT_EQ(app.children[1].children[0].children[0].relPath, "APACEApp/src/Axis.cpp");
	EXPECT_EQ(root.children[1].label, "Other files");
	EXPECT_EQ(CountFiles(root), 5u);
}

TEST(RedSquirrelExplorerTree, IdsAreStableAndUnique)
{
	const ExplorerNode first = Sample();
	const ExplorerNode second = Sample();
	EXPECT_EQ(first.children[0].children[0].id, second.children[0].children[0].id);
	EXPECT_TRUE(first.children[0].children[0].id != first.children[0].children[1].id);
}

TEST(RedSquirrelExplorerTree, FilterKeepsMatchesAndTheirParents)
{
	const ExplorerNode filtered = FilterTree(Sample(), "AXIS");
	EXPECT_EQ(CountFiles(filtered), 2u);
	ASSERT_EQ(filtered.children.size(), 1u);                    // "Other files" had no match
	EXPECT_EQ(filtered.children[0].children.size(), 1u);        // only APACEApp
	EXPECT_EQ(CountFiles(FilterTree(Sample(), "nothing like this")), 0u);
}

TEST(RedSquirrelExplorerTree, FolderViewGroupsByPath)
{
	const ExplorerNode root = BuildFolderTree({ "b.cpp", "src/z.cpp", "src/a.cpp", "src/core/x.h" });
	ASSERT_EQ(root.children.size(), 2u);
	EXPECT_EQ(root.children[0].label, "src");
	EXPECT_EQ(root.children[1].label, "b.cpp");
	ASSERT_EQ(root.children[0].children.size(), 3u);
	EXPECT_EQ(root.children[0].children[0].label, "core");
	EXPECT_EQ(root.children[0].children[1].label, "a.cpp");
}

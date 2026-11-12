#include <set>
#include <string>
#include <vector>

#include <gtest/gtest.h>

#include "RedSquirrelWalkTree.h"

using namespace redsquirrel;

namespace
{
	WalkTree Sample()
	{
		return BuildWalkTree("demo", { { "core", "core", "40 files \xC2\xB7 library", "The base.", "Engine, Clock, Log, Extra" },
			{ "axis", "axis", "12 files \xC2\xB7 library", "Moves axes.", "" }, { "app", "app", "5 files \xC2\xB7 program", "", "Main" } });
	}
}

TEST(RedSquirrelWalkTree, PartsHangUnderTheRepositoryInTheOrderGiven)
{
	const WalkTree tree = Sample();
	ASSERT_EQ(tree.nodes.size(), 4u);
	EXPECT_EQ(tree.nodes[0].label, "demo");
	EXPECT_EQ(tree.nodes[0].files, 57);
	ASSERT_EQ(tree.nodes[0].children.size(), 3u);
	EXPECT_EQ(tree.nodes[tree.nodes[0].children[0]].id, "core");
	EXPECT_EQ(tree.nodes[1].files, 40);
	EXPECT_EQ(tree.nodes[1].role, "library");
	EXPECT_EQ(tree.nodes[3].role, "program");
	ASSERT_EQ(tree.nodes[1].keySymbols.size(), 3u);   // the top three only
	EXPECT_EQ(tree.nodes[1].keySymbols[2], "Log");
}

TEST(RedSquirrelWalkTree, FoldersComeFromTheFilesBelowThePart)
{
	WalkTree tree = Sample();
	AddWalkFolders(tree, "core", { { "core/io/File.h", "Reads files." }, { "core/io/Path.h", "" }, { "core/base.h", "x" }, { "core/math/Vec.h", "Vectors." }, { "axis/a.h", "no" } });
	const WalkNode& core = tree.nodes[tree.Find("core")];
	ASSERT_EQ(core.children.size(), 2u);
	EXPECT_EQ(tree.nodes[core.children[0]].id, "core/io");
	EXPECT_EQ(tree.nodes[core.children[0]].files, 2);
	EXPECT_EQ(tree.nodes[core.children[0]].description, "Reads files.");
	// Reading the page again replaces the folders instead of doubling them.
	AddWalkFolders(tree, "core", { { "core/io/File.h", "" } });
	EXPECT_EQ(tree.nodes[tree.Find("core")].children.size(), 1u);
	EXPECT_EQ(tree.nodes.size(), 5u);
	EXPECT_NE(tree.Find("axis"), tree.nodes.size());
}

TEST(RedSquirrelWalkTree, OnlyOpenedPartsShowTheirChildren)
{
	WalkTree tree = Sample();
	AddWalkFolders(tree, "core", { { "core/io/File.h", "" }, { "core/math/Vec.h", "" } });
	EXPECT_EQ(LayoutWalk(tree, {}).size(), 4u);
	const std::vector<WalkRow> rows = LayoutWalk(tree, { "core" });
	ASSERT_EQ(rows.size(), 6u);
	EXPECT_EQ(rows[0].depth, 0);
	EXPECT_EQ(tree.nodes[rows[1].node].id, "core");
	EXPECT_EQ(tree.nodes[rows[2].node].id, "core/io");
	EXPECT_EQ(rows[2].depth, 2);
	EXPECT_EQ(tree.nodes[rows[4].node].id, "axis");
	EXPECT_EQ(rows[5].row, 5);
}

TEST(RedSquirrelWalkTree, ReadNextFollowsTheOrderAndLeavesTheFolder)
{
	WalkTree tree = Sample();
	AddWalkFolders(tree, "core", { { "core/io/File.h", "" }, { "core/math/Vec.h", "" } });
	const std::vector<std::size_t> afterCore = ReadNext(tree, tree.Find("core"));
	ASSERT_EQ(afterCore.size(), 2u);
	EXPECT_EQ(tree.nodes[afterCore[0]].id, "axis");
	const std::vector<std::size_t> afterIo = ReadNext(tree, tree.Find("core/io"));
	ASSERT_EQ(afterIo.size(), 3u);
	EXPECT_EQ(tree.nodes[afterIo[0]].id, "core/math");
	EXPECT_EQ(tree.nodes[afterIo[1]].id, "axis");
	EXPECT_EQ(ReadNext(tree, 0, 2).size(), 2u);
	EXPECT_TRUE(ReadNext(tree, tree.Find("app")).empty());
}

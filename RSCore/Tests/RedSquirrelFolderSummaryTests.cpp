#include <algorithm>
#include <filesystem>
#include <fstream>
#include <string>

#include <gtest/gtest.h>

#include "RSCore.h"
#include "RedSquirrelFolderSummary.h"
#include "RedSquirrelIndexPipeline.h"
#include "RedSquirrelPaths.h"

using namespace redsquirrel;

// A folder gets its own summary: the files with code under it, the classes in them and its sub-folders, by its exact
// path (not "Axi", not a file).
TEST(RedSquirrelFolderSummary, AFolderIsSummedUpFromTheIndexAndTheDisk)
{
	const std::filesystem::path fixtures = REDSQUIRREL_FIXTURES;
	const std::filesystem::path folder = std::filesystem::temp_directory_path() / "redsquirrel_folder_summary";
	std::filesystem::remove_all(folder);
	std::filesystem::create_directories(folder);
	std::filesystem::copy(fixtures / "machine", folder / "repo", std::filesystem::copy_options::recursive);
	std::filesystem::create_directories(folder / "repo" / "Axis" / "Notes");
	{
		std::ofstream note(folder / "repo" / "Axis" / "notes.txt");
		note << "not code\n";
	}
	CoreSettings settings;
	settings.storage.databaseFile = folder / "redsquirrel.db";
	RSCore& core = RSCore::Instance();
	core.Start(settings);
	const RepositoryRecord repository = core.Repositories().Upsert("machine", ToUtf8(folder / "repo"));
	IndexPipeline(core.IndexingStores(), core.Settings().index).Run(repository, { true, 0 }, nullptr);

	const std::filesystem::path root = folder / "repo";
	EXPECT_TRUE(IsRepositoryFolder(root, "Axis"));
	EXPECT_TRUE(IsRepositoryFolder(root, "Axis/"));
	EXPECT_FALSE(IsRepositoryFolder(root, "Axis/AxisBase.cpp"));
	EXPECT_FALSE(IsRepositoryFolder(root, "../"));

	const FolderSummary axis = ReadFolderSummary(core.GetDatabase(), repository.id, root, "Axis/");
	EXPECT_EQ(axis.relPath, "Axis");
	EXPECT_GE(axis.files, 9);
	EXPECT_EQ(axis.filesHere, axis.files);
	EXPECT_GE(axis.filesOnDisk, axis.filesHere);   // notes.txt is on disk too, in the index or not
	EXPECT_GT(axis.classes, 0);
	EXPECT_GT(axis.functions, 0);
	ASSERT_FALSE(axis.topFiles.empty());
	EXPECT_GE(axis.topFiles.front().symbols, axis.topFiles.back().symbols);
	ASSERT_FALSE(axis.mainClasses.empty());
	EXPECT_TRUE(std::any_of(axis.mainClasses.begin(), axis.mainClasses.end(), [](const FolderClass& type) { return (type.name.find("AxisBase") != std::string::npos); }));
	ASSERT_EQ(axis.subFolders.size(), 1u);
	EXPECT_EQ(axis.subFolders.front().relPath, "Axis/Notes");
	EXPECT_EQ(axis.subFolders.front().files, 0);

	// The root counts every file and lists Axis with its files; a prefix of a name is not a folder.
	const FolderSummary top = ReadFolderSummary(core.GetDatabase(), repository.id, root, "");
	EXPECT_GT(top.files, axis.files);
	const auto axisRow = std::find_if(top.subFolders.begin(), top.subFolders.end(), [](const SubFolder& sub) { return (sub.relPath == "Axis"); });
	ASSERT_NE(axisRow, top.subFolders.end());
	EXPECT_EQ(axisRow->files, axis.files);
	EXPECT_EQ(ReadFolderSummary(core.GetDatabase(), repository.id, root, "Axi").files, 0);

	// What the view gets over the bridge is the same summary.
	const FolderSummary back = FolderSummaryFromJson(FolderSummaryToJson(axis));
	EXPECT_EQ(back.files, axis.files);
	EXPECT_EQ(back.mainClasses.size(), axis.mainClasses.size());
	EXPECT_EQ(back.subFolders.front().relPath, "Axis/Notes");
	core.Stop();
	std::filesystem::remove_all(folder);
}

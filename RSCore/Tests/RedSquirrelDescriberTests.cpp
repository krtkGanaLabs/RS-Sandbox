#include <algorithm>
#include <cstdio>
#include <filesystem>
#include <string>

#include <gtest/gtest.h>

#include "RedSquirrelProvider.h"
#include "RSCore.h"
#include "RedSquirrelAtlasPage.h"
#include "RedSquirrelDescriber.h"
#include "RedSquirrelFileMap.h"
#include "RedSquirrelIndexPipeline.h"
#include "RedSquirrelPaths.h"

using namespace redsquirrel;

namespace
{
	std::string TextFor(const std::vector<SymbolDescription>& descriptions, const std::string& name)
	{
		const auto found = std::find_if(descriptions.begin(), descriptions.end(), [&](const SymbolDescription& item) { return item.qualifiedName == name; });
		return found == descriptions.end() ? std::string("<missing>") : found->text;
	}
}

// Every class, function and data member of a file gets one line from the code alone: the author's comment when
// there is one, otherwise what it calls and changes. No model takes part.
TEST(RedSquirrelDescriber, EachSymbolOfAFileGetsOneLine)
{
	const std::filesystem::path fixtures = REDSQUIRREL_FIXTURES;
	const std::filesystem::path folder = std::filesystem::temp_directory_path() / "redsquirrel_describer";
	std::filesystem::remove_all(folder);
	std::filesystem::create_directories(folder);
	std::filesystem::copy(fixtures / "machine", folder / "repo", std::filesystem::copy_options::recursive);
	CoreSettings settings;
	settings.storage.databaseFile = folder / "redsquirrel.db";
	RSCore& core = RSCore::Instance();
	core.Start(settings);
	const RepositoryRecord repository = core.Repositories().Upsert("machine", ToUtf8(folder / "repo"));
	IndexPipeline(core.IndexingStores(), core.Settings().index).Run(repository, { true, 0 }, nullptr);

	for (const char* relPath : { "Axis/AxisBase.cpp", "Axis/AxisBase.h" })
	{
		const std::vector<SymbolDescription> descriptions = DescribeFile(core.GetDatabase(), repository.id, folder / "repo", relPath, 0.4);
		ASSERT_FALSE(descriptions.empty()) << relPath;
		for (const SymbolDescription& description : descriptions)
		{
			EXPECT_FALSE(description.text.empty()) << description.qualifiedName;
			if (!ReadEnvironment("REDSQUIRREL_SHOW_DESCRIPTIONS").empty())
				std::printf("%-45s %-9s %s\n", description.qualifiedName.c_str(), description.source.c_str(), description.text.c_str());
		}
	}
	const SymbolDescription homing = DescribeSymbol(core.GetDatabase(), repository.id, folder / "repo", "machine::AxisBase::SetHomingIsDone", 0.4);
	EXPECT_FALSE(homing.text.empty());
	EXPECT_EQ(DescribeSymbol(core.GetDatabase(), repository.id, folder / "repo", "machine::NoSuchThing", 0.4).text, "");
	core.Stop();
}

// A file as jobs: the functions other files call, what they run inside the file, and the ways to reach a function.
TEST(RedSquirrelDescriber, AFileMapsIntoJobsAndPaths)
{
	const std::filesystem::path fixtures = REDSQUIRREL_FIXTURES;
	const std::filesystem::path folder = std::filesystem::temp_directory_path() / "redsquirrel_filemap";
	std::filesystem::remove_all(folder);
	std::filesystem::create_directories(folder);
	std::filesystem::copy(fixtures / "machine", folder / "repo", std::filesystem::copy_options::recursive);
	CoreSettings settings;
	settings.storage.databaseFile = folder / "redsquirrel.db";
	RSCore& core = RSCore::Instance();
	core.Start(settings);
	const RepositoryRecord repository = core.Repositories().Upsert("machine", ToUtf8(folder / "repo"));
	IndexPipeline(core.IndexingStores(), core.Settings().index).Run(repository, { true, 0 }, nullptr);

	const std::vector<SymbolDescription> described = DescribeFile(core.GetDatabase(), repository.id, folder / "repo", "Axis/AxisBase.cpp", 0.4);
	const FileMap map = BuildFileMap(core.GetDatabase(), repository.id, folder / "repo", "Axis/AxisBase.cpp", 0.4, described);
	EXPECT_GT(map.functions, 5);
	ASSERT_FALSE(map.groups.empty());
	std::size_t rows = 0;
	std::string roleOfInit;
	std::string roleOfStart;
	for (const FileMapGroup& group : map.groups)
		for (const FileMapRow& row : group.rows)
		{
			++rows;
			if (row.name == "machine::AxisBase::Init")
				roleOfInit = group.id;
			if (row.name == "machine::AxisBase::StartAbs")
				roleOfStart = group.id;
		}
	EXPECT_EQ(rows, static_cast<std::size_t>(map.functions));   // every function once
	EXPECT_EQ(roleOfInit, "setup");
	EXPECT_EQ(roleOfStart, "main");
	EXPECT_EQ(FileMapFromJson(FileMapToJson(map)).groups.size(), map.groups.size());

	const CallerPaths paths = FindCallerPaths(core.GetDatabase(), repository.id, "machine::AxisBase::StartCommand", 0.4);
	ASSERT_FALSE(paths.paths.empty());
	EXPECT_EQ(paths.paths.front().names.back(), "machine::AxisBase::StartCommand");
	EXPECT_GE(paths.paths.front().names.size(), 2u);
	core.Stop();
}

// The top of a file's Summary: one line of purpose and at most five short points, nothing made up.
namespace
{
	redsquirrel::AtlasPage HeaderPage(int typeCount, int userCount)
	{
		using namespace redsquirrel;
		AtlasPage page;
		AtlasSection inside{ "inside", "Inside", "", {}, 0, "" };
		for (int index = 0; index < typeCount; ++index)
			inside.rows.push_back({ "symbol", "ns::Type" + std::to_string(index), "Type" + std::to_string(index), "struct", "", "models.h", index + 1 });
		AtlasSection usedBy{ "used_by", "Who uses this file", "", {}, 0, "" };
		for (int index = 0; index < userCount; ++index)
			usedBy.rows.push_back({ "file", "src/User" + std::to_string(index) + ".cpp", "User" + std::to_string(index) + ".cpp", "", "", "src/User" + std::to_string(index) + ".cpp", 0 });
		page.sections.push_back(inside);
		page.sections.push_back(usedBy);
		return page;
	}
}

TEST(RedSquirrelDescriber, AFileDigestStaysShortAndSaysWhatTheFileHolds)
{
	using namespace redsquirrel;
	FileMap map;
	map.callingFiles = 14;
	const FileDigest header = BuildFileDigest(map, HeaderPage(6, 14));
	EXPECT_EQ(header.purpose, "Declares 6 types used by 14 files");   // no comment and no sentence: what it holds, not an invented purpose
	ASSERT_FALSE(header.points.empty());
	EXPECT_LE(header.points.size(), kFileDigestPoints);
	EXPECT_NE(header.points.front().find("Main types: `Type0`, `Type1`, `Type2` and 3 more"), std::string::npos);

	// The author's opening comment wins, cut to its first sentence; threads and busy functions are the risks.
	FileMap busy;
	busy.functions = 30;
	busy.callingFiles = 2;
	busy.headline = "Drives the axis. It also owns the retry logic.";
	FileMapGroup group{ "main", "Main work", "", {}, false };
	for (int index = 0; index < 8; ++index)
	{
		FileMapRow row;
		row.name = "ns::Axis::Move" + std::to_string(index);
		row.callers = 12 - index;
		row.thread = (index == 1);
		row.comment = (index == 0 ? "Moves to a target." : "");
		group.rows.push_back(row);
	}
	busy.groups.push_back(group);
	const FileDigest digest = BuildFileDigest(busy, HeaderPage(4, 2));
	EXPECT_EQ(digest.purpose, "Drives the axis.");
	EXPECT_LE(digest.points.size(), kFileDigestPoints);
	bool threads = false;
	for (const std::string& point : digest.points)
		threads = threads || point.find("Threads:") == 0;
	EXPECT_TRUE(threads);

	// A file nothing is known about gives no made-up line.
	EXPECT_TRUE(BuildFileDigest(FileMap(), AtlasPage()).purpose.empty());
}

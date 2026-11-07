#include <gtest/gtest.h>

#include <filesystem>
#include <fstream>

#include "RSCore.h"
#include "RedSquirrelIndexPipeline.h"
#include "RedSquirrelPaths.h"

using namespace redsquirrel;

namespace
{
	class IndexPipelineTest : public ::testing::Test
	{
	protected:
		void SetUp() override
		{
			folder = std::filesystem::temp_directory_path() / ("redsquirrel_" +
				std::string(::testing::UnitTest::GetInstance()->current_test_info()->name()));
			std::filesystem::remove_all(folder);
			std::filesystem::create_directories(folder / "repo" / "src");
			CoreSettings settings;
			settings.storage.databaseFile = folder / "redsquirrel.db";
			settings.index.parseThreads = 2;
			RSCore::Instance().Start(settings);
			repository = RSCore::Instance().Repositories().Upsert("demo", ToUtf8(folder / "repo"));
		}

		void TearDown() override
		{
			RSCore::Instance().Stop();
			std::filesystem::remove_all(folder);
		}

		void Write(const std::string& relPath, const std::string& text)
		{
			std::ofstream(folder / "repo" / relPath, std::ios::binary) << text;
		}

		IndexRun Index(bool full = false)
		{
			RSCore& core = RSCore::Instance();
			IndexPipeline pipeline(core.Files(), core.Symbols(), core.IndexRuns(), core.Settings().index);
			return pipeline.Run(repository, { full, 0 }, nullptr);
		}

		std::filesystem::path folder;
		RepositoryRecord repository;
	};
}

TEST_F(IndexPipelineTest, FirstRunParsesEverythingAndLaterRunsOnlyWhatChanged)
{
	Write("src/Axis.cpp", "namespace motion { void Home() {} void Move(int target) {} }\n");
	Write("src/Io.h", "struct Io { int Read(); };\n");
	Write("README.md", "# Demo\n");
	IndexRun first = Index();
	EXPECT_EQ(first.status, IndexStatus::Completed);
	EXPECT_EQ(first.filesTotal, 3);
	EXPECT_EQ(first.filesParsed, 2);   // the readme is a document, not code
	SymbolStore& symbols = RSCore::Instance().Symbols();
	EXPECT_EQ(symbols.ByQualifiedName(repository.id, "motion::Move").size(), 1u);

	EXPECT_EQ(Index().filesParsed, 0);   // nothing changed

	Write("src/Axis.cpp", "namespace motion { void Home() {} void Stop() {} }\n");
	const IndexRun changed = Index();
	EXPECT_EQ(changed.filesParsed, 1);
	EXPECT_TRUE(symbols.ByQualifiedName(repository.id, "motion::Move").empty());
	EXPECT_EQ(symbols.ByQualifiedName(repository.id, "motion::Stop").size(), 1u);
	EXPECT_EQ(Index(true).filesParsed, 2);
}

TEST_F(IndexPipelineTest, DeletedFilesLoseTheirSymbolsAndBrokenFilesArePartial)
{
	Write("src/Axis.cpp", "void Home() {}\n");
	Write("src/Broken.cpp", "class Foo { void bar( ; };\n");
	Index();
	FileStore& files = RSCore::Instance().Files();
	EXPECT_EQ(files.GetByPath(repository.id, "src/broken.CPP")->parseStatus, ParseStatus::Partial);
	EXPECT_EQ(files.GetByPath(repository.id, "src/Axis.cpp")->parseStatus, ParseStatus::Ok);
	std::filesystem::remove(folder / "repo" / "src" / "Axis.cpp");
	Index();
	EXPECT_FALSE(files.GetByPath(repository.id, "src/Axis.cpp").has_value());
	EXPECT_TRUE(RSCore::Instance().Symbols().ByName(repository.id, "Home").empty());
	EXPECT_EQ(files.Count(repository.id), 1);
}

TEST_F(IndexPipelineTest, ACancelledRunSaysSo)
{
	Write("src/Axis.cpp", "void Home() {}\n");
	std::atomic<bool> cancel{ true };
	RSCore& core = RSCore::Instance();
	IndexPipeline pipeline(core.Files(), core.Symbols(), core.IndexRuns(), core.Settings().index);
	EXPECT_EQ(pipeline.Run(repository, {}, nullptr, &cancel).status, IndexStatus::Cancelled);
	EXPECT_EQ(core.IndexRuns().Latest(repository.id)->status, IndexStatus::Cancelled);
}

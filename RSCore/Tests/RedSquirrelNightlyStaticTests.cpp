#include <gtest/gtest.h>

#include <atomic>
#include <filesystem>

#include "RedSquirrelNightlyStatic.h"

using namespace redsquirrel;

TEST(NightlyStatic, AFolderThatIsNotARepositoryIsSkippedWithTheReason)
{
	const std::filesystem::path folder = std::filesystem::temp_directory_path() / "redsquirrel_nightly_static_tests";
	std::filesystem::remove_all(folder);
	std::filesystem::create_directories(folder);
	NightlyConfig config;
	config.repoRoot = folder;
	config.outFolder = folder / "out";
	const NightlyStepOutcome outcome = MakeNightlyStaticStep(config)(std::atomic<bool>(false));
	EXPECT_TRUE(outcome.skipped);
	EXPECT_NE(outcome.note.find("not a git repository"), std::string::npos);
	std::error_code ignored;
	std::filesystem::remove_all(folder, ignored);
}

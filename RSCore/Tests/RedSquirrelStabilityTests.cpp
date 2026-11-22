#include <gtest/gtest.h>

#include <filesystem>

#include <unordered_map>
#include <utility>
#include <vector>

#include "RSCore.h"
#include "RedSquirrelAppSettings.h"
#include "RedSquirrelResolver.h"

using namespace redsquirrel;

// Every key the app reads and writes through RedSquirrelCapabilities must be declared, or writing it is refused and a
// switch springs back (the start-up indexing switch did), or the window layout is rebuilt every frame (it was).
TEST(Stability, EverySettingTheAppUsesIsDeclared)
{
	for (const char* key : { "index_at_start", "workspace_folder", "chat_layout", "layout_built_for", "screenshots", "screenshot_copy", "companion",
	                         "review_on_switch", "model_mode", "git_auto_fetch", "ado_sync", "ado_team" })
		EXPECT_NE(FindSetting(key), nullptr) << key;

	const std::filesystem::path folder = std::filesystem::temp_directory_path() / "redsquirrel_stability";
	std::filesystem::remove_all(folder);
	CoreSettings settings;
	settings.storage.databaseFile = folder / "redsquirrel.db";
	RSCore& core = RSCore::Instance();
	core.Start(settings);
	EXPECT_EQ(WriteSetting(core.AppConfig(), "index_at_start", "on"), "");
	EXPECT_EQ(ReadSetting(core.AppConfig(), "index_at_start"), "on");
	EXPECT_EQ(WriteSetting(core.AppConfig(), "index_at_start", "off"), "");
	EXPECT_EQ(ReadSetting(core.AppConfig(), "index_at_start"), "off");
	EXPECT_EQ(WriteSetting(core.AppConfig(), "layout_built_for", "beside"), "");
	EXPECT_EQ(ReadSetting(core.AppConfig(), "layout_built_for"), "beside");
	EXPECT_EQ(WriteSetting(core.AppConfig(), "workspace_folder", "D:\\0_Code"), "");
	EXPECT_EQ(ReadSetting(core.AppConfig(), "workspace_folder"), "D:\\0_Code");
	core.Stop();
	std::filesystem::remove_all(folder);
}

#ifdef REDSQUIRREL_DEMO_DATA
// The recorded Azure DevOps folder is a plain text setting: it is saved as given and clears with an empty value.
TEST(Stability, RecordedAdoFolderSettingSavesAndClears)
{
	const std::filesystem::path folder = std::filesystem::temp_directory_path() / "redsquirrel_stability_replay";
	std::filesystem::remove_all(folder);
	CoreSettings settings;
	settings.storage.databaseFile = folder / "redsquirrel.db";
	RSCore& core = RSCore::Instance();
	core.Start(settings);
	EXPECT_NE(FindSetting("ado_replay_folder"), nullptr);
	EXPECT_EQ(ReadSetting(core.AppConfig(), "ado_replay_folder"), "");
	EXPECT_EQ(WriteSetting(core.AppConfig(), "ado_replay_folder", "D:\\recorded\\ado"), "");
	EXPECT_EQ(ReadSetting(core.AppConfig(), "ado_replay_folder"), "D:\\recorded\\ado");
	EXPECT_EQ(WriteSetting(core.AppConfig(), "ado_replay_folder", ""), "");
	EXPECT_EQ(ReadSetting(core.AppConfig(), "ado_replay_folder"), "");
	core.Stop();
	std::filesystem::remove_all(folder);
}
#endif

// Linking calls reports how far it is, so a long run on a large repository visibly moves.
TEST(Stability, LinkingCallsReportsProgress)
{
	std::vector<ParsedFile> files(250);
	std::unordered_map<std::string, std::string> ids;
	std::vector<const ParsedFile*> pointers;
	for (std::size_t index = 0; index < files.size(); ++index)
	{
		files[index].relPath = "src/file" + std::to_string(index) + ".cpp";
		ids[files[index].relPath] = "id" + std::to_string(index);
		pointers.push_back(&files[index]);
	}
	std::vector<std::pair<int, int>> reports;
	Resolver::Resolve(pointers, ids, nullptr, [&reports](int done, int total) { reports.push_back({ done, total }); });
	ASSERT_EQ(reports.size(), 2u);   // about every 100 files
	EXPECT_EQ(reports.front(), (std::pair<int, int>{ 100, 250 }));
	EXPECT_EQ(reports.back(), (std::pair<int, int>{ 200, 250 }));
}

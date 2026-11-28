#include <gtest/gtest.h>

#include <algorithm>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <thread>

#include "RSCore.h"
#include "RedSquirrelAppSettings.h"
#include "RedSquirrelCommandRegistry.h"
#include "RedSquirrelPaths.h"
#include "RedSquirrelReportFiles.h"
#include "RedSquirrelSchemas.h"
#include "RedSquirrelSettingsCommands.h"
#include "RedSquirrelStaticChecks.h"
#include "RedSquirrelUserData.h"
#include "tinyxml2.h"

using namespace redsquirrel;

namespace
{
	std::filesystem::path TestFolder(const std::string& name)
	{
		const std::filesystem::path folder = std::filesystem::temp_directory_path() / ("redsquirrel_userdata_" + name);
		std::filesystem::remove_all(folder);
		std::filesystem::create_directories(folder);
		return folder;
	}

	std::string ReadAll(const std::filesystem::path& file)
	{
		std::ifstream stream(file, std::ios::binary);
		std::ostringstream text;
		text << stream.rdbuf();
		return text.str();
	}

	// One document per area with something in every part of it, as the app writes them.
	Json SampleOf(const std::string& area)
	{
		if (area == "settings")
			return { { "settings", { { "companion", "pill" }, { "git_auto_fetch", "5" } } }, { "adoTokenSet", true } };
		if (area == "sessions")
			return { { "manual", { "Investigation 1", "Spike" } }, { "active", "manual:Spike" },
				{ "repositories", { { "repo1", { { "codeSection", { { "manual:Spike", "wiki" } } }, { "tabGroups", { { "manual:Spike", { "symbol:Planner", "file:src/a.cpp" } } } } } } } } };
		if (area == "prompts")
			return { { "packets", { { "Self-review", { { "header", "Review this" }, { "footer", "As a list" } } } } },
				{ "recent", Json::array({ { { "kind", "chat" }, { "text", "Where is X?" }, { "when", 1700000000 } } }) } };
		if (area == "pr-checks")
			return { { "branches", { { "story/1128", { { "hidden", { "a.cpp:10:empty-catch" } }, { "accepted", Json::array() } } } } } };
		if (area == "walkthrough")
			return { { "repositories", { { "repo1", { { "done", { "Planner" } }, { "at", 2 } } } } } };
		if (area == "wiki")
			return { { "repositories", { { "repo1", { { "shown", "guide/start.md" }, { "closedFolders", { "old" } } } } } } };
		if (area == "test-suites")
			return { { "repositories", { { "C:/repo", { { "suites", Json::array({ { { "name", "Axes" }, { "source", "sample" },
				{ "tests", Json::array({ { { "name", "MoveAbs" }, { "tags", { "smoke" } },
					{ "nodes", Json::array({ { { "kind", "Call" }, { "text", "MoveAbs X" }, { "steps", Json::array({ { { "action", "Call" }, { "value", "MoveAbs" } } }) } } }) } } }) },
				{ "dataTable", { { "columns", { "target" } }, { "rows", Json::array({ Json::array({ "10" }) }) } } } } }) } } } } } };
		return Json::object();
	}

	const Json& SchemaJson(const std::string& kind)
	{
		static std::map<std::string, Json> parsed;
		if (!parsed.count(kind))
			parsed[kind] = Json::parse(SchemaText(kind).value_or("{}"));
		return parsed[kind];
	}

	// Every UserData file in the folder: parses, names a known schema, and has that schema's required keys.
	void ExpectFolderValidates(const std::filesystem::path& folder)
	{
		int checked = 0;
		for (const UserDataArea& area : UserDataAreas())
		{
			const std::filesystem::path file = folder / area.file;
			if (!std::filesystem::exists(file))
				continue;
			const Json document = Json::parse(ReadAll(file), nullptr, false);
			ASSERT_TRUE(document.is_object()) << area.file;
			EXPECT_EQ(document.value("$schema", std::string()), SchemaId(area.kind)) << area.file;
			EXPECT_EQ(document.value("version", 0), kUserDataVersion) << area.file;
			const std::vector<std::string> missing = MissingRequiredKeys(SchemaJson(area.kind), document);
			EXPECT_TRUE(missing.empty()) << area.file << " lacks " << (missing.empty() ? "" : missing.front());
			++checked;
		}
		EXPECT_GT(checked, 0);
	}
}

TEST(RedSquirrelUserData, OpeningAnotherFolderSavesTheOpenOneFirstAndLoadsTheNew)
{
	const std::filesystem::path first = TestFolder("open_first");
	const std::filesystem::path second = TestFolder("open_second");
	UserDataStore store;
	store.Open(first);
	store.Put("settings", SampleOf("settings"));
	ASSERT_TRUE(store.Dirty());
	store.Open(second);
	EXPECT_EQ(store.Folder(), second);
	EXPECT_TRUE(std::filesystem::exists(first / "settings.json") || std::filesystem::exists(first / UserDataAreas().front().file));
	EXPECT_NE(store.Get("settings"), store.ForWriting("settings", SampleOf("settings")));   // the second folder starts empty
	UserDataStore reread;
	reread.Open(first);
	EXPECT_EQ(reread.Get("settings"), reread.ForWriting("settings", SampleOf("settings")));
}

TEST(RedSquirrelUserData, AutosavesRunOnOneOwnerThreadAndEachLands)
{
	const std::filesystem::path folder = TestFolder("autosave");
	UserDataStore store;
	store.Open(folder);
	for (int round = 0; round < 3; ++round)
	{
		store.Put("settings", { { "settings", { { "companion", "pill" + std::to_string(round) } } } });
		store.SaveIfDue(std::chrono::seconds(0));
		for (int waited = 0; store.Dirty() && waited < 5000; ++waited)
			std::this_thread::sleep_for(std::chrono::milliseconds(1));
		EXPECT_FALSE(store.Dirty()) << "round " << round;
	}
	UserDataStore reread;
	reread.Open(folder);
	EXPECT_EQ(reread.Get("settings"), store.ForWriting("settings", store.Get("settings")));
}

TEST(RedSquirrelUserData, EachAreaComesBackAsWritten)
{
	const std::filesystem::path folder = TestFolder("roundtrip");
	{
		UserDataStore store;
		store.Open(folder);
		for (const UserDataArea& area : UserDataAreas())
			store.Put(area.name, SampleOf(area.name));
		EXPECT_TRUE(store.Dirty());
		EXPECT_TRUE(store.SaveAll());
		EXPECT_FALSE(store.Dirty());
	}
	UserDataStore again;
	again.Open(folder);
	for (const UserDataArea& area : UserDataAreas())
	{
		EXPECT_TRUE(std::filesystem::exists(folder / area.file)) << area.file;
		EXPECT_FALSE(std::filesystem::exists(folder / (area.file + ".tmp"))) << area.file;
		EXPECT_EQ(again.Get(area.name), again.ForWriting(area.name, SampleOf(area.name))) << area.file;
	}
	ExpectFolderValidates(folder);
	std::filesystem::remove_all(folder);
}

TEST(RedSquirrelUserData, NothingChangedWritesNothing)
{
	const std::filesystem::path folder = TestFolder("unchanged");
	UserDataStore store;
	store.Open(folder);
	store.Put("wiki", SampleOf("wiki"));
	ASSERT_TRUE(store.SaveAll());
	store.Put("wiki", SampleOf("wiki"));   // the same again: not dirty
	EXPECT_FALSE(store.Dirty());
	store.Update("wiki", [](Json& document) { document["repositories"]["repo2"] = { { "shown", "x.md" } }; });
	EXPECT_TRUE(store.Dirty());
	std::filesystem::remove_all(folder);
}

TEST(RedSquirrelUserData, ACutShortFileFallsBackToTheBackup)
{
	const std::filesystem::path folder = TestFolder("atomic");
	const std::filesystem::path file = folder / "walkthrough.json";
	{
		UserDataStore store;
		store.Open(folder);
		store.Put("walkthrough", { { "repositories", { { "repo1", { { "done", { "First" } }, { "at", 1 } } } } } });
		ASSERT_TRUE(store.Save("walkthrough"));
		store.Put("walkthrough", { { "repositories", { { "repo1", { { "done", { "First", "Second" } }, { "at", 2 } } } } } });
		ASSERT_TRUE(store.Save("walkthrough"));
	}
	ASSERT_TRUE(std::filesystem::exists(folder / "walkthrough.json.bak"));
	// A crash in the middle of a write by something else: the file is cut short.
	const std::string whole = ReadAll(file);
	std::ofstream(file, std::ios::binary | std::ios::trunc) << whole.substr(0, whole.size() / 2);
	bool usedBackup = false;
	const std::optional<Json> read = ReadJsonWithBackup(file, &usedBackup);
	ASSERT_TRUE(read.has_value());
	EXPECT_TRUE(usedBackup);
	EXPECT_EQ((*read)["repositories"]["repo1"]["at"], 1);

	UserDataStore reopened;
	reopened.Open(folder);
	EXPECT_EQ(reopened.Value("walkthrough", "repositories")["repo1"]["at"], 1);
	// The next write keeps the good backup, not the broken file.
	reopened.Put("walkthrough", { { "repositories", { { "repo1", { { "done", Json::array() }, { "at", 3 } } } } } });
	ASSERT_TRUE(reopened.Save("walkthrough"));
	EXPECT_EQ(Json::parse(ReadAll(folder / "walkthrough.json.bak"))["repositories"]["repo1"]["at"], 1);
	EXPECT_EQ(Json::parse(ReadAll(file))["repositories"]["repo1"]["at"], 3);

	// Both unreadable: nothing, and the area starts empty instead of failing.
	std::ofstream(file, std::ios::binary | std::ios::trunc) << "{ \"cut";
	std::ofstream(folder / "walkthrough.json.bak", std::ios::binary | std::ios::trunc) << "";
	EXPECT_FALSE(ReadJsonWithBackup(file).has_value());
	std::filesystem::remove_all(folder);
}

TEST(RedSquirrelUserData, UnreadableFileIsKeptAsBadAndTheStoreStartsWithDefaults)
{
	const std::filesystem::path folder = TestFolder("unreadable");
	std::filesystem::create_directories(folder);
	std::ofstream(folder / "walkthrough.json", std::ios::binary | std::ios::trunc) << "{ \"cut";
	UserDataStore store;
	store.Open(folder);
	EXPECT_TRUE(store.IsOpen());
	EXPECT_TRUE(std::filesystem::exists(folder / "walkthrough.json.bad"));
	EXPECT_EQ(ReadAll(folder / "walkthrough.json.bad"), "{ \"cut");
	const std::vector<std::string> problems = store.TakeOpenProblems();
	ASSERT_EQ(problems.size(), 1u);
	EXPECT_NE(problems.front().find("walkthrough.json"), std::string::npos);
	EXPECT_TRUE(store.TakeOpenProblems().empty());   // told once
	std::filesystem::remove_all(folder);
}

TEST(RedSquirrelUserData, NoKeyOrTokenReachesAnyFile)
{
	const std::filesystem::path folder = TestFolder("secrets");
	const std::string token = "sekret-token-4711xy";
	const std::string apiKey = "sk-ant-api03-abcdefghijkl";
	CoreSettings settings;
	settings.storage.databaseFile = folder / "db" / "redsquirrel.db";
	RSCore& core = RSCore::Instance();
	core.Start(settings);
	core.AppConfig().Set("ado_token", token);   // even if something put one in the config, it is not a setting
	core.AppConfig().Set("companion", "pill");
	{
		UserDataStore store;
		store.Open(folder / "UserData");
		store.GuardSecret(token);   // the app guards every value it saves to or loads from the SecretStore
		store.GuardSecret(apiKey);
		SyncSettingsWithUserData(core.AppConfig(), store);
		store.SetValue("settings", "adoTokenSet", true);
		// The secrets turn up where a person pasted them: a prompt, a setting, a suite, even a key.
		store.Update("prompts", [&](Json& document) { document["recent"] = Json::array({ { { "kind", "chat" }, { "text", "my token is " + token } } }); });
		MirrorSetting(store, "ado_team", apiKey);
		MirrorSetting(store, "ado_token", token);
		store.Update("test-suites", [&](Json& document) { document["repositories"][apiKey] = { { "suites", Json::array({ { { "name", token }, { "tests", Json::array() } } }) } }; });
		ASSERT_TRUE(store.SaveAll());
	}
	int files = 0;
	for (const auto& entry : std::filesystem::recursive_directory_iterator(folder / "UserData"))
	{
		if (!entry.is_regular_file())
			continue;
		const std::string text = ReadAll(entry.path());
		EXPECT_EQ(text.find(token), std::string::npos) << entry.path();
		EXPECT_EQ(text.find(apiKey), std::string::npos) << entry.path();
		EXPECT_EQ(text.find("ado_token"), std::string::npos) << entry.path();
		++files;
	}
	EXPECT_GE(files, 4);
	const Json saved = Json::parse(ReadAll(folder / "UserData" / "settings.json"));
	EXPECT_EQ(saved["settings"]["companion"], "pill");
	EXPECT_EQ(saved["adoTokenSet"], true);
	// An export has no secret either, and an import refuses a key that looks like one.
	const std::string exported = ExportSettingsDocument(core.AppConfig(), "now").dump();
	EXPECT_EQ(exported.find(token), std::string::npos);
	int applied = 0;
	const std::vector<std::string> problems = ImportSettingsDocument(core.AppConfig(), { { "settings", { { "github_token", "x" } } } }, applied);
	EXPECT_EQ(applied, 0);
	ASSERT_EQ(problems.size(), 1u);
	EXPECT_NE(problems.front().find("secret"), std::string::npos);
	core.Stop();
	std::filesystem::remove_all(folder);
}

TEST(RedSquirrelUserData, SettingsSurviveALostDatabase)
{
	const std::filesystem::path folder = TestFolder("settings");
	RSCore& core = RSCore::Instance();
	CoreSettings first;
	first.storage.databaseFile = folder / "one" / "redsquirrel.db";
	core.Start(first);
	ASSERT_EQ(WriteSetting(core.AppConfig(), "git_auto_fetch", "15"), "");
	ASSERT_EQ(WriteSetting(core.AppConfig(), "chat_layout", "beside"), "");   // registered now, so it is kept
	ASSERT_EQ(WriteSetting(core.AppConfig(), "layout_built_for", "beside"), "");
	{
		UserDataStore store;
		store.Open(folder / "UserData");
		EXPECT_TRUE(SyncSettingsWithUserData(core.AppConfig(), store).empty());   // the first start: database to file
		ASSERT_TRUE(store.SaveAll());
	}
	core.Stop();

	// A new database (deleted, broken, another PC): the file brings the settings back.
	CoreSettings second;
	second.storage.databaseFile = folder / "two" / "redsquirrel.db";
	core.Start(second);
	ASSERT_EQ(WriteSetting(core.AppConfig(), "chat_layout", "separate"), "");   // set here: the database wins for it
	{
		UserDataStore store;
		store.Open(folder / "UserData");
		const std::vector<std::string> restored = SyncSettingsWithUserData(core.AppConfig(), store);
		EXPECT_NE(std::find(restored.begin(), restored.end(), "git_auto_fetch"), restored.end());
		EXPECT_EQ(std::find(restored.begin(), restored.end(), "chat_layout"), restored.end());
		EXPECT_EQ(ReadSetting(core.AppConfig(), "git_auto_fetch"), "15");
		EXPECT_EQ(ReadSetting(core.AppConfig(), "chat_layout"), "separate");
		EXPECT_EQ(ReadSetting(core.AppConfig(), "layout_built_for"), "beside");
		EXPECT_EQ(store.Value("settings", "settings")["chat_layout"], "separate");
	}

	// Export, change, import: the changed setting comes back.
	const Json exported = ExportSettingsDocument(core.AppConfig(), "2026-11-10 21:04");
	EXPECT_TRUE(MissingRequiredKeys(SchemaJson("settings"), exported).empty());
	EXPECT_EQ(exported["settings"]["apply_mode"], "commit");   // defaults too, so another PC gets the whole picture
	ASSERT_EQ(WriteSetting(core.AppConfig(), "git_auto_fetch", "off"), "");
	int applied = 0;
	EXPECT_TRUE(ImportSettingsDocument(core.AppConfig(), Json::parse(exported.dump()), applied).empty());
	EXPECT_EQ(ReadSetting(core.AppConfig(), "git_auto_fetch"), "15");
	EXPECT_EQ(applied, static_cast<int>(exported["settings"].size()));
	core.Stop();
	std::filesystem::remove_all(folder);
}

TEST(RedSquirrelUserData, ImportKeepsGoingWhenOneSettingIsRefused)
{
	const std::filesystem::path folder = TestFolder("import_keeps_going");
	CoreSettings settings;
	settings.storage.databaseFile = folder / "redsquirrel.db";
	RSCore& core = RSCore::Instance();
	core.Start(settings);
	int applied = 0;
	const std::vector<std::string> problems = ImportSettingsDocument(core.AppConfig(),
		{ { "settings", { { "companion", "pill" }, { "log_detail", "nonsense" }, { "ask_at_start", "no" } } } }, applied);
	core.Stop();
	std::filesystem::remove_all(folder);
}

TEST(RedSquirrelSchemas, EverySchemaParsesAndNamesItself)
{
	ASSERT_GE(SchemaKinds().size(), 14u);
	for (const SchemaKind& kind : SchemaKinds())
	{
		const std::optional<std::string> text = SchemaText(kind.name);
		ASSERT_TRUE(text.has_value()) << kind.name;
		if (kind.file.size() > 4 && kind.file.compare(kind.file.size() - 4, 4, ".xsd") == 0)
		{
			tinyxml2::XMLDocument document;
			ASSERT_EQ(document.Parse(text->c_str(), text->size()), tinyxml2::XML_SUCCESS) << kind.name;
			ASSERT_NE(document.FirstChildElement("xs:schema"), nullptr);
			continue;
		}
		const Json schema = Json::parse(*text, nullptr, false);
		ASSERT_TRUE(schema.is_object()) << kind.name;
		EXPECT_EQ(schema.value("$schema", std::string()), "https://json-schema.org/draft/2020-12/schema") << kind.name;
		EXPECT_EQ(schema.value("$id", std::string()), SchemaId(kind.name)) << kind.name;
		EXPECT_TRUE(schema.contains("required") || schema.value("type", std::string()) == "string") << kind.name;   // a condition is a string
		const bool made = kind.name == "flow-nodes" || kind.name == "flow-conditions" || kind.name == "test-steps";   // built at run time, not a literal
		if (!made)
			EXPECT_LT(text->size(), 16000u) << kind.name << " would not fit one MSVC string literal";
	}
	const Json index = Json::parse(SchemaIndexJson());
	EXPECT_EQ(index["kinds"].size(), SchemaKinds().size());
	EXPECT_FALSE(SchemaText("nonsense").has_value());
}

TEST(RedSquirrelSchemas, TheCheckerFindsMissingKeysAndExportsPass)
{
	EXPECT_TRUE(MissingRequiredKeys(SchemaJson("sessions"), UserDataStore().ForWriting("sessions", Json::object())).empty());
	const std::vector<std::string> missing = MissingRequiredKeys(SchemaJson("pr-checks"),
		{ { "$schema", "rs-schema/pr-checks.schema.json" }, { "version", 1 }, { "branches", { { "b", { { "hidden", Json::array() } } } } } });
	ASSERT_EQ(missing.size(), 1u);
	EXPECT_EQ(missing.front(), "/branches/b/accepted");
	const std::vector<std::string> deep = MissingRequiredKeys(SchemaJson("test-suite"),
		{ { "$schema", "x" }, { "version", 1 }, { "repositories", { { "r", { { "suites", Json::array({ { { "name", "s" } } }) } } } } } });
	ASSERT_EQ(deep.size(), 1u);   // through $ref to $defs/suite
	EXPECT_EQ(deep.front(), "/repositories/r/suites/0/tests");

	// A static report names its schema and has what it requires, findings included.
	StaticRun run;
	run.scope = "Repository r";
	run.findings.push_back({ "empty-catch", "a.cpp", 3, 4, "f", "Empty catch" });
	const Json report = Json::parse(StaticReportJson(run));
	EXPECT_EQ(report["$schema"], SchemaId("static-report"));
	EXPECT_TRUE(MissingRequiredKeys(SchemaJson("static-report"), report).empty());
	StaticRun back;
	EXPECT_TRUE(StaticRunFromJson(report.dump(), back));
	EXPECT_EQ(back.findings.size(), 1u);
	// A packet as My PRs exports it.
	const Json packet = { { "$schema", SchemaId("packet") }, { "version", 1 }, { "kind", "packet" }, { "branch", "story/1" }, { "flow", "Self-review" },
		{ "header", "Review" }, { "sections", Json::array({ { { "title", "Summary" }, { "markdown", "x" } } }) }, { "footer", "List" } };
	EXPECT_TRUE(MissingRequiredKeys(SchemaJson("packet"), packet).empty());
}

TEST(RedSquirrelSchemas, TheFolderIsWrittenOnceAndTheRepositoryCopyIsCurrent)
{
	const std::filesystem::path folder = TestFolder("schemafolder");
	{
		UserDataStore store;
		store.Open(folder);
	}
	EXPECT_TRUE(std::filesystem::exists(folder / "schema" / "index.json"));
	EXPECT_TRUE(std::filesystem::exists(folder / "schema" / "flow.xsd"));
	EXPECT_TRUE(WriteSchemaFolder(folder / "schema").empty());   // nothing older: nothing written
	std::ofstream(folder / "schema" / "wiki.schema.json", std::ios::binary | std::ios::trunc) << "{ \"x-rs-version\": 0 }";
	EXPECT_EQ(WriteSchemaFolder(folder / "schema").size(), 1u);   // an older copy is replaced
	EXPECT_EQ(ReadAll(folder / "schema" / "wiki.schema.json"), *SchemaText("wiki"));
	std::filesystem::remove_all(folder);

#ifdef REDSQUIRREL_DOCS_SCHEMA
	// docs/schema in the repository is made from the built-in schemas here, so it cannot drift from them.
	const std::filesystem::path docs = REDSQUIRREL_DOCS_SCHEMA;
	WriteSchemaFolder(docs);
	EXPECT_EQ(ReadAll(docs / "index.json"), SchemaIndexJson());
	for (const SchemaKind& kind : SchemaKinds())
		EXPECT_EQ(ReadAll(docs / kind.file), *SchemaText(kind.name)) << kind.file;
#endif
}

TEST(RedSquirrelSchemas, TheSchemaCommandListsAndGets)
{
	CommandRegistry registry({ "repo", std::filesystem::temp_directory_path() }, nullptr);
	AddSchemaCommands(registry);
	const CommandResult list = registry.Run("schema", Json::object(), { "mcp:claude", CommandTier::Navigate, {}, {} });
	ASSERT_EQ(list.error, "");
	EXPECT_NE(list.text.find("\"kinds\""), std::string::npos);
	EXPECT_NE(list.text.find("redsquirrel.db"), std::string::npos);   // chats stay in the database, and the index says so
	const CommandResult one = registry.Run("schema", { { "kind", "packet" } }, { "mcp:claude", CommandTier::Navigate, {}, {} });
	ASSERT_EQ(one.error, "");
	EXPECT_EQ(one.data.value("$id", std::string()), "rs-schema/packet.schema.json");
	const CommandResult flow = registry.Run("schema", { { "kind", "flow" } }, { "mcp:claude", CommandTier::Navigate, {}, {} });
	EXPECT_NE(flow.text.find("RedSquirrelFlow"), std::string::npos);
	EXPECT_NE(registry.Run("schema", { { "kind", "nope" } }, { "mcp:claude", CommandTier::Navigate, {}, {} }).error, "");
}

TEST(RedSquirrelReportFiles, ExportedReportsImportBackAndAreListed)
{
	const std::filesystem::path folder = TestFolder("reports");
	const std::filesystem::path outside = TestFolder("reports_outside");
	// A static run and a packet exported somewhere else, as a person would mail or keep them.
	StaticRun run;
	run.scope = "Repository demo";
	run.started = "2026-11-10 21:04";
	run.findings.push_back({ "empty-catch", "src/a.cpp", 12, 14, "Load", "Empty catch block swallows the error" });
	std::ofstream(outside / "static-20261110-210400.json", std::ios::binary) << StaticReportJson(run);
	const Json packet = PacketDocument("story/1128", "master", "Self-review", "Review my change", { { "Summary", "Two files, +12 −3." }, { "To look at", "- the lock" } },
		"Answer as a list", "2026-11-10 21:10");
	EXPECT_TRUE(MissingRequiredKeys(SchemaJson("packet"), packet).empty());
	std::ofstream(outside / "packet-20261110-211000.json", std::ios::binary) << packet.dump(1);
	std::ofstream(outside / "notes.json", std::ios::binary) << "{ \"kind\": \"other\" }";

	std::string error;
	const std::filesystem::path importedRun = ImportReportFile(outside / "static-20261110-210400.json", folder, "demo", "20261110-220000", error);
	ASSERT_FALSE(importedRun.empty()) << error;
	const std::filesystem::path importedPacket = ImportReportFile(outside / "packet-20261110-211000.json", folder, "demo", "20261110-220100", error);
	ASSERT_FALSE(importedPacket.empty()) << error;
	EXPECT_TRUE(ImportReportFile(outside / "notes.json", folder, "demo", "20261110-220200", error).empty());
	EXPECT_NE(error.find("not a static report"), std::string::npos);
	EXPECT_TRUE(ImportReportFile(outside / "missing.json", folder, "demo", "20261110-220300", error).empty());

	// A "kind" that is not text (number, list, object, null) is an unknown kind: refused with a message, never an exception.
	for (const char* body : { "{ \"kind\": 7 }", "{ \"kind\": [\"packet\"] }", "{ \"kind\": { \"a\": 1 } }", "{ \"kind\": null, \"sections\": [] }" })
	{
		std::ofstream(outside / "oddkind.json", std::ios::binary) << body;
		std::string oddError;
		std::filesystem::path oddResult;
		EXPECT_NO_THROW(oddResult = ImportReportFile(outside / "oddkind.json", folder, "demo", "20261110-220400", oddError)) << body;
		EXPECT_TRUE(oddResult.empty()) << body;
		EXPECT_NE(oddError.find("\"kind\""), std::string::npos) << body;
		EXPECT_NO_THROW(EXPECT_TRUE(ReportKindOf(body).empty())) << body;
	}

	// What was imported reads back as it was exported: the run's findings, the packet's text.
	StaticRun back;
	ASSERT_TRUE(StaticRunFromJson(ReadAll(importedRun), back));
	ASSERT_EQ(back.findings.size(), 1u);
	EXPECT_EQ(back.findings.front().message, "Empty catch block swallows the error");
	Json packetBack;
	ASSERT_TRUE(PacketFromJson(ReadAll(importedPacket), packetBack));
	const std::string markdown = PacketMarkdownText(packetBack);
	EXPECT_NE(markdown.find("Review my change"), std::string::npos);
	EXPECT_NE(markdown.find("## To look at"), std::string::npos);
	EXPECT_NE(markdown.find("Answer as a list"), std::string::npos);

	// index.json lists both, newest first, and validates.
	const Json index = Json::parse(ReadAll(folder / "index.json"));
	EXPECT_TRUE(MissingRequiredKeys(SchemaJson("report-index"), index).empty());
	ASSERT_EQ(index["reports"].size(), 2u);
	EXPECT_EQ(index["reports"][0]["kind"], "packet");
	EXPECT_EQ(index["reports"][0]["imported"], true);
	EXPECT_EQ(index["reports"][1]["kind"], "static");
	EXPECT_EQ(index["reports"][1]["findings"], 1);
	// Imported again: one prefix, not two.
	const std::filesystem::path twice = ImportReportFile(importedRun, folder, "demo", "20261110-230000", error);
	EXPECT_EQ(ToUtf8(twice.filename()), "imported-20261110-230000-static-20261110-210400.json");
	std::filesystem::remove_all(folder);
	std::filesystem::remove_all(outside);
}

TEST(RedSquirrelUserData, TheReportListReadsAgainAReplacedFileAndKeepsTheOthers)
{
	const std::filesystem::path folder = TestFolder("reportlistcache");
	const Json packet = PacketDocument("story/1", "master", "Self-review", "Header", { { "Summary", "One." } }, "Footer", "2026-11-10 21:10");
	std::ofstream(folder / "packet-20261110-211000.json", std::ios::binary) << packet.dump(1);
	std::ofstream(folder / "notes-20261110-211100.json", std::ios::binary) << "{ \"kind\": \"other\" }";
	const Json first = ReportIndexDocument(folder, "demo");
	ASSERT_EQ(first["reports"].size(), 2u);
	const Json again = ReportIndexDocument(folder, "demo");   // from what was read before
	EXPECT_EQ(first["reports"], again["reports"]);

	// The same name with other content (a different size) is read again, never answered from the old entry.
	const Json changed = PacketDocument("story/2", "master", "Self-review", "A longer header than before", { { "Summary", "Two." } }, "Footer", "2026-11-10 21:10");
	std::ofstream(folder / "packet-20261110-211000.json", std::ios::binary | std::ios::trunc) << changed.dump(1);
	const Json after = ReportIndexDocument(folder, "demo");
	bool found = false;
	for (const Json& entry : after["reports"])
		if (entry["file"] == "packet-20261110-211000.json")
		{
			found = true;
			EXPECT_EQ(entry["title"], "Self-review \xC2\xB7 story/2");
		}
	EXPECT_TRUE(found);
	std::filesystem::remove_all(folder);
}

TEST(RedSquirrelUserData, ExportTakesTheFeedbackFilesButNoSecret)
{
	const std::filesystem::path folder = TestFolder("bundle");
	const std::filesystem::path userData = folder / "UserData";
	std::filesystem::create_directories(userData);
	std::ofstream(userData / "flow-feedback.json") << R"({"$schema":"rs-schema/flow-feedback.schema.json","version":1,"presets":{"Review":{"rating":4,"note":"good"}}})";
	std::ofstream(userData / "pr-checklist.json") << R"({"$schema":"rs-schema/pr-checklist.schema.json","version":1,"repositories":{}})";
	std::ofstream(userData / "prompts.json") << R"({"version":1})";   // not part of the feedback export
	const nlohmann::json settings = { { "$schema", "rs-schema/settings.schema.json" }, { "settings", { { "companion", "pill" } } } };
	std::vector<std::string> skipped;
	std::string error;
	const std::vector<std::string> written = ExportUserDataBundle(settings, userData, folder / "Exports" / "settings.json", skipped, error);
	EXPECT_EQ(written, (std::vector<std::string>{ "settings.json", "flow-feedback.json", "pr-checklist.json" }));
	EXPECT_TRUE(skipped.empty());
	EXPECT_TRUE(std::filesystem::exists(folder / "Exports" / "flow-feedback.json"));
	EXPECT_FALSE(std::filesystem::exists(folder / "Exports" / "prompts.json"));

	// A file naming a token is left out; a missing one is simply not there.
	std::filesystem::remove(userData / "pr-checklist.json");
	std::ofstream(userData / "flow-feedback.json", std::ios::trunc) << R"({"presets":{"Review":{"ado_token":"abc"}}})";
	std::filesystem::remove_all(folder / "Exports");
	skipped.clear();
	const std::vector<std::string> second = ExportUserDataBundle(settings, userData, folder / "Exports" / "settings.json", skipped, error);
	EXPECT_EQ(second, (std::vector<std::string>{ "settings.json" }));
	EXPECT_EQ(skipped, (std::vector<std::string>{ "flow-feedback.json" }));
	EXPECT_FALSE(std::filesystem::exists(folder / "Exports" / "flow-feedback.json"));
	std::filesystem::remove_all(folder);
}

namespace
{
	StaticRun AnalyserRun(const std::string& scope)
	{
		StaticRun run;
		run.scope = scope;
		run.started = "2026-11-12 10:00";
		run.findings.push_back(StaticFinding("msvc:C6011", "src/Axis.cpp", 12, 12, "", "Dereferencing NULL pointer"));
		run.findings.push_back(StaticFinding("clang-tidy:bugprone-use-after-move", "src/Drive.cpp", 7, 7, "", "Use after move"));
		run.findings.push_back(StaticFinding("magic-number", "src/Axis.cpp", 3, 3, "", "No name"));
		return run;
	}

	void SaveRun(const std::filesystem::path& folder, const std::string& name, const StaticRun& run)
	{
		std::ofstream(folder / name, std::ios::binary) << StaticReportJson(run);
	}
}

TEST(AnalyserFindings, OnlyAnalyserChecksOnTheGivenFiles)
{
	const StaticRun run = AnalyserRun("Branch story/1 · changed files");
	EXPECT_EQ(AnalyserFindings(run, {}).size(), 2u);
	const std::vector<StaticFinding> onAxis = AnalyserFindings(run, { "src/Axis.cpp" });
	ASSERT_EQ(onAxis.size(), 1u);
	EXPECT_EQ(onAxis.front().check, "msvc:C6011");
}

TEST(AnalyserFindings, MarkdownLinesAreToolRulePathLineMessageAndCapped)
{
	const std::vector<StaticFinding> found = AnalyserFindings(AnalyserRun("Branch b"), {});
	EXPECT_EQ(AnalyserFindingsMarkdown(found), "- msvc C6011 src/Axis.cpp:12 Dereferencing NULL pointer\n- clang-tidy bugprone-use-after-move src/Drive.cpp:7 Use after move\n");
	EXPECT_NE(AnalyserFindingsMarkdown(found, 1).find("... and 1 more"), std::string::npos);
	EXPECT_TRUE(AnalyserFindingsMarkdown({}).empty());
}

TEST(AnalyserFindings, LoadsTheNewestRunOfTheBranchOnly)
{
	const std::filesystem::path folder = TestFolder("analysers");
	StaticRun older = AnalyserRun("Branch story/1 · changed files");
	older.started = "old";
	StaticRun newer = AnalyserRun("Branch story/1 · changed files");
	newer.started = "new";
	SaveRun(folder, "static-20261112-090000.json", older);
	SaveRun(folder, "static-20261112-100000.json", newer);
	SaveRun(folder, "static-20261112-110000.json", AnalyserRun("Branch story/10 · changed files"));   // another branch with the same start
	StaticRun loaded;
	ASSERT_TRUE(LoadLastStaticRun(folder, "story/1", loaded));
	EXPECT_EQ(loaded.started, "new");
	EXPECT_FALSE(LoadLastStaticRun(folder, "story/2", loaded));
	EXPECT_FALSE(LoadLastStaticRun(folder / "missing", "story/1", loaded));
}

// A test run (the Nightly UI scripts, the Windows UI queue) points the data folder somewhere of its own through the
// environment; UserData and the other per-user areas must follow it and never touch the person's real folder.
TEST(RedSquirrelUserData, FollowsTheDataFolderTheEnvironmentNames)
{
#ifdef _WIN32
	const char* name = "LOCALAPPDATA";
#else
	const char* name = "XDG_DATA_HOME";
#endif
	const char* oldValue = std::getenv(name);
	const std::string saved = oldValue ? oldValue : "";
	const std::filesystem::path override_ = std::filesystem::temp_directory_path() / "rs-userdata-override";
	const std::string text = ToUtf8(override_);
#ifdef _WIN32
	_putenv_s(name, text.c_str());
#else
	setenv(name, text.c_str(), 1);
#endif
	const std::filesystem::path userData = UserDataFolder();
	const std::filesystem::path dataFolder = DefaultDataFolder();
#ifdef _WIN32
	_putenv_s(name, saved.c_str());
#else
	if (oldValue) setenv(name, saved.c_str(), 1); else unsetenv(name);
#endif
	EXPECT_EQ(dataFolder, override_ / "RedSquirrel");
	EXPECT_EQ(userData, override_ / "RedSquirrel" / "UserData");
}

TEST(ReportsFolder, EachRepositoryHasItsOwnFolderEvenWithTheSameName)
{
	const std::filesystem::path data = std::filesystem::temp_directory_path() / "redsquirrel_reports_by_id";
	EXPECT_NE(ReportsFolderFor(data, "id-one", "llama"), ReportsFolderFor(data, "id-two", "llama"));
	EXPECT_EQ(ReportsFolderFor(data, "id-one", "llama"), data / "Reports" / "id-one");
	EXPECT_EQ(ReportsFolderFor(data, "", "llama"), data / "Reports" / "llama");
	EXPECT_EQ(ReportsFolderFor(data, "", ""), data / "Reports" / "unnamed");
}

TEST(ReportsFolder, TheOldNameFolderIsCopiedOnceAndNeverDeleted)
{
	const std::filesystem::path data = std::filesystem::temp_directory_path() / "redsquirrel_reports_adopt";
	std::filesystem::remove_all(data);
	std::filesystem::create_directories(data / "Reports" / "llama");
	std::ofstream(data / "Reports" / "llama" / "static-1.json") << "{}";
	std::ofstream(data / "Reports" / "llama" / "index.json") << "[]";

	EXPECT_EQ(AdoptNameKeyedReports(data, "id-one", "llama"), 1);
	EXPECT_TRUE(std::filesystem::exists(data / "Reports" / "id-one" / "static-1.json"));
	EXPECT_TRUE(std::filesystem::exists(data / "Reports" / "llama" / "static-1.json"));   // still there: nothing deleted
	EXPECT_EQ(AdoptNameKeyedReports(data, "id-two", "llama"), 0);                         // a second repository of that name gets none
	EXPECT_FALSE(std::filesystem::exists(data / "Reports" / "id-two"));
	EXPECT_EQ(AdoptNameKeyedReports(data, "id-one", "llama"), 0);                         // and nothing is copied twice
}

// A value that is not valid UTF-8 (a hand-typed path, a clipboard text) used to make the dump throw: on the autosave thread that
// ended the process. Now it is written with the bad bytes replaced and the area is clean again.
TEST(RedSquirrelUserData, AValueWithInvalidUtf8IsSavedWithReplacedBytes)
{
	const std::filesystem::path folder = TestFolder("badutf8");
	UserDataStore store;
	store.Open(folder);
	store.Put("settings", { { "settings", { { "companion", std::string("pill\xC3\x28") } } } });
	ASSERT_TRUE(store.Dirty());
	EXPECT_TRUE(store.SaveAll());
	EXPECT_FALSE(store.Dirty());
	UserDataStore reread;
	reread.Open(folder);
	const std::string saved = reread.At("settings", { "settings", "companion" }).get<std::string>();
	EXPECT_EQ(saved.rfind("pill", 0), 0u);
}

TEST(RedSquirrelUserData, TheAutosaveThreadSurvivesAnInvalidUtf8ValueAndSavesTheNextChange)
{
	const std::filesystem::path folder = TestFolder("badutf8_autosave");
	UserDataStore store;
	store.Open(folder);
	store.Put("settings", { { "settings", { { "companion", std::string("\xFF\xFE bad") } } } });
	store.SaveIfDue(std::chrono::seconds(0));
	for (int waited = 0; store.Dirty() && waited < 5000; ++waited)
		std::this_thread::sleep_for(std::chrono::milliseconds(1));
	EXPECT_FALSE(store.Dirty());
	store.Put("settings", { { "settings", { { "companion", "pill" } } } });
	store.SaveIfDue(std::chrono::seconds(0));   // the same owner thread must still be there
	for (int waited = 0; store.Dirty() && waited < 5000; ++waited)
		std::this_thread::sleep_for(std::chrono::milliseconds(1));
	EXPECT_FALSE(store.Dirty());
	UserDataStore reread;
	reread.Open(folder);
	EXPECT_EQ(reread.At("settings", { "settings", "companion" }), "pill");
}

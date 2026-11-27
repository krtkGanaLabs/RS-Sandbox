#include <gtest/gtest.h>

#include <filesystem>
#include <fstream>
#include <stdexcept>

#include "RSCore.h"
#include "RedSquirrelCodeCommands.h"
#include "RedSquirrelPaths.h"
#include "RedSquirrelBase64.h"
#include "RedSquirrelSeal.h"
#include "RedSquirrelAppSettings.h"
#include "RedSquirrelSettingsCommands.h"

using namespace redsquirrel;

namespace
{
	std::filesystem::path TestFolder(const std::string& name)
	{
		const std::filesystem::path folder = std::filesystem::temp_directory_path() / ("redsquirrel_" + name);
		std::filesystem::remove_all(folder);
		std::filesystem::create_directories(folder);
		return folder;
	}

	std::vector<Json> ReadLog(const std::filesystem::path& folder)
	{
		std::vector<Json> entries;
		for (const auto& file : std::filesystem::directory_iterator(folder))
		{
			std::ifstream stream(file.path());
			for (std::string line; std::getline(stream, line);)
				entries.push_back(Json::parse(line));
		}
		return entries;
	}

	Command Move()
	{
		return { "machine", "move", "Moves an axis",
			{ { "axis", ParameterKind::Choice, "Which axis", true, {}, { "X", "Y" }, {}, {} },
			  { "position", ParameterKind::Number, "Target in mm", true, {}, {}, -100.0, 100.0 },
			  { "fast", ParameterKind::Toggle, "Full speed", false, false, {}, {}, {} } },
			CommandTier::Approve, [](const Json& arguments)
			{
				CommandResult result;
				result.text = arguments["axis"].get<std::string>() + " to " + arguments["position"].dump() + (arguments["fast"].get<bool>() ? " fast" : "");
				return result;
			} };
	}
}

TEST(RedSquirrelCommand, ArgumentsAreCheckedInOnePlace)
{
	const std::filesystem::path folder = TestFolder("command_arguments");
	CommandRegistry registry({ "repo", folder }, nullptr);
	registry.Add(Move());
	const CommandCaller person{ "ui", CommandTier::Approve, {}, {} };

	EXPECT_EQ(registry.Run("move", { { "axis", "X" }, { "position", 12.5 } }, person).text, "X to 12.5");
	EXPECT_EQ(registry.Run("move", { { "axis", "Z" }, { "position", 1 } }, person).error, "'axis' must be one of: X, Y");
	EXPECT_EQ(registry.Run("move", { { "axis", "X" }, { "position", "abc" } }, person).error, "'position' must be a number");
	EXPECT_EQ(registry.Run("move", { { "axis", "X" }, { "position", 250 } }, person).error, "'position' must be at most 100.0");
	EXPECT_EQ(registry.Run("move", { { "axis", "X" } }, person).error, "'position' is required");
	EXPECT_EQ(registry.Run("move", { { "axis", "X" }, { "position", 1 }, { "speed", 3 } }, person).error, "'speed' is not a parameter of move");
	EXPECT_EQ(registry.Run("nothing", Json::object(), person).error, "There is no command called nothing");

	const Json schema = ParameterSchema(registry.Find("move")->parameters);
	EXPECT_EQ(schema["properties"]["axis"]["enum"], Json::array({ "X", "Y" }));
	EXPECT_EQ(schema["properties"]["position"]["maximum"], 100.0);
	EXPECT_EQ(schema["required"], Json::array({ "axis", "position" }));
}

TEST(RedSquirrelCommand, ScriptsAndModelsNeverApprove)
{
	const std::filesystem::path folder = TestFolder("command_policy");
	auto log = std::make_shared<ActivityLog>(folder / "activity");
	CommandRegistry registry({ "repo", folder }, log);
	registry.Add(Move());
	EXPECT_EQ(DefaultMaxTier("ui"), CommandTier::Approve);
	EXPECT_EQ(DefaultMaxTier("mcp:claude-code"), CommandTier::Change);

	const CommandResult refused = registry.Run("move", { { "axis", "X" }, { "position", 1 } }, { "mcp:claude-code", DefaultMaxTier("mcp:claude-code"), "chat-1", {} });
	EXPECT_EQ(refused.error, "move needs 'approve' rights, which mcp:claude-code does not have");

	const std::vector<Json> entries = ReadLog(folder / "activity");
	ASSERT_EQ(entries.size(), 1u);
	EXPECT_EQ(entries[0]["client"], "mcp:claude-code");
	EXPECT_EQ(entries[0]["action"], "move");
	EXPECT_EQ(entries[0]["tier"], "approve");
	EXPECT_EQ(entries[0]["conversation"], "chat-1");
	EXPECT_EQ(entries[0]["outcome"], refused.error);
}

TEST(RedSquirrelCommand, TheLogNamesTheCommit)
{
	const std::filesystem::path folder = TestFolder("command_git");
	std::filesystem::create_directories(folder / ".git" / "refs" / "heads");
	std::ofstream(folder / ".git" / "HEAD") << "ref: refs/heads/main\n";
	std::ofstream(folder / ".git" / "packed-refs") << "# pack-refs with: peeled\n1111111111111111111111111111111111111111 refs/heads/main\n";
	EXPECT_EQ(ReadGitHead(folder), "1111111111111111111111111111111111111111");
	std::ofstream(folder / ".git" / "refs" / "heads" / "main") << "2222222222222222222222222222222222222222\n";
	EXPECT_EQ(ReadGitHead(folder), "2222222222222222222222222222222222222222");   // a loose ref is newer
	EXPECT_EQ(ReadGitHead(folder / "nothing"), "");

	auto log = std::make_shared<ActivityLog>(folder / "activity");
	CommandRegistry registry({ "repo", folder }, log);
	registry.Add(Move());
	registry.Run("move", { { "axis", "Y" }, { "position", 2 } }, { "ui", CommandTier::Approve, {}, {} });
	const std::vector<Json> entries = ReadLog(folder / "activity");
	ASSERT_EQ(entries.size(), 1u);
	EXPECT_EQ(entries[0]["commit"], "2222222222222222222222222222222222222222");
	EXPECT_EQ(entries[0]["outcome"], "ok");
	EXPECT_FALSE(entries[0]["time"].get<std::string>().empty());
}

namespace
{
	class CodeCommandsTest : public ::testing::Test
	{
	protected:
		void SetUp() override
		{
			folder = TestFolder("code_commands");
			Write("motion/Axis.h", "class Axis {\npublic:\n    virtual void Home();\n    void Move(int target);\n};\n"
				"class LinearAxis : public Axis {\npublic:\n    void Home() override;\n};\n");
			Write("motion/Axis.cpp", "#include \"Axis.h\"\n\nvoid Axis::Home()\n{\n    Move(0);\n}\n\nvoid Axis::Move(int target)\n{\n}\n");
			Write("README.md", "# Demo\n\n## Homing\nEvery axis homes on its reference switch.\n");
			Write("drive/Motor.h", "class Motor {\npublic:\n    Motor();\n    void Spin(int speed);\n    void Spin(double speed);\n};\n");
			Write("drive/Motor.cpp", "#include \"Motor.h\"\n\nMotor::Motor()\n{\n}\n\nvoid Motor::Spin(int speed)\n{\n}\n\nvoid Motor::Spin(double speed)\n{\n}\n");
			Write("io/Log.cpp", "namespace io {\nclass Log {\npublic:\n    void Write();\n    void Info();\n};\n\n"
				"void Log::Write()\n{\n}\n\nvoid Log::Info()\n{\n    Write();\n}\n}\n");
			CoreSettings settings;
			settings.storage.databaseFile = folder / "redsquirrel.db";
			RSCore& core = RSCore::Instance();
			core.Start(settings);
			repository = core.Repositories().Upsert("demo", ToUtf8(folder / "repo"));
			IndexPipeline(core.IndexingStores(), core.Settings().index).Run(repository, {}, nullptr);
			search = std::make_unique<CodeSearch>(core.GetDatabase(), core.Files(), core.Symbols());
			graph = std::make_unique<GraphQueries>(core.GetDatabase(), 0.4);
			commands = std::make_unique<CommandRegistry>(CommandScope{ repository.id, folder / "repo" }, nullptr);
			AddCodeCommands(*commands, { *search, *graph, core.Files(), core.Symbols(), repository.id, folder / "repo" });
		}

		void TearDown() override
		{
			RSCore::Instance().Stop();
			std::filesystem::remove_all(folder);
		}

		void Write(const std::string& relPath, const std::string& text)
		{
			std::filesystem::create_directories((folder / "repo" / relPath).parent_path());
			std::ofstream(folder / "repo" / relPath, std::ios::binary) << text;
		}

		std::string Run(const std::string& name, const Json& arguments)
		{
			const CommandResult result = commands->Run(name, arguments, { "cli", CommandTier::Navigate, {}, {} });
			EXPECT_EQ(result.error, "") << name;
			return result.text;
		}

		std::filesystem::path folder;
		RepositoryRecord repository;
		std::unique_ptr<CodeSearch> search;
		std::unique_ptr<GraphQueries> graph;
		std::unique_ptr<CommandRegistry> commands;
	};
}

TEST_F(CodeCommandsTest, TheCodeCommandsAnswerFromTheIndex)
{
	EXPECT_EQ(commands->List("code").size(), CodeCommandNames().size());
	EXPECT_NE(Run("search_symbols", { { "query", "Home" } }).find("Axis::Home  motion/Axis.cpp:3"), std::string::npos);
	EXPECT_NE(Run("read_symbol", { { "symbol", "Axis::Home" } }).find("Move(0);"), std::string::npos);
	EXPECT_NE(Run("read_code", { { "path", "motion/Axis.cpp" }, { "start_line", 8 }, { "end_line", 8 } }).find("void Axis::Move(int target)"), std::string::npos);
	EXPECT_NE(Run("callers", { { "symbol", "Move" } }).find("Axis::Home"), std::string::npos);
	EXPECT_NE(Run("callees", { { "symbol", "Axis::Home" } }).find("Axis::Move"), std::string::npos);
	EXPECT_NE(Run("class_hierarchy", { { "class", "LinearAxis" } }).find("# Bases\nAxis"), std::string::npos);
	EXPECT_NE(Run("file_overview", { { "path", "motion/Axis.cpp" } }).find("motion/Axis.h"), std::string::npos);
	EXPECT_NE(Run("find_text", { { "pattern", "Move\\(0\\)" } }).find("motion/Axis.cpp:5"), std::string::npos);
	EXPECT_NE(Run("search_docs", { { "query", "reference switch" } }).find("README.md"), std::string::npos);

	// Written for a model to read: no repeats, no indentation, no line 0, the type before its constructor.
	EXPECT_EQ(Run("search_symbols", { { "query", "Motor" } }).rfind("class Motor  drive/Motor.h:1", 0), 0u);
	const std::string methods = Run("class_hierarchy", { { "class", "Motor" } });
	EXPECT_NE(methods.find("Motor::Spin  drive/Motor.cpp:7\nMotor::Spin  drive/Motor.cpp:11"), std::string::npos);   // both overloads, each once
	EXPECT_EQ(methods.find("drive/Motor.h:4"), std::string::npos);                                                     // not the declarations too
	const std::string overview = Run("file_overview", { { "path", "drive/Motor.h" } });
	EXPECT_NE(overview.find("# Symbols\nclass Motor  drive/Motor.h:1\n"), std::string::npos);
	EXPECT_NE(overview.find("# Included by\ndrive/Motor.cpp\n"), std::string::npos);

	// Class::Method finds a method inside a namespace without the namespace being typed.
	EXPECT_NE(Run("callers", { { "symbol", "Log::Write" } }).find("io::Log::Info"), std::string::npos);
	EXPECT_NE(Run("callees", { { "symbol", "Log::Info" } }).find("io::Log::Write"), std::string::npos);

	const CommandResult callers = commands->Run("callers", { { "symbol", "Axis::Move" } }, { "cli", CommandTier::Navigate, {}, {} });
	EXPECT_EQ(callers.data["Axis::Move"][0]["name"], "Axis::Home");   // scripts get the same answer as data
	EXPECT_EQ(commands->Run("callers", Json::object(), { "cli", CommandTier::Navigate, {}, {} }).error, "'symbol' is required");
	EXPECT_NE(commands->Run("read_code", { { "path", "../secret.txt" } }, { "cli", CommandTier::Navigate, {}, {} }).error, "");

	ToolRegistry tools;
	AddCommandTools(tools, *commands, { "callers", "unknown" }, { "agent", CommandTier::Navigate, {}, {} });
	EXPECT_EQ(tools.Names(), std::vector<std::string>{ "callers" });
	EXPECT_EQ(tools.Find("callers")->schema.parameters["required"], Json::array({ "symbol" }));
	EXPECT_NE(tools.Run("callers", { { "symbol", "Move" } }).content.find("Axis::Home"), std::string::npos);
}

TEST(RedSquirrelCommand, TheFullLevelKeepsAnswersAndRsLogReadsThemBack)
{
	const std::filesystem::path folder = TestFolder("full_log");
	auto log = std::make_shared<ActivityLog>(folder);
	CommandRegistry registry({ "repo", folder }, log);
	registry.Add(Move());
	const CommandCaller person{ "ui", CommandTier::Approve, {}, {} };
	registry.Run("move", { { "axis", "X" }, { "position", 1 } }, person);
	log->SetDetail(ActivityDetail::Full);
	registry.Run("move", { { "axis", "Y" }, { "position", 2 } }, person);

	const std::vector<Json> entries = ReadActivity(folder, {});
	ASSERT_EQ(entries.size(), 2u);
	EXPECT_EQ(entries[0].value("result", ""), "");       // Summary keeps no answers
	EXPECT_EQ(entries[1]["result"], "Y to 2");            // Full does, opened again for the same person
	EXPECT_NE(entries[1]["arguments"].get<std::string>().find("\"Y\""), std::string::npos);
	EXPECT_EQ(ReadActivity(folder, { 1, "MOVE result", 50 }).size(), 1u);   // every word, any case
	EXPECT_EQ(ReadActivity(folder, { 1, "", 1 }).front()["result"], "Y to 2");   // the newest
	EXPECT_NE(ActivityToText(entries).find("ui  move  ok"), std::string::npos);

	std::string onDisk;
	for (const auto& file : std::filesystem::directory_iterator(folder))
		onDisk += std::string(std::istreambuf_iterator<char>(std::ifstream(file.path(), std::ios::binary).rdbuf()), {});
	EXPECT_EQ(onDisk.find("Y to 2") == std::string::npos, CanSeal());   // sealed where DPAPI is
	EXPECT_EQ(Unseal(Seal("text")).value_or(""), "text");
	std::filesystem::remove_all(folder);
}

TEST(RedSquirrelCommand, Base64GoesBothWays)
{
	for (const std::string text : { "", "M", "Ma", "Man", "any carnal pleas\xff" })
		EXPECT_EQ(FromBase64(Base64(text)).value_or("?"), text);
	EXPECT_FALSE(FromBase64("abc").has_value());
	EXPECT_FALSE(FromBase64("ab!=").has_value());
}

TEST(RedSquirrelCommand, OldDaysArePackedIntoOneFilePerMonth)
{
	const std::filesystem::path folder = TestFolder("pack_log");
	const auto writeDay = [&folder](const std::string& day)
	{
		std::ofstream(folder / ("activity-" + day + ".jsonl"), std::ios::binary) << Json{ { "time", day + "T10:00:00Z" }, { "action", "read_code" } }.dump() << "\n";
	};
	writeDay("2020-01-30");
	writeDay("2020-01-31");
	writeDay("2020-02-01");
	ActivityLog(folder).Write({ {}, {}, {}, "cli", {}, {}, {}, {}, "today", {}, {}, "ok", {}, {}, 0 });

	std::string error;
	EXPECT_EQ(PackActivity(folder, 30, error), 3);
	EXPECT_EQ(error, "");
	EXPECT_TRUE(std::filesystem::exists(folder / "activity-2020-01-00-packed.jsonl"));
	EXPECT_TRUE(std::filesystem::exists(folder / "activity-2020-02-00-packed.jsonl"));
	EXPECT_FALSE(std::filesystem::exists(folder / "activity-2020-01-30.jsonl"));

	const std::vector<Json> entries = ReadActivity(folder, { 10, "", 50 });
	ASSERT_EQ(entries.size(), 4u);
	EXPECT_EQ(entries[0]["time"], "2020-01-30T10:00:00Z");   // oldest first, today last
	EXPECT_EQ(entries[3]["action"], "today");
	EXPECT_EQ(PackActivity(folder, 30, error), 0);            // today stays a day file
	std::filesystem::remove_all(folder);
}

TEST(RedSquirrelCommand, SettingsAreCheckedAndOnlyAPersonChangesThem)
{
	const std::filesystem::path folder = TestFolder("settings");
	CoreSettings settings;
	settings.storage.databaseFile = folder / "redsquirrel.db";
	RSCore& core = RSCore::Instance();
	core.Start(settings);
	std::string changed;
	CommandRegistry registry({ "repo", folder }, nullptr);
	AddSettingsCommands(registry, core.AppConfig(), [&changed](const std::string& key, const std::string& value) { changed = key + "=" + value; });

	EXPECT_EQ(ReadSetting(core.AppConfig(), "apply_mode"), "commit");   // the default
	core.AppConfig().Set("apply_mode", "nonsense");
	EXPECT_EQ(ReadSetting(core.AppConfig(), "apply_mode"), "commit");   // an unknown stored value reads as the default
	EXPECT_NE(registry.Run("settings", Json::object(), { "cli", CommandTier::Change, {}, {} }).text.find("apply_mode = commit   [commit|working_tree]"), std::string::npos);

	const Json change = { { "key", "log_detail" }, { "value", "full" } };
	EXPECT_NE(registry.Run("set_setting", change, { "mcp:claude", CommandTier::Change, {}, {} }).error, "");
	EXPECT_EQ(registry.Run("set_setting", change, { "ui", CommandTier::Approve, {}, {} }).error, "");
	EXPECT_EQ(changed, "log_detail=full");
	EXPECT_EQ(registry.Run("set_setting", { { "key", "log_detail" }, { "value", "all" } }, { "ui", CommandTier::Approve, {}, {} }).error,
		"log_detail is one of: summary, full");
	EXPECT_EQ(WriteSetting(core.AppConfig(), "no_such", "x"), "No setting no_such");
	EXPECT_EQ(WriteSetting(core.AppConfig(), "model_slot", "local"), "");   // the Ask model slot is a real setting: a refused write left Ask on the remote path
	EXPECT_EQ(ReadSetting(core.AppConfig(), "model_slot"), "local");
	EXPECT_EQ(WriteSetting(core.AppConfig(), "model_slot", ""), "");
	EXPECT_EQ(ReadSetting(core.AppConfig(), "model_slot"), "");
	core.Stop();
	std::filesystem::remove_all(folder);
}

TEST(RedSquirrelCommand, TheCallerOfARunIsPutBackWhateverTheCommandThrows)
{
	CommandRegistry registry({ "repo", {} }, nullptr);
	const CommandCaller* seenInside = nullptr;
	const CommandCaller* seenAfterInner = nullptr;
	registry.Add({ "machine", "boom_int", "Throws something that is not an exception", {}, CommandTier::Navigate, [](const Json&) -> CommandResult { throw 42; } });
	registry.Add({ "machine", "boom_text", "Throws an exception", {}, CommandTier::Navigate, [](const Json&) -> CommandResult { throw std::runtime_error("no"); } });
	registry.Add({ "machine", "inner", "Runs inside another command", {}, CommandTier::Navigate, [&seenInside](const Json&) { seenInside = CurrentCaller(); return CommandResult{}; } });
	registry.Add({ "machine", "outer", "Runs another command, which fails", {}, CommandTier::Navigate, [&registry, &seenAfterInner](const Json&)
		{
			const CommandCaller nested{ "nested", CommandTier::Navigate, {}, {} };
			registry.Run("inner", Json::object(), nested);
			registry.Run("boom_int", Json::object(), nested);
			seenAfterInner = CurrentCaller();
			return CommandResult{};
		} });
	const CommandCaller person{ "ui", CommandTier::Approve, {}, {} };

	EXPECT_EQ(CurrentCaller(), nullptr);
	const CommandResult thrownInt = registry.Run("boom_int", Json::object(), person);
	EXPECT_EQ(thrownInt.error, "boom_int failed");
	EXPECT_EQ(CurrentCaller(), nullptr);
	EXPECT_EQ(registry.Run("boom_text", Json::object(), person).error, "boom_text failed: no");
	EXPECT_EQ(CurrentCaller(), nullptr);

	EXPECT_EQ(registry.Run("outer", Json::object(), person).error, "");
	ASSERT_NE(seenInside, nullptr);
	EXPECT_EQ(seenInside->client, "nested");
	ASSERT_NE(seenAfterInner, nullptr);
	EXPECT_EQ(seenAfterInner->client, "ui");   // the nested runs gave the outer caller back
	EXPECT_EQ(CurrentCaller(), nullptr);
}

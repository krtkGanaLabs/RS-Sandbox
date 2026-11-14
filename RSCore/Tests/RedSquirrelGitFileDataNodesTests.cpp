#include <gtest/gtest.h>

#include <filesystem>
#include <fstream>

#include "RedSquirrelAgentNodes.h"
#include "RedSquirrelGitFileDataNodes.h"
#include "RedSquirrelProcess.h"

using namespace redsquirrel;

namespace
{
	namespace fs = std::filesystem;

	std::unique_ptr<FlowNode> Make(const std::string& path)
	{
		FlowRegistry registry;
		RegisterGitFileDataNodes(registry);
		return registry.Create("Node" + path.substr(path.rfind('/') + 1));
	}

	void Set(FlowNode& node, const std::string& key, const std::string& value)
	{
		node.Property(key)->value = value;
	}

	// A temp folder that is gone at the end, with services whose root it is.
	struct TempRepository
	{
		fs::path root;
		AgentServices services;
		FlowContext context;

		TempRepository()
		{
			root = fs::temp_directory_path() / ("rs_gfd_" + std::to_string(reinterpret_cast<std::uintptr_t>(this)));
			fs::remove_all(root);
			fs::create_directories(root);
			services.root = root;
			context.services = &services;
		}
		~TempRepository()
		{
			std::error_code code;
			fs::remove_all(root, code);
		}
		void Write(const std::string& relative, const std::string& text) const
		{
			fs::create_directories((root / relative).parent_path());
			std::ofstream(root / relative, std::ios::binary) << text;
		}
		bool Git(const std::vector<std::string>& arguments) const
		{
			return RunProcess("git", arguments, root).Succeeded();
		}
		bool InitWithCommit()
		{
			if (!RunProcess("git", { "--version" }, root).Succeeded())
				return false;
			Write("a.txt", "one\n");
			return (Git({ "init", "-q" }) && Git({ "checkout", "-q", "-b", "main" }) && Git({ "add", "-A" }) &&
				Git({ "-c", "user.name=T", "-c", "user.email=t@t", "commit", "-qm", "first commit" }));
		}
	};
}

TEST(DataNodes, TemplateFillsValues)
{
	FlowContext context;
	context.values["name"] = "World";
	auto node = Make("Data/Template");
	Set(*node, "template", "Hello {{name}}!");
	EXPECT_EQ(node->Execute(context).state, NodeState::Done);
	EXPECT_EQ(context.values["text"], "Hello World!");
}

TEST(DataNodes, JsonPickWalksKeysAndIndexes)
{
	FlowContext context;
	context.values["json"] = R"({"a":{"b":[{"c":"deep"},{"c":2}]}})";
	auto node = Make("Data/JsonPick");
	Set(*node, "path", "a.b[0].c");
	EXPECT_EQ(node->Execute(context).state, NodeState::Done);
	EXPECT_EQ(context.values["value"], "deep");
	Set(*node, "path", "a.b[1]");
	EXPECT_EQ(node->Execute(context).state, NodeState::Done);
	EXPECT_EQ(context.values["value"], "{\"c\":2}");
}

TEST(DataNodes, JsonPickReportsMissingKeyAndBadJson)
{
	FlowContext context;
	context.values["json"] = R"({"a":1})";
	auto node = Make("Data/JsonPick");
	Set(*node, "path", "b");
	EXPECT_EQ(node->Execute(context).state, NodeState::Error);
	context.values["json"] = "not json";
	EXPECT_EQ(node->Execute(context).state, NodeState::Error);
}

TEST(DataNodes, ListMapAppliesTemplatePerItem)
{
	FlowContext context;
	context.values["files"] = "a.cpp\nb.cpp";
	auto node = Make("Data/ListMap");
	Set(*node, "template", "- {{item}}");
	EXPECT_EQ(node->Execute(context).state, NodeState::Done);
	EXPECT_EQ(context.values["list"], "- a.cpp\n- b.cpp");
}

TEST(DataNodes, ListFilterContainsRegexAndNot)
{
	FlowContext context;
	context.values["files"] = "a.cpp\nb.h\nc.cpp";
	auto node = Make("Data/ListFilter");
	Set(*node, "pattern", ".cpp");
	EXPECT_EQ(node->Execute(context).state, NodeState::Done);
	EXPECT_EQ(context.values["list"], "a.cpp\nc.cpp");
	Set(*node, "not", "true");
	EXPECT_EQ(node->Execute(context).state, NodeState::Done);
	EXPECT_EQ(context.values["list"], "b.h");
	Set(*node, "not", "false");
	Set(*node, "mode", "regex");
	Set(*node, "pattern", "^[ab]\\.");
	EXPECT_EQ(node->Execute(context).state, NodeState::Done);
	EXPECT_EQ(context.values["list"], "a.cpp\nb.h");
}

TEST(DataNodes, ListFilterRejectsBadRegex)
{
	FlowContext context;
	context.values["files"] = "a";
	auto node = Make("Data/ListFilter");
	Set(*node, "mode", "regex");
	Set(*node, "pattern", "(");
	EXPECT_EQ(node->Execute(context).state, NodeState::Error);
	EXPECT_FALSE(node->Problems().empty());
}

TEST(DataNodes, ListJoinUsesSeparator)
{
	FlowContext context;
	context.values["list"] = "a\nb\nc";
	auto node = Make("Data/ListJoin");
	EXPECT_EQ(node->Execute(context).state, NodeState::Done);
	EXPECT_EQ(context.values["text"], "a, b, c");
	Set(*node, "separator", "\\n--\\n");
	EXPECT_EQ(node->Execute(context).state, NodeState::Done);
	EXPECT_EQ(context.values["text"], "a\n--\nb\n--\nc");
}

TEST(DataNodes, MissingInputIsAnError)
{
	FlowContext context;
	EXPECT_EQ(Make("Data/ListJoin")->Execute(context).state, NodeState::Error);
}

TEST(FileNodes, GlobFindsSortedMatchesInTree)
{
	TempRepository repository;
	repository.Write("src/b.cpp", "");
	repository.Write("src/sub/a.cpp", "");
	repository.Write("src/sub/a.h", "");
	repository.Write("other/c.cpp", "");
	auto node = Make("Files/Glob");
	Set(*node, "pattern", "src/**/*.cpp");
	ASSERT_EQ(node->Execute(repository.context).state, NodeState::Done);
	EXPECT_EQ(repository.context.values["files"], "src/b.cpp\nsrc/sub/a.cpp");
}

TEST(FileNodes, ReadReturnsText)
{
	TempRepository repository;
	repository.Write("dir/x.txt", "hello");
	auto node = Make("Files/Read");
	Set(*node, "path", "dir/x.txt");
	ASSERT_EQ(node->Execute(repository.context).state, NodeState::Done);
	EXPECT_EQ(repository.context.values["file_text"], "hello");
}

TEST(FileNodes, ReadRefusesOutsideRootAndBigFiles)
{
	TempRepository repository;
	repository.Write("big.bin", std::string(1024 * 1024 + 1, 'x'));
	auto node = Make("Files/Read");
	Set(*node, "path", "../outside.txt");
	EXPECT_EQ(node->Execute(repository.context).state, NodeState::Error);
	repository.context.values["p"] = (repository.root.parent_path() / "x.txt").string();
	Set(*node, "from", "p");
	EXPECT_EQ(node->Execute(repository.context).state, NodeState::Error);
	Set(*node, "from", "");
	Set(*node, "path", "big.bin");
	const NodeResult result = node->Execute(repository.context);
	EXPECT_EQ(result.state, NodeState::Error);
	EXPECT_NE(result.message.find("1 MB"), std::string::npos);
}

TEST(FileNodes, WriteWritesInsideRootOnly)
{
	TempRepository repository;
	repository.context.values["file_text"] = "content";
	auto node = Make("Files/Write");
	Set(*node, "path", "new/out.txt");
	ASSERT_EQ(node->Execute(repository.context).state, NodeState::Done);
	EXPECT_TRUE(fs::exists(repository.root / "new" / "out.txt"));
	Set(*node, "path", "../escape.txt");
	EXPECT_EQ(node->Execute(repository.context).state, NodeState::Error);
	EXPECT_FALSE(fs::exists(repository.root.parent_path() / "escape.txt"));
}

TEST(FileNodes, WriteNeedsApprovalAndSkipsInDryRun)
{
	TempRepository repository;
	repository.context.values["file_text"] = "content";
	auto node = Make("Files/Write");
	EXPECT_TRUE(node->Posts());
	Set(*node, "path", "dry.txt");
	repository.context.dryRun = true;
	EXPECT_EQ(node->Execute(repository.context).state, NodeState::Done);
	EXPECT_FALSE(fs::exists(repository.root / "dry.txt"));
}

TEST(GitNodes, NeedARootAndAnswerInDryRun)
{
	FlowContext context;
	for (const char* path : { "Git/Status", "Git/ChangedFiles", "Git/Diff", "Git/Log" })
	{
		auto node = Make(path);
		EXPECT_EQ(node->Execute(context).state, NodeState::Error) << path;
		context.dryRun = true;
		EXPECT_EQ(node->Execute(context).state, NodeState::Done) << path;
		context.dryRun = false;
	}
}

TEST(GitNodes, StatusLogDiffAndChangedFilesInTempRepository)
{
	TempRepository repository;
	if (!repository.InitWithCommit())
		GTEST_SKIP() << "git is not available";

	auto status = Make("Git/Status");
	ASSERT_EQ(status->Execute(repository.context).state, NodeState::Done);
	EXPECT_EQ(repository.context.values["git_branch"], "main");
	EXPECT_EQ(repository.context.values["git_clean"], "true");

	ASSERT_TRUE(repository.Git({ "checkout", "-q", "-b", "feature" }));
	repository.Write("b.txt", "two\n");
	ASSERT_TRUE(repository.Git({ "add", "-A" }));
	ASSERT_TRUE(repository.Git({ "-c", "user.name=T", "-c", "user.email=t@t", "commit", "-qm", "second commit" }));
	repository.Write("a.txt", "changed\n");

	ASSERT_EQ(status->Execute(repository.context).state, NodeState::Done);
	EXPECT_EQ(repository.context.values["git_branch"], "feature");
	EXPECT_EQ(repository.context.values["git_clean"], "false");
	EXPECT_EQ(repository.context.values["git_changed"], "a.txt");

	auto changed = Make("Git/ChangedFiles");
	Set(*changed, "base", "main");
	ASSERT_EQ(changed->Execute(repository.context).state, NodeState::Done);
	EXPECT_EQ(repository.context.values["changed_files"], "b.txt");

	auto log = Make("Git/Log");
	Set(*log, "count", "1");
	ASSERT_EQ(log->Execute(repository.context).state, NodeState::Done);
	EXPECT_NE(repository.context.values["git_log"].find("second commit"), std::string::npos);
	EXPECT_EQ(repository.context.values["git_log"].find("first commit"), std::string::npos);

	auto diff = Make("Git/Diff");
	repository.context.values.erase("changed_files");
	ASSERT_EQ(diff->Execute(repository.context).state, NodeState::Done);
	EXPECT_NE(repository.context.values["diff"].find("+changed"), std::string::npos);
}

TEST(GitNodes, FailureCarriesGitMessage)
{
	TempRepository repository;
	if (!RunProcess("git", { "--version" }, repository.root).Succeeded())
		GTEST_SKIP() << "git is not available";
	auto log = Make("Git/Log");   // not a repository
	const NodeResult result = log->Execute(repository.context);
	EXPECT_EQ(result.state, NodeState::Error);
	EXPECT_NE(result.message.find("git log failed"), std::string::npos);
}

TEST(GitFileDataSpecs, SettingKeysExistOnCreatedNodes)
{
	FlowRegistry registry;
	RegisterGitFileDataNodes(registry);
	NodeSpecRegistry specs;
	RegisterGitFileDataSpecs(specs);
	ASSERT_EQ(specs.All().size(), 12u);
	for (const NodeSpec* spec : specs.All())
	{
		auto node = registry.Create(spec->type);
		ASSERT_NE(node, nullptr) << spec->type;
		EXPECT_FALSE(node->Description().empty());
		for (const DataPortSpec& port : spec->inputs)
			EXPECT_NE(node->Property(port.settingKey), nullptr) << spec->type << "." << port.name;
		for (const DataPortSpec& port : spec->outputs)
			EXPECT_NE(node->Property(port.settingKey), nullptr) << spec->type << "." << port.name;
	}
}

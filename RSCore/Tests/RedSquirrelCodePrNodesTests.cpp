#include <gtest/gtest.h>

#include <filesystem>
#include <fstream>

#include "RedSquirrelAgentNodes.h"
#include "RedSquirrelCodePrNodes.h"
#include "RedSquirrelCommandRegistry.h"

using namespace redsquirrel;

namespace
{
	const char* const kTypes[] = { "NodeFind", "NodeCallers", "NodeCallees", "NodeExplain", "NodeStaticChecks", "NodeAnalysers", "NodeBuildPacket", "NodeCopyToAgent" };

	class CodePrNodesTest : public ::testing::Test
	{
	protected:
		void SetUp() override
		{
			folder = std::filesystem::temp_directory_path() / "redsquirrel_codepr_nodes";
			std::filesystem::remove_all(folder);
			std::filesystem::create_directories(folder);
			RegisterCodePrNodes(registry);
			RegisterCodePrSpecs(specs);
			services.root = folder;
			context.services = &services;
		}

		void TearDown() override { std::filesystem::remove_all(folder); }

		std::unique_ptr<FlowNode> Make(const std::string& type, const std::map<std::string, std::string>& settings = {})
		{
			std::unique_ptr<FlowNode> node = registry.Create(type);
			EXPECT_NE(node, nullptr) << type;
			if (!node)
				return node;
			for (const auto& [key, value] : settings)
			{
				NodeProperty* property = node->Property(key);
				EXPECT_NE(property, nullptr) << type << "." << key;
				if (property != nullptr)
					property->value = value;
			}
			return node;
		}

		void WriteFile(const std::string& relative, const std::string& text)
		{
			const std::filesystem::path path = folder / relative;
			std::filesystem::create_directories(path.parent_path());
			std::ofstream(path, std::ios::binary) << text;
		}

		void FakeCommands()
		{
			commands = std::make_unique<CommandRegistry>(CommandScope{ "repo", folder }, std::make_shared<ActivityLog>(folder / "activity"));
			commands->Add({ "code", "search_symbols", "Finds symbols", { { "query", ParameterKind::Text, "Words", true, {}, {}, {}, {} },
				{ "limit", ParameterKind::Integer, "At most", false, 15, {}, 1.0, 50.0 } }, CommandTier::Navigate, [](const Json& arguments)
				{
					CommandResult result;
					result.data = Json::array({ { { "kind", "function" }, { "name", "Axis::" + arguments["query"].get<std::string>() }, { "path", "src/Axis.cpp" }, { "line", 12 } } });
					result.text = "function ...";
					return result;
				} });
			commands->Add({ "code", "callers", "Callers", { { "symbol", ParameterKind::Text, "Name", true, {}, {}, {}, {} } }, CommandTier::Navigate,
				[](const Json& arguments)
				{
					CommandResult result;
					result.text = "## " + arguments["symbol"].get<std::string>() + "\nMain::Start  src/Main.cpp:30\nProcess::Run  src/Process.cpp:88\n";
					return result;
				} });
			commands->Add({ "review", "pr_context", "Packet", { { "depth", ParameterKind::Text, "Depth", false, "small", {}, {}, {} },
				{ "branch", ParameterKind::Text, "Branch", false, "", {}, {}, {} } }, CommandTier::Navigate, [](const Json& arguments)
				{
					CommandResult result;
					result.text = "packet " + arguments["depth"].get<std::string>();
					return result;
				} });
			services.commands = commands.get();
			services.caller = { "cli", DefaultMaxTier("cli"), "chat", {} };
		}

		std::filesystem::path folder;
		FlowRegistry registry;
		NodeSpecRegistry specs;
		AgentServices services;
		FlowContext context;
		std::unique_ptr<CommandRegistry> commands;
	};
}

TEST_F(CodePrNodesTest, EveryNodeHasASpecWhosePortSettingsExist)
{
	for (const char* type : kTypes)
	{
		const NodeSpec* spec = specs.Find(type);
		ASSERT_NE(spec, nullptr) << type;
		const std::unique_ptr<FlowNode> node = Make(type);
		ASSERT_NE(node, nullptr);
		EXPECT_TRUE(spec->category == "Code" || spec->category == "PR") << type;
		EXPECT_FALSE(spec->summary.empty());
		EXPECT_FALSE(spec->docs.empty());
		for (const DataPortSpec& port : spec->inputs)
			EXPECT_NE(node->Property(port.settingKey), nullptr) << type << " input " << port.name;
		for (const DataPortSpec& port : spec->outputs)
			EXPECT_NE(node->Property(port.settingKey), nullptr) << type << " output " << port.name;
	}
}

TEST_F(CodePrNodesTest, RegistryEntriesMatchTheSpecs)
{
	for (const char* type : kTypes)
	{
		const auto& entries = registry.Types();
		const auto found = std::find_if(entries.begin(), entries.end(), [&](const NodeTypeEntry& entry) { return entry.type == type; });
		ASSERT_NE(found, entries.end()) << type;
		EXPECT_EQ(found->summary, specs.Find(type)->summary);
	}
}

TEST_F(CodePrNodesTest, DryRunSimulationsWriteTheirOutputs)
{
	for (const char* type : kTypes)
	{
		const std::unique_ptr<FlowNode> node = Make(type);
		FlowContext dry;
		dry.dryRun = true;
		dry.simulate = true;
		const std::optional<NodeResult> result = node->Simulate(dry);
		ASSERT_TRUE(result.has_value()) << type;
		EXPECT_EQ(result->state, NodeState::Done) << type;
		for (const DataPortSpec& port : specs.Find(type)->outputs)
			EXPECT_EQ(dry.values.count(node->Text(port.settingKey)), 1u) << type << " " << port.name;
	}
}

TEST_F(CodePrNodesTest, SimulatedFindingsCountMatchesTheirJson)
{
	const std::unique_ptr<FlowNode> node = Make("NodeStaticChecks");
	FlowContext dry;
	node->Simulate(dry);
	EXPECT_EQ(dry.values["staticCount"], "1");
	EXPECT_NE(dry.values["staticFindings"].find("empty-catch"), std::string::npos);
}

TEST_F(CodePrNodesTest, CommandNodesSayWhenCommandsAreMissing)
{
	services.commands = nullptr;
	const std::unique_ptr<FlowNode> node = Make("NodeFind", { { "query", "Home" } });
	const NodeResult result = node->Execute(context);
	EXPECT_EQ(result.state, NodeState::Error);
	EXPECT_NE(result.message.find("needs RedSquirrel's commands"), std::string::npos);
}

TEST_F(CodePrNodesTest, MissingCommandIsNamed)
{
	FakeCommands();
	const NodeResult result = Make("NodeCallees", { { "symbol", "Axis::Home" } })->Execute(context);
	EXPECT_EQ(result.state, NodeState::Error);
	EXPECT_NE(result.message.find("'callees'"), std::string::npos);
}

TEST_F(CodePrNodesTest, FindWritesKindNamePathLine)
{
	FakeCommands();
	const NodeResult result = Make("NodeFind", { { "query", "Home" } })->Execute(context);
	EXPECT_EQ(result.state, NodeState::Done);
	EXPECT_EQ(context.values["codeFound"], "function Axis::Home src/Axis.cpp:12");
}

TEST_F(CodePrNodesTest, WiredInputWinsOverTheSetting)
{
	FakeCommands();
	context.values["w3.text"] = "Move";
	Make("NodeFind", { { "query", "Home" }, { "from", "w3.text" } })->Execute(context);
	EXPECT_EQ(context.values["codeFound"], "function Axis::Move src/Axis.cpp:12");
}

TEST_F(CodePrNodesTest, CallersListsOneLinePerCallerWithoutHeadings)
{
	FakeCommands();
	const NodeResult result = Make("NodeCallers", { { "symbol", "Axis::Home" } })->Execute(context);
	EXPECT_EQ(result.state, NodeState::Done);
	EXPECT_EQ(context.values["codeCallers"], "Main::Start  src/Main.cpp:30\nProcess::Run  src/Process.cpp:88");
}

TEST_F(CodePrNodesTest, EmptyQueryIsRefused)
{
	FakeCommands();
	EXPECT_EQ(Make("NodeFind")->Execute(context).state, NodeState::Error);
	EXPECT_FALSE(Make("NodeFind")->Problems().empty());
}

TEST_F(CodePrNodesTest, StaticChecksFindsATeamRuleSlip)
{
	WriteFile("src/Slip.cpp", "void Run()\n{\n\ttry\n\t{\n\t\tStep();\n\t}\n\tcatch (...)\n\t{\n\t}\n}\n");
	const NodeResult result = Make("NodeStaticChecks")->Execute(context);
	ASSERT_EQ(result.state, NodeState::Done) << result.message;
	EXPECT_NE(context.values["staticFindings"].find("empty-catch"), std::string::npos);
	EXPECT_NE(context.values["staticCount"], "0");
}

TEST_F(CodePrNodesTest, StaticChecksOnACleanTreeFindsNothing)
{
	WriteFile("src/Clean.cpp", "int Add(int left, int right)\n{\n\treturn (left + right);\n}\n");
	EXPECT_EQ(Make("NodeStaticChecks")->Execute(context).state, NodeState::Done);
	EXPECT_EQ(context.values["staticCount"], "0");
}

TEST_F(CodePrNodesTest, AnalysersWithNoToolReportZero)
{
	WriteFile("src/Clean.cpp", "int One()\n{\n\treturn 1;\n}\n");
	const NodeResult result = Make("NodeAnalysers", { { "tools", "no-such-tool" } })->Execute(context);
	EXPECT_EQ(result.state, NodeState::Done);
	EXPECT_EQ(context.values["analysisCount"], "0");
	EXPECT_NE(result.message.find("No analysis tool"), std::string::npos);
}

TEST_F(CodePrNodesTest, BuildPacketPassesTheSize)
{
	FakeCommands();
	EXPECT_EQ(Make("NodeBuildPacket", { { "size", "full" } })->Execute(context).state, NodeState::Done);
	EXPECT_EQ(context.values["prPacket"], "packet full");
}

TEST_F(CodePrNodesTest, CopyToAgentWritesOnlyInsideDotRedsquirrel)
{
	context.values["prPacket"] = "# Packet\nbody";
	const NodeResult result = Make("NodeCopyToAgent")->Execute(context);
	ASSERT_EQ(result.state, NodeState::Done) << result.message;
	const std::filesystem::path file = folder / ".redsquirrel" / "agent-packet.md";
	EXPECT_TRUE(std::filesystem::exists(file));
	std::ifstream in(file, std::ios::binary);
	const std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
	EXPECT_EQ(text, "# Packet\nbody");
	EXPECT_NE(context.values["agentPacketPath"].find("agent-packet.md"), std::string::npos);
	int entries = 0;
	for (const auto& entry : std::filesystem::directory_iterator(folder))
		entries += entry.path().filename() == ".redsquirrel" ? 1 : 0;
	EXPECT_EQ(entries, 1);
}

TEST_F(CodePrNodesTest, CopyToAgentRefusesEmptyText)
{
	EXPECT_EQ(Make("NodeCopyToAgent")->Execute(context).state, NodeState::Error);
}

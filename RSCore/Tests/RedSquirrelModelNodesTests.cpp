#include <gtest/gtest.h>

#include <filesystem>
#include <fstream>

#include "RedSquirrelAgentNodes.h"
#include "RedSquirrelCommandRegistry.h"
#include "RedSquirrelModelNodes.h"
#include "RedSquirrelProcess.h"
#include "RedSquirrelRecordedTransport.h"
#ifdef REDSQUIRREL_WITH_TESTBENCH
#include "TestBench/Support.h"
#endif

using namespace redsquirrel;

namespace
{
	std::string TextReply(const std::string& text)
	{
		return Json{ { "choices", { { { "message", { { "content", text } } }, { "finish_reason", "stop" } } } },
			{ "usage", { { "prompt_tokens", 50 }, { "completion_tokens", 5 } } } }.dump();
	}

	class ModelNodesTest : public ::testing::Test
	{
	protected:
		void SetUp() override
		{
			RegisterAgentNodes(registry);
			ProviderSettings settings;
			settings.name = "Local";
			settings.kind = ProviderKind::ChatCompletions;
			settings.baseUrl = "http://localhost:8080/v1";
			settings.apiKeyEnv.clear();
			settings.stream = false;
			settings.maxRetries = 0;
			services.providers.push_back(std::make_shared<ChatProvider>(settings, transport));
			services.onUsage = [this](NodeId, const TokenUsage& usage) { outputTokens += usage.output; };
			context.services = &services;
		}

		FlowNode* Make(const std::string& type, const std::map<std::string, std::string>& settings)
		{
			nodes.push_back(registry.Create(type));
			FlowNode* node = nodes.back().get();
			EXPECT_NE(node, nullptr) << type;
			for (const auto& [key, value] : settings)
			{
				NodeProperty* property = node->Property(key);
				EXPECT_NE(property, nullptr) << type << "." << key;
				if (property != nullptr)
					property->value = value;
			}
			return node;
		}

		Json Sent(std::size_t request) const
		{
			return Json::parse(transport->Requests().at(request).body);
		}

		FlowRegistry registry;
		std::shared_ptr<RecordedTransport> transport = std::make_shared<RecordedTransport>();
		AgentServices services;
		FlowContext context;
		std::vector<std::unique_ptr<FlowNode>> nodes;
		int outputTokens = 0;
	};
}

TEST_F(ModelNodesTest, APromptIsOneModelCallWithoutTools)
{
	transport->Queue({ 200, TextReply("Axis::Home calls Move."), {}, {} });
	context.values["question"] = "who calls Move";
	FlowNode* prompt = Make("NodePrompt", { { "prompt", "Answer: {{question}}" }, { "provider", "" } });
	EXPECT_EQ(prompt->Execute(context).state, NodeState::Done);
	EXPECT_EQ(context.values["answer"], "Axis::Home calls Move.");
	const Json sent = Sent(0);
	EXPECT_FALSE(sent.contains("tools")) << "a prompt offers no tools";
	EXPECT_EQ(sent["messages"].back()["content"], "Answer: who calls Move");
	EXPECT_EQ(outputTokens, 5) << "usage is counted like the Agent node's";

	FlowNode* empty = Make("NodePrompt", { { "prompt", "{{nothing}}" } });
	EXPECT_EQ(empty->Execute(context).state, NodeState::Error) << "an empty prompt is not sent";
	context.services = nullptr;
	EXPECT_NE(prompt->Execute(context).message.find("needs a model"), std::string::npos);
}

TEST_F(ModelNodesTest, ClassifyFollowsTheLabelTheModelChose)
{
	FlowNode* classify = Make("NodeClassify", { { "labels", "passed\nfailed\nflaky" }, { "text", "{{log}}" } });
	ASSERT_EQ(classify->OutputPins().size(), 4u);
	context.values["log"] = "12 passed, 1 failed";

	transport->Queue({ 200, TextReply("Failed."), {}, {} });
	const NodeResult failed = classify->Execute(context);
	EXPECT_EQ(failed.outputPin, 2) << "a full stop or a capital does not matter";
	EXPECT_EQ(context.values["label"], "failed");
	EXPECT_NE(Sent(0)["messages"][0]["content"].get<std::string>().find("passed, failed, flaky"), std::string::npos);

	transport->Queue({ 200, TextReply("I cannot tell"), {}, {} });
	const NodeResult unclear = classify->Execute(context);
	EXPECT_EQ(unclear.outputPin, 4);
	EXPECT_EQ(context.values["label"], "unclear");
	EXPECT_FALSE(Make("NodeClassify", { { "labels", "only" } })->Problems().empty()) << "one label is no choice";
}

TEST_F(ModelNodesTest, ExtractWritesFieldsAndSaysWhichAreMissing)
{
	FlowNode* extract = Make("NodeExtract", { { "fields", "axis: the axis\nposition: in mm\nerror: the error text" }, { "text", "{{report}}" } });
	context.values["report"] = "Axis X stopped at 12.5 mm";
	transport->Queue({ 200, TextReply("Here you go:\n```json\n{ \"axis\": \"X\", \"position\": 12.5, \"error\": null }\n```"), {}, {} });
	const NodeResult result = extract->Execute(context);
	EXPECT_EQ(result.outputPin, kPin2);
	EXPECT_NE(result.message.find("error"), std::string::npos);
	EXPECT_EQ(context.values["axis"], "X");
	EXPECT_EQ(context.values["position"], "12.5") << "numbers come as their text";
	EXPECT_EQ(context.values["error"], "");

	transport->Queue({ 200, TextReply("no idea"), {}, {} });
	EXPECT_EQ(extract->Execute(context).state, NodeState::Error) << "an answer without JSON pauses the run";
	EXPECT_FALSE(Make("NodeExtract", { { "fields", "two words: x" } })->Problems().empty());
}

TEST_F(ModelNodesTest, SummarizeAsksForAboutSoManyWords)
{
	FlowNode* summarize = Make("NodeSummarize", { { "words", "40" }, { "text", "{{log}}" } });
	context.values["log"] = std::string(2000, 'x');
	transport->Queue({ 200, TextReply("  Short.  "), {}, {} });
	EXPECT_EQ(summarize->Execute(context).state, NodeState::Done);
	EXPECT_EQ(context.values["summary"], "Short.");
	EXPECT_NE(Sent(0)["messages"][0]["content"].get<std::string>().find("about 40 words"), std::string::npos);
}

TEST_F(ModelNodesTest, CommandRunsAsTheRunsCallerAndApproveNeedsAnApproval)
{
	const std::filesystem::path folder = std::filesystem::temp_directory_path() / "redsquirrel_command_node";
	std::filesystem::remove_all(folder);
	CommandRegistry commands({ "repo", folder }, std::make_shared<ActivityLog>(folder / "activity"));
	commands.Add({ "code", "echo_back", "Says the text back", { { "text", ParameterKind::Text, "What to say", true, {}, {}, 0.0, 0.0 } },
		CommandTier::Navigate, [](const Json& arguments) { CommandResult result; result.text = "said " + arguments["text"].get<std::string>(); return result; } });
	commands.Add({ "code", "fails", "Always fails", {}, CommandTier::Navigate, [](const Json&) { return CommandResult::Failed("nothing to do"); } });
	commands.Add({ "review", "merge_it", "Merges", {}, CommandTier::Approve, [](const Json&) { CommandResult result; result.text = "merged"; return result; } });

	FlowNode* echo = Make("NodeCommand", { { "command", "echo_back" }, { "arguments", R"({ "text": "{{question}}" })" } });
	context.values["question"] = "hi \"there\"";
	EXPECT_NE(echo->Execute(context).message.find("needs RedSquirrel's commands"), std::string::npos) << "no registry: it says so";

	services.commands = &commands;
	services.caller = { "mcp:claude", DefaultMaxTier("mcp:claude"), "chat-1", {} };
	EXPECT_EQ(echo->Execute(context).outputPin, kPin1);
	EXPECT_EQ(context.values["commandResult"], "said hi \"there\"") << "values are escaped for the JSON";

	EXPECT_EQ(Make("NodeCommand", { { "command", "fails" }, { "arguments", "{}" } })->Execute(context).outputPin, kPin2);
	EXPECT_EQ(context.values["commandResult"], "nothing to do");

	FlowNode* merge = Make("NodeCommand", { { "command", "merge_it" }, { "arguments", "{}" } });
	EXPECT_NE(merge->Execute(context).message.find("approval"), std::string::npos);
	context.values[kApprovedValue] = "yes";
	EXPECT_NE(merge->Execute(context).message.find("above what this run may do"), std::string::npos) << "an AI caller never approves, approval or not";
	services.caller = { "ui", DefaultMaxTier("ui"), "chat-1", {} };
	EXPECT_EQ(merge->Execute(context).outputPin, kPin1);
	EXPECT_EQ(Make("NodeCommand", { { "command", "nope" }, { "arguments", "{}" } })->Execute(context).state, NodeState::Error);
}

TEST_F(ModelNodesTest, ScriptRunsOnlyInsideTheRepositoryAfterAnApproval)
{
	const std::filesystem::path root = std::filesystem::temp_directory_path() / "redsquirrel_script_node";
	std::filesystem::remove_all(root);
	std::filesystem::create_directories(root / "tools");
	std::ofstream(root / "tools" / "check.ps1") << "param($name)\nWrite-Output \"checked $name\"\nexit 0\n";
	std::ofstream(root / "outside.txt") << "x";
	services.root = root;

	FlowNode* script = Make("NodeScript", { { "path", "tools/check.ps1" }, { "arguments", "{{axis}}" } });
	context.values["axis"] = "X";
	EXPECT_NE(script->Execute(context).message.find("approved"), std::string::npos) << "no approval, no script";
	context.values[kApprovedValue] = "yes";
	EXPECT_NE(Make("NodeScript", { { "path", "../escape.ps1" } })->Execute(context).message.find("inside the repository"), std::string::npos);
	EXPECT_NE(Make("NodeScript", { { "path", "outside.txt" } })->Execute(context).message.find("inside the repository"), std::string::npos);
	EXPECT_FALSE(Make("NodeScript", { { "path", "tool.sh" } })->Problems().empty());

	const bool hasPowerShell = RunProcess(
#ifdef _WIN32
		"powershell",
#else
		"pwsh",
#endif
		{ "-NoProfile", "-Command", "exit 0" }, root, {}, std::chrono::seconds(20)).Succeeded();
	if (!hasPowerShell)
		GTEST_SKIP() << "no PowerShell on this machine; the checks above still ran";
	const NodeResult result = script->Execute(context);
	if (result.outputPin == kPin2 && context.values["scriptOutput"].find("digitally signed") != std::string::npos)
		GTEST_SKIP() << "this PC's script policy (AllSigned) blocks the unsigned test script, as it should";
	EXPECT_EQ(result.outputPin, kPin1) << result.message;
	EXPECT_NE(context.values["scriptOutput"].find("checked X"), std::string::npos);
}

namespace
{
	// Scripts are off or on for one test; the process-wide switch is put back after.
	class ScriptsSwitch
	{
	public:
		explicit ScriptsSwitch(bool allowed) : before(ScriptsAllowed()) { SetScriptsAllowed(allowed); }
		~ScriptsSwitch() { SetScriptsAllowed(before); }
	private:
		bool before;
	};
}

TEST_F(ModelNodesTest, ScriptStepIsRefusedWhileScriptsAreOffAndAllowedWhenOn)
{
	const std::filesystem::path root = std::filesystem::temp_directory_path() / "redsquirrel_script_off";
	std::filesystem::remove_all(root);
	std::filesystem::create_directories(root / "tools");
	std::ofstream(root / "tools" / "check.ps1") << "exit 0\n";
	services.root = root;
	context.values[kApprovedValue] = "yes";
	FlowNode* script = Make("NodeScript", { { "path", "tools/check.ps1" } });
	{
		const ScriptsSwitch off(false);
		const NodeResult refused = script->Execute(context);
		EXPECT_EQ(refused.state, NodeState::Error);
		EXPECT_NE(refused.message.find("Scripts are off"), std::string::npos) << "even approved, with a good script";
		const std::vector<std::string> problems = script->Problems();
		ASSERT_FALSE(problems.empty());
		EXPECT_EQ(problems.front(), ScriptsOffReason()) << "the inspector shows why the step is greyed";
		const ProcessResult shell = RunProcess("powershell", { "-NoProfile", "-Command", "exit 0" }, root, {}, std::chrono::seconds(5));
		EXPECT_FALSE(shell.Succeeded());
		EXPECT_NE(shell.errors.find("Scripts are off"), std::string::npos);
		EXPECT_FALSE(RunProcess("cmd.exe", { "/c", "exit 0" }, root, {}, std::chrono::seconds(5)).Succeeded());
		ChildProcess child;
		std::string error;
		EXPECT_FALSE(child.Start((root / "tools" / "check.ps1").string(), {}, root, error));
		EXPECT_NE(error.find("Scripts are off"), std::string::npos);
#ifdef REDSQUIRREL_WITH_TESTBENCH
		const testbench::ProcessOutput suiteScript = testbench::RunProgram({ "powershell.exe", "-NoProfile", "-File", "x.ps1" }, root, std::chrono::seconds(5));
		EXPECT_FALSE(suiteScript.started) << "a TestBench suite's script step is refused too";
		EXPECT_NE(suiteScript.output.find("Scripts are off"), std::string::npos);
#endif
	}
	{
		const ScriptsSwitch on(true);
		EXPECT_TRUE(script->Problems().empty());
		std::filesystem::remove(root / "tools" / "check.ps1");
		const NodeResult allowed = script->Execute(context);   // past the switch: it now stops at the missing file, as before
		EXPECT_NE(allowed.message.find("No script at"), std::string::npos) << allowed.message;
		context.values.erase(kApprovedValue);
		EXPECT_NE(script->Execute(context).message.find("approved"), std::string::npos) << "approval is still needed when scripts are on";
	}
}

TEST(ScriptPolicy, NamesTheInterpretersAndScriptFilesButNotPrograms)
{
	for (const char* script : { "powershell", "PowerShell.exe", "pwsh", "cmd.exe", "C:\\Windows\\System32\\cmd.exe", "wscript.exe", "bash", "sh", "run.ps1", "build.CMD", "x.bat" })
		EXPECT_TRUE(IsScriptProgram(script)) << script;
	for (const char* program : { "git", "APACE.exe", "C:\\APACE\\APACE.exe", "rs", "fake_apace", "shell32.exe" })
		EXPECT_FALSE(IsScriptProgram(program)) << program;
}

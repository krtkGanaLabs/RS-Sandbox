#include <gtest/gtest.h>

#include <chrono>
#include <fstream>
#include <map>
#include <thread>

#include "RedSquirrelAtlasPage.h"
#include "RedSquirrelBridge.h"
#include "RedSquirrelSequence.h"
#include "RedSquirrelSyntaxSpans.h"

using namespace redsquirrel;
using namespace std::chrono_literals;

namespace
{
	// The next answer of this type, polling as the UI does once per frame.
	Event WaitFor(RedSquirrelBridge& bridge, EventType type)
	{
		const auto deadline = std::chrono::steady_clock::now() + 10s;
		static std::vector<Event> backlog;
		while (std::chrono::steady_clock::now() < deadline)
		{
			for (Event& event : bridge.PollEvents())
				backlog.push_back(std::move(event));
			for (auto event = backlog.begin(); event != backlog.end(); ++event)
				if (event->type == type)
				{
					Event found = *event;
					backlog.erase(event);
					return found;
				}
			std::this_thread::sleep_for(2ms);
		}
		ADD_FAILURE() << "no event " << static_cast<int>(type);
		return {};
	}
}

TEST(RedSquirrelSyntaxSpans, KeywordsTypesStringsAndCommentsAreColoured)
{
	const auto lines = CppSyntaxSpans("// note\nint main() { return \"hi\"[0]; }\n");
	ASSERT_GE(lines.size(), 2u);
	ASSERT_EQ(lines[0].size(), 1u);
	EXPECT_EQ(lines[0][0].kind, "comment");
	EXPECT_EQ(lines[0][0].end, 7);
	std::vector<std::string> kinds;
	for (const SyntaxSpan& span : lines[1])
		kinds.push_back(span.kind);
	EXPECT_EQ(kinds, (std::vector<std::string>{ "type", "function", "keyword", "string", "number" }));
}

TEST(RedSquirrelBridge, ThePanelsGetTheirAnswersFromRSCore)
{
	const std::filesystem::path folder = std::filesystem::temp_directory_path() / "redsquirrel_bridge";
	std::filesystem::remove_all(folder);
	std::filesystem::create_directories(folder / "repo" / "motion");
	std::ofstream(folder / "repo" / "motion" / "Axis.cpp") << "// Homing\nvoid Home() { Move(0); }\nvoid Move(int target) {}\n";
	CoreSettings settings;
	settings.storage.databaseFile = folder / "data" / "redsquirrel.db";
	{
		RedSquirrelBridge bridge(settings);
		EXPECT_EQ(bridge.StartupError(), "");

		bridge.OpenRepository(folder.string() + "/repo", "");
		const Event opened = WaitFor(bridge, EventType::OpenRepository);
		ASSERT_TRUE(opened.ok) << opened.error;
		EXPECT_EQ(opened.payload.value("name", ""), "repo");
		const std::string repoId = opened.ctxRepo;

		bridge.StartIndex(repoId, false);
		WaitFor(bridge, EventType::StartIndex);
		Json status;
		for (int attempt = 0; attempt < 500; ++attempt)
		{
			bridge.GetIndexStatus(repoId);
			status = WaitFor(bridge, EventType::IndexStatus).payload;
			if (!status.value("running", true))
				break;
			std::this_thread::sleep_for(10ms);
		}
		EXPECT_EQ(status["run"].value("status", ""), "completed");

		bridge.ListRepositories();
		const Event listed = WaitFor(bridge, EventType::ListRepositories);
		ASSERT_EQ(listed.payload.size(), 1u);
		EXPECT_EQ(listed.payload[0].value("files", 0), 1);
		EXPECT_GE(listed.payload[0].value("symbols", 0), 2);

		bridge.ListFiles(repoId, "", 100);
		EXPECT_EQ(WaitFor(bridge, EventType::FileList).payload[0].value("rel_path", ""), "motion/Axis.cpp");

		bridge.ViewFile(repoId, "motion/Axis.cpp");
		// Two answers: the code from the disk first, then the summary from the saved index.
		const Event view = WaitFor(bridge, EventType::ViewFile);
		ASSERT_TRUE(view.ok) << view.error;
		EXPECT_EQ(view.ctxStr, "motion/Axis.cpp");
		EXPECT_EQ(view.ctxInt, 1);
		EXPECT_NE(view.payload.value("text", "").find("void Home()"), std::string::npos);
		EXPECT_EQ(view.payload["spans"][0][0][2], "comment");
		const Event summary = WaitFor(bridge, EventType::ViewFile);
		ASSERT_TRUE(summary.ok) << summary.error;
		EXPECT_EQ(summary.ctxInt, 2);
		EXPECT_EQ(summary.payload["outline"].size(), 2u);
		bridge.ViewFile(repoId, "../outside.txt");
		EXPECT_FALSE(WaitFor(bridge, EventType::ViewFile).ok);

		bridge.GetAtlas(repoId);
		const Event atlas = WaitFor(bridge, EventType::Atlas);
		ASSERT_TRUE(atlas.ok) << atlas.error;
		EXPECT_EQ(atlas.payload["modules"].size(), 1u);

		// An Atlas page: a function's code, who calls it and the lines around the call, by a short name.
		bridge.ReadAtlasPage(repoId, "symbol", "Move");
		const Event move = WaitFor(bridge, EventType::AtlasPage);
		ASSERT_TRUE(move.ok) << move.error;
		EXPECT_EQ(move.ctxStr, "symbol\nMove");
		const AtlasPage page = AtlasPageFromJson(move.payload);
		EXPECT_EQ(page.kind, "function");
		ASSERT_EQ(page.code.size(), 1u);
		EXPECT_EQ(page.code[0], "void Move(int target) {}");
		ASSERT_EQ(page.uses.size(), 1u);
		EXPECT_EQ(page.uses[0].user, "Home");
		EXPECT_EQ(page.uses[0].line, 2);
		ASSERT_EQ(page.sentences.size(), 2u);
		EXPECT_EQ(page.sentences[0], "Does nothing.");   // the one line on what it does comes first: its body is empty
		EXPECT_EQ(page.sentences[1], "Called by `Home`.");
		bridge.ReadSequence(repoId, "Home", 2);
		const Event home = WaitFor(bridge, EventType::Sequence);
		ASSERT_TRUE(home.ok) << home.error;
		const Sequence sequence = SequenceFromJson(home.payload);
		ASSERT_EQ(sequence.messages.size(), 1u);
		EXPECT_EQ(sequence.messages[0].target, "Move");
		EXPECT_NE(home.payload.value("mermaid", "").find("sequenceDiagram"), std::string::npos);

		const std::string conversation = RSCore::Instance().Conversations().Create(repoId, "Pins").id;
		bridge.AddPin(conversation, "motion/Axis.cpp");
		EXPECT_TRUE(WaitFor(bridge, EventType::PinAdd).ok);
		bridge.ListPins(conversation);
		EXPECT_EQ(WaitFor(bridge, EventType::PinList).payload[0].value("rel_path", ""), "motion/Axis.cpp");
		bridge.AddPin(conversation, "missing.cpp");
		EXPECT_FALSE(WaitFor(bridge, EventType::PinAdd).ok);

		bridge.GetProviders();
		const Event providers = WaitFor(bridge, EventType::Providers);
		ASSERT_EQ(providers.payload.size(), 1u);
		EXPECT_EQ(providers.payload[0].value("name", ""), "Claude");
		Json rows = providers.payload;
		rows.push_back({ { "name", "Local" }, { "kind", "chat-completions" }, { "base_url", "http://127.0.0.1:8080/v1" },
			{ "model", "qwen" }, { "api_key_env", "" } });
		bridge.SaveProviders(rows);
		EXPECT_TRUE(WaitFor(bridge, EventType::SaveProviders).ok);
		EXPECT_EQ(WaitFor(bridge, EventType::Providers).payload.size(), 2u);
		EXPECT_EQ(WaitFor(bridge, EventType::Models).payload[1].value("target", ""), "Local");
		rows[1]["base_url"] = "not a url";
		bridge.SaveProviders(rows);
		EXPECT_FALSE(WaitFor(bridge, EventType::SaveProviders).ok);
		EXPECT_EQ(bridge.Session().ProviderNames().size(), 2u);   // the bad list was not taken

		bridge.SetApiKey("REDSQUIRREL_BRIDGE_TEST_KEY", "secret");
		EXPECT_TRUE(WaitFor(bridge, EventType::SetApiKey).payload.value("ok", false));
		EXPECT_EQ(ReadEnvironment("REDSQUIRREL_BRIDGE_TEST_KEY"), "secret");

		bridge.Explain(repoId, "call_flow", "Home", 2);
		const Event explained = WaitFor(bridge, EventType::Explain);
		ASSERT_TRUE(explained.ok) << explained.error;
		EXPECT_EQ(explained.payload["nodes"].size(), 2u);   // Home -> Move
		EXPECT_EQ(explained.payload.value("mermaid", "").rfind("flowchart LR", 0), 0u);
		EXPECT_EQ(explained.text, "atlas");   // who asked, so the chat's pictures do not land in the Atlas
		bridge.Explain(repoId, "call_flow", "Home", 2, "chat:1");
		EXPECT_EQ(WaitFor(bridge, EventType::Explain).text, "chat:1");
		bridge.Explain(repoId, "impact", "", 2);
		EXPECT_FALSE(WaitFor(bridge, EventType::Explain).ok);   // needs a target

		bridge.GetSolution(repoId);
		const Event solution = WaitFor(bridge, EventType::Solution);
		EXPECT_TRUE(solution.payload["solutions"].empty());
		EXPECT_EQ(solution.payload["loose"][0], "motion/Axis.cpp");   // no solution lists it

		bridge.PrepareReview(repoId, "", "");
		const Event review = WaitFor(bridge, EventType::Review);
		EXPECT_FALSE(review.ok);
		EXPECT_NE(review.error.find("not a git working tree"), std::string::npos);

		bridge.Undo(repoId);
		EXPECT_FALSE(WaitFor(bridge, EventType::Undo).ok);   // not a git repository
		bridge.GetGitStatus(repoId);
		EXPECT_EQ(WaitFor(bridge, EventType::GitStatus).payload.value("uncommitted", -1), 0);
	}
	EXPECT_FALSE(RSCore::Instance().IsRunning());
	std::filesystem::remove_all(folder);
}

// A repository without kept counts (a fresh or old database) is listed twice: at once, and again once counted. Both answers
// name the same repository and no OpenRepository answer comes with them, so the window updates rows and counts only.
TEST(RedSquirrelBridge, ASecondListAnswerKeepsTheOpenRepository)
{
	const std::filesystem::path folder = std::filesystem::temp_directory_path() / "redsquirrel_bridge_twice";
	std::filesystem::remove_all(folder);
	std::filesystem::create_directories(folder / "repo");
	CoreSettings settings;
	settings.storage.databaseFile = folder / "data" / "redsquirrel.db";
	RedSquirrelBridge bridge(settings);
	ASSERT_EQ(bridge.StartupError(), "");
	bridge.OpenRepository(folder.string() + "/repo", "");
	const Event opened = WaitFor(bridge, EventType::OpenRepository);
	ASSERT_TRUE(opened.ok) << opened.error;

	bridge.ListRepositories();
	std::vector<Event> answers;
	answers.push_back(WaitFor(bridge, EventType::ListRepositories));
	answers.push_back(WaitFor(bridge, EventType::ListRepositories));   // whichever lane answered first
	int provisional = 0;
	for (const Event& answer : answers)
	{
		ASSERT_TRUE(answer.ok) << answer.error;
		ASSERT_EQ(answer.payload.size(), 1u);
		EXPECT_EQ(answer.payload[0].value("id", ""), opened.ctxRepo);
		EXPECT_EQ(answer.payload[0].value("files", -1), 0);
		provisional += answer.ctxStr == "provisional" ? 1 : 0;
	}
	EXPECT_EQ(provisional, 1);
	std::this_thread::sleep_for(50ms);
	for (const Event& event : bridge.PollEvents())
		EXPECT_NE(event.type, EventType::OpenRepository);
}

// The window starts the core in the background: the constructor returns before the core runs, a request made meanwhile waits for
// it and is answered, and the core is there once CoreReady says so.
TEST(RedSquirrelBridge, TheCoreCanStartInTheBackgroundAndRequestsWaitForIt)
{
	const std::filesystem::path folder = std::filesystem::temp_directory_path() / "redsquirrel_bridge_background";
	std::filesystem::remove_all(folder);
	std::filesystem::create_directories(folder / "repo");
	CoreSettings settings;
	settings.storage.databaseFile = folder / "data" / "redsquirrel.db";
	{
		RedSquirrelBridge bridge(settings, RedSquirrelBridge::StartMode::Background);
		bridge.OpenRepository(folder.string() + "/repo", "");   // asked before the core is ready, if the start is still going
		const auto deadline = std::chrono::steady_clock::now() + 30s;
		while (!bridge.CoreReady() && std::chrono::steady_clock::now() < deadline)
			std::this_thread::sleep_for(2ms);
		ASSERT_TRUE(bridge.CoreReady());
		EXPECT_EQ(bridge.StartupError(), "");
		EXPECT_TRUE(RSCore::Instance().IsRunning());
		const Event opened = WaitFor(bridge, EventType::OpenRepository);
		ASSERT_TRUE(opened.ok) << opened.error;
		EXPECT_EQ(opened.payload.value("name", ""), "repo");
	}
	EXPECT_FALSE(RSCore::Instance().IsRunning());
	std::filesystem::remove_all(folder);
}

TEST(RedSquirrelBridge, AnOpenedFileAnswersItsTextAtOnceThenItsSummary)
{
	const std::filesystem::path folder = std::filesystem::temp_directory_path() / "redsquirrel_bridge_view";
	std::filesystem::remove_all(folder);
	std::filesystem::create_directories(folder / "repo");
	std::ofstream(folder / "repo" / "One.cpp") << "void One() {}\n";
	std::ofstream(folder / "repo" / "Two.cpp") << "void Two() {}\n";
	CoreSettings settings;
	settings.storage.databaseFile = folder / "data" / "redsquirrel.db";
	RedSquirrelBridge bridge(settings);
	bridge.OpenRepository(folder.string() + "/repo", "");
	const Event opened = WaitFor(bridge, EventType::OpenRepository);
	ASSERT_TRUE(opened.ok) << opened.error;
	const std::string repoId = opened.ctxRepo;

	// The file has a lane of its own; an older request may answer its summary as skipped.
	const auto began = std::chrono::steady_clock::now();
	bridge.ViewFile(repoId, "One.cpp");
	bridge.ViewFile(repoId, "Two.cpp");
	std::map<std::string, std::vector<long long>> phases;
	while (phases["One.cpp"].size() < 2 || phases["Two.cpp"].size() < 2)
	{
		const Event answer = WaitFor(bridge, EventType::ViewFile);
		ASSERT_TRUE(answer.ok) << answer.error;
		phases[answer.ctxStr].push_back(answer.ctxInt);
	}
	EXPECT_LT(std::chrono::steady_clock::now() - began, 1s);
	EXPECT_EQ(phases["One.cpp"], (std::vector<long long>{ 1, 2 }));
	EXPECT_EQ(phases["Two.cpp"], (std::vector<long long>{ 1, 2 }));
}

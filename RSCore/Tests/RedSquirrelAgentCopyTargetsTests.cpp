#include <gtest/gtest.h>

#include <map>
#include <set>
#include <vector>
#include <string>

#include "RedSquirrelAgentContext.h"
#include "RedSquirrelAgentCopyTargets.h"
#include "RedSquirrelAgentPacket.h"

using namespace redsquirrel;

namespace
{
	const char* kShow = "0123456789abcdef0123456789abcdef01234567\x1f" "Karthik\x1f" "2026-11-10T09:00:00+01:00\x1f" "fix(axis): clamp the target\x1f" "Keeps it inside the limits.\n\x1e\n"
		"diff --git a/src/Axis.cpp b/src/Axis.cpp\nindex 1..2 100644\n--- a/src/Axis.cpp\n+++ b/src/Axis.cpp\n@@ -1,3 +1,3 @@\n int Axis::Move(int target)\n {\n-\treturn target;\n+\treturn Clamp(target);\n }\n"
		"diff --git a/.env b/.env\nnew file mode 100644\n--- /dev/null\n+++ b/.env\n@@ -0,0 +1 @@\n+API_KEY=abcdef0123456789abcdef\n";

	AgentSources MakeSources()
	{
		AgentSources sources;
		sources.origin = { "demo", "story/1145", "abc1234" };
		const std::map<std::string, std::string> files = { { "src/Axis.cpp", "int Axis::Move(int target)\n{\n\tint limited = Clamp(target);\n\treturn limited;\n}\n" } };
		sources.index.readFile = [files](const std::string& path) { const auto found = files.find(path); return (found == files.end() ? std::string() : found->second); };
		sources.enclosing = [](const std::string& relPath, int line) -> std::optional<ContextFunction>
		{
			if (relPath == "src/Axis.cpp" && line >= 1 && line <= 5)
				return ContextFunction{ "Axis::Move", "src/Axis.cpp", 1, 5, false, false };
			return std::nullopt;
		};
		sources.card = [](const std::string& key) -> AnswerCard
		{
			AnswerCard card;
			if (key != "symbol:Axis::Move")
				return card;
			card.layer = "function";
			card.title = "Axis::Move";
			card.kind = "function";
			card.relPath = "src/Axis.cpp";
			card.line = 1;
			card.signature = "int Axis::Move(int target)";
			return card;
		};
		sources.rule = [](const std::string& check) { return AgentRule{ check, "Style guide", "" }; };
		sources.commit = [](const std::string& hash) -> std::optional<AgentCommit>
		{
			if (hash.rfind("0123456", 0) != 0)
				return std::nullopt;
			return ParseGitShow(kShow);
		};
		return sources;
	}

	// What the agent_context command does with a request's arguments for the simple kinds, then the packet the clipboard text names.
	std::string ContentIdOf(const AgentCopyRequest& request, AgentDepth depth, std::string* markdown = nullptr)
	{
		AgentKind kind = AgentKind::Symbol;
		if (!AgentKindFromName(request.arguments["kind"].get<std::string>(), kind))
			return "unknown kind";
		AgentTarget target;
		target.key = request.arguments.value("key", "");
		target.relPath = request.arguments.value("path", "");
		target.firstLine = request.arguments.value("first_line", 0);
		target.lastLine = request.arguments.value("last_line", 0);
		if (kind == AgentKind::Finding)
			target.findings.push_back(StaticFinding(request.arguments["check"].get<std::string>(), target.relPath, request.arguments["line"].get<int>(), 0, "",
				request.arguments["message"].get<std::string>()));
		const AgentSources sources = MakeSources();
		const AgentContext context = BuildAgentContext(sources, kind, target, depth);
		if (!context.error.empty())
			return "error: " + context.error;
		if (markdown != nullptr)
			*markdown = context.markdown;
		return BuildAgentPacket(context, kind, depth, sources.origin, "").contentId;
	}
}

TEST(AgentCopyTargets, TheSameThingAsksTheSameWhereverItsButtonIs)
{
	EXPECT_EQ(AgentCopyForCard("symbol:Axis::Move").cacheId, AgentCopyForCard("symbol:Axis::Move").cacheId);
	EXPECT_EQ(AgentCopyForCard("symbol:Axis::Move").arguments, (Json{ { "kind", "symbol" }, { "key", "symbol:Axis::Move" } }));
	EXPECT_NE(AgentCopyForCard("symbol:Axis::Move").cacheId, AgentCopyForCard("symbol:Axis::Home").cacheId);
	EXPECT_EQ(AgentCopyForBranch("story/1145").arguments, (Json{ { "kind", "pr" }, { "key", "story/1145" } }));
	EXPECT_EQ(AgentCopyForCommit("abc1234").arguments, (Json{ { "kind", "commit" }, { "key", "abc1234" } }));
	EXPECT_NE(AgentCopyForCommit("abc1234").cacheId, AgentCopyForBranch("abc1234").cacheId);   // a branch and a commit never share a cached answer
}

TEST(AgentCopyTargets, ACodeHitAsksForTheLinesAroundItInsideTheFile)
{
	const AgentCopyRequest hit = AgentCopyForCodeHit("src/Axis.cpp", 3);
	EXPECT_EQ(hit.arguments["kind"], "selection");
	EXPECT_EQ(hit.arguments["path"], "src/Axis.cpp");
	EXPECT_EQ(hit.arguments["first_line"], 1);   // never before the first line
	EXPECT_EQ(hit.arguments["last_line"], 9);
	EXPECT_EQ(AgentCopyForCodeHit("src/Axis.cpp", 40).arguments["first_line"], 37);
	EXPECT_NE(AgentCopyForCodeHit("src/Axis.cpp", 3).cacheId, AgentCopyForCodeHit("src/Axis.cpp", 4).cacheId);
}

TEST(AgentCopyTargets, EveryCallSiteGivesAPacketWithAStableContentId)
{
	const std::vector<AgentCopyRequest> requests = { AgentCopyForCard("symbol:Axis::Move"), AgentCopyForCodeHit("src/Axis.cpp", 3),
		AgentCopyForJobFinding("detached-thread", "src/Axis.cpp", 3, "std::thread is detached"), AgentCopyForCommit("0123456789abcdef0123456789abcdef01234567") };
	std::set<std::string> ids;
	for (const AgentCopyRequest& request : requests)
		for (const AgentDepth depth : { AgentDepth::Small, AgentDepth::Large })
		{
			const std::string first = ContentIdOf(request, depth);
			EXPECT_EQ(first.rfind("error", 0), std::string::npos) << request.cacheId << ": " << first;
			EXPECT_FALSE(first.empty()) << request.cacheId;
			EXPECT_EQ(first, ContentIdOf(request, depth)) << request.cacheId;   // asked again: the same id
			ids.insert(first);
		}
	EXPECT_EQ(ids.size(), requests.size() * 2);   // other thing or other size: another id
}

TEST(AgentCopyTargets, ACommitPacketHasTheMessageAndThePatchesAndNeverASecretFile)
{
	std::string markdown;
	ContentIdOf(AgentCopyForCommit("0123456789abcdef0123456789abcdef01234567"), AgentDepth::Small, &markdown);
	EXPECT_NE(markdown.find("fix(axis): clamp the target"), std::string::npos);
	EXPECT_NE(markdown.find("Keeps it inside the limits."), std::string::npos);
	EXPECT_NE(markdown.find("+\treturn Clamp(target);"), std::string::npos);
	EXPECT_EQ(markdown.find("secret file left out"), std::string::npos);   // not named, not read
	EXPECT_EQ(markdown.find("API_KEY"), std::string::npos);
	EXPECT_NE(ContentIdOf(AgentCopyForCommit("ffffffff"), AgentDepth::Small).rfind("error", 0), std::string::npos);   // an unknown commit says so
}

TEST(AgentCopyTargets, GitShowIsReadIntoMessageAndFiles)
{
	const AgentCommit commit = ParseGitShow(kShow);
	EXPECT_EQ(commit.hash, "0123456789abcdef0123456789abcdef01234567");
	EXPECT_EQ(commit.author, "Karthik");
	EXPECT_EQ(commit.subject, "fix(axis): clamp the target");
	EXPECT_EQ(commit.body, "Keeps it inside the limits.");
	ASSERT_EQ(commit.files.size(), 2u);
	EXPECT_EQ(commit.files[0].path, "src/Axis.cpp");
	EXPECT_EQ(commit.files[0].added, 1);
	EXPECT_EQ(commit.files[0].removed, 1);
	EXPECT_EQ(commit.files[1].path, ".env");
	EXPECT_TRUE(ParseGitShow("").hash.empty());
	EXPECT_TRUE(ParseGitShow("garbage without a separator").hash.empty());
}

TEST(AgentCopyTargets, ThePacketOfACommitRowIsTheOneTheCommandNames)
{
	AgentKind kind = AgentKind::Symbol;
	ASSERT_TRUE(AgentKindFromName("commit", kind));
	EXPECT_EQ(kind, AgentKind::Commit);
	EXPECT_STREQ(AgentKindName(AgentKind::Commit), "commit");
}

#include <gtest/gtest.h>

#include <cstdlib>
#include <algorithm>
#include <fstream>
#include <map>
#include <sstream>

#include "RedSquirrelAgentContext.h"
#include "RedSquirrelReviewBrief.h"

using namespace redsquirrel;

// The three prompts of Copy to agent (pr, symbol, conflict): envelope, fixed section order, the same bytes for the same
// inputs, no key or token. Fixed fake sources; the example outputs in the docs are made from these.
namespace
{
	const char* const kAxis = "int Axis::Move(int target)\n{\n\tint limited = Clamp(target);\n\treturn (limited * kScale);\n}\n";

	AgentSources MakeSources()
	{
		AgentSources sources;
		sources.origin = { "demo", "story/1145-axis-limits", "abc1234", "master" };
		sources.index.readFile = [](const std::string& path)
		{
			if (path == "src/Axis.cpp")
				return std::string(kAxis);
			if (path == "src/Clamp.cpp")
				return std::string("int Clamp(int value)\n{\n\treturn value;\n}\n");
			if (path == "src/AxisTest.cpp")
				return std::string("TEST(Axis, Moves)\n{\n\tAxis axis;\n\taxis.Move(1);\n}\n");
			if (path == ".env")
				return std::string("API_KEY=abcdef0123456789abcdef\n");
			return std::string();
		};
		sources.index.callers = [](const std::string& name) -> std::vector<ContextRef>
		{
			if (name != "Axis::Move")
				return {};
			return { { "Drive::Run", "src/Drive.cpp", 4, 0.95 }, { "Axis::Home", "src/Axis.cpp", 20, 0.9 } };   // unsorted on purpose
		};
		sources.index.callees = [](const std::string& name) -> std::vector<ContextRef>
		{
			return (name == "Axis::Move" ? std::vector<ContextRef>{ { "Clamp", "src/Clamp.cpp", 1, 0.9 } } : std::vector<ContextRef>());
		};
		sources.index.locate = [](const std::string& name) -> std::optional<ContextSymbol>
		{
			if (name == "Axis_Moves")
				return ContextSymbol{ name, "src/AxisTest.cpp", 1, "function" };
			return std::nullopt;
		};
		sources.index.testsReaching = [](const std::string&) { return std::vector<std::string>{ "Axis_Moves" }; };
		sources.index.recentCommits = [](const std::string&) { return std::vector<std::string>{ "abc1234 fix(axis): clamp the target" }; };
		sources.findFunction = [](const std::string& name) -> std::optional<ContextFunction>
		{
			return (name == "Axis::Move" ? std::optional<ContextFunction>(ContextFunction{ "Axis::Move", "src/Axis.cpp", 1, 5, false, false }) : std::nullopt);
		};
		sources.enclosing = [](const std::string& relPath, int line) -> std::optional<ContextFunction>
		{
			return (relPath == "src/Axis.cpp" && line >= 1 && line <= 5 ? std::optional<ContextFunction>(ContextFunction{ "Axis::Move", "src/Axis.cpp", 1, 5, false, false }) : std::nullopt);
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
			card.where = "src/Axis.cpp:1 \xC2\xB7 5 lines";
			card.signature = "int Axis::Move(int target)";
			card.purpose = "Moves the axis to the target, clamped to the limits.";
			return card;
		};
		sources.conflicts = [](const std::string&)
		{
			AgentConflict file;
			file.path = "src/Axis.cpp";
			file.hunks.push_back({ 3, "int limit = 1;", "int limit = 2;", "int limit = 3;" });
			file.masterMessage = "9f8e7d6 feat(axis): limit changes";
			file.mineMessage = "1a2b3c4 fix(axis): clamp target";
			file.masterSide = "int limit = 2;\n";
			file.mineSide = "int limit = 3;\n";
			file.masterChanges = "-int limit = 1;\n+int limit = 2;\n";
			return std::vector<AgentConflict>{ file };
		};
		sources.prInput = [](const std::string& branch, const std::string& notes) -> std::optional<AgentPrInput>
		{
			AgentPrInput input;
			input.branch = branch.empty() ? "story/1145-axis-limits" : branch;
			input.base = "master";
			input.story = { 1145, true, "Limit the axis target", "Active", "The axis must not move beyond its limits.", "- The target is clamped to the limits.\n- A move beyond the limit is refused." };
			input.hasPullRequest = true;
			input.title = "Clamp the axis target";
			input.source = "story/1145-axis-limits";
			input.target = "master";
			input.description = "";
			ContextChangedFile zebra{ "src/Zebra.cpp", "@@ -1,1 +1,2 @@\n a\n+b\n", 1, 0, {} };   // after Axis.cpp once sorted
			ContextChangedFile axis{ "src/Axis.cpp", "@@ -1,4 +1,5 @@ int Axis::Move(int target)\n {\n+\tint limited = Clamp(target);\n-\tint limited = target;\n \treturn (limited * kScale);\n }\n", 1, 1, {} };
			axis.functions.push_back({ "Axis::Move", "src/Axis.cpp", 1, 5, false, false });
			ContextChangedFile secret{ ".env", "@@ -0,0 +1 @@\n+API_KEY=abcdef0123456789abcdef\n", 1, 0, {} };
			input.files = { zebra, secret, axis };
			input.commits = { "abc1234 fix(axis): clamp the target", "def5678 test(axis): move is clamped" };
			input.rules = "- Every changed function has a test.";
			input.checks = "1. `src/Axis.cpp:3` **Magic number** (warning): kScale has no name.\n";
			input.notes = notes;
			return input;
		};
		return sources;
	}

	AgentTarget PrTarget()
	{
		AgentTarget target;
		target.key = "story/1145-axis-limits";
		target.notes = "Check the home move too.";
		return target;
	}

	AgentTarget SymbolTarget()
	{
		AgentTarget target;
		target.key = "symbol:Axis::Move";
		return target;
	}

	bool Has(const std::string& text, const std::string& part)
	{
		return (text.find(part) != std::string::npos);
	}

	std::size_t At(const std::string& text, const std::string& part)
	{
		return text.find(part);
	}

	std::string ReadAll(const std::string& path)
	{
		std::ifstream stream(path, std::ios::binary);
		std::ostringstream text;
		text << stream.rdbuf();
		std::string content = text.str();
		// A Windows checkout may turn the golden's line ends into CRLF; the prompt itself always uses LF.
		content.erase(std::remove(content.begin(), content.end(), '\r'), content.end());
		return content;
	}
}

TEST(AgentPrompt, PrHasTheEnvelopeThenTheSectionsInOrder)
{
	const AgentContext context = BuildAgentContext(MakeSources(), AgentKind::Pr, PrTarget(), AgentDepth::Small);
	ASSERT_TRUE(context.error.empty());
	const std::string& text = context.markdown;
	EXPECT_EQ(text.rfind("# Review story/1145-axis-limits against its story\n\nGoal: ", 0), 0u);
	EXPECT_TRUE(Has(text, "Repository: demo \xC2\xB7 branch story/1145-axis-limits \xC2\xB7 base master \xC2\xB7 abc1234\nWhere: module `src`\nSize: Small \xC2\xB7 \xE2\x89\x88"));
	EXPECT_TRUE(Has(text, "## Answer format\n\n1. Findings, one per line: file:line"));
	std::size_t last = 0;
	for (const char* heading : { "## Answer format", "## Contents", "## C1 Story", "## C2 Pull request", "## C3 Files", "## C4 Commits", "## C5 Changed functions and callers", "## C6 Diff",
		"## C7 Tests reaching the change", "## C8 Team rules and check findings", "## C9 Your notes", "## Not included (budget)" })
	{
		const std::size_t at = At(text, heading);
		ASSERT_NE(at, std::string::npos) << heading;
		EXPECT_GE(at, last) << heading;
		last = at;
	}
	EXPECT_TRUE(Has(text, "**Story 1145: Limit the axis target** \xC2\xB7 Active"));
	EXPECT_TRUE(Has(text, "- The target is clamped to the limits."));
	EXPECT_TRUE(Has(text, "Source \xE2\x86\x92 target: story/1145-axis-limits \xE2\x86\x92 master"));
	EXPECT_TRUE(Has(text, "In `Axis::Move`:"));
	EXPECT_TRUE(Has(text, "Check the home move too."));
	EXPECT_LT(At(text, "src/Axis.cpp` |"), At(text, "src/Zebra.cpp` |"));          // files sorted by path
	EXPECT_LT(At(text, "called from `Axis::Home`"), At(text, "called from `Drive::Run`"));   // callers sorted by name
	EXPECT_EQ(context.tokens, EstimateTokens(context.markdown));
}

TEST(AgentPrompt, PrStoryWhenNotSyncedOrNotLinked)
{
	AgentSources sources = MakeSources();
	const auto make = sources.prInput;
	sources.prInput = [make](const std::string& branch, const std::string& notes)
	{
		std::optional<AgentPrInput> input = make(branch, notes);
		input->story = { 1145, false, "", "", "", "" };
		return input;
	};
	EXPECT_TRUE(Has(BuildAgentContext(sources, AgentKind::Pr, PrTarget(), AgentDepth::Small).markdown, "Story 1145: not synced \xE2\x80\x94 paste it below the prompt"));
	sources.prInput = [make](const std::string& branch, const std::string& notes)
	{
		std::optional<AgentPrInput> input = make(branch, notes);
		input->story = AgentPrStory();
		input->hasPullRequest = false;
		return input;
	};
	const std::string text = BuildAgentContext(sources, AgentKind::Pr, PrTarget(), AgentDepth::Small).markdown;
	EXPECT_TRUE(Has(text, "No story linked"));
	EXPECT_FALSE(Has(text, "Story check"));
	// A branch without a pull request: the same packet, no "Pull request" section, and the goal says so.
	EXPECT_FALSE(Has(text, "Pull request\n\nNo pull request"));
	EXPECT_FALSE(Has(text, "## C2 Pull request"));
	EXPECT_FALSE(Has(text, "- C2 Pull request"));
	EXPECT_TRUE(Has(text, "- C1 Files"));
	EXPECT_TRUE(Has(text, "## C1 Files"));
	EXPECT_TRUE(Has(text, "Goal: Review this branch (it has no pull request yet) against its story"));
	// The story id read from the branch name says where it came from.
	sources.prInput = [make](const std::string& branch, const std::string& notes)
	{
		std::optional<AgentPrInput> input = make(branch, notes);
		input->story = AgentPrStory();
		input->story.id = 1145;
		input->story.fromBranchName = true;
		input->hasPullRequest = false;
		return input;
	};
	EXPECT_TRUE(Has(BuildAgentContext(sources, AgentKind::Pr, PrTarget(), AgentDepth::Small).markdown, "Story 1145 (read from the branch name): not synced"));
}

TEST(AgentPrompt, PrLargeAddsWholeFunctionsCalleeBodiesAndTests)
{
	const AgentContext small = BuildAgentContext(MakeSources(), AgentKind::Pr, PrTarget(), AgentDepth::Small);
	const AgentContext large = BuildAgentContext(MakeSources(), AgentKind::Pr, PrTarget(), AgentDepth::Large);
	ASSERT_TRUE(large.error.empty());
	EXPECT_FALSE(Has(small.markdown, "### Whole changed functions"));
	EXPECT_TRUE(Has(large.markdown, "### Whole changed functions"));
	EXPECT_TRUE(Has(large.markdown, "### Callee bodies"));
	EXPECT_TRUE(Has(large.markdown, "TEST(Axis, Moves)"));
	EXPECT_GT(large.tokens, small.tokens);
}

TEST(AgentPrompt, PrSmallBringsTheFirstTestCaseAndTheOtherHalfOfAChangedFile)
{
	AgentSources sources = MakeSources();
	const auto read = sources.index.readFile;
	sources.index.readFile = [read](const std::string& path)
	{
		return (path == "src/Axis.h" ? std::string("class Axis\n{\n\tint Move(int target);\n};\n") : read(path));
	};
	sources.index.referenceFiles = [] { return std::vector<std::string>{ "src/Axis.cpp", "src/Axis.h", "src/AxisTest.cpp" }; };
	const std::string text = BuildAgentContext(sources, AgentKind::Pr, PrTarget(), AgentDepth::Small).markdown;
	EXPECT_TRUE(Has(text, "### Other half of the changed files\n\n#### pair of Axis::Move \xE2\x80\x94 src/Axis.h:3\n\nDeclaration of `Axis::Move` in the paired header src/Axis.h:3:\n```cpp\n\tint Move(int target);\n```"));
	EXPECT_TRUE(Has(text, "### First test case reaching each changed function\n\n#### test Axis_Moves reaches Axis::Move \xE2\x80\x94 src/AxisTest.cpp:1\n\n`Axis_Moves` src/AxisTest.cpp:1-5:\n```cpp\nTEST(Axis, Moves)"));
	EXPECT_LT(At(text, "### Other half of the changed files"), At(text, "### First test case reaching each changed function"));
	EXPECT_LT(At(text, "### First test case reaching each changed function"), At(text, "## C7 Tests reaching the change"));
	EXPECT_FALSE(Has(text, "### Whole changed functions"));
	EXPECT_TRUE(Has(text, "all but the first test case per changed function"));
	// The same bytes every time.
	EXPECT_EQ(text, BuildAgentContext(sources, AgentKind::Pr, PrTarget(), AgentDepth::Small).markdown);
}

TEST(AgentPrompt, PrIsTheSameBytesEveryTimeAndMatchesTheGolden)
{
	for (const AgentDepth depth : { AgentDepth::Small, AgentDepth::Large })
		EXPECT_EQ(BuildAgentContext(MakeSources(), AgentKind::Pr, PrTarget(), depth).markdown, BuildAgentContext(MakeSources(), AgentKind::Pr, PrTarget(), depth).markdown);
	const std::string made = BuildAgentContext(MakeSources(), AgentKind::Pr, PrTarget(), AgentDepth::Small).markdown;
	const std::string golden = std::string(REDSQUIRREL_FIXTURES) + "/agent_pr_small.golden.md";
	if (std::getenv("REDSQUIRREL_UPDATE_GOLDEN") != nullptr)
		std::ofstream(golden, std::ios::binary) << made;
	else if (made != ReadAll(golden))
		std::ofstream(golden + ".new", std::ios::binary) << made;   // for the owner to review; the golden itself stays
	EXPECT_EQ(made, ReadAll(golden)) << "If the change is intended, run once with REDSQUIRREL_UPDATE_GOLDEN=1 and review the diff.";
}

TEST(AgentPrompt, SymbolHasTheEnvelopeAndIsTheSameBytesEveryTime)
{
	const AgentContext first = BuildAgentContext(MakeSources(), AgentKind::Symbol, SymbolTarget(), AgentDepth::Large);
	ASSERT_TRUE(first.error.empty());
	EXPECT_EQ(first.markdown, BuildAgentContext(MakeSources(), AgentKind::Symbol, SymbolTarget(), AgentDepth::Large).markdown);
	EXPECT_EQ(first.markdown.rfind("# Explain Axis::Move\n\nGoal: ", 0), 0u);
	EXPECT_TRUE(Has(first.markdown, "Repository: demo \xC2\xB7 branch story/1145-axis-limits \xC2\xB7 base master \xC2\xB7 abc1234\nWhere: module `src`\nSize: Large"));
	EXPECT_TRUE(Has(first.markdown, "2. How it is used by its callers.\n3. Risks when changing it.\n4. Tests that cover it or are missing."));
	EXPECT_LT(At(first.markdown, "## Answer format"), At(first.markdown, "## Contents"));
}

TEST(AgentPrompt, ConflictHasTheEnvelopeAndIsTheSameBytesEveryTime)
{
	const AgentContext first = BuildAgentContext(MakeSources(), AgentKind::Conflict, AgentTarget(), AgentDepth::Large);
	ASSERT_TRUE(first.error.empty());
	EXPECT_EQ(first.markdown, BuildAgentContext(MakeSources(), AgentKind::Conflict, AgentTarget(), AgentDepth::Large).markdown);
	EXPECT_EQ(first.markdown.rfind("# Resolve the conflict in src/Axis.cpp\n\nGoal: ", 0), 0u);
	EXPECT_TRUE(Has(first.markdown, "For each conflicting region: the resolved code, then one line why (what master changed, what my commit changed)."));
	EXPECT_LT(At(first.markdown, "## Answer format"), At(first.markdown, "## Contents"));
}

TEST(AgentPrompt, EveryAnswerFormatAsksForGapsAndNoCodeBlockIsEmpty)
{
	const AgentTarget noTarget;
	for (const AgentKind kind : { AgentKind::Pr, AgentKind::Symbol, AgentKind::Conflict })
		for (const AgentDepth depth : { AgentDepth::Small, AgentDepth::Large })
		{
			const AgentContext context = BuildAgentContext(MakeSources(), kind, kind == AgentKind::Pr ? PrTarget() : kind == AgentKind::Symbol ? SymbolTarget() : noTarget, depth);
			ASSERT_TRUE(context.error.empty());
			const std::string& text = context.markdown;
			// The pull request packet names what it left out itself and asks only for the other gaps.
			EXPECT_TRUE(Has(text, "Gaps: what this packet did not contain that you needed") || (kind == AgentKind::Pr && Has(text, "\nOther gaps: what else you needed"))) << AgentKindName(kind);
			EXPECT_FALSE(Has(text, "```cpp\n```")) << AgentKindName(kind) << ": an empty code block";
			EXPECT_FALSE(Has(text, "```cpp\n\n```")) << AgentKindName(kind) << ": an empty code block\n" << text.substr(text.find("```cpp\n\n```") == std::string::npos ? 0 : text.find("```cpp\n\n```") - 200, 400);
		}
	const std::string conflict = BuildAgentContext(MakeSources(), AgentKind::Conflict, AgentTarget(), AgentDepth::Large).markdown;
	EXPECT_TRUE(Has(conflict, "If both intents cannot be kept, say so, pick the safer side, and list what is lost."));
}

TEST(AgentPrompt, ThePageRequestPointsAtADiagramOnlyWhenThereIsOne)
{
	EXPECT_FALSE(Has(PageRequest("the file `a.cpp`"), "diagram above"));
	EXPECT_TRUE(Has(PageRequest("the file `a.cpp`"), "do not add a call that is not given"));
	EXPECT_TRUE(Has(PageRequest("this review", true), "Start from the diagram above and correct it."));
}

TEST(AgentPrompt, NoKeyOrTokenReachesAnyPrompt)
{
	AgentSources sources = MakeSources();
	const auto make = sources.prInput;
	sources.prInput = [make](const std::string& branch, const std::string& notes)
	{
		std::optional<AgentPrInput> input = make(branch, notes);
		input->notes = "my token: ghp_abcdefghijklmnopqrstuvwxyz0123456789 and password = hunter2hunter2";
		input->description = "api_key = abcdef0123456789abcdef";
		return input;
	};
	sources.conflicts = [](const std::string&)
	{
		AgentConflict file;
		file.path = "src/Axis.cpp";
		file.hunks.push_back({ 3, "password = \"hunter2hunter2\";", "int a;", "int b;" });
		return std::vector<AgentConflict>{ file };
	};
	for (const AgentKind kind : { AgentKind::Pr, AgentKind::Symbol, AgentKind::Conflict })
		for (const AgentDepth depth : { AgentDepth::Small, AgentDepth::Large })
		{
			const AgentContext context = BuildAgentContext(sources, kind, kind == AgentKind::Symbol ? SymbolTarget() : PrTarget(), depth);
			ASSERT_TRUE(context.error.empty()) << AgentKindName(kind);
			for (const char* secret : { "ghp_abcdefghijklmnopqrstuvwxyz", "hunter2hunter2", "abcdef0123456789abcdef", "API_KEY=" })
				EXPECT_FALSE(Has(context.markdown, secret)) << AgentKindName(kind) << " " << secret;
		}
	const std::string pr = BuildAgentContext(sources, AgentKind::Pr, PrTarget(), AgentDepth::Small).markdown;
	EXPECT_FALSE(Has(pr, "secret file left out"));
	EXPECT_TRUE(Has(pr, "| `.env` |"));   // its row stays in the Files table
}

// REDSQUIRREL_EXAMPLES_DIR=<folder>: writes one example of each prompt (Small for pr, Large for symbol and conflict) for the docs.
TEST(AgentPrompt, WritesExamplesWhenAsked)
{
	const char* folder = std::getenv("REDSQUIRREL_EXAMPLES_DIR");
	if (folder == nullptr)
		return;   // not asked
	const std::string base = folder;
	std::ofstream(base + "/pr.md", std::ios::binary) << BuildAgentContext(MakeSources(), AgentKind::Pr, PrTarget(), AgentDepth::Large).markdown;
	std::ofstream(base + "/symbol.md", std::ios::binary) << BuildAgentContext(MakeSources(), AgentKind::Symbol, SymbolTarget(), AgentDepth::Large).markdown;
	std::ofstream(base + "/conflict.md", std::ios::binary) << BuildAgentContext(MakeSources(), AgentKind::Conflict, AgentTarget(), AgentDepth::Large).markdown;
}

TEST(AgentPrompt, ABranchWithNoCommitsOfItsOwnSaysSoAndNamesTheBase)
{
	AgentSources sources = MakeSources();
	sources.prInput = [](const std::string&, const std::string&) -> std::optional<AgentPrInput>
	{
		AgentPrInput input;
		input.branch = "story/1145-axis-limits";
		input.base = "origin/master";
		input.baseSha = "79ba2d6";
		return input;
	};
	const AgentContext context = BuildAgentContext(sources, AgentKind::Pr, PrTarget(), AgentDepth::Small);
	ASSERT_TRUE(context.error.empty());
	EXPECT_TRUE(Has(context.markdown, " \xC2\xB7 base origin/master @ 79ba2d6 \xC2\xB7 "));
	const std::string sentence = "No commits of its own on this branch yet (compared with origin/master @ 79ba2d6).";
	EXPECT_TRUE(Has(context.markdown, "## C1 Files\n\n" + sentence));
	EXPECT_TRUE(Has(context.markdown, "## C2 Commits\n\n" + sentence));
}

TEST(AgentPrompt, PrHasAnAnalyserSectionOnlyWhenThereAreFindings)
{
	AgentSources sources = MakeSources();
	const std::string without = BuildAgentContext(sources, AgentKind::Pr, PrTarget(), AgentDepth::Small).markdown;
	EXPECT_FALSE(Has(without, "Analyser findings"));
	const auto make = sources.prInput;
	sources.prInput = [make](const std::string& branch, const std::string& notes)
	{
		std::optional<AgentPrInput> input = make(branch, notes);
		input->analysers = "- msvc C6011 src/Axis.cpp:3 Dereferencing NULL pointer\n";
		return input;
	};
	const std::string with = BuildAgentContext(sources, AgentKind::Pr, PrTarget(), AgentDepth::Small).markdown;
	EXPECT_TRUE(Has(with, "Analyser findings"));
	EXPECT_TRUE(Has(with, "- msvc C6011 src/Axis.cpp:3 Dereferencing NULL pointer"));
}

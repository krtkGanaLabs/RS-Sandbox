#include <gtest/gtest.h>

#include <algorithm>
#include <map>

#include "RedSquirrelAgentContext.h"

using namespace redsquirrel;

namespace
{
	std::map<std::string, std::string> Files()
	{
		return { { "src/Axis.cpp", "int Axis::Move(int target)\n{\n\tScale scale;\n\tint limited = Clamp(target);\n\treturn (limited * kScale);\n}\n" },
			{ "src/Clamp.cpp", "// helper\nint Clamp(int value)\n{\n\treturn value;\n}\n" },
			{ "src/Drive.cpp", "void Drive::Run()\n{\n\tAxis axis;\n\taxis.Move(5);\n}\n" },
			{ "src/Types.h", "struct Scale\n{\n\tint value;\n};\n" },
			{ "src/AxisTest.cpp", "TEST(Axis, Moves)\n{\n\tAxis axis;\n\taxis.Move(1);\n}\n" },
			{ "src/Config.cpp", "void Load()\n{\n\tconst char* password = \"hunter2hunter2\";\n\tUse(password);\n}\n" },
			{ ".env", "API_KEY=abcdef0123456789abcdef\n" } };
	}

	AgentSources MakeSources()
	{
		const std::map<std::string, std::string> files = Files();
		AgentSources sources;
		sources.origin = { "demo", "story/1145", "abc1234" };
		sources.index.readFile = [files](const std::string& path) { const auto found = files.find(path); return (found == files.end() ? std::string() : found->second); };
		sources.index.callers = [](const std::string& name) -> std::vector<ContextRef>
		{
			return (name == "Axis::Move" ? std::vector<ContextRef>{ { "Drive::Run", "src/Drive.cpp", 4, 0.95 } } : std::vector<ContextRef>());
		};
		sources.index.callees = [](const std::string& name) -> std::vector<ContextRef>
		{
			return (name == "Axis::Move" ? std::vector<ContextRef>{ { "Clamp", "src/Clamp.cpp", 2, 0.7 } } : std::vector<ContextRef>());
		};
		sources.index.locate = [](const std::string& name) -> std::optional<ContextSymbol>
		{
			if (name == "Drive::Run")
				return ContextSymbol{ name, "src/Drive.cpp", 1, "method" };
			if (name == "Scale")
				return ContextSymbol{ name, "src/Types.h", 1, "struct" };
			if (name == "Axis_Moves")
				return ContextSymbol{ name, "src/AxisTest.cpp", 1, "function" };
			return std::nullopt;
		};
		sources.index.testsReaching = [](const std::string&) { return std::vector<std::string>{ "Axis_Moves" }; };
		sources.index.recentCommits = [](const std::string&) { return std::vector<std::string>{ "abc1234 fix(axis): clamp the target" }; };
		sources.findFunction = [](const std::string& name) -> std::optional<ContextFunction>
		{
			if (name == "Axis::Move")
				return ContextFunction{ "Axis::Move", "src/Axis.cpp", 1, 6, false, false };
			return std::nullopt;
		};
		sources.enclosing = [](const std::string& relPath, int line) -> std::optional<ContextFunction>
		{
			if (relPath == "src/Axis.cpp" && line >= 1 && line <= 6)
				return ContextFunction{ "Axis::Move", "src/Axis.cpp", 1, 6, false, false };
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
			card.where = "src/Axis.cpp:1 · 6 lines";
			card.signature = "int Axis::Move(int target)";
			card.purpose = "Moves the axis to the target, clamped to the limits.";
			return card;
		};
		sources.rule = [](const std::string& check)
		{
			return AgentRule{ "Detached thread", "Style guide \xC2\xA7" "3.2", "G-THR-01 Join or own every thread: " + check };
		};
		sources.conflicts = [](const std::string&)
		{
			AgentConflict file;
			file.path = "src/Axis.cpp";
			file.hunks.push_back({ 3, "int a = 1;", "int a = 2;", "int a = 3;" });
			file.masterMessage = "9f8e7d6 feat(axis): limit changes";
			file.mineMessage = "1a2b3c4 fix(axis): clamp target";
			file.masterSide = "MASTER SIDE LINE\n";
			file.mineSide = "MY SIDE LINE\n";
			file.masterChanges = "-int a = 1;\n+int a = 2;\n";
			return std::vector<AgentConflict>{ file };
		};
		sources.prPacket = [](AgentDepth depth)
		{
			return std::string("# Packet ") + AgentDepthName(depth) + "\n\n## Contents\n\n- C1 changed Axis::Move\n\n## Not included (budget)\n\n- callee Clamp src/Clamp.cpp:2\n- test Axis_Moves\n\n## Changed\n\ncode\n";
		};
		return sources;
	}

	AgentTarget SymbolTarget()
	{
		AgentTarget target;
		target.key = "symbol:Axis::Move";
		return target;
	}

	StaticFinding Finding(int line, const std::string& path = "src/Axis.cpp")
	{
		return StaticFinding("detached-thread", path, line, line, "Axis::Move", "std::thread is detached");
	}

	bool Has(const std::string& text, const std::string& part)
	{
		return (text.find(part) != std::string::npos);
	}
}

TEST(AgentContext, SymbolSmallHasSignatureLocationPurposeAndTopCallersCallees)
{
	const AgentContext small = BuildAgentContext(MakeSources(), AgentKind::Symbol, SymbolTarget(), AgentDepth::Small);
	ASSERT_TRUE(small.error.empty());
	EXPECT_TRUE(Has(small.markdown, "Signature: `int Axis::Move(int target)`"));
	EXPECT_TRUE(Has(small.markdown, "src/Axis.cpp:1 \xC2\xB7 6 lines"));
	EXPECT_TRUE(Has(small.markdown, "Moves the axis to the target"));
	EXPECT_TRUE(Has(small.markdown, "caller `void Drive::Run()`"));
	EXPECT_TRUE(Has(small.markdown, "callee `"));
	EXPECT_FALSE(Has(small.markdown, "Code (src/Axis.cpp"));   // the body is for Large
	EXPECT_FALSE(Has(small.markdown, "call of `Axis::Move`"));
	EXPECT_TRUE(Has(small.markdown, "Small leaves out on purpose: caller call sites"));
}

TEST(AgentContext, SymbolLargeAddsCallSitesBodiesTypesTestsAndCommits)
{
	const AgentContext large = BuildAgentContext(MakeSources(), AgentKind::Symbol, SymbolTarget(), AgentDepth::Large);
	ASSERT_TRUE(large.error.empty());
	EXPECT_TRUE(Has(large.markdown, "Code (src/Axis.cpp"));
	EXPECT_TRUE(Has(large.markdown, "call of `Axis::Move` at src/Drive.cpp:4"));
	EXPECT_TRUE(Has(large.markdown, "axis.Move(5);"));
	EXPECT_TRUE(Has(large.markdown, "`Clamp` src/Clamp.cpp:2"));   // the callee's body
	EXPECT_TRUE(Has(large.markdown, "struct `Scale`") || Has(large.markdown, "struct Scale"));
	EXPECT_TRUE(Has(large.markdown, "Axis_Moves"));
	EXPECT_TRUE(Has(large.markdown, "abc1234 fix(axis): clamp the target"));
	EXPECT_FALSE(Has(large.markdown, "Small leaves out"));
	EXPECT_GT(large.tokens, BuildAgentContext(MakeSources(), AgentKind::Symbol, SymbolTarget(), AgentDepth::Small).tokens);
}

TEST(AgentContext, StartsWithHeaderLineAndContentsAndNotIncludedList)
{
	const AgentContext context = BuildAgentContext(MakeSources(), AgentKind::Symbol, SymbolTarget(), AgentDepth::Small);
	const std::size_t header = context.markdown.find("repo demo, branch story/1145, commit abc1234");
	const std::size_t contents = context.markdown.find("## Contents");
	const std::size_t notIncluded = context.markdown.find("## Not included (budget)");
	ASSERT_NE(header, std::string::npos);
	ASSERT_NE(contents, std::string::npos);
	ASSERT_NE(notIncluded, std::string::npos);
	EXPECT_LT(header, contents);
	EXPECT_LT(contents, notIncluded);
	EXPECT_TRUE(Has(context.markdown, "- C1 about Axis::Move \xE2\x80\x94 src/Axis.cpp:1"));
	EXPECT_TRUE(Has(context.markdown.substr(0, 40), "# Copy to agent"));
	EXPECT_EQ(context.tokens, EstimateTokens(context.markdown));   // the number the button shows is the number copied
}

TEST(AgentContext, BudgetCutsCalleeBodiesFirstThenCallSitesTestsAndCommitsAndKeepsTheRest)
{
	const AgentContext large = BuildAgentContext(MakeSources(), AgentKind::Symbol, SymbolTarget(), AgentDepth::Large);
	ASSERT_TRUE(large.notIncluded.empty());
	EXPECT_TRUE(Has(large.markdown, "Nothing was cut."));
	// Squeeze the budget a little at a time and note which kind of item drops out first.
	std::vector<std::string> order;
	for (int budget = large.tokens - 1; budget > 0; budget -= 2)
	{
		const AgentContext squeezed = BuildAgentContext(MakeSources(), AgentKind::Symbol, SymbolTarget(), AgentDepth::Large, budget);
		for (const std::string& kind : { "callee bodies", "call sites", "tests", "last commits", "type definitions" })
		{
			bool cut = false;
			for (const std::string& line : squeezed.notIncluded)
				cut = cut || Has(line, "[" + kind + "]");
			if (cut && std::find(order.begin(), order.end(), kind) == order.end())
				order.push_back(kind);
		}
	}
	const std::vector<std::string> expected = { "callee bodies", "call sites", "tests", "last commits", "type definitions" };
	EXPECT_EQ(order, expected);
	// Whatever the budget: the about item, the code and the callers' and callees' signatures stay.
	const AgentContext starved = BuildAgentContext(MakeSources(), AgentKind::Symbol, SymbolTarget(), AgentDepth::Large, 1);
	EXPECT_TRUE(Has(starved.markdown, "Signature: `int Axis::Move(int target)`"));
	EXPECT_TRUE(Has(starved.markdown, "Code (src/Axis.cpp"));
	EXPECT_TRUE(Has(starved.markdown, "caller `void Drive::Run()`"));
	EXPECT_TRUE(Has(starved.markdown, "call sites"));   // named in the not included list
	EXPECT_FALSE(Has(starved.markdown, "axis.Move(5);"));
}

TEST(AgentContext, SymbolNobodyKnowsIsAnError)
{
	AgentTarget target;
	target.key = "symbol:NoSuchThing";
	EXPECT_FALSE(BuildAgentContext(MakeSources(), AgentKind::Symbol, target, AgentDepth::Small).error.empty());
}

TEST(AgentContext, SelectionSmallIsSelectionAndEnclosingFunctionLargeAddsCallersTypesTests)
{
	AgentTarget target;
	target.relPath = "src/Axis.cpp";
	target.firstLine = 4;
	target.lastLine = 4;
	const AgentContext small = BuildAgentContext(MakeSources(), AgentKind::Selection, target, AgentDepth::Small);
	ASSERT_TRUE(small.error.empty());
	EXPECT_TRUE(Has(small.markdown, "int limited = Clamp(target);"));
	EXPECT_TRUE(Has(small.markdown, "enclosing function Axis::Move"));
	EXPECT_TRUE(Has(small.markdown, "return (limited * kScale);"));
	EXPECT_FALSE(Has(small.markdown, "Drive::Run"));
	const AgentContext large = BuildAgentContext(MakeSources(), AgentKind::Selection, target, AgentDepth::Large);
	EXPECT_TRUE(Has(large.markdown, "Drive::Run"));
	EXPECT_TRUE(Has(large.markdown, "Axis_Moves"));
	EXPECT_FALSE(Has(large.markdown, "callee `"));   // callers, types and tests only
}

TEST(AgentContext, FindingSmallHasRuleSourceAndLinesLargeAddsFunctionAndSimilar)
{
	AgentTarget target;
	target.findings = { Finding(4), Finding(2, "src/Drive.cpp") };
	const AgentContext small = BuildAgentContext(MakeSources(), AgentKind::Finding, target, AgentDepth::Small);
	ASSERT_TRUE(small.error.empty());
	EXPECT_TRUE(Has(small.markdown, "Detached thread"));
	EXPECT_TRUE(Has(small.markdown, "Style guide \xC2\xA7" "3.2"));
	EXPECT_TRUE(Has(small.markdown, "G-THR-01"));
	EXPECT_TRUE(Has(small.markdown, "int limited = Clamp(target);"));
	EXPECT_FALSE(Has(small.markdown, "whole function Axis::Move"));
	EXPECT_FALSE(Has(small.markdown, "similar src/Drive.cpp:2"));
	const AgentContext large = BuildAgentContext(MakeSources(), AgentKind::Finding, target, AgentDepth::Large);
	EXPECT_TRUE(Has(large.markdown, "whole function Axis::Move"));
	EXPECT_TRUE(Has(large.markdown, "similar src/Drive.cpp:2"));
	EXPECT_FALSE(BuildAgentContext(MakeSources(), AgentKind::Finding, AgentTarget(), AgentDepth::Small).error.empty());
}

TEST(AgentContext, TestsReportSmallHasSummaryAndNewFindingsLargeHasEveryFindingWithItsLine)
{
	AgentTarget target;
	target.run.scope = "Repository";
	target.run.files = 6;
	target.run.lines = 40;
	target.run.findings = { Finding(4), Finding(5), Finding(2, "src/Drive.cpp") };
	target.hasBaseline = true;
	target.newFindings = { AgentFindingKey(target.run.findings[1]) };
	const AgentContext small = BuildAgentContext(MakeSources(), AgentKind::TestsReport, target, AgentDepth::Small);
	ASSERT_TRUE(small.error.empty());
	EXPECT_TRUE(Has(small.markdown, "3 findings"));
	EXPECT_TRUE(Has(small.markdown, "1 new since the baseline"));
	EXPECT_TRUE(Has(small.markdown, "line 5 `detached-thread`"));
	EXPECT_FALSE(Has(small.markdown, "line 4 `detached-thread`"));
	EXPECT_FALSE(Has(small.markdown, "return (limited * kScale);"));
	const AgentContext large = BuildAgentContext(MakeSources(), AgentKind::TestsReport, target, AgentDepth::Large);
	EXPECT_TRUE(Has(large.markdown, "line 4 `detached-thread`"));
	EXPECT_TRUE(Has(large.markdown, "int limited = Clamp(target);"));
	EXPECT_TRUE(Has(large.markdown, "findings in src/Drive.cpp"));
	// The budget cuts the code listings of the last files first and says so; the new findings stay.
	const AgentContext tight = BuildAgentContext(MakeSources(), AgentKind::TestsReport, target, AgentDepth::Large, 1);
	EXPECT_FALSE(tight.notIncluded.empty());
	EXPECT_TRUE(Has(tight.markdown, "Summary") || Has(tight.markdown, "summary"));
}

TEST(AgentContext, ConflictSmallHasHunksAndBothMessagesLargeAddsSidesAndMasterChanges)
{
	AgentTarget target;
	const AgentContext small = BuildAgentContext(MakeSources(), AgentKind::Conflict, target, AgentDepth::Small);
	ASSERT_TRUE(small.error.empty());
	EXPECT_TRUE(Has(small.markdown, "Base (before both)"));
	EXPECT_TRUE(Has(small.markdown, "int a = 2;"));
	EXPECT_TRUE(Has(small.markdown, "int a = 3;"));
	EXPECT_TRUE(Has(small.markdown, "9f8e7d6 feat(axis): limit changes"));
	EXPECT_TRUE(Has(small.markdown, "1a2b3c4 fix(axis): clamp target"));
	EXPECT_FALSE(Has(small.markdown, "MASTER SIDE LINE"));
	const AgentContext large = BuildAgentContext(MakeSources(), AgentKind::Conflict, target, AgentDepth::Large);
	EXPECT_TRUE(Has(large.markdown, "MASTER SIDE LINE"));
	EXPECT_TRUE(Has(large.markdown, "MY SIDE LINE"));
	EXPECT_TRUE(Has(large.markdown, "+int a = 2;"));
	AgentSources none = MakeSources();
	none.conflicts = [](const std::string&) { return std::vector<AgentConflict>(); };
	EXPECT_FALSE(BuildAgentContext(none, AgentKind::Conflict, target, AgentDepth::Small).error.empty());
}

TEST(AgentContext, PrReusesThePacketAndReadsItsNotIncludedList)
{
	AgentTarget target;
	const AgentContext large = BuildAgentContext(MakeSources(), AgentKind::Pr, target, AgentDepth::Large);
	ASSERT_TRUE(large.error.empty());
	EXPECT_TRUE(Has(large.markdown, "# Packet large"));
	EXPECT_TRUE(Has(large.markdown, "commit abc1234"));
	ASSERT_EQ(large.notIncluded.size(), 2u);
	EXPECT_EQ(large.notIncluded[0], "callee Clamp src/Clamp.cpp:2");
	EXPECT_TRUE(Has(BuildAgentContext(MakeSources(), AgentKind::Pr, target, AgentDepth::Small).markdown, "# Packet small"));
}

TEST(AgentContext, NeverCarriesSecrets)
{
	// A literal password in the copied code is cut, and a secrets file is never read.
	AgentTarget target;
	target.relPath = "src/Config.cpp";
	target.firstLine = 3;
	target.lastLine = 4;
	const AgentContext selection = BuildAgentContext(MakeSources(), AgentKind::Selection, target, AgentDepth::Small);
	EXPECT_FALSE(Has(selection.markdown, "hunter2hunter2"));
	EXPECT_TRUE(Has(selection.markdown, "password = \"[redacted]\""));
	AgentTarget env;
	env.relPath = ".env";
	env.firstLine = 1;
	env.lastLine = 1;
	const AgentContext secretFile = BuildAgentContext(MakeSources(), AgentKind::Selection, env, AgentDepth::Large);
	EXPECT_FALSE(secretFile.error.empty());
	EXPECT_FALSE(Has(secretFile.markdown, "abcdef0123456789"));
	EXPECT_TRUE(LooksLikeSecretFile("deploy/server.pem"));
	EXPECT_TRUE(LooksLikeSecretFile("config/.env.local"));
	EXPECT_FALSE(LooksLikeSecretFile("src/Environment.cpp"));
}

TEST(AgentContext, RedactSecretsCutsValuesKeysAndPrivateKeysButNotPlainCode)
{
	EXPECT_EQ(RedactSecrets("api_key = \"sk-abcdefghijklmnopqrstuvwx\";"), "api_key = \"[redacted]\";");
	EXPECT_EQ(RedactSecrets("Authorization: Bearer abcdef0123456789abcdef"), "Authorization: Bearer [redacted]");
	EXPECT_EQ(RedactSecrets("token: ghp_abcdefghijklmnopqrstuvwxyz0123"), "token: [redacted]");
	EXPECT_EQ(RedactSecrets("const x = \"ghp_abcdefghijklmnopqrstuvwxyz0123\";"), "const x = \"[redacted]\";");
	EXPECT_EQ(RedactSecrets("-----BEGIN RSA PRIVATE KEY-----\nMIIEabc\n-----END RSA PRIVATE KEY-----\nafter"), "[private key removed]\nafter");
	// Code that only names a token or a password stays as it is.
	const std::string plain = "std::string token = NextToken();\nif (password.empty()) return;\ncommit 0123456789abcdef0123456789abcdef01234567";
	EXPECT_EQ(RedactSecrets(plain), plain);
}

TEST(AgentContext, TestsReportWithoutBaselineCountsEveryFindingAsNewAndNamesIt)
{
	AgentTarget target;
	target.run.scope = "Repository";
	target.run.findings = { Finding(4), Finding(5) };
	const AgentContext small = BuildAgentContext(MakeSources(), AgentKind::TestsReport, target, AgentDepth::Small);
	EXPECT_TRUE(Has(small.markdown, "No baseline: every finding counts as new"));
	EXPECT_TRUE(Has(small.markdown, "line 4 `detached-thread`"));
	EXPECT_TRUE(Has(small.markdown, "line 5 `detached-thread`"));
}

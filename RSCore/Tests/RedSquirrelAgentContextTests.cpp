#include <gtest/gtest.h>

#include <algorithm>
#include <chrono>
#include <map>

#include "RedSquirrelAgentContext.h"
#include "RedSquirrelStaticChecks.h"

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

	// The index knows `count` callers of Axis::Move: Caller0 is the most certain; every call is on line 4 of Drive.cpp or AxisTest.cpp.
	AgentSources ManyCallersSources(int count)
	{
		AgentSources sources = MakeSources();
		sources.index.callers = [count](const std::string& name) -> std::vector<ContextRef>
		{
			std::vector<ContextRef> refs;
			if (name != "Axis::Move")
				return refs;
			for (int number = 0; number < count; ++number)
				refs.push_back({ "Caller" + std::to_string(1000 + number), (number % 2 == 0 ? "src/Drive.cpp" : "src/AxisTest.cpp"), 4, 0.95 - number * 0.0001 });
			return refs;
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
	EXPECT_TRUE(Has(small.markdown, "Code (src/Axis.cpp"));    // the function's own code: an agent cannot explain what it was not shown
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
	const std::size_t header = context.markdown.find("Repository: demo \xC2\xB7 branch story/1145 \xC2\xB7 base - \xC2\xB7 abc1234");
	const std::size_t contents = context.markdown.find("## Contents");
	const std::size_t notIncluded = context.markdown.find("## Not included (budget)");
	ASSERT_NE(header, std::string::npos);
	ASSERT_NE(contents, std::string::npos);
	EXPECT_EQ(notIncluded != std::string::npos, !context.notIncluded.empty());   // the heading only when something was cut
	EXPECT_LT(header, contents);
	if (notIncluded != std::string::npos)
		EXPECT_LT(contents, notIncluded);
	EXPECT_TRUE(Has(context.markdown, "- C1 about Axis::Move \xE2\x80\x94 src/Axis.cpp:1"));
	EXPECT_TRUE(Has(context.markdown.substr(0, 40), "# Explain Axis::Move"));
	EXPECT_TRUE(Has(context.markdown, "\nSize: Small \xC2\xB7 \xE2\x89\x88"));
	EXPECT_TRUE(Has(context.markdown, "## Answer format\n\n1. What it does (3\xE2\x80\x93" "5 lines)."));
	EXPECT_EQ(context.tokens, EstimateTokens(context.markdown));   // the number the button shows is the number copied
}

TEST(AgentContext, BudgetCutsCalleeBodiesFirstThenCallSitesTestsAndCommitsAndKeepsTheRest)
{
	const AgentContext large = BuildAgentContext(MakeSources(), AgentKind::Symbol, SymbolTarget(), AgentDepth::Large);
	ASSERT_TRUE(large.notIncluded.empty());
	EXPECT_FALSE(Has(large.markdown, "Not included (budget)"));   // nothing was cut: no heading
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
	EXPECT_TRUE(Has(small.markdown, "src/Drive.cpp:4 Drive::Run"));   // a selection lists every caller as file:line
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
	EXPECT_TRUE(Has(small.markdown, "In `Axis::Move`"));
	EXPECT_FALSE(Has(small.markdown, "similar src/Drive.cpp:2"));
	const AgentContext large = BuildAgentContext(MakeSources(), AgentKind::Finding, target, AgentDepth::Large);
	EXPECT_TRUE(Has(large.markdown, "In `Axis::Move`"));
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
	EXPECT_TRUE(Has(large.markdown, "branch story/1145 \xC2\xB7 base - \xC2\xB7 abc1234"));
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

TEST(AgentContext, TestsReportOfSeventyThousandFindingsStaysSmallAndKeepsItsSummary)
{
	// A whole-repository run of a big project: the report is over 8 MB as JSON, the copy at small depth still counts them all.
	StaticRun run;
	run.scope = "Repository, level 3";
	for (int index = 0; index < 70000; ++index)
		run.findings.push_back(Finding(1 + index % 900, "src/dir" + std::to_string(index % 700) + "/File" + std::to_string(index % 1500) + ".cpp"));
	const std::string report = StaticReportJson(run, -1);
	EXPECT_GT(report.size(), 8u * 1024 * 1024);
	EXPECT_LT(report.size(), StaticReportJson(run).size());   // one line is the smaller form
	AgentTarget target;
	ASSERT_TRUE(StaticRunFromJson(report, target.run));
	ASSERT_EQ(target.run.findings.size(), 70000u);
	const auto started = std::chrono::steady_clock::now();
	const AgentContext small = BuildAgentContext(MakeSources(), AgentKind::TestsReport, target, AgentDepth::Small);
	EXPECT_LT(std::chrono::steady_clock::now() - started, std::chrono::seconds(5));
	EXPECT_TRUE(small.error.empty());
	EXPECT_TRUE(Has(small.markdown, "70000 findings"));
	EXPECT_TRUE(Has(small.markdown, "No baseline: every finding counts as new"));
	EXPECT_TRUE(Has(small.markdown, "## Contents"));
	EXPECT_TRUE(Has(small.markdown, "more findings (cap of 80)"));
	EXPECT_LT(small.markdown.size(), 200u * 1024);
}

TEST(AgentContext, RedactSecretsCoversShortPasswordsUrlsSchemesMarkupAndShapes)
{
	EXPECT_EQ(RedactSecrets("password = \"p@ss!\";"), "password = \"[redacted]\";");
	EXPECT_EQ(RedactSecrets("pwd=a!b@c"), "pwd=[redacted]");
	EXPECT_EQ(RedactSecrets("Server=db;Password=x1;Timeout=5"), "Server=db;Password=[redacted];Timeout=5");
	EXPECT_EQ(RedactSecrets("secret: hunter2"), "secret: [redacted]");
	EXPECT_EQ(RedactSecrets("url = https://alice:s3cr3t@example.com/repo.git"), "url = https://[redacted]@example.com/repo.git");
	EXPECT_EQ(RedactSecrets("clone ssh://git@example.com/repo.git"), "clone ssh://git@example.com/repo.git");
	EXPECT_EQ(RedactSecrets("Authorization: Basic dXNlcjpwYXNzd29yZA=="), "Authorization: Basic [redacted]");
	EXPECT_EQ(RedactSecrets("Authorization: Bearer abcdef0123456789"), "Authorization: Bearer [redacted]");
	EXPECT_EQ(RedactSecrets("<Password>hunter2</Password>"), "<Password>[redacted]</Password>");
	EXPECT_EQ(RedactSecrets("\"password\": \"x\","), "\"password\": \"[redacted]\",");
	EXPECT_EQ(RedactSecrets("AccountKey=Zm9vYmFyYmF6cXV4MTIzNDU2;"), "AccountKey=[redacted];");
	EXPECT_EQ(RedactSecrets("pat: abcdefghijklmnop"), "pat: [redacted]");
	EXPECT_EQ(RedactSecrets("key = \"abc\""), "key = \"[redacted]\"");
	const std::string ado(52, 'a');
	EXPECT_EQ(RedactSecrets("use " + ado + " here"), "use [redacted] here");
	EXPECT_EQ(RedactSecrets("blob QWxhZGRpbjpvcGVuIHNlc2FtZTEyMzQ1Njc4OWFiY2RlZmdoaWo here"), "blob [redacted] here");
	// Ordinary code stays: calls, member access, a key type, a commit hash.
	const std::string plain = "auto key = MakeKey(a);\nstd::map<int, int> keys;\nif (pwd.empty()) return;\ncommit 0123456789abcdef0123456789abcdef01234567";
	EXPECT_EQ(RedactSecrets(plain), plain);
}

TEST(AgentContext, SecretFilesAreLeftOutOfConflictsAndThePacket)
{
	AgentSources sources = MakeSources();
	sources.conflicts = [](const std::string&)
	{
		AgentConflict secret;
		secret.path = "config/.env";
		secret.hunks.push_back({ 1, "A=1", "API_KEY=masterSecretValue99", "API_KEY=mineSecretValue99" });
		AgentConflict plain;
		plain.path = "src/Axis.cpp";
		plain.hunks.push_back({ 3, "a", "b", "c" });
		return std::vector<AgentConflict>{ secret, plain };
	};
	const AgentContext conflict = BuildAgentContext(sources, AgentKind::Conflict, AgentTarget(), AgentDepth::Large);
	ASSERT_TRUE(conflict.error.empty());
	EXPECT_FALSE(Has(conflict.markdown, "masterSecretValue99"));
	EXPECT_FALSE(Has(conflict.markdown, "secret file left out"));
	EXPECT_TRUE(Has(conflict.markdown, "conflicting regions of src/Axis.cpp"));
	sources.conflicts = [](const std::string&) { AgentConflict secret; secret.path = "a.pem"; return std::vector<AgentConflict>{ secret }; };
	EXPECT_FALSE(BuildAgentContext(sources, AgentKind::Conflict, AgentTarget(), AgentDepth::Small).error.empty());

	sources.prPacket = [](AgentDepth)
	{
		return std::string("# Packet\n\n## Contents\n\n- C1 changed Load \xE2\x80\x94 src/Config.cpp:1\n- C2 file \xE2\x80\x94 deploy/server.pem:1\n\n## Changes\n\n### deploy/server.pem (+1 -0)\n\nPRIVATE-BODY\n\n### src/Axis.cpp (+1 -0)\n\nPUBLIC-BODY\n");
	};
	const AgentContext pr = BuildAgentContext(sources, AgentKind::Pr, AgentTarget(), AgentDepth::Small);
	EXPECT_FALSE(Has(pr.markdown, "PRIVATE-BODY"));
	EXPECT_FALSE(Has(pr.markdown, "server.pem:1"));
	EXPECT_TRUE(Has(pr.markdown, "PUBLIC-BODY"));
	EXPECT_TRUE(Has(pr.markdown, "src/Config.cpp:1"));
	for (const std::string& line : pr.notIncluded)
		EXPECT_FALSE(Has(line, "secret file left out"));
}

TEST(AgentContext, HugeItemsAndLongLinesAreCutWithAMarker)
{
	AgentSources sources = MakeSources();
	std::string big;
	for (int line = 0; line < 400; ++line)
		big += std::string(1000, 'x') + "\n";
	sources.index.readFile = [big](const std::string&) { return big; };
	AgentTarget target;
	target.relPath = "src/Big.cpp";
	target.firstLine = 1;
	target.lastLine = 300;
	const AgentContext context = BuildAgentContext(sources, AgentKind::Selection, target, AgentDepth::Small, 1000000);
	ASSERT_TRUE(context.error.empty());
	EXPECT_TRUE(Has(context.markdown, " ... cut"));
	EXPECT_LT(context.markdown.size(), 60000u);
	EXPECT_FALSE(Has(context.markdown, std::string(500, 'x')));   // a line is cut at 400 characters
	// A conflict with many regions lists the rest as not included.
	sources = MakeSources();
	sources.conflicts = [](const std::string&)
	{
		AgentConflict file;
		file.path = "src/Axis.cpp";
		for (int region = 0; region < 20; ++region)
			file.hunks.push_back({ region + 1, "a", "b", "c" });
		return std::vector<AgentConflict>{ file };
	};
	const AgentContext conflict = BuildAgentContext(sources, AgentKind::Conflict, AgentTarget(), AgentDepth::Small);
	bool noted = false;
	for (const std::string& line : conflict.notIncluded)
		noted = noted || Has(line, "8 more regions of src/Axis.cpp");
	EXPECT_TRUE(noted);
}

TEST(AgentContext, CapTextNeverCutsInsideAUtf8Character)
{
	const std::string text = "ab\xC3\xA4\xC3\xA4\xC3\xA4";   // a, b, then three two-byte characters
	EXPECT_EQ(CapText(text, 100), text);
	EXPECT_EQ(CapText(text, 3), "ab ... cut");         // byte 3 is the second half of a character: back to its lead byte
	EXPECT_EQ(CapText(text, 4), "ab\xC3\xA4 ... cut");
	EXPECT_EQ(CapText(text, 5), "ab\xC3\xA4 ... cut");
}

TEST(AgentContext, SymbolPacketListsEveryCallerWithFileAndLineNotOnlyTheFirstFew)
{
	for (const AgentDepth depth : { AgentDepth::Small, AgentDepth::Large })
	{
		const AgentContext packet = BuildAgentContext(ManyCallersSources(10), AgentKind::Symbol, SymbolTarget(), depth);
		ASSERT_TRUE(packet.error.empty());
		EXPECT_TRUE(Has(packet.markdown, "10 callers of `Axis::Move`")) << AgentDepthName(depth);
		for (int number = 0; number < 10; ++number)
			EXPECT_TRUE(Has(packet.markdown, "Caller" + std::to_string(1000 + number))) << number << " " << AgentDepthName(depth);
		// The most certain ones carry their code line; rows with the same line of code are one line with a count, and every file:line stays.
		const int withCode = (depth == AgentDepth::Large ? 8 : 5);
		std::string driveRows;
		std::string testRows;
		int driveCount = 0;
		int testCount = 0;
		for (int number = 0; number < withCode; ++number)
		{
			std::string& rows = (number % 2 == 0 ? driveRows : testRows);
			rows += (rows.empty() ? "" : ", ") + std::string(number % 2 == 0 ? "src/Drive.cpp:4 Caller" : "src/AxisTest.cpp:4 Caller") + std::to_string(1000 + number);
			++(number % 2 == 0 ? driveCount : testCount);
		}
		EXPECT_TRUE(Has(packet.markdown, "- " + std::to_string(driveCount) + " callers (resolved) at " + driveRows + ": `axis.Move(5);`")) << AgentDepthName(depth);
		EXPECT_TRUE(Has(packet.markdown, "- " + std::to_string(testCount) + " callers (resolved) at " + testRows + ": `axis.Move(1);`")) << AgentDepthName(depth);
		EXPECT_FALSE(Has(packet.markdown, "- src/Drive.cpp:4 Caller1000 (resolved)"));
		EXPECT_TRUE(Has(packet.markdown, "- src/AxisTest.cpp:4 Caller1009 (resolved)\n"));   // the rest is file:line only
		EXPECT_FALSE(Has(packet.markdown, "more callers of"));
	}
}

TEST(AgentContext, SameFunctionCallingAtSeveralPlacesIsOneCallerLineWithACount)
{
	AgentSources sources = MakeSources();
	sources.index.callers = [](const std::string& name) -> std::vector<ContextRef>
	{
		if (name != "Axis::Move")
			return {};
		std::vector<ContextRef> refs;
		for (int number = 0; number < 12; ++number)
			refs.push_back({ "Runner::Step", "src/Runner.cpp", 10 + number, 0.5 });   // below the first rows: no code line is read for these
		return refs;
	};
	const AgentContext packet = BuildAgentContext(sources, AgentKind::Symbol, SymbolTarget(), AgentDepth::Small);
	ASSERT_TRUE(packet.error.empty());
	EXPECT_TRUE(Has(packet.markdown, "12 callers of `Axis::Move`"));
	for (int number = 0; number < 12; ++number)
		EXPECT_TRUE(Has(packet.markdown, "src/Runner.cpp:" + std::to_string(10 + number))) << number;
	EXPECT_FALSE(Has(packet.markdown, "- src/Runner.cpp:10 Runner::Step"));
}

TEST(AgentContext, SymbolPacketSaysHowManyCallersTheBudgetLeftOut)
{
	const AgentContext packet = BuildAgentContext(ManyCallersSources(400), AgentKind::Symbol, SymbolTarget(), AgentDepth::Small);
	ASSERT_TRUE(packet.error.empty());
	EXPECT_TRUE(Has(packet.markdown, "400 callers of `Axis::Move`"));
	const auto note = std::find_if(packet.notIncluded.begin(), packet.notIncluded.end(), [](const std::string& line) { return Has(line, "more callers of `Axis::Move`"); });
	ASSERT_NE(note, packet.notIncluded.end());
	EXPECT_TRUE(Has(*note, std::to_string(400 - kSmallBudgetTokens / 80) + " more callers"));   // 75 rows fit the 6000 token budget
	EXPECT_TRUE(Has(packet.markdown, "## Not included (budget)"));
	EXPECT_TRUE(Has(packet.markdown, "Caller1074"));
	EXPECT_FALSE(Has(packet.markdown, "Caller1075"));
}

TEST(AgentContext, SelectionPacketListsEveryCallerOfTheEnclosingFunction)
{
	AgentTarget target;
	target.relPath = "src/Axis.cpp";
	target.firstLine = 4;
	target.lastLine = 4;
	for (const AgentDepth depth : { AgentDepth::Small, AgentDepth::Large })
	{
		const AgentContext packet = BuildAgentContext(ManyCallersSources(10), AgentKind::Selection, target, depth);
		ASSERT_TRUE(packet.error.empty());
		EXPECT_TRUE(Has(packet.markdown, "10 callers of `Axis::Move`")) << AgentDepthName(depth);
		EXPECT_TRUE(Has(packet.markdown, "Caller1009")) << AgentDepthName(depth);
	}
}

TEST(AgentContext, FewCallersStayInTheirOwnItemsWithoutASecondList)
{
	const AgentContext packet = BuildAgentContext(MakeSources(), AgentKind::Symbol, SymbolTarget(), AgentDepth::Small);
	ASSERT_TRUE(packet.error.empty());
	EXPECT_FALSE(Has(packet.markdown, "all callers of"));
}

TEST(AgentContext, SymbolAndSelectionSmallBringThePairedHeaderAndTheFirstTestThatReachesTheFunction)
{
	AgentSources sources = MakeSources();
	const auto read = sources.index.readFile;
	sources.index.readFile = [read](const std::string& path) { return (path == "src/Axis.h" ? std::string("struct Axis\n{\n\tint Move(int target);\n};\n") : read(path)); };
	sources.index.filesWithStem = [](const std::string& stem) { return (stem == "Axis" ? std::vector<std::string>{ "src/Axis.cpp", "src/Axis.h" } : std::vector<std::string>()); };
	AgentTarget selection;
	selection.relPath = "src/Axis.cpp";
	selection.firstLine = 4;
	selection.lastLine = 4;
	for (const AgentContext& packet : { BuildAgentContext(sources, AgentKind::Symbol, SymbolTarget(), AgentDepth::Small), BuildAgentContext(sources, AgentKind::Selection, selection, AgentDepth::Small) })
	{
		ASSERT_TRUE(packet.error.empty());
		EXPECT_TRUE(Has(packet.markdown, "Declaration of `Axis::Move` in the paired header src/Axis.h:3")) << packet.markdown;
		EXPECT_TRUE(Has(packet.markdown, "test Axis_Moves reaches Axis::Move"));
		EXPECT_TRUE(Has(packet.markdown, "axis.Move(1);"));
	}
}

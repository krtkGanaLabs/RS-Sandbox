#include <gtest/gtest.h>

#include <algorithm>
#include <cctype>
#include <filesystem>
#include <fstream>
#include <map>
#include <nlohmann/json.hpp>
#include <sstream>

#include "RSCore.h"
#include "RedSquirrelAgentCommands.h"
#include "RedSquirrelAgentContext.h"
#include "RedSquirrelAgentPr.h"
#include "RedSquirrelIndexPipeline.h"
#include "RedSquirrelMigrations.h"
#include "RedSquirrelPaths.h"

using namespace redsquirrel;

// What Copy to agent packs for each kind of task, on fixed fake sources and on the demo world indexed for real: the same envelope and
// sections for every kind, the Small/Large difference named, the budget, no secret, no path of this PC, no person, the same bytes for
// the same inputs. The goldens at the end are written for the owner to review; this file never accepts one.
namespace
{
	const char* const kRoot = "C:\\Users\\jane\\work\\demo";
	const char* const kSecretValue = "abcdef0123456789abcdef";

	const char* const kShow = "0123456789abcdef0123456789abcdef01234567\x1f" "Jane Example\x1f" "2026-11-10T09:00:00+01:00\x1f" "fix(axis): clamp the target\x1f"
		"Keeps it inside the limits.\n\nSigned-off-by: Jane Example <jane@example.invalid>\nCo-authored-by: Joe Example <joe@example.invalid>\n\x1e"
		"diff --git a/src/Axis.cpp b/src/Axis.cpp\nindex 1..2 100644\n--- a/src/Axis.cpp\n+++ b/src/Axis.cpp\n@@ -1,3 +1,3 @@\n int Axis::Move(int target)\n {\n-\treturn target;\n+\treturn Clamp(target);\n"
		"diff --git a/.env b/.env\nnew file mode 100644\n--- /dev/null\n+++ b/.env\n@@ -0,0 +1 @@\n+API_KEY=abcdef0123456789abcdef\n";

	const char* const kAxisPatch = "@@ -1,6 +1,6 @@\n-int Axis::Move(int target)\n+int Axis::Move(int target, int speed)\n {\n \tScale scale;\n \tint limited = Clamp(target);\n"
		"-\treturn (limited * kScale);\n+\treturn (limited * speed);\n }\n";

	std::map<std::string, std::string> Files()
	{
		return { { "src/Axis.cpp", "int Axis::Move(int target, int speed)\n{\n\tScale scale;\n\tint limited = Clamp(target);\n\treturn (limited * speed);\n}\n" },
			{ "src/Clamp.cpp", "// helper\nint Clamp(int value)\n{\n\treturn value;\n}\n" },
			{ "src/Drive.cpp", "void Drive::Run()\n{\n\tAxis axis;\n\taxis.Move(5);\n}\n\nvoid Arm::Reach()\n{\n\taxis.Move(5);\n}\n" },
			{ "src/Types.h", "struct Scale\n{\n\tint value;\n};\n" },
			{ "src/Axis.h", "class Axis\n{\npublic:\n\tint Move(int target);\n};\n" },
			{ "src/Scale.h", "constexpr int kScale = 2;\n" },
			{ "src/Report.cpp", "int Report(int value)\n{\n\treturn (value * kScale);\n}\n" },
			{ "src/AxisTest.cpp", "TEST(Axis, Moves)\n{\n\tAxis axis;\n\taxis.Move(1, 1);\n}\n" },
			{ "src/Path.cpp", "const char* kLog = \"C:\\\\Users\\\\jane\\\\work\\\\demo\\\\log.txt\";\nconst char* kHome = \"/home/jane/cache\";\n" },
			{ "src/Config.cpp", "void Load()\n{\n\tconst char* password = \"hunter2hunter2\";\n\tUse(password);\n}\n" },
			{ ".env", std::string("API_KEY=") + kSecretValue + "\n" } };
	}

	AgentSources MakeSources(bool reversedIndex = false)
	{
		const std::map<std::string, std::string> files = Files();
		AgentSources sources;
		sources.origin = { "demo", "story/1145-axis-limits", "abc1234", "master", "def5678" };
		sources.rootPath = kRoot;
		sources.index.readFile = [files](const std::string& path) { const auto found = files.find(path); return (found == files.end() ? std::string() : found->second); };
		sources.index.referenceFiles = [files]
		{
			std::vector<std::string> paths;
			for (const auto& [path, text] : files)
				paths.push_back(path);
			return paths;
		};
		sources.index.callers = [reversedIndex](const std::string& name) -> std::vector<ContextRef>
		{
			if (name != "Axis::Move")
				return {};
			std::vector<ContextRef> refs = { { "Drive::Run", "src/Drive.cpp", 4, 0.95 }, { "Axis::Home", "src/Axis.cpp", 20, 0.9 }, { "Arm::Reach", "src/Drive.cpp", 8, 0.9 } };
			if (reversedIndex)
				std::reverse(refs.begin(), refs.end());
			return refs;
		};
		sources.index.callees = [reversedIndex](const std::string& name) -> std::vector<ContextRef>
		{
			if (name != "Axis::Move")
				return {};
			std::vector<ContextRef> refs = { { "Clamp", "src/Clamp.cpp", 2, 0.9 }, { "Scale::Apply", "src/Types.h", 1, 0.9 } };
			if (reversedIndex)
				std::reverse(refs.begin(), refs.end());
			return refs;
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
			return (name == "Axis::Move" ? std::optional<ContextFunction>(ContextFunction{ "Axis::Move", "src/Axis.cpp", 1, 6, true, false }) : std::nullopt);
		};
		sources.enclosing = [](const std::string& relPath, int line) -> std::optional<ContextFunction>
		{
			return (relPath == "src/Axis.cpp" && line >= 1 && line <= 6 ? std::optional<ContextFunction>(ContextFunction{ "Axis::Move", "src/Axis.cpp", 1, 6, true, false }) : std::nullopt);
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
			card.where = "src/Axis.cpp:1 \xC2\xB7 6 lines";
			card.signature = "int Axis::Move(int target, int speed)";
			card.purpose = "Moves the axis to the target, clamped to the limits.";
			return card;
		};
		sources.rule = [](const std::string& check) { return AgentRule{ "Detached thread", "Style guide \xC2\xA7" "3.2", "G-THR-01 Join or own every thread: " + check }; };
		sources.commit = [](const std::string& hash) -> std::optional<AgentCommit>
		{
			if (hash.rfind("0123456", 0) != 0)
				return std::nullopt;
			return ParseGitShow(kShow);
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
		sources.prInput = [](const std::string& branch, const std::string& notes) -> std::optional<AgentPrInput>
		{
			AgentPrInput input;
			input.branch = branch.empty() ? "story/1145-axis-limits" : branch;
			input.base = "master";
			input.baseSha = "def5678";
			input.story = { 1145, true, "Limit the axis target", "Active", "The axis must not move beyond its limits.", "- The target is clamped to the limits." };
			input.hasPullRequest = true;
			input.title = "Clamp the axis target";
			input.source = input.branch;
			input.target = "master";
			ContextChangedFile axis{ "src/Axis.cpp", kAxisPatch, 2, 2, {} };
			axis.functions.push_back({ "Axis::Move", "src/Axis.cpp", 1, 6, true, false });
			ContextChangedFile secret{ ".env", "@@ -0,0 +1 @@\n+API_KEY=abcdef0123456789abcdef\n", 1, 0, {} };
			input.files = { secret, axis };
			input.commits = { "abc1234 fix(axis): clamp the target" };
			input.rules = "- Every changed function has a test.";
			input.checks = "1. `src/Axis.cpp:4` **Magic number** (warning): no name.\n";
			input.notes = notes;
			return input;
		};
		return sources;
	}

	StaticFinding Finding(int line, const std::string& path = "src/Axis.cpp")
	{
		return StaticFinding("detached-thread", path, line, line, "Axis::Move", "std::thread is detached");
	}

	AgentTarget TargetFor(AgentKind kind)
	{
		AgentTarget target;
		switch (kind)
		{
		case AgentKind::Symbol: target.key = "symbol:Axis::Move"; break;
		case AgentKind::Selection: target.relPath = "src/Axis.cpp"; target.firstLine = 3; target.lastLine = 4; break;
		case AgentKind::Finding: target.findings = { Finding(4), Finding(2, "src/Drive.cpp") }; break;
		case AgentKind::TestsReport:
			target.run.scope = "Repository";
			target.run.files = 6;
			target.run.lines = 40;
			target.run.findings = { Finding(4), Finding(5), Finding(2, "src/Drive.cpp") };
			break;
		case AgentKind::Conflict: break;
		case AgentKind::Pr: target.key = "story/1145-axis-limits"; target.notes = "Check the home move too."; break;
		case AgentKind::Commit: target.key = "0123456789abcdef0123456789abcdef01234567"; break;
		}
		return target;
	}

	const AgentKind kAllKinds[] = { AgentKind::Symbol, AgentKind::Selection, AgentKind::Finding, AgentKind::TestsReport, AgentKind::Conflict, AgentKind::Pr, AgentKind::Commit };

	bool Has(const std::string& text, const std::string& part)
	{
		return (text.find(part) != std::string::npos);
	}

	std::string Describe(AgentKind kind, AgentDepth depth)
	{
		return std::string(AgentKindName(kind)) + " " + AgentDepthName(depth);
	}

	std::string ReadAll(const std::string& path)
	{
		std::ifstream stream(path, std::ios::binary);
		std::ostringstream text;
		text << stream.rdbuf();
		std::string content = text.str();
		content.erase(std::remove(content.begin(), content.end(), '\r'), content.end());
		return content;
	}

	// Compares a packet with its golden. A golden is never written or rewritten here: the new text is put beside it as <name>.golden.md.new
	// for the owner to read. No golden yet: the test is skipped (pending owner review). A different golden: the test fails.
	void ExpectGolden(const std::string& name, const std::string& made)
	{
		const std::string golden = std::string(REDSQUIRREL_FIXTURES) + "/" + name + ".golden.md";
		if (!std::filesystem::exists(golden))
		{
			std::ofstream(golden + ".new", std::ios::binary) << made;
			GTEST_SKIP() << "golden pending owner review: " << golden << ".new";
		}
		const bool same = (made == ReadAll(golden));
		if (!same)
			std::ofstream(golden + ".new", std::ios::binary) << made;
		EXPECT_TRUE(same) << name << ": the packet differs from its golden. The new text is in " << golden << ".new; the owner reviews it and accepts it.";
	}
}

TEST(AgentPacketKinds, EveryKindAndDepthStartsWithTheSameEnvelopeAndHasTheSameSections)
{
	for (const AgentKind kind : kAllKinds)
		for (const AgentDepth depth : { AgentDepth::Small, AgentDepth::Large })
		{
			SCOPED_TRACE(Describe(kind, depth));
			const AgentContext context = BuildAgentContext(MakeSources(), kind, TargetFor(kind), depth);
			ASSERT_TRUE(context.error.empty()) << context.error;
			const std::string& text = context.markdown;
			EXPECT_EQ(text.rfind("# ", 0), 0u);
			const std::size_t goal = text.find("\n\nGoal: ");
			const std::size_t repository = text.find("\n\nRepository: demo \xC2\xB7 branch ");
			const std::size_t size = text.find(std::string("\nSize: ") + (depth == AgentDepth::Large ? "Large" : "Small") + " \xC2\xB7 \xE2\x89\x88");
			const std::size_t format = text.find("\n## Answer format\n\n");
			const std::size_t contents = text.find("## Contents");
			const std::size_t left = text.find("## Not included (budget)");
			ASSERT_NE(goal, std::string::npos);
			ASSERT_NE(repository, std::string::npos);
			ASSERT_NE(size, std::string::npos);
			ASSERT_NE(format, std::string::npos);
			ASSERT_NE(contents, std::string::npos);
			EXPECT_EQ(left != std::string::npos, !context.notIncluded.empty());   // the heading only when something was cut
			EXPECT_LT(goal, repository);
			EXPECT_LT(repository, size);
			EXPECT_LT(size, format);
			EXPECT_LT(format, contents);
			EXPECT_LT(contents, left);
			EXPECT_TRUE(Has(text, "Gaps: what this packet did not contain that you needed") || (kind == AgentKind::Pr && Has(text, "\nOther gaps: what else you needed")));
			EXPECT_FALSE(Has(text, "# Copy to agent:"));
			EXPECT_EQ(context.tokens, EstimateTokens(text));
		}
}

TEST(AgentPacketKinds, SmallNamesWhatItLeavesOutAndLargeDoesNot)
{
	for (const AgentKind kind : kAllKinds)
	{
		SCOPED_TRACE(AgentKindName(kind));
		const AgentContext small = BuildAgentContext(MakeSources(), kind, TargetFor(kind), AgentDepth::Small);
		const AgentContext large = BuildAgentContext(MakeSources(), kind, TargetFor(kind), AgentDepth::Large);
		EXPECT_TRUE(Has(small.markdown, "Small leaves out on purpose: "));
		EXPECT_TRUE(Has(small.markdown, "Copy Large to get them."));
		EXPECT_FALSE(Has(large.markdown, "Small leaves out"));
		EXPECT_GE(large.tokens + 100, small.tokens);   // Large carries more; Small carries its note of what it leaves out
	}
}

TEST(AgentPacketKinds, TheContentsListAndTheSectionsAgreeAndWhatIsCutIsNamed)
{
	for (const AgentKind kind : { AgentKind::Symbol, AgentKind::Selection, AgentKind::Finding, AgentKind::TestsReport, AgentKind::Conflict, AgentKind::Commit })
		for (const int budget : { 0, 1 })
		{
			SCOPED_TRACE(std::string(AgentKindName(kind)) + " budget " + std::to_string(budget));
			const AgentContext context = BuildAgentContext(MakeSources(), kind, TargetFor(kind), AgentDepth::Large, budget);
			ASSERT_TRUE(context.error.empty());
			const std::size_t contentsAt = context.markdown.find("## Contents\n\n");
			std::size_t leftAt = context.markdown.find("\n## Not included (budget)");
			if (leftAt == std::string::npos)
				leftAt = context.markdown.find("\n## C", contentsAt + 1);   // nothing was cut: the contents end where the first item starts
			ASSERT_NE(contentsAt, std::string::npos);
			ASSERT_NE(leftAt, std::string::npos);
			std::istringstream lines(context.markdown.substr(contentsAt, leftAt - contentsAt));
			int listed = 0;
			for (std::string line; std::getline(lines, line);)
				if (line.rfind("- C", 0) == 0)
				{
					++listed;
					const std::string id = line.substr(2, line.find(' ', 2) - 2);
					EXPECT_TRUE(Has(context.markdown, "\n## " + id + " ")) << "no section for " << id;
				}
			int sections = 0;
			for (std::size_t at = context.markdown.find("\n## C"); at != std::string::npos; at = context.markdown.find("\n## C", at + 1))
				sections += (at + 5 < context.markdown.size() && std::isdigit(static_cast<unsigned char>(context.markdown[at + 5])) != 0 ? 1 : 0);
			EXPECT_EQ(sections, listed);
			if (budget == 1 && kind == AgentKind::Symbol)
				EXPECT_FALSE(context.notIncluded.empty());
			for (const std::string& line : context.notIncluded)
				EXPECT_TRUE(Has(context.markdown, "- " + line)) << line;
		}
}

TEST(AgentPacketKinds, TheSameInputsGiveTheSameBytesWhateverOrderTheIndexAnswersIn)
{
	for (const AgentKind kind : kAllKinds)
		for (const AgentDepth depth : { AgentDepth::Small, AgentDepth::Large })
		{
			SCOPED_TRACE(Describe(kind, depth));
			const std::string first = BuildAgentContext(MakeSources(false), kind, TargetFor(kind), depth).markdown;
			EXPECT_EQ(first, BuildAgentContext(MakeSources(false), kind, TargetFor(kind), depth).markdown);
			EXPECT_EQ(first, BuildAgentContext(MakeSources(true), kind, TargetFor(kind), depth).markdown);
		}
}

TEST(AgentPacketKinds, NoSecretNoPathOfThisPcAndNoPersonInAnyPacket)
{
	AgentSources sources = MakeSources();
	// The selection covers the file with the paths in it; the finding message and the notes carry one too.
	for (const AgentKind kind : kAllKinds)
		for (const AgentDepth depth : { AgentDepth::Small, AgentDepth::Large })
		{
			SCOPED_TRACE(Describe(kind, depth));
			AgentTarget target = TargetFor(kind);
			if (kind == AgentKind::Selection)
			{
				target.relPath = "src/Path.cpp";
				target.firstLine = 1;
				target.lastLine = 2;
			}
			if (kind == AgentKind::Finding)
				target.findings.front() = StaticFinding("detached-thread", "src/Path.cpp", 1, 1, "", "opened C:\\Users\\jane\\work\\demo\\src\\Axis.cpp from /home/jane/cache");
			if (kind == AgentKind::Pr)
				target.notes = "Build log is in C:\\Users\\jane\\AppData\\Local\\log.txt and " + std::string(kRoot) + "\\out";
			const AgentContext context = BuildAgentContext(sources, kind, target, depth);
			ASSERT_TRUE(context.error.empty()) << context.error;
			const std::string& text = context.markdown;
			EXPECT_FALSE(Has(text, kSecretValue));
			EXPECT_FALSE(Has(text, "hunter2hunter2"));
			EXPECT_FALSE(Has(text, "C:\\Users\\jane"));
			EXPECT_FALSE(Has(text, "C:\\\\Users\\\\jane"));
			EXPECT_FALSE(Has(text, "/home/jane"));
			EXPECT_FALSE(Has(text, "work\\demo"));
			EXPECT_FALSE(Has(text, "Jane Example"));
			EXPECT_FALSE(Has(text, "jane@example.invalid"));
			EXPECT_FALSE(Has(text, "joe@example.invalid"));
			EXPECT_FALSE(Has(text, "Author:"));
		}
}

TEST(AgentPacketKinds, ScrubLocalPathsHidesTheRepositoryFolderAndTheUserFolderOnly)
{
	EXPECT_EQ(ScrubLocalPaths("see C:\\Users\\jane\\work\\demo\\src\\a.cpp:3", "C:\\Users\\jane\\work\\demo"), "see <repo>\\src\\a.cpp:3");
	EXPECT_EQ(ScrubLocalPaths("see C:/Users/jane/work/demo/src/a.cpp", "C:\\Users\\jane\\work\\demo\\"), "see <repo>/src/a.cpp");
	EXPECT_EQ(ScrubLocalPaths("c:\\users\\jane\\work\\demo\\a.cpp", "C:\\Users\\jane\\work\\demo"), "<repo>\\a.cpp");
	EXPECT_EQ(ScrubLocalPaths("cl C:\\Users\\jane\\AppData\\x.obj", ""), "cl C:\\Users\\<user>\\AppData\\x.obj");
	EXPECT_EQ(ScrubLocalPaths("in /home/jane/cache and (/Users/joe/src)", ""), "in /home/<user>/cache and (/Users/<user>/src)");
	EXPECT_EQ(ScrubLocalPaths("/home/<user>/cache", ""), "/home/<user>/cache");
	// Not a path of this PC: a URL and a source path that merely contain the words.
	EXPECT_EQ(ScrubLocalPaths("https://host/home/page and src/users/list.cpp", ""), "https://host/home/page and src/users/list.cpp");
	EXPECT_EQ(ScrubLocalPaths("plain text", "/"), "plain text");
}

TEST(AgentPacketKinds, ACommitKeepsItsIdAndDateAndDropsTheAuthorAndThePeopleInItsMessage)
{
	const AgentContext context = BuildAgentContext(MakeSources(), AgentKind::Commit, TargetFor(AgentKind::Commit), AgentDepth::Small);
	ASSERT_TRUE(context.error.empty());
	EXPECT_TRUE(Has(context.markdown, "# Review commit 0123456\n"));
	EXPECT_TRUE(Has(context.markdown, "Commit: 0123456\nDate: 2026-11-10T09:00:00+01:00"));
	EXPECT_TRUE(Has(context.markdown, "fix(axis): clamp the target"));
	EXPECT_TRUE(Has(context.markdown, "Keeps it inside the limits."));
	EXPECT_FALSE(Has(context.markdown, "Signed-off-by"));
	EXPECT_FALSE(Has(context.markdown, "Co-authored-by"));
	EXPECT_FALSE(Has(context.markdown, "Jane"));
	EXPECT_FALSE(Has(context.markdown, "secret file left out"));
	EXPECT_TRUE(Has(context.markdown, "+\treturn Clamp(target);"));
}

TEST(AgentPacketKinds, SmallPrNamesTheSignatureBeforeAndLargeShowsBothSidesOfTheChangedFunction)
{
	AgentTarget target = TargetFor(AgentKind::Pr);
	const AgentContext small = BuildAgentContext(MakeSources(), AgentKind::Pr, target, AgentDepth::Small);
	ASSERT_TRUE(small.error.empty());
	EXPECT_TRUE(Has(small.markdown, "signature changed"));
	EXPECT_TRUE(Has(small.markdown, "signature before: `int Axis::Move(int target)`"));
	EXPECT_TRUE(Has(small.markdown, "+int Axis::Move(int target, int speed)"));   // the hunks stay
	EXPECT_FALSE(Has(small.markdown, "### Whole changed functions"));
	const AgentContext large = BuildAgentContext(MakeSources(), AgentKind::Pr, target, AgentDepth::Large);
	ASSERT_TRUE(large.error.empty());
	const std::size_t whole = large.markdown.find("### Whole changed functions");
	ASSERT_NE(whole, std::string::npos);
	const std::size_t before = large.markdown.find("Before (src/Axis.cpp:1-6)", whole);
	const std::size_t after = large.markdown.find("After (src/Axis.cpp:1-6)", whole);
	ASSERT_NE(before, std::string::npos);
	ASSERT_NE(after, std::string::npos);
	EXPECT_LT(before, after);
	EXPECT_TRUE(Has(large.markdown.substr(before, after - before), "return (limited * kScale);"));
	EXPECT_TRUE(Has(large.markdown.substr(after), "return (limited * speed);"));
}

TEST(AgentPacketKinds, PrCallersShowTheirCallLineAndWhetherTheChangeUpdatedIt)
{
	const AgentContext large = BuildAgentContext(MakeSources(), AgentKind::Pr, TargetFor(AgentKind::Pr), AgentDepth::Large);
	const AgentContext small = BuildAgentContext(MakeSources(), AgentKind::Pr, TargetFor(AgentKind::Pr), AgentDepth::Small);
	ASSERT_TRUE(large.error.empty());
	ASSERT_TRUE(small.error.empty());
	const std::size_t finding = large.markdown.find("Signature changed (`Axis::Move`); 2 of 3 callers not updated: `Arm::Reach` src/Drive.cpp:9, `Drive::Run` src/Drive.cpp:4. 1 could not be checked: `Axis::Home` src/Axis.cpp:20.\n");
	ASSERT_NE(finding, std::string::npos);
	EXPECT_LT(finding, large.markdown.find("- `src/Axis.cpp`\n  - `Axis::Move`"));   // the finding stands above the list
	EXPECT_FALSE(Has(small.markdown, "Signature changed (`Axis::Move`);"));   // Small has the same facts under Facts (computed)
	EXPECT_TRUE(Has(small.markdown, "- `Axis::Move`: 2 of 3 callers not updated: `Arm::Reach` src/Drive.cpp:9, `Drive::Run` src/Drive.cpp:4; not checkable: `Axis::Home` src/Axis.cpp:20.\n"));
	for (const AgentContext* context : { &large, &small })
	{
		const std::string& text = context->markdown;
		EXPECT_TRUE(Has(text, "called from `Arm::Reach` src/Drive.cpp:9 \xE2\x80\x94 not updated\n"));
		EXPECT_TRUE(Has(text, "called from `Drive::Run` src/Drive.cpp:4 \xE2\x80\x94 not updated\n"));
		EXPECT_TRUE(Has(text, "called from `Axis::Home` src/Axis.cpp:20 \xE2\x80\x94 unknown\n"));   // line 20 is past the end of the file
	}
	EXPECT_TRUE(Has(small.markdown, "      `axis.Move(5);`\n"));   // Small: the call line
	EXPECT_FALSE(Has(small.markdown, "> 4 | "));
	EXPECT_TRUE(Has(large.markdown, "      > 4 | \taxis.Move(5);\n"));   // Large: the call line and two lines each side
	EXPECT_TRUE(Has(large.markdown, "      > 9 | \taxis.Move(5);\n"));   // the index said line 8, the brace: the call is the line below it
}

TEST(AgentPacketKinds, ACallerTheChangeRewroteIsMarkedUpdatedAndTheFindingCountsOnlyTheOthers)
{
	const AgentSources sources = MakeSources();
	AgentPrInput input = *sources.prInput("", "");
	input.files.push_back({ "src/Drive.cpp", "@@ -4 +4 @@\n-\taxis.Move(5);\n+\taxis.Move(5, 2);\n", 1, 1, {} });
	const std::string text = BuildAgentPrBody(input, sources.index, AgentDepth::Large, 24000).markdown;
	EXPECT_TRUE(Has(text, "called from `Drive::Run` src/Drive.cpp:4 \xE2\x80\x94 updated in this PR\n"));
	EXPECT_TRUE(Has(text, "called from `Arm::Reach` src/Drive.cpp:9 \xE2\x80\x94 not updated\n"));   // same file, but its line was left as it was
	EXPECT_TRUE(Has(text, "Signature changed (`Axis::Move`); 1 of 3 callers not updated: `Arm::Reach` src/Drive.cpp:9. 1 could not be checked: `Axis::Home` src/Axis.cpp:20.\n"));
}

TEST(AgentPacketKinds, ACallLineThatDoesNotNameTheCalleeIsSearchedBelowItOrMarkedUnknown)
{
	AgentSources sources = MakeSources();
	const AgentPrInput input = *sources.prInput("", "");
	sources.index.callers = [](const std::string&) { return std::vector<ContextRef>{ { "Arm::Reach", "src/Drive.cpp", 8, 0.9 } }; };
	EXPECT_TRUE(Has(BuildAgentPrBody(input, sources.index, AgentDepth::Large, 24000).markdown, "called from `Arm::Reach` src/Drive.cpp:9 \xE2\x80\x94 not updated\n"));
	sources.index.callers = [](const std::string&) { return std::vector<ContextRef>{ { "Arm::Reach", "src/Drive.cpp", 10, 0.9 } }; };   // the closing brace: no call below it
	EXPECT_TRUE(Has(BuildAgentPrBody(input, sources.index, AgentDepth::Large, 24000).markdown, "called from `Arm::Reach` src/Drive.cpp:10 \xE2\x80\x94 unknown\n"));
}

TEST(AgentPacketKinds, TheSignatureFindingSaysWhenEveryCallerIsUpdatedOrThereIsNone)
{
	AgentSources sources = MakeSources();
	AgentPrInput input = *sources.prInput("", "");
	input.files.push_back({ "src/Drive.cpp", "@@ -4 +4 @@\n-\taxis.Move(5);\n+\taxis.Move(5, 2);\n", 1, 1, {} });
	sources.index.callers = [](const std::string&) { return std::vector<ContextRef>{ { "Drive::Run", "src/Drive.cpp", 4, 0.95 } }; };
	EXPECT_TRUE(Has(BuildAgentPrBody(input, sources.index, AgentDepth::Large, 24000).markdown, "Signature changed (`Axis::Move`); its only caller is updated in this PR.\n"));
	sources.index.callers = [](const std::string&) { return std::vector<ContextRef>(); };
	EXPECT_TRUE(Has(BuildAgentPrBody(input, sources.index, AgentDepth::Large, 24000).markdown, "Signature changed (`Axis::Move`); no callers found in the index, so nothing to check.\n"));
}

TEST(AgentPacketKinds, PrNamesWhatTheChangeRemovedAndWhereItIsStillReferenced)
{
	for (const AgentDepth depth : { AgentDepth::Small, AgentDepth::Large })
	{
		const AgentContext context = BuildAgentContext(MakeSources(), AgentKind::Pr, TargetFor(AgentKind::Pr), depth);
		ASSERT_TRUE(context.error.empty());
		EXPECT_TRUE(Has(context.markdown, "- `kScale` removed from `src/Axis.cpp`; still referenced in 2 places:\n  - src/Report.cpp:3 `return (value * kScale);`\n  - src/Scale.h:1 `constexpr int kScale = 2;`\n"));
		EXPECT_FALSE(Has(context.markdown, "- `limited` removed"));   // a name the change writes again is not a removed name
		EXPECT_FALSE(Has(context.markdown, "- `Move` removed"));
	}
}

TEST(AgentPacketKinds, PrSaysWhenTheRemovedNamesCouldNotBeSearchedFor)
{
	AgentSources sources = MakeSources();
	sources.index.referenceFiles = nullptr;
	const AgentContext context = BuildAgentContext(sources, AgentKind::Pr, TargetFor(AgentKind::Pr), AgentDepth::Large);
	ASSERT_TRUE(context.error.empty());
	EXPECT_FALSE(Has(context.markdown, "removed from `src/Axis.cpp`"));
	bool named = false;
	for (const std::string& line : context.notIncluded)
		named = named || (line == "where the 1 removed names are still referenced [the index gave no file list]");
	EXPECT_TRUE(named);
}

TEST(AgentPacketKinds, PrShowsTheHeaderDeclarationNextToTheSourceChangeAndFlagsOneThatWasNotUpdated)
{
	const AgentContext small = BuildAgentContext(MakeSources(), AgentKind::Pr, TargetFor(AgentKind::Pr), AgentDepth::Small);
	ASSERT_TRUE(small.error.empty());
	EXPECT_TRUE(Has(small.markdown, "    - declared in `src/Axis.h:4` `int Move(int target);` \xE2\x80\x94 not changed in this PR\n"));
	EXPECT_TRUE(Has(small.markdown, "- `Axis::Move` header declaration not updated: `src/Axis.h:4` `int Move(int target);`.\n"));
	const AgentContext largeContext = BuildAgentContext(MakeSources(), AgentKind::Pr, TargetFor(AgentKind::Pr), AgentDepth::Large);
	EXPECT_TRUE(Has(largeContext.markdown, "Declaration not updated (`Axis::Move`): `src/Axis.h:4` `int Move(int target);` is unchanged in this PR.\n"));

	// The header is part of the change: its declaration is shown as changed, with the hunk in Large, and nothing is flagged.
	const AgentSources sources = MakeSources();
	AgentPrInput input = *sources.prInput("", "");
	input.files.push_back({ "src/Axis.h", "@@ -4 +4 @@\n-\tint Move(int target);\n+\tint Move(int target, int speed);\n", 1, 1, {} });
	const std::string large = BuildAgentPrBody(input, sources.index, AgentDepth::Large, 24000).markdown;
	EXPECT_TRUE(Has(large, "    - declared in `src/Axis.h:4` `int Move(int target);` \xE2\x80\x94 changed in this PR\n      ```diff\n      @@ -4 +4 @@\n      -\tint Move(int target);\n      +\tint Move(int target, int speed);\n      ```\n"));
	EXPECT_FALSE(Has(large, "Declaration not updated"));
}

TEST(AgentPacketKinds, PrSaysHowEachReachingTestCallsTheChangedFunctionAndWhetherItsFileIsPartOfThePr)
{
	for (const AgentDepth depth : { AgentDepth::Small, AgentDepth::Large })
	{
		const AgentContext context = BuildAgentContext(MakeSources(), AgentKind::Pr, TargetFor(AgentKind::Pr), depth);
		ASSERT_TRUE(context.error.empty());
		EXPECT_TRUE(Has(context.markdown, "- `Axis_Moves` src/AxisTest.cpp:1 \xE2\x80\x94 test file not part of this PR\n  - `Axis::Move`: calls the new signature (2 arguments, src/AxisTest.cpp:4)\n"));
	}

	// A test that still passes one argument calls the signature the function had before; its file may or may not be in the change.
	AgentSources sources = MakeSources();
	const auto read = sources.index.readFile;
	sources.index.readFile = [read](const std::string& path) { return (path == "src/AxisTest.cpp" ? std::string("TEST(Axis, Moves)\n{\n\tAxis axis;\n\taxis.Move(1);\n}\n") : read(path)); };
	AgentPrInput input = *sources.prInput("", "");
	const std::string notInPr = BuildAgentPrBody(input, sources.index, AgentDepth::Small, 6000).markdown;
	EXPECT_TRUE(Has(notInPr, "- `Axis_Moves` src/AxisTest.cpp:1 \xE2\x80\x94 test file not part of this PR\n  - `Axis::Move`: calls the OLD signature (1 argument, src/AxisTest.cpp:4)\n"));
	input.files.push_back({ "src/AxisTest.cpp", "@@ -2 +2 @@\n-\tAxis axis;\n+\tAxis axis;   // fixture\n", 1, 1, {} });
	const std::string inPr = BuildAgentPrBody(input, sources.index, AgentDepth::Small, 6000).markdown;
	EXPECT_TRUE(Has(inPr, "- `Axis_Moves` src/AxisTest.cpp:1 \xE2\x80\x94 test file changed in this PR\n  - `Axis::Move`: calls the OLD signature (1 argument, src/AxisTest.cpp:4)\n"));
}

TEST(AgentPacketKinds, PrSaysWhenATestOnlyReachesTheFunctionThroughOtherCodeOrIsNotInTheIndex)
{
	AgentSources sources = MakeSources();
	const auto read = sources.index.readFile;
	sources.index.readFile = [read](const std::string& path) { return (path == "src/AxisTest.cpp" ? std::string("TEST(Axis, Moves)\n{\n\tDriveOnce();\n}\n") : read(path)); };
	AgentPrInput input = *sources.prInput("", "");
	EXPECT_TRUE(Has(BuildAgentPrBody(input, sources.index, AgentDepth::Small, 6000).markdown, "  - `Axis::Move`: reaches it through other code; the test body has no direct call\n"));
	sources.index.locate = [](const std::string&) { return std::optional<ContextSymbol>(); };
	EXPECT_TRUE(Has(BuildAgentPrBody(input, sources.index, AgentDepth::Small, 6000).markdown, "- `Axis_Moves`\n  - `Axis::Move`: the test's code is not in the index, so how it calls this function is not known\n"));
}

TEST(AgentPacketKinds, PrOpensWithAtMostTenComputedFactsInFrontOfTheNumberedSections)
{
	for (const AgentDepth depth : { AgentDepth::Small, AgentDepth::Large })
	{
		SCOPED_TRACE(AgentDepthName(depth));
		const AgentContext context = BuildAgentContext(MakeSources(), AgentKind::Pr, TargetFor(AgentKind::Pr), depth);
		ASSERT_TRUE(context.error.empty());
		const std::string& text = context.markdown;
		const std::size_t facts = text.find("\n## Facts (computed)\n\n");
		const std::size_t contents = text.find("\n## Contents\n");
		ASSERT_NE(facts, std::string::npos);
		ASSERT_NE(contents, std::string::npos);
		EXPECT_LT(text.find("\n## Answer format\n"), facts);
		EXPECT_LT(facts, contents);
		EXPECT_LT(contents, text.find("\n## C1 Story\n"));   // the numbered sections keep their numbers; Facts is not one of them
		EXPECT_FALSE(Has(text, "- C1 Facts"));
		int lines = 0;
		for (std::size_t at = text.find("\n- ", facts); at != std::string::npos && at < contents; at = text.find("\n- ", at + 1))
			++lines;
		EXPECT_GE(lines, 5);
		EXPECT_LE(lines, 10);
		EXPECT_TRUE(Has(text, "- 1 file read, 1 secret by name not read; 1 changed function (0 new, 1 with a changed signature).\n"));
		EXPECT_TRUE(Has(text, "- `Axis::Move` signature changed, src/Axis.cpp:1: `int Axis::Move(int target)` \xE2\x86\x92 `int Axis::Move(int target, int speed)`.\n"));
		EXPECT_TRUE(Has(text, "- `Axis::Move`: 2 of 3 callers not updated: `Arm::Reach` src/Drive.cpp:9, `Drive::Run` src/Drive.cpp:4; not checkable: `Axis::Home` src/Axis.cpp:20.\n"));
		EXPECT_TRUE(Has(text, "- `Axis::Move` header declaration not updated: `src/Axis.h:4` `int Move(int target);`.\n"));
		EXPECT_TRUE(Has(text, "- `kScale` removed from `src/Axis.cpp` but still referenced at src/Report.cpp:3, src/Scale.h:1.\n"));
		EXPECT_TRUE(Has(text, "- Test `Axis_Moves` src/AxisTest.cpp:1 \xE2\x80\x94 `Axis::Move`: calls the new signature (2 arguments, src/AxisTest.cpp:4); its file is not part of this PR.\n"));
		EXPECT_EQ(context.tokens, EstimateTokens(text));   // the size line counts the facts too
	}
}

TEST(AgentPacketKinds, SmallKeepsTheFactsTheStoryAndTheDiffAndDropsTheWholeFunctionDumps)
{
	const AgentContext small = BuildAgentContext(MakeSources(), AgentKind::Pr, TargetFor(AgentKind::Pr), AgentDepth::Small);
	ASSERT_TRUE(small.error.empty());
	for (const char* kept : { "## Facts (computed)", "## C1 Story", "## C6 Diff", "In `Axis::Move`:", "## Answer format" })
		EXPECT_TRUE(Has(small.markdown, kept)) << kept;
	for (const char* dropped : { "### Whole changed functions", "### Callee bodies", "### Whole changed files", "```cpp\n  " })
		EXPECT_FALSE(Has(small.markdown, dropped)) << dropped;
	EXPECT_FALSE(Has(small.markdown, "Signature changed (`Axis::Move`);"));   // the same lines are under Facts
}

TEST(AgentPacketKinds, PrGapsLinesNameWhatThePacketLeftOutAndLeaveTheRestToTheAgent)
{
	const std::string other = "Other gaps: what else you needed that is not named above, at most 3 lines, or \"none\".\n";
	const AgentContext large = BuildAgentContext(MakeSources(), AgentKind::Pr, TargetFor(AgentKind::Pr), AgentDepth::Large);
	ASSERT_TRUE(large.error.empty());
	EXPECT_TRUE(Has(large.markdown, "Gaps (left out by this packet): the content of `.env` [secret file by name, never read].\n" + other));
	const AgentContext small = BuildAgentContext(MakeSources(), AgentKind::Pr, TargetFor(AgentKind::Pr), AgentDepth::Small);
	EXPECT_TRUE(Has(small.markdown, "Gaps (left out by this packet): the content of `.env` [secret file by name, never read]; whole changed functions and callee bodies [Small].\n" + other));
	// Everything the budget cut is in the Gaps line with its reason, the same words as under Not included.
	const AgentContext tight = BuildAgentContext(MakeSources(), AgentKind::Pr, TargetFor(AgentKind::Pr), AgentDepth::Large, 1);
	ASSERT_TRUE(tight.error.empty());
	ASSERT_FALSE(tight.notIncluded.empty());
	const std::size_t gaps = tight.markdown.find("Gaps (left out by this packet): ");
	ASSERT_NE(gaps, std::string::npos);
	const std::string gapsLine = tight.markdown.substr(gaps, tight.markdown.find('\n', gaps) - gaps);
	for (const std::string& line : tight.notIncluded)
		EXPECT_TRUE(Has(gapsLine, line)) << line;
	// A test-writing packet says it the same way; a packet made elsewhere (no input) keeps the general line.
	AgentTarget testTarget = TargetFor(AgentKind::Pr);
	testTarget.goal = AgentGoal::Test;
	EXPECT_TRUE(Has(BuildAgentContext(MakeSources(), AgentKind::Pr, testTarget, AgentDepth::Large).markdown, "Gaps (left out by this packet): "));
	AgentSources made = MakeSources();
	made.prInput = nullptr;
	made.prPacket = [](AgentDepth) { return std::string("## C1 Story\n\ntext\n"); };
	const AgentContext elsewhere = BuildAgentContext(made, AgentKind::Pr, TargetFor(AgentKind::Pr), AgentDepth::Large);
	ASSERT_TRUE(elsewhere.error.empty());
	EXPECT_TRUE(Has(elsewhere.markdown, "Gaps: what this packet did not contain that you needed, at most 3 lines, or \"none\".\n"));
	EXPECT_FALSE(Has(elsewhere.markdown, "Other gaps:"));
}

TEST(AgentPacketKinds, ACalleeBodyIsShownOnlyWhenItIsTheCalleesOwnBody)
{
	// The index line of Scale::Apply points at `struct Scale`: the label "callee Scale::Apply" must not carry that struct body, and the packet
	// says so, naming what the index pointed at.
	const AgentContext large = BuildAgentContext(MakeSources(), AgentKind::Pr, TargetFor(AgentKind::Pr), AgentDepth::Large);
	ASSERT_TRUE(large.error.empty());
	EXPECT_FALSE(Has(large.markdown, "`Scale::Apply` src/Types.h"));
	EXPECT_TRUE(Has(large.markdown, "#### callee Scale::Apply \xE2\x80\x94 src/Types.h:1\n\nBody not resolved: the index points at `struct Scale` (src/Types.h:1), which is not a function named `Apply`.\n"));
	EXPECT_FALSE(Has(large.markdown, "struct Scale\n{"));
	// A callee whose line is its own function keeps its body.
	EXPECT_TRUE(Has(large.markdown, "`Clamp` src/Clamp.cpp"));
}

TEST(AgentPacketKinds, TheHeaderNamesTheModuleTheProjectAndTheBuildTarget)
{
	// No project index: the module is the top folder of the changed files, nothing is said about a project or target.
	for (const AgentKind kind : { AgentKind::Symbol, AgentKind::Selection, AgentKind::Finding, AgentKind::Commit, AgentKind::Conflict, AgentKind::Pr })
	{
		SCOPED_TRACE(Describe(kind, AgentDepth::Small));
		const AgentContext plain = BuildAgentContext(MakeSources(), kind, TargetFor(kind), AgentDepth::Small);
		ASSERT_TRUE(plain.error.empty()) << plain.error;
		EXPECT_TRUE(Has(plain.markdown, "\nWhere: module `src`\n")) << plain.markdown.substr(0, 600);
		EXPECT_FALSE(Has(plain.markdown, "build target"));
	}
	AgentSources sources = MakeSources();
	sources.placeOf = [](const std::string& relPath) -> AgentPlace
	{
		return (relPath == "src/Axis.cpp" ? AgentPlace{ "motion", "Motion.vcxproj", "Motion" } : AgentPlace());
	};
	const AgentContext known = BuildAgentContext(sources, AgentKind::Pr, TargetFor(AgentKind::Pr), AgentDepth::Small);
	ASSERT_TRUE(known.error.empty());
	EXPECT_TRUE(Has(known.markdown, "\nWhere: module `motion`")) << known.markdown.substr(0, 600);
	EXPECT_TRUE(Has(known.markdown, "project `Motion.vcxproj` \xC2\xB7 build target `Motion`"));
	// The header sits between the Repository line and the Size line, in the same paragraph.
	EXPECT_LT(known.markdown.find("Repository: "), known.markdown.find("\nWhere: "));
	EXPECT_LT(known.markdown.find("\nWhere: "), known.markdown.find("\nSize: "));
}

TEST(AgentPacketKinds, ThePlaceLineNeverNamesASecretFileAndCutsALongList)
{
	AgentSources sources = MakeSources();
	EXPECT_EQ(AgentPlaceLine(sources, { ".env" }), "");
	EXPECT_EQ(AgentPlaceLine(sources, {}), "");
	EXPECT_EQ(AgentPlaceLine(sources, { "README.md" }), "Where: module `(repository root)`");
	EXPECT_EQ(AgentPlaceLine(sources, { "a/x.cpp", "b/y.cpp", "c/z.cpp", "d/w.cpp", "a/again.cpp" }), "Where: module `a`, `b`, `c` and 1 more");
}

TEST(AgentPacketKinds, ALargePrNamesTheBothSidesThatDoNotFitTheBudget)
{
	AgentSources sources = MakeSources();
	const auto inner = sources.prInput;
	sources.prInput = [inner](const std::string& branch, const std::string& notes)
	{
		std::optional<AgentPrInput> input = inner(branch, notes);
		// Three more changed functions with long bodies, so the whole functions cannot all fit a small budget.
		for (int function = 0; function < 3; ++function)
		{
			const std::string path = "src/Big" + std::to_string(function) + ".cpp";
			input->files.push_back({ path, "@@ -1,1 +1,2 @@\n void Big()\n+{\n", 1, 0, { { "Big" + std::to_string(function), path, 1, 123, false, false } } });
		}
		return input;
	};
	const std::string big = [&] { std::string body = "void Big()\n{\n"; for (int line = 0; line < 120; ++line) body += "\tStep(" + std::to_string(line) + ");\n"; return body + "}\n"; }();
	const auto read = sources.index.readFile;
	sources.index.readFile = [read, big](const std::string& path) { return (path.rfind("src/Big", 0) == 0 ? big : read(path)); };
	const AgentContext tight = BuildAgentContext(sources, AgentKind::Pr, TargetFor(AgentKind::Pr), AgentDepth::Large, 2500);
	ASSERT_TRUE(tight.error.empty());
	bool named = false;
	for (const std::string& line : tight.notIncluded)
		named = named || (Has(line, "before and after of Big") && Has(line, "[budget]"));
	EXPECT_TRUE(named) << tight.markdown.substr(tight.markdown.find("## Not included (budget)"));
}

TEST(AgentPacketKinds, LargePrPacketHoldsTheWholeChangedFileAndSmallDoesNot)
{
	const AgentSources sources = MakeSources();
	const std::string small = BuildAgentContext(sources, AgentKind::Pr, TargetFor(AgentKind::Pr), AgentDepth::Small).markdown;
	const std::string large = BuildAgentContext(sources, AgentKind::Pr, TargetFor(AgentKind::Pr), AgentDepth::Large).markdown;
	EXPECT_EQ(small.find("Whole changed files"), std::string::npos);
	EXPECT_NE(large.find("### Whole changed files (after the change)"), std::string::npos);
	EXPECT_NE(large.find("int limited = Clamp(target);"), std::string::npos);
}

TEST(AgentPacketKinds, PrPacketNamesWhatTheChangedFilesIncludeAndWhoIncludesThem)
{
	AgentSources sources = MakeSources();
	sources.index.includesOf = [](const std::string& relPath) { return (relPath == "src/Axis.cpp" ? std::vector<std::string>{ "src/Axis.h", "secrets/api.key" } : std::vector<std::string>()); };
	sources.index.includedBy = [](const std::string& relPath) { return (relPath == "src/Axis.cpp" ? std::vector<std::string>{ "src/Main.cpp" } : std::vector<std::string>()); };
	const std::string text = BuildAgentContext(sources, AgentKind::Pr, TargetFor(AgentKind::Pr), AgentDepth::Small).markdown;
	EXPECT_NE(text.find("includes: `src/Axis.h`"), std::string::npos);
	EXPECT_NE(text.find("included by: `src/Main.cpp`"), std::string::npos);
	EXPECT_EQ(text.find("api.key"), std::string::npos);
}

TEST(AgentPacketKinds, TestGoalAsksForTestsAndNamesTheChangedFunctionsNoTestReaches)
{
	AgentSources sources = MakeSources();
	sources.index.testsReaching = [](const std::string&) { return std::vector<std::string>(); };
	AgentTarget target = TargetFor(AgentKind::Pr);
	target.goal = AgentGoal::Test;
	const std::string testing = BuildAgentContext(sources, AgentKind::Pr, target, AgentDepth::Small).markdown;
	const std::string reviewing = BuildAgentContext(sources, AgentKind::Pr, TargetFor(AgentKind::Pr), AgentDepth::Small).markdown;
	EXPECT_NE(testing.find("Goal: Write the tests this change is missing"), std::string::npos);
	EXPECT_NE(testing.find("Missing tests per changed function"), std::string::npos);
	EXPECT_NE(testing.find("no test reaches it"), std::string::npos);
	EXPECT_NE(testing.find("Suggested test cases"), std::string::npos);
	EXPECT_NE(testing.find("Missing tests, one per line"), std::string::npos);
	EXPECT_EQ(reviewing.find("Suggested test cases"), std::string::npos);
	EXPECT_NE(reviewing.find("Verdict only on what is shown"), std::string::npos);
}

TEST(AgentPacketKinds, PrWithoutAStoryHasNoStoryCheckNoStorySectionAndSaysSoOnce)
{
	AgentSources sources = MakeSources();
	const auto inner = sources.prInput;
	sources.prInput = [inner](const std::string& branch, const std::string& notes)
	{
		std::optional<AgentPrInput> input = inner(branch, notes);
		if (input)
			input->story = AgentPrStory();
		return input;
	};
	const std::string text = BuildAgentContext(sources, AgentKind::Pr, TargetFor(AgentKind::Pr), AgentDepth::Large).markdown;
	EXPECT_EQ(text.find("Story check"), std::string::npos);
	EXPECT_EQ(text.find(" Story\n"), std::string::npos);
	const std::size_t first = text.find("No story linked");
	ASSERT_NE(first, std::string::npos);
	EXPECT_EQ(text.find("No story linked", first + 1), std::string::npos);
}

TEST(AgentPacketKinds, FindingPacketHoldsTheWholeEnclosingFunction)
{
	const std::string text = BuildAgentContext(MakeSources(), AgentKind::Finding, TargetFor(AgentKind::Finding), AgentDepth::Small).markdown;
	EXPECT_NE(text.find("In `Axis::Move`"), std::string::npos);
	EXPECT_NE(text.find("return (limited * speed);"), std::string::npos);
}

TEST(AgentPacketKinds, StableOrderPutsTheMostConfidentFirstThenNameFileAndLine)
{
	ContextIndex index = MakeSources(true).index;
	const ContextIndex stable = StableOrder(index);
	const std::vector<ContextRef> callers = stable.callers("Axis::Move");
	ASSERT_EQ(callers.size(), 3u);
	EXPECT_EQ(callers[0].name, "Drive::Run");
	EXPECT_EQ(callers[1].name, "Arm::Reach");
	EXPECT_EQ(callers[2].name, "Axis::Home");
	EXPECT_EQ(stable.callees("Axis::Move").front().name, "Clamp");
}

TEST(AgentPacketKinds, TheBudgetIsKeptByEveryKind)
{
	// Measures what the packet really weighs against what was asked for. A long story, rules, checks and notes in a pull request, and a
	// commit of many long patches, must still fit the Small budget of 6000 tokens, with the envelope and the contents counted.
	AgentSources sources = MakeSources();
	const std::string longText = [] { std::string text; for (int line = 0; line < 3000; ++line) text += "- line " + std::to_string(line) + " of a long text that nobody can read in one go\n"; return text; }();
	const auto inner = sources.prInput;
	sources.prInput = [inner, longText](const std::string& branch, const std::string&)
	{
		std::optional<AgentPrInput> input = inner(branch, longText);
		input->rules = longText;
		input->checks = longText;
		input->analysers = longText;
		input->story.description = longText;
		input->story.acceptance = longText;
		input->description = longText;
		return input;
	};
	sources.commit = [](const std::string&) -> std::optional<AgentCommit>
	{
		AgentCommit commit;
		commit.hash = "0123456789abcdef0123456789abcdef01234567";
		commit.subject = "feat(axis): many files";
		for (int file = 0; file < 40; ++file)
		{
			AgentCommitFile entry;
			entry.path = "src/File" + std::to_string(file) + ".cpp";
			entry.patch = "diff --git a/" + entry.path + " b/" + entry.path + "\n@@ -1,300 +1,300 @@\n";
			for (int line = 0; line < 300; ++line)
				entry.patch += "+\tStatement" + std::to_string(line) + "();\n";
			entry.added = 300;
			commit.files.push_back(entry);
		}
		return commit;
	};
	for (const AgentKind kind : { AgentKind::Pr, AgentKind::Commit })
		for (const AgentDepth depth : { AgentDepth::Small, AgentDepth::Large })
		{
			SCOPED_TRACE(Describe(kind, depth));
			const AgentContext context = BuildAgentContext(sources, kind, TargetFor(kind), depth);
			ASSERT_TRUE(context.error.empty());
			EXPECT_LE(context.tokens, context.budgetTokens) << "weighs " << context.tokens << " tokens, budget " << context.budgetTokens;
		}
}

TEST(AgentPacketKinds, AHandoffHasTheSameShapeNoSecretAndNoPath)
{
	AgentHandoffInput input;
	input.heading = "Context from RedSquirrel";
	input.task = "use the items below.";
	input.session = "Axis work";
	input.items = { { "Axis::Move", "password = \"hunter2hunter2\"\nsee C:\\Users\\jane\\x.cpp" }, { "Clamp", "int Clamp(int value);" } };
	const std::string text = AgentHandoffMarkdown(input);
	EXPECT_EQ(text.rfind("# Context from RedSquirrel\n\nTask: use the items below.\nSession: Axis work\nSize: 2 items, \xE2\x89\x88", 0), 0u);
	EXPECT_TRUE(Has(text, "## Contents\n\n- Axis::Move\n- Clamp\n\n## Axis::Move\n\n"));
	EXPECT_FALSE(Has(text, "Not included (budget)"));   // nothing cut: no heading
	EXPECT_TRUE(Has(text, "## Clamp\n\nint Clamp(int value);"));
	EXPECT_FALSE(Has(text, "hunter2hunter2"));
	EXPECT_FALSE(Has(text, "C:\\Users\\jane"));
	input.notIncluded = { "the last 300 characters [Small]" };
	input.items.resize(1);
	input.session.clear();
	const std::string cut = AgentHandoffMarkdown(input);
	EXPECT_TRUE(Has(cut, "Size: 1 item, "));
	EXPECT_TRUE(Has(cut, "## Not included (budget)\n\n- the last 300 characters [Small]\n"));
	EXPECT_FALSE(Has(cut, "Session:"));
}

TEST(AgentPacketKinds, DemoWorldPacketsFromTheRealIndexHaveTheChangedFunctionItsCallersAndCalleesAndNoPath)
{
	const std::filesystem::path folder = std::filesystem::temp_directory_path() / "redsquirrel_agent_kinds";
	std::filesystem::remove_all(folder);
	std::filesystem::create_directories(folder);
	std::filesystem::copy(REDSQUIRREL_WORLD_SRC, folder / "repo", std::filesystem::copy_options::recursive);
	std::ofstream(folder / "repo" / ".env", std::ios::binary) << "API_KEY=" << kSecretValue << "\n";

	CoreSettings settings;
	settings.storage.databaseFile = folder / "redsquirrel.db";
	RSCore& core = RSCore::Instance();
	core.Start(settings);
	const RepositoryRecord repository = core.Repositories().Upsert("world", ToUtf8(folder / "repo"));
	const IndexRun run = IndexPipeline(core.IndexingStores(), core.Settings().index).Run(repository, { true, 0 }, nullptr);
	ASSERT_EQ(run.status, IndexStatus::Completed);

	PrContextSources contextSources{ core.GetDatabase(), repository.id, folder / "repo", core.Settings().retrieval.minEdgeConfidence, nullptr, std::filesystem::path() };
	const AgentSources sources = MakeAgentSources(contextSources, folder / "userdata", nullptr);
	EXPECT_EQ(sources.rootPath, ToUtf8(folder / "repo"));

	AgentTarget symbol;
	symbol.key = "symbol:mach::AxisController::MoveTo";
	const AgentContext small = BuildAgentContext(sources, AgentKind::Symbol, symbol, AgentDepth::Small);
	const AgentContext large = BuildAgentContext(sources, AgentKind::Symbol, symbol, AgentDepth::Large);
	ASSERT_TRUE(small.error.empty()) << small.error;
	ASSERT_TRUE(large.error.empty()) << large.error;
	EXPECT_TRUE(Has(small.markdown, "# Explain "));
	EXPECT_TRUE(Has(small.markdown, "MoveAllTo"));          // a caller
	EXPECT_TRUE(Has(small.markdown, "Contains"));           // a callee
	EXPECT_TRUE(Has(small.markdown, "Small leaves out on purpose"));
	EXPECT_TRUE(Has(large.markdown, "MoveAllTo"));
	EXPECT_TRUE(Has(large.markdown, "Contains"));
	EXPECT_TRUE(Has(large.markdown, "RefusesMoveBeforeHoming") || Has(large.markdown, "ReachesTarget"));   // a test that reaches it
	EXPECT_GT(large.tokens, small.tokens);
	EXPECT_LE(small.tokens, small.budgetTokens);
	EXPECT_LE(large.tokens, large.budgetTokens);
	EXPECT_EQ(small.markdown, BuildAgentContext(sources, AgentKind::Symbol, symbol, AgentDepth::Small).markdown);

	const std::optional<ContextFunction> function = sources.findFunction("mach::AxisController::MoveTo");
	ASSERT_TRUE(function.has_value());
	AgentTarget selection;
	selection.relPath = function->relPath;
	selection.firstLine = function->start;
	selection.lastLine = (std::min)(function->end, function->start + 2);
	const AgentContext picked = BuildAgentContext(sources, AgentKind::Selection, selection, AgentDepth::Large);
	ASSERT_TRUE(picked.error.empty()) << picked.error;
	EXPECT_TRUE(Has(picked.markdown, "# Explain lines "));
	EXPECT_TRUE(Has(picked.markdown, "MoveTo"));

	AgentTarget secret;
	secret.relPath = ".env";
	secret.firstLine = 1;
	secret.lastLine = 1;
	const AgentContext refused = BuildAgentContext(sources, AgentKind::Selection, secret, AgentDepth::Small);
	EXPECT_FALSE(refused.error.empty());
	EXPECT_FALSE(Has(refused.markdown, kSecretValue));

	for (const AgentContext* context : { &small, &large, &picked })
	{
		EXPECT_FALSE(Has(context->markdown, ToUtf8(folder)));
		EXPECT_FALSE(Has(context->markdown, ToUtf8(std::filesystem::temp_directory_path())));
		EXPECT_FALSE(Has(context->markdown, kSecretValue));
	}
	core.Stop();
	std::filesystem::remove_all(folder);
}

TEST(AgentPacketKinds, PrPacketOutlinesChangedFilesWithNamesWhenSmallAndSignaturesWhenLarge)
{
	AgentSources sources = MakeSources();
	sources.index.outline = [](const std::string& relPath)
	{
		return (relPath == "src/Axis.cpp" ? std::vector<ContextOutlineEntry>{ { "method", "Axis::Move", "void Axis::Move(double target)", 1, 0 } } : std::vector<ContextOutlineEntry>());
	};
	const std::string small = BuildAgentContext(sources, AgentKind::Pr, TargetFor(AgentKind::Pr), AgentDepth::Small).markdown;
	const std::string large = BuildAgentContext(sources, AgentKind::Pr, TargetFor(AgentKind::Pr), AgentDepth::Large).markdown;
	EXPECT_NE(small.find("File outlines"), std::string::npos);
	EXPECT_NE(small.find("method `Axis::Move` :1"), std::string::npos);
	EXPECT_EQ(small.find("void Axis::Move(double target)"), std::string::npos);
	EXPECT_NE(large.find("method `void Axis::Move(double target)` :1"), std::string::npos);
}

TEST(AgentPacketKinds, ThePacketReadsOnlyIndexedFilesInsideTheRepositoryNeverGitSecretsOrLinksOutOfIt)
{
	namespace fs = std::filesystem;
	const fs::path folder = fs::temp_directory_path() / "redsquirrel_agent_readable";
	fs::remove_all(folder);
	fs::create_directories(folder / "repo" / "src");
	fs::create_directories(folder / "repo" / ".git");
	fs::create_directories(folder / "outside");
	const auto write = [&](const fs::path& file, const std::string& text) { std::ofstream(file, std::ios::binary) << text; };
	write(folder / "repo" / "src" / "Axis.cpp", "void Axis::Move() {}\n");
	write(folder / "repo" / "src" / "a..b.h", "int AB();\n");
	write(folder / "repo" / "src" / "unindexed.cpp", "int Never();\n");
	write(folder / "repo" / ".git" / "config", "[remote \"origin\"]\n\turl = https://user:tok3n@example.org/x.git\n");
	write(folder / "repo" / ".env", "API_KEY=abcdef0123456789abcdef\n");
	write(folder / "outside" / "secret.txt", "outside the repository\n");
	bool linked = true;
	try
	{
		fs::create_symlink(folder / "outside" / "secret.txt", folder / "repo" / "src" / "link.txt");
		fs::create_directory_symlink(folder / "outside", folder / "repo" / "src" / "linkdir");
		fs::create_directory_symlink(folder / "repo" / ".git", folder / "repo" / "src" / "gitlink");
	}
	catch (const fs::filesystem_error&)
	{
		linked = false;   // no right to make links here: the lexical cases below still run
	}

	Database database(folder / "readable.db");
	ApplyMigrations(database.ForThisThread());
	Connection& connection = database.ForThisThread();
	connection.Execute("INSERT INTO repositories(id, name, root_path, created_at) VALUES ('r1', 'demo', '" + ToUtf8(folder / "repo") + "', 't')");
	int number = 0;
	for (const char* indexed : { "src/Axis.cpp", "src/a..b.h", ".git/config", ".env", "src/link.txt", "src/linkdir/secret.txt", "src/gitlink/config" })
	{
		Statement insert = connection.Prepare("INSERT INTO files(id, repo_id, rel_path, language, size_bytes, sha256, mtime_ns) VALUES (?1, 'r1', ?2, 'cpp', 0, '', 0)");
		insert.Bind(1, "f" + std::to_string(number++)).Bind(2, std::string(indexed));
		insert.Step();   // the index took all of these, so only the path rules keep some of them out
	}

	PrContextSources contextSources{ database, "r1", folder / "repo", 0.4, nullptr, fs::path() };
	const AgentSources sources = MakeAgentSources(contextSources, folder / "userdata", nullptr);
	const auto read = [&](const std::string& relPath) { return sources.index.readFile(relPath); };
	EXPECT_EQ(read("src/Axis.cpp"), "void Axis::Move() {}\n");
	EXPECT_EQ(read("src/a..b.h"), "int AB();\n") << "a name with two dots is not a parent folder";
	EXPECT_EQ(read("src/unindexed.cpp"), "") << "a file the index never took";
	EXPECT_EQ(read(".git/config"), "");
	EXPECT_EQ(read(".GIT/config"), "");
	EXPECT_EQ(read(".env"), "");
	EXPECT_EQ(read("../outside/secret.txt"), "");
	EXPECT_EQ(read("src/../src/Axis.cpp"), "");
	EXPECT_EQ(read((folder / "repo" / "src" / "Axis.cpp").generic_string()), "") << "an absolute path";
	EXPECT_EQ(read(""), "");
	if (linked)
	{
		EXPECT_EQ(read("src/link.txt"), "") << "a link to a file outside the repository";
		EXPECT_EQ(read("src/linkdir/secret.txt"), "") << "a link to a folder outside the repository";
		EXPECT_EQ(read("src/gitlink/config"), "") << "a link into .git";
	}
	std::error_code cleanupFailed;   // the index database may still be closing on Windows: cleanup is best effort
	fs::remove_all(folder, cleanupFailed);
}

// ---- Goldens, for the owner to review -------------------------------------------------------------------------------------------
TEST(AgentPacketKinds, GoldenSymbolSmall)
{
	ExpectGolden("agent_symbol_small", BuildAgentContext(MakeSources(), AgentKind::Symbol, TargetFor(AgentKind::Symbol), AgentDepth::Small).markdown);
}

TEST(AgentPacketKinds, GoldenPrLarge)
{
	ExpectGolden("agent_pr_large", BuildAgentContext(MakeSources(), AgentKind::Pr, TargetFor(AgentKind::Pr), AgentDepth::Large).markdown);
}

TEST(AgentPacketKinds, GoldenCommitSmall)
{
	ExpectGolden("agent_commit_small", BuildAgentContext(MakeSources(), AgentKind::Commit, TargetFor(AgentKind::Commit), AgentDepth::Small).markdown);
}

TEST(AgentPacketKinds, GoldenFindingSmall)
{
	ExpectGolden("agent_finding_small", BuildAgentContext(MakeSources(), AgentKind::Finding, TargetFor(AgentKind::Finding), AgentDepth::Small).markdown);
}

TEST(AgentPacketKinds, GoldenConflictLarge)
{
	ExpectGolden("agent_conflict_large", BuildAgentContext(MakeSources(), AgentKind::Conflict, TargetFor(AgentKind::Conflict), AgentDepth::Large).markdown);
}

TEST(AgentPacketKinds, TheReportLimitIsSmallerOutsideTheUi)
{
	const CommandCaller ui{ "ui", CommandTier::Approve, {}, {} };
	const CommandCaller mcp{ "mcp:claude", CommandTier::Navigate, {}, {} };
	const CommandCaller script{ "rs", CommandTier::Change, {}, {} };
	EXPECT_EQ(AgentMostReportCharacters(&ui), 64u * 1024 * 1024);
	EXPECT_EQ(AgentMostReportCharacters(nullptr), 64u * 1024 * 1024);
	EXPECT_EQ(AgentMostReportCharacters(&mcp), 16u * 1024 * 1024);
	EXPECT_EQ(AgentMostReportCharacters(&script), 16u * 1024 * 1024);
	EXPECT_GE(AgentMostReportCharacters(&mcp), 15u * 1024 * 1024);   // the biggest real whole-repository report still fits
}

// Parser fuzz and property tests. Every reader of text that comes from outside (a flow file, a SARIF log, git's porcelain
// output, Azure DevOps JSON, a diff) is fed (a) its real sample cut off at many places, (b) the sample with random bytes
// changed (fixed seed, so a failure repeats), (c) deep nesting and huge sizes. What must hold: no crash, nothing thrown
// out of the public API, the call ends within a time bound, and a refusal comes with a readable error.
#include <gtest/gtest.h>

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <functional>
#include <random>
#include <sstream>
#include <string>
#include <vector>

#include "RedSquirrelAdo.h"
#include "RedSquirrelAgentNodes.h"
#include "RedSquirrelFlowGraph.h"
#include "RedSquirrelFlowXml.h"
#include "RedSquirrelGitStatus.h"
#include "RedSquirrelGitWorkspace.h"
#include "RedSquirrelPrCheck.h"
#include "RedSquirrelSarif.h"

using namespace redsquirrel;
using namespace redsquirrel::ado;

namespace
{
	using Clock = std::chrono::steady_clock;

	constexpr unsigned kSeed = 20261115u;
	constexpr int kFlipCases = 500;
	constexpr int kTruncationCases = 200;
	constexpr double kCaseSeconds = 2.0;    // one parse of a small mutated sample
	constexpr double kHugeSeconds = 20.0;   // one parse of a multi-megabyte or very deep input

	// What the tests collect: the first problems with the case that caused them, so a failure can be replayed.
	struct Problems
	{
		std::vector<std::string> lines;
		int cases = 0;
		void Add(const std::string& line)
		{
			if (lines.size() < 12)
				lines.push_back(line);
		}
		void Expect(const char* group) const
		{
			std::string all;
			for (const std::string& line : lines)
				all += "\n  " + line;
			EXPECT_GT(cases, 0) << group << ": nothing was tried";
			EXPECT_TRUE(lines.empty()) << group << ": problems in " << cases << " cases, first ones:" << all;
		}
	};

	// A refusal the person can read: not empty, short, no control characters.
	bool Readable(const std::string& text)
	{
		if (text.empty() || text.size() > 600)
			return false;
		return std::all_of(text.begin(), text.end(), [](char letter)
		{
			const unsigned char byte = static_cast<unsigned char>(letter);
			return (byte >= 0x20 || byte == '\n' || byte == '\t');
		});
	}

	std::string Describe(const std::string& text)
	{
		std::string shown = text.substr(0, 60);
		for (char& letter : shown)
			if (static_cast<unsigned char>(letter) < 0x20)
				letter = '?';
		return ("\"" + shown + "\"" + (text.size() > 60 ? "..." : "") + " (" + std::to_string(text.size()) + " bytes)");
	}

	// Runs one parse: a throw or a slow call is a problem. Gives the seconds it took.
	void RunCase(Problems& problems, const std::string& label, double limitSeconds, const std::function<void()>& parse)
	{
		++problems.cases;
		const auto started = Clock::now();
		try
		{
			parse();
		}
		catch (const std::exception& problem)
		{
			problems.Add(label + ": threw " + problem.what());
			return;
		}
		catch (...)
		{
			problems.Add(label + ": threw something that is not an exception");
			return;
		}
		const double seconds = std::chrono::duration<double>(Clock::now() - started).count();
		if (seconds > limitSeconds)
			problems.Add(label + ": took " + std::to_string(seconds) + " s (limit " + std::to_string(limitSeconds) + " s)");
	}

	// Where to cut: evenly spread, plus the first few and the last few bytes.
	std::vector<std::size_t> CutPoints(std::size_t size, int most)
	{
		std::vector<std::size_t> cuts;
		const std::size_t step = (std::max<std::size_t>)(1, size / static_cast<std::size_t>(most));
		for (std::size_t at = 0; at < size; at += step)
			cuts.push_back(at);
		for (std::size_t at = 0; at < 4 && at < size; ++at)
			cuts.push_back(at);
		for (std::size_t back = 1; back <= 4 && back <= size; ++back)
			cuts.push_back(size - back);
		std::sort(cuts.begin(), cuts.end());
		cuts.erase(std::unique(cuts.begin(), cuts.end()), cuts.end());
		return cuts;
	}

	// Some bytes changed: half of the new bytes are the ones a parser cares about.
	std::string Flipped(const std::string& sample, std::mt19937& random)
	{
		static const std::string structural = std::string("<>\"'{}[]&/=:,\\\n\t -", 18) + std::string(1, '\0');
		std::string text = sample;
		if (text.empty())
			return text;
		const int changes = 1 + static_cast<int>(random() % 8);
		for (int change = 0; change < changes; ++change)
		{
			const std::size_t at = random() % text.size();
			text[at] = (random() % 2 == 0) ? structural[random() % structural.size()] : static_cast<char>(random() % 256);
		}
		if (random() % 8 == 0)   // now and then a piece goes missing or doubles
		{
			const std::size_t at = random() % text.size();
			const std::size_t length = (std::min)(text.size() - at, static_cast<std::size_t>(1 + random() % 40));
			if (random() % 2 == 0)
				text.erase(at, length);
			else
				text.insert(at, text.substr(at, length));
		}
		return text;
	}

	std::string ReadFile(const std::filesystem::path& file)
	{
		std::ifstream stream(file, std::ios::binary);
		std::ostringstream text;
		text << stream.rdbuf();
		return text.str();
	}

	// The end of the real content: a cut at or after it only drops white space, so the sample is still whole.
	std::size_t ContentEnd(const std::string& sample)
	{
		const std::size_t last = sample.find_last_not_of(" \t\r\n");
		return (last == std::string::npos ? 0 : last + 1);
	}

	std::string Repeat(const std::string& piece, std::size_t times)
	{
		std::string text;
		text.reserve(piece.size() * times);
		for (std::size_t count = 0; count < times; ++count)
			text += piece;
		return text;
	}

	// ---- samples ----------------------------------------------------------------------------------------------

	const FlowRegistry& Nodes()
	{
		static const FlowRegistry registry = []
		{
			FlowRegistry made;
			RegisterAgentNodes(made);
			return made;
		}();
		return registry;
	}

	std::filesystem::path SourceFolder()
	{
		return (std::filesystem::path(__FILE__).parent_path().parent_path());
	}

	std::string FlowV1Sample()
	{
		return ReadFile(SourceFolder() / "Flow" / "Presets" / "pr" / "pr-api-break-small.xml");
	}

	// The same flow as schema 2, written by the product.
	std::string FlowV2Sample()
	{
		const LoadedFlow loaded = FlowFromXml(Nodes(), FlowV1Sample());
		return (loaded.flow != nullptr ? FlowToXml(*loaded.flow) : std::string());
	}

	const char* const kSarifSample = R"json({
  "version": "2.1.0",
  "runs": [{
    "tool": { "driver": { "name": "Cppcheck", "version": "2.13",
      "rules": [ { "id": "nullPointer", "helpUri": "https://cppcheck.example/np", "defaultConfiguration": { "level": "error" } },
                 { "id": "noteRule", "shortDescription": { "text": "A note" } } ] } },
    "results": [
      { "ruleId": "nullPointer", "ruleIndex": 0, "level": "warning", "message": { "text": "Null pointer dereference" },
        "locations": [{ "physicalLocation": { "artifactLocation": { "uri": "file:///D:/repo/src/a.cpp" }, "region": { "startLine": 12, "startColumn": 5, "endLine": 14 } } }],
        "fixes": [{ "artifactChanges": [{ "replacements": [{ "insertedContent": { "text": "if (p)" } }] }] }] },
      { "ruleId": "noteRule", "level": "note", "message": { "text": "fyi" }, "suppressions": [{ "kind": "inSource" }],
        "locations": [{ "physicalLocation": { "artifactLocation": { "uri": "src\\c.cpp" }, "region": { "startLine": 4 } } }] }
    ]
  }]
})json";

	const char* const kStatusSample =
		"## feature/shortest-path...origin/feature/shortest-path [ahead 2, behind 1]\n"
		" M src/Axis.cpp\n"
		"M  src/Axis.h\n"
		"R  old name.cpp -> src/new name.cpp\n"
		"?? notes.txt\n"
		"UU src/conflict.cpp\n";

	const char* const kRefsSample =
		"refs/heads/main\t\t3 days ago\t \n"
		"refs/heads/feature/x\t[ahead 3, behind 1]\t2 hours ago\t*\n"
		"refs/heads/gone\t[gone]\t2 weeks ago\t \n"
		"refs/remotes/origin/HEAD\t\t3 days ago\t \n"
		"refs/remotes/origin/main\t\t3 days ago\t \n"
		"refs/remotes/origin/feature/x\t[ahead 1]\t1 hour ago\t \n"
		"refs/tags/v1\t\t1 year ago\t \n";

	const char* const kLogSample =
		"1111111111111111111111111111111111111111\x1f" "feat(axis): add shortest path\x1f" "Body line one.\nBody line two.\n\x1e"
		"2222222222222222222222222222222222222222\x1f" "fix(axis): clamp\x1f\x1e"
		"3333333333333333333333333333333333333333\x1f" "docs: notes\x1f" "Closes #12\n\x1e";

	const char* const kDiffSample =
		"diff --git a/src/Axis.cpp b/src/Axis.cpp\nindex 111..222 100644\n--- a/src/Axis.cpp\n+++ b/src/Axis.cpp\n@@ -1,2 +1,3 @@\n a\n-b\n+c\n+d\n"
		"diff --git a/old.cpp b/old.cpp\ndeleted file mode 100644\n--- a/old.cpp\n+++ /dev/null\n@@ -1 +0,0 @@\n-x\n"
		"diff --git a/docs/with space.md b/docs/with space.md\nnew file mode 100644\n--- /dev/null\n+++ b/docs/with space.md\n@@ -0,0 +1 @@\n+hi\n";

	const char* const kDiffReplySample = "Clamp it\n```diff\n--- a/a.cpp\n+++ b/a.cpp\n@@ -1 +1 @@\n-x\n+y\n--- /dev/null\n+++ b/new.h\n```\n";

	// A few real replies of the recorded demo world, one of each kind the parsers read.
	std::vector<std::pair<std::string, std::string>> AdoSamples()
	{
		const std::filesystem::path world = REDSQUIRREL_WORLD_ADO;
		std::vector<std::pair<std::string, std::string>> samples;
		for (const char* name : { "Demo_pullrequests-bffd5258040f", "2101_threads-f09081238235", "2101_workitems-93c04fdf5680",
				 "policy_evaluations-61daeae20477", "apis_connectionData-9c51db674603", "boards_Stories-0dbba3187e64", "wit_workitems-f48a38b6ad15" })
			if (std::filesystem::exists(world / name))
				samples.push_back({ name, ReadFile(world / name) });
		samples.push_back({ "comments", R"({"count":2,"comments":[{"id":1,"text":"<p>Hi</p>","createdBy":{"displayName":"A"},"createdDate":"2026-01-02T03:04:05Z"},{"id":2,"text":"x"}]})" });
		return samples;
	}

	// Every ADO JSON reader on the same text. Gives the errors they reported, in order.
	std::vector<std::string> AllAdoParsers(const std::string& text)
	{
		std::vector<std::string> errors(9);
		(void)ParsePullRequests(text, errors[0]);
		(void)ParseThreads(text, errors[1]);
		(void)ParsePolicies(text, errors[2]);
		(void)ParseWorkItemIds(text, errors[3]);
		(void)ParseWorkItems(text, errors[4]);
		(void)ParseWorkItemComments(text, errors[5]);
		(void)ParseSignedInName(text, errors[6]);
		(void)ParseBoardColumns(text, errors[7]);
		(void)ParseBacklogIds(text, errors[8]);
		AdoSnapshot snapshot;
		(void)SnapshotFromJson(text, snapshot);
		return errors;
	}

	// The shared shape of a cut-off / flipped run over one sample: `parse` is the whole check for one input.
	void Fuzz(const char* group, const std::string& sample, const std::function<void(const std::string& input, bool cutShort, const std::string& label)>& parse,
		Problems& problems)
	{
		ASSERT_FALSE(sample.empty()) << group << ": empty sample";
		const std::size_t whole = ContentEnd(sample);
		for (const std::size_t cut : CutPoints(sample.size(), kTruncationCases))
		{
			const std::string input = sample.substr(0, cut);
			const std::string label = std::string(group) + " cut at " + std::to_string(cut);
			RunCase(problems, label, kCaseSeconds, [&] { parse(input, cut < whole, label); });
		}
		std::mt19937 random(kSeed);
		for (int index = 0; index < kFlipCases; ++index)
		{
			const std::string input = Flipped(sample, random);
			const std::string label = std::string(group) + " flip #" + std::to_string(index) + " " + Describe(input);
			RunCase(problems, label, kCaseSeconds, [&] { parse(input, false, label); });
		}
	}
}

// ---- flow files (schema 1 and 2) ------------------------------------------------------------------------------

namespace
{
	void FlowCase(Problems& problems, const std::string& input, bool cutShort, const std::string& label)
	{
		const LoadedFlow loaded = FlowFromXml(Nodes(), input);
		if (loaded.flow == nullptr)
		{
			if (loaded.warnings.empty() || !Readable(loaded.warnings.front()))
				problems.Add(label + ": refused without a readable reason");
		}
		else
		{
			if (loaded.schema != 1 && loaded.schema != 2)
				problems.Add(label + ": loaded with schema " + std::to_string(loaded.schema));
			// What loaded must save again and load again: a damaged file never leaves a graph that cannot be written.
			const std::string again = FlowToXml(*loaded.flow);
			if (FlowFromXml(Nodes(), again).flow == nullptr)
				problems.Add(label + ": the loaded flow was written as XML that does not load");
		}
		if (cutShort && loaded.flow != nullptr)
			problems.Add(label + ": a file cut off before its end loaded as a whole flow");
	}
}

TEST(ParserFuzz, FlowXmlSchema2CutOffAndFlipped)
{
	const std::string sample = FlowV2Sample();
	Problems problems;
	Fuzz("flow v2", sample, [&](const std::string& input, bool cutShort, const std::string& label) { FlowCase(problems, input, cutShort, label); }, problems);
	problems.Expect("flow v2");
}

TEST(ParserFuzz, FlowXmlSchema1CutOffAndFlipped)
{
	const std::string sample = FlowV1Sample();
	Problems problems;
	Fuzz("flow v1", sample, [&](const std::string& input, bool cutShort, const std::string& label) { FlowCase(problems, input, cutShort, label); }, problems);
	problems.Expect("flow v1");
}

TEST(ParserFuzz, FlowXmlDeepNestingAndHugeSizes)
{
	Problems problems;
	const auto check = [&](const std::string& label, const std::string& xml)
	{
		RunCase(problems, label, kHugeSeconds, [&]
		{
			const LoadedFlow loaded = FlowFromXml(Nodes(), xml);
			if (loaded.flow == nullptr && (loaded.warnings.empty() || !Readable(loaded.warnings.front())))
				problems.Add(label + ": refused without a readable reason");
		});
	};
	check("v2 nested 100000 elements", "<RedSquirrelFlow schema=\"2\">" + Repeat("<a>", 100000) + Repeat("</a>", 100000) + "</RedSquirrelFlow>");
	check("v2 nested 100000 unclosed", "<RedSquirrelFlow schema=\"2\"><nodes>" + Repeat("<node>", 100000));
	check("v1 nested 100000", "<APACE FileType=\"RedSquirrelFlow\"><flow>" + Repeat("<item>", 100000) + Repeat("</item>", 100000) + "</flow></APACE>");
	check("v2 name of 20 MB", "<RedSquirrelFlow schema=\"2\"><name>" + std::string(20u << 20, 'n') + "</name></RedSquirrelFlow>");
	check("v2 attribute of 20 MB", "<RedSquirrelFlow schema=\"2\" x=\"" + std::string(20u << 20, 'a') + "\"/>");
	check("v2 100000 nodes", "<RedSquirrelFlow schema=\"2\"><nodes>" + Repeat("<node id=\"1\" type=\"NodeStart\"/>", 100000) + "</nodes></RedSquirrelFlow>");
	check("v2 100000 wires", "<RedSquirrelFlow schema=\"2\"><nodes><node id=\"1\" type=\"NodeStart\"/></nodes><wires>"
		+ Repeat("<wire from=\"1\" fromPort=\"a\" to=\"1\" toPort=\"b\"/>", 100000) + "</wires></RedSquirrelFlow>");
	check("v2 node ids that overflow", "<RedSquirrelFlow schema=\"2\"><nodes><node id=\"99999999999999999999999\" type=\"NodeStart\"/>"
		"<node id=\"-5\" type=\"NodeStart\"/><node id=\"2147483648\" type=\"NodeSummarize\"/></nodes></RedSquirrelFlow>");
	check("binary noise 8 MB", std::string(8u << 20, '\xff'));
	check("only NULs", std::string(1000, '\0'));
	problems.Expect("flow huge");
}

// ---- SARIF ----------------------------------------------------------------------------------------------------

namespace
{
	void SarifCase(Problems& problems, const std::string& input, bool cutShort, const std::string& label)
	{
		const SarifReadResult result = ReadSarif(input, "D:/repo");
		if (!result.ok && (result.warnings.empty() || !Readable(result.warnings.front())))
			problems.Add(label + ": refused without a readable warning");
		if (cutShort && result.ok)
			problems.Add(label + ": a log cut off before its end was read as a whole log");
		(void)ToStaticFindings(result.findings, "sarif.");
	}
}

TEST(ParserFuzz, SarifCutOffAndFlipped)
{
	Problems problems;
	Fuzz("sarif", kSarifSample, [&](const std::string& input, bool cutShort, const std::string& label) { SarifCase(problems, input, cutShort, label); }, problems);
	problems.Expect("sarif");
}

TEST(ParserFuzz, SarifDeepNestingAndHugeSizes)
{
	Problems problems;
	const auto check = [&](const std::string& label, const std::string& text)
	{
		RunCase(problems, label, kHugeSeconds, [&]
		{
			const SarifReadResult result = ReadSarif(text, "/repo");
			if (!result.ok && (result.warnings.empty() || !Readable(result.warnings.front())))
				problems.Add(label + ": refused without a readable warning");
		});
	};
	check("arrays nested 100000", Repeat("[", 100000) + Repeat("]", 100000));
	check("arrays nested 100000 unclosed", Repeat("[", 100000));
	check("objects nested 100000", Repeat("{\"a\":", 100000) + "1" + Repeat("}", 100000));
	check("runs nested 100000", "{\"runs\":[{\"tool\":" + Repeat("{\"driver\":", 100000) + "1" + Repeat("}", 100000) + "}]}");
	check("message of 20 MB", "{\"runs\":[{\"results\":[{\"ruleId\":\"x\",\"message\":{\"text\":\"" + std::string(20u << 20, 'm') + "\"}}]}]}");
	check("200000 results", "{\"runs\":[{\"results\":[" + Repeat("{\"ruleId\":\"r\",\"message\":{\"text\":\"t\"},\"locations\":[{\"physicalLocation\":{\"artifactLocation\":{\"uri\":\"a.cpp\"},\"region\":{\"startLine\":1}}}]},", 200000)
		+ "{}]}]}");
	check("numbers that overflow", "{\"runs\":[{\"results\":[{\"ruleId\":\"r\",\"message\":{\"text\":\"t\"},\"locations\":[{\"physicalLocation\":{\"artifactLocation\":{\"uri\":\"a.cpp\"},"
		"\"region\":{\"startLine\":99999999999999999999999,\"startColumn\":-1e999,\"endLine\":4294967296}}}]}]}]}");
	check("invalid UTF-8 everywhere", "{\"runs\":[{\"tool\":{\"driver\":{\"name\":\"\xff\xfe\"}},\"results\":[{\"ruleId\":\"\xc3\x28\",\"message\":{\"text\":\"\xed\xa0\x80\"}}]}]}");
	check("binary noise 8 MB", std::string(8u << 20, '\xff'));
	problems.Expect("sarif huge");
}

// ---- git porcelain and log ------------------------------------------------------------------------------------

TEST(ParserFuzz, GitStatusBranchListAndLogCutOffAndFlipped)
{
	Problems problems;
	Fuzz("git status", kStatusSample, [&](const std::string& input, bool, const std::string&)
	{
		const PorcelainStatus status = ParsePorcelainStatus(input);
		(void)status.branch.size();
	}, problems);
	Fuzz("git branches", kRefsSample, [&](const std::string& input, bool, const std::string&)
	{
		const GitBranchList list = ParseBranchRefs(input);
		for (const GitBranch& branch : list.local)
			if (branch.remote)
				problems.Add("a remote branch in the local list");
		for (const GitBranch& branch : list.remote)
			if (!branch.remote)
				problems.Add("a local branch in the remote list");
	}, problems);
	Fuzz("git log", kLogSample, [&](const std::string& input, bool, const std::string&) { (void)ParseGitLog(input); }, problems);
	Fuzz("git diff", kDiffSample, [&](const std::string& input, bool, const std::string&) { (void)DiffPaths(input); }, problems);
	Fuzz("diff reply", kDiffReplySample, [&](const std::string& input, bool, const std::string&) { (void)ParseDiff(input); }, problems);
	problems.Expect("git parsers");
}

TEST(ParserFuzz, GitParsersKeepTheirMeaningOnWholeSamples)
{
	const PorcelainStatus status = ParsePorcelainStatus(kStatusSample);
	EXPECT_EQ(status.branch, "feature/shortest-path");
	ASSERT_EQ(status.files.size(), 5u);
	EXPECT_EQ(status.files[2], "src/new name.cpp");
	EXPECT_EQ(ParsePorcelainStatus("## No commits yet on main\n").branch, "main");

	const GitBranchList list = ParseBranchRefs(kRefsSample);
	ASSERT_EQ(list.local.size(), 3u);
	ASSERT_EQ(list.remote.size(), 2u) << "origin/HEAD is not a branch";
	EXPECT_TRUE(list.local[1].current);
	EXPECT_EQ(list.local[1].ahead, 3);
	EXPECT_EQ(list.local[1].behind, 1);
	EXPECT_EQ(ParseGitLog(kLogSample).size(), 3u);
}

TEST(ParserFuzz, GitParsersDeepAndHuge)
{
	Problems problems;
	const auto check = [&](const std::string& label, const std::function<void()>& parse) { RunCase(problems, label, kHugeSeconds, parse); };
	const std::string manyLines = Repeat(" M some/path/file.cpp\n", 1000000);
	check("status 1000000 files", [&] { EXPECT_EQ(ParsePorcelainStatus("## main\n" + manyLines).files.size(), 1000000u); });
	check("status one line of 20 MB", [&] { (void)ParsePorcelainStatus("## " + std::string(20u << 20, 'b')); });
	check("status 20 MB without newline", [&] { (void)ParsePorcelainStatus(std::string(20u << 20, ' ')); });
	check("status arrows", [&] { (void)ParsePorcelainStatus("R  " + Repeat(" -> ", 1000000)); });
	check("branches 500000", [&] { EXPECT_EQ(ParseBranchRefs(Repeat("refs/heads/b\t\t1 day ago\t \n", 500000)).local.size(), 500000u); });
	check("branches tabs only", [&] { (void)ParseBranchRefs(std::string(20u << 20, '\t')); });
	check("branch counts that overflow", [&] { (void)ParseBranchRefs("refs/heads/x\t[ahead 99999999999999999999999, behind -99999999999999999999]\tnow\t*\n"); });
	check("log 200000 records", [&] { EXPECT_EQ(ParseGitLog(Repeat("h\x1f" "s\x1f" "b\x1e", 200000)).size(), 200000u); });
	check("log separators only", [&] { (void)ParseGitLog(std::string(20u << 20, '\x1f')); });
	check("log record of 20 MB", [&] { (void)ParseGitLog("h\x1f" + std::string(20u << 20, 's')); });
	check("diff 200000 files", [&] { (void)DiffPaths(Repeat("diff --git a/f b/f\n--- a/f\n+++ b/f\n@@ -1 +1 @@\n-a\n+b\n", 200000)); });
	check("diff path of 20 MB", [&] { (void)DiffPaths("+++ b/" + std::string(20u << 20, 'p')); });
	check("diff reply fences", [&] { (void)ParseDiff(Repeat("```diff\n", 500000)); });
	check("diff reply 20 MB", [&] { (void)ParseDiff("```diff\n" + std::string(20u << 20, '-')); });
	problems.Expect("git huge");
}

// ---- Azure DevOps JSON ----------------------------------------------------------------------------------------

TEST(ParserFuzz, AdoJsonCutOffAndFlipped)
{
	Problems problems;
	for (const auto& [name, sample] : AdoSamples())
	{
		const std::size_t problemsBefore = problems.lines.size();
		Fuzz(name.c_str(), sample, [&](const std::string& input, bool cutShort, const std::string& label)
		{
			const std::vector<std::string> errors = AllAdoParsers(input);
			if (cutShort)   // the text is no JSON any more: every reader must say so
				for (std::size_t index = 0; index < errors.size(); ++index)
					if (!Readable(errors[index]))
						problems.Add(label + ": reader " + std::to_string(index) + " gave no readable error for broken JSON");
		}, problems);
		(void)problemsBefore;
	}
	problems.Expect("ado json");
}

TEST(ParserFuzz, AdoJsonDeepNestingAndHugeSizes)
{
	Problems problems;
	const auto check = [&](const std::string& label, const std::string& text, bool mustBeRefused)
	{
		RunCase(problems, label, kHugeSeconds, [&]
		{
			const std::vector<std::string> errors = AllAdoParsers(text);
			if (mustBeRefused)
				for (std::size_t index = 0; index < errors.size(); ++index)
					if (!Readable(errors[index]))
						problems.Add(label + ": reader " + std::to_string(index) + " gave no readable error");
		});
	};
	check("arrays nested 100000 unclosed", Repeat("[", 100000), true);
	check("arrays nested 100000", Repeat("[", 100000) + Repeat("]", 100000), false);
	check("objects nested 100000", Repeat("{\"value\":", 100000) + "1" + Repeat("}", 100000), false);
	check("value nested in a pull request", "{\"value\":[{\"pullRequestId\":1,\"title\":" + Repeat("[", 100000) + Repeat("]", 100000) + "}]}", false);
	check("string of 20 MB", "{\"value\":[{\"pullRequestId\":1,\"title\":\"" + std::string(20u << 20, 't') + "\"}]}", false);
	check("200000 pull requests", "{\"value\":[" + Repeat("{\"pullRequestId\":1,\"title\":\"t\",\"status\":\"active\"},", 200000) + "{}]}", false);
	check("ids that overflow", "{\"value\":[{\"pullRequestId\":99999999999999999999999,\"id\":-1e999,\"workItemId\":4294967296}],\"workItems\":[{\"id\":99999999999999999999}]}", false);
	check("wrong types everywhere", "{\"value\":[null,1,\"x\",[],{\"pullRequestId\":\"7\",\"title\":5,\"createdBy\":3,\"reviewers\":{},\"fields\":[]}],\"workItems\":{},\"columns\":1}", false);
	check("binary noise 8 MB", std::string(8u << 20, '\xff'), true);
	check("empty", "", true);
	problems.Expect("ado huge");
}

// The samples themselves are good: if one of them stopped loading, the cut-off checks above would test nothing.
TEST(ParserFuzz, TheRealSamplesAreReadWhole)
{
	const LoadedFlow v1 = FlowFromXml(Nodes(), FlowV1Sample());
	ASSERT_NE(v1.flow, nullptr);
	EXPECT_EQ(v1.schema, 1);
	const LoadedFlow v2 = FlowFromXml(Nodes(), FlowV2Sample());
	ASSERT_NE(v2.flow, nullptr);
	EXPECT_EQ(v2.schema, 2);
	const SarifReadResult sarif = ReadSarif(kSarifSample, "D:/repo");
	EXPECT_TRUE(sarif.ok);
	EXPECT_EQ(sarif.findings.size(), 2u);
	EXPECT_GE(AdoSamples().size(), 8u) << "the recorded demo world is missing samples";
	for (const auto& [name, sample] : AdoSamples())
		EXPECT_FALSE(sample.empty()) << name;
	std::string error;
	EXPECT_FALSE(ParsePullRequests(AdoSamples().front().second, error).empty()) << error;
	EXPECT_EQ(DiffPaths(kDiffSample).size(), 3u);
	EXPECT_EQ(ParseDiff(kDiffReplySample).files.size(), 2u);
}

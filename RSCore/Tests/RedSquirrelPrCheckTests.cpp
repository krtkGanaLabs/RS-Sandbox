#include <gtest/gtest.h>

#include <algorithm>
#include <filesystem>
#include <fstream>

#include "RedSquirrelCliArguments.h"
#include "RedSquirrelPrCheck.h"
#include "RedSquirrelProcess.h"
#include "RedSquirrelRules.h"
#include "RedSquirrelSchemas.h"

using namespace redsquirrel;

namespace
{
	RuleSet With(const char* file)
	{
		RuleSet set = DefaultRules();
		EXPECT_TRUE(ApplyRulesFile(set, file, RuleSource::Team));
		EXPECT_TRUE(set.notes.empty()) << (set.notes.empty() ? std::string() : set.notes.front());
		return set;
	}

	std::vector<StaticFinding> Of(const std::vector<StaticFinding>& findings, const std::string& check)
	{
		std::vector<StaticFinding> picked;
		std::copy_if(findings.begin(), findings.end(), std::back_inserter(picked), [&](const StaticFinding& finding) { return finding.check == check; });
		return picked;
	}

	// Invented commits and an invented diff.
	const std::vector<PrCommit> kCommits = {
		{ "1111111aaaa", "feat(axis): add a soft limit", "Refs #4711" },
		{ "2222222bbbb", "fixed stuff", "" },
		{ "3333333cccc", "docs(readme): explain the soft limit in many more words than any reader would want to see here", "" },
	};

	const char* kDiff =
		"diff --git a/src/Axis.cpp b/src/Axis.cpp\n"
		"--- a/src/Axis.cpp\n"
		"+++ b/src/Axis.cpp\n"
		"@@ -10,2 +10,4 @@ void Axis::Move()\n"
		" \tCheck();\n"
		"+\tconst char* password = \"hunter2hunter2\";\n"
		"+\tLoad(\"C:\\\\Users\\\\someone\\\\axis.ini\");\n"
		" \tGo();\n"
		"@@ -40,1 +42,2 @@\n"
		"-\tOld();\n"
		"+\t// asked by Exampleperson\n"
		"++\tint plusPlus = 1;\n"
		"diff --git a/docs/notes.md b/docs/notes.md\n"
		"--- a/docs/notes.md\n"
		"+++ b/docs/notes.md\n"
		"@@ -1,0 +1,1 @@\n"
		"+A plain line.\n";

	const std::filesystem::path TestRepo()
	{
		const std::filesystem::path folder = std::filesystem::temp_directory_path() / "rs_prcheck_repo";
		std::filesystem::remove_all(folder);
		std::filesystem::create_directories(folder / "src");
		return folder;
	}

	void Git(const std::filesystem::path& folder, const std::vector<std::string>& arguments)
	{
		const ProcessResult result = RunProcess("git", arguments, folder);
		ASSERT_TRUE(result.Succeeded()) << result.errors;
	}
}

TEST(PrCheck, NoPrRulesMeansNoPrChecksAndTheCodeEngineIgnoresThem)
{
	const RuleSet defaults = DefaultRules();
	EXPECT_TRUE(PrChecksUpTo(defaults).empty());
	EXPECT_TRUE(CheckPullRequest({}, kCommits, kDiff, defaults).empty());   // nothing runs without a rules file
	const RuleSet set = With(R"({ "rules": [ { "id": "commit-format", "kind": "pr", "check": "commit-subject" } ] })");
	EXPECT_EQ(set.ChecksUpTo(3), defaults.ChecksUpTo(3));   // the code checks are unchanged
	EXPECT_TRUE(Of(CheckSource("a.cpp", "int x;\n", { "commit-format" }, &set), "commit-format").empty());
}

TEST(PrCheck, CommitSubjectsFollowTheFormatAndTheLength)
{
	const RuleSet set = With(R"({ "rules": [
		{ "id": "commit-format", "kind": "pr", "check": "commit-subject", "severity": "error", "source": { "doc": "Example process page", "section": "2.1" } },
		{ "id": "subject-length", "kind": "pr", "options": { "limit": 60 } } ] })");
	const std::vector<StaticFinding> findings = CheckPullRequest({}, kCommits, "", set);
	const std::vector<StaticFinding> format = Of(findings, "commit-format");
	ASSERT_EQ(format.size(), 1u);   // the default pattern: only "fixed stuff" misses it
	EXPECT_EQ(format[0].symbol, "commit 2222222");
	EXPECT_EQ(format[0].severity, "error");
	EXPECT_EQ(format[0].citation.Label(), "Example process page \xC2\xA7" "2.1");
	const std::vector<StaticFinding> length = Of(findings, "subject-length");
	ASSERT_EQ(length.size(), 1u);
	EXPECT_EQ(length[0].symbol, "commit 3333333");
	EXPECT_NE(length[0].message.find("limit 60"), std::string::npos);
	// A pattern of the team's own replaces the default one.
	const RuleSet own = With(R"({ "rules": [ { "id": "commit-subject", "kind": "pr", "pattern": "^[A-Z]" } ] })");
	EXPECT_EQ(Of(CheckPullRequest({}, kCommits, "", own), "commit-subject").size(), 3u);
	EXPECT_TRUE(CheckPullRequest({}, {}, "", own).empty());   // no commits: nothing to say
}

TEST(PrCheck, AWorkItemIsLinkedByThePullRequestTheBranchOrACommit)
{
	const RuleSet set = With(R"({ "rules": [ { "id": "work-item", "kind": "pr" } ] })");
	const std::vector<PrCommit> unlinked = { { "4444444", "feat(axis): add a soft limit", "" } };
	EXPECT_EQ(CheckPullRequest({}, unlinked, "", set, "feature/soft-limit").size(), 1u);
	EXPECT_TRUE(CheckPullRequest({}, kCommits, "", set, "feature/soft-limit").empty());   // "Refs #4711"
	EXPECT_TRUE(CheckPullRequest({}, unlinked, "", set, "story/4711-soft-limit").empty());   // the branch's number
	PrData linked;
	linked.known = true;
	linked.id = 12;
	linked.workItems = { 4711 };
	linked.sourceBranch = "feature/soft-limit";
	EXPECT_TRUE(CheckPullRequest(linked, unlinked, "", set).empty());
	linked.workItems.clear();
	const std::vector<StaticFinding> missing = CheckPullRequest(linked, unlinked, "", set);
	ASSERT_EQ(missing.size(), 1u);
	EXPECT_EQ(missing[0].symbol, "pull request 12");
}

TEST(PrCheck, TheDescriptionAndTheBranchName)
{
	const RuleSet set = With(R"({ "rules": [ { "id": "pr-description", "kind": "pr", "options": { "limit": 20 } },
		{ "id": "branch-name", "kind": "pr", "pattern": "^(feature|bugfix|story)/[a-z0-9-]+$" } ] })");
	std::vector<std::string> notes;
	EXPECT_TRUE(Of(CheckPullRequest({}, kCommits, "", set, "feature/soft-limit", 3, &notes), "pr-description").empty());   // no pull request known
	ASSERT_EQ(notes.size(), 1u);
	EXPECT_NE(notes[0].find("not checked"), std::string::npos);
	PrData pullRequest;
	pullRequest.known = true;
	pullRequest.id = 7;
	pullRequest.sourceBranch = "Feature/Soft_Limit";
	pullRequest.description = "  \n ";
	std::vector<StaticFinding> findings = CheckPullRequest(pullRequest, kCommits, "", set);
	ASSERT_EQ(Of(findings, "pr-description").size(), 1u);
	EXPECT_NE(Of(findings, "pr-description")[0].message.find("no description"), std::string::npos);
	ASSERT_EQ(Of(findings, "branch-name").size(), 1u);
	pullRequest.description = "Too short.";
	EXPECT_NE(Of(CheckPullRequest(pullRequest, kCommits, "", set), "pr-description")[0].message.find("10 characters"), std::string::npos);
	pullRequest.description = "Adds a soft limit to the example axis.";
	pullRequest.sourceBranch = "feature/soft-limit";
	EXPECT_TRUE(CheckPullRequest(pullRequest, kCommits, "", set).empty());
}

TEST(PrCheck, TestsMustChangeWithTheSources)
{
	const RuleSet set = With(R"({ "rules": [ { "id": "tests-touched", "kind": "pr", "sources": ["src/**"], "tests": ["tests/**", "**/*Tests.cpp"] } ] })");
	EXPECT_EQ(DiffPaths(kDiff), (std::vector<std::string>{ "docs/notes.md", "src/Axis.cpp" }));
	const std::vector<StaticFinding> missing = CheckPullRequest({}, {}, kDiff, set);
	ASSERT_EQ(missing.size(), 1u);
	EXPECT_EQ(missing[0].path, "src/Axis.cpp");
	const std::string withTest = std::string(kDiff) + "diff --git a/tests/AxisTests.cpp b/tests/AxisTests.cpp\n--- a/tests/AxisTests.cpp\n+++ b/tests/AxisTests.cpp\n";
	EXPECT_TRUE(CheckPullRequest({}, {}, withTest, set).empty());
	EXPECT_TRUE(CheckPullRequest({}, {}, "diff --git a/docs/a.md b/docs/a.md\n", set).empty());   // no source changed
}

TEST(PrCheck, TheDiffMustNotAddSecretsPathsOrListedNames)
{
	const RuleSet defaults = With(R"({ "rules": [ { "id": "no-secrets", "kind": "pr", "check": "diff-content", "severity": "error" } ] })");
	const std::vector<StaticFinding> found = CheckPullRequest({}, {}, kDiff, defaults);
	ASSERT_EQ(found.size(), 2u);
	EXPECT_EQ(found[0].path, "src/Axis.cpp");
	EXPECT_EQ(found[0].line, 11);
	EXPECT_NE(found[0].message.find("password or key"), std::string::npos);
	EXPECT_EQ(found[0].message.find("hunter2"), std::string::npos);   // the secret itself is never repeated
	EXPECT_EQ(found[1].line, 12);
	EXPECT_NE(found[1].message.find("user folder"), std::string::npos);

	const RuleSet listed = With(R"({ "rules": [ { "id": "no-names", "kind": "pr", "check": "diff-content", "names": ["exampleperson"],
		"forbidden": ["plusPlus"] } ] })");
	const std::vector<StaticFinding> names = CheckPullRequest({}, {}, kDiff, listed);
	ASSERT_EQ(names.size(), 2u);   // a list replaces the built-in patterns
	EXPECT_EQ(names[0].line, 42);
	EXPECT_NE(names[0].message.find("name 1"), std::string::npos);
	EXPECT_EQ(names[0].message.find("xampleperson"), std::string::npos);
	EXPECT_EQ(names[1].line, 43);   // "++\tint plusPlus" is an added line, not a file header
	EXPECT_TRUE(CheckPullRequest({}, {}, "", listed).empty());
	EXPECT_TRUE(CheckPullRequest({}, {}, "not a diff at all\n@@ broken @@\n+++\n+x", listed).empty());
}

TEST(PrCheck, BadPrRulesAreLeftOutAndTheRunFeedsTheReports)
{
	RuleSet set = DefaultRules();
	ASSERT_TRUE(ApplyRulesFile(set, R"({ "rules": [
		{ "id": "unknown-check", "kind": "pr" },
		{ "id": "branch-name", "kind": "pr" },
		{ "id": "bad", "kind": "pr", "check": "commit-subject", "pattern": "(" },
		{ "id": "commit-subject", "kind": "pr", "source": { "doc": "Example process page", "url": "https://wiki.example.invalid/process" } } ] })", RuleSource::Team));
	EXPECT_EQ(set.notes.size(), 3u);
	const std::vector<StaticFinding> findings = CheckPullRequest({}, kCommits, "", set);
	const StaticRun run = PrCheckRun("Pull request checks main..HEAD", findings, set);
	EXPECT_EQ(run.checks, std::vector<std::string>{ "commit-subject" });
	EXPECT_NE(StaticReportMarkdown(run).find("fixed stuff"), std::string::npos);
	EXPECT_NE(StaticReportSarif(run).find("https://wiki.example.invalid/process"), std::string::npos);
	EXPECT_TRUE(MissingRequiredKeys(nlohmann::json::parse(*SchemaText("static-report")), nlohmann::json::parse(StaticReportJson(run))).empty());
	std::vector<Rule> own = { *set.Find("commit-subject") };
	RuleSet again = DefaultRules();
	ASSERT_TRUE(ApplyRulesFile(again, RulesFileText(own), RuleSource::Team));
	EXPECT_EQ(again.Find("commit-subject")->kind, RuleKind::Pr);
}

TEST(PrCheck, GitGivesTheCommitsTheDiffAndTheBranch)
{
	const std::filesystem::path repo = TestRepo();
	Git(repo, { "init", "-q", "-b", "main" });
	Git(repo, { "config", "user.name", "Example" });
	Git(repo, { "config", "user.email", "example@example.invalid" });
	std::ofstream(repo / "src" / "a.cpp", std::ios::binary) << "int a = 1;\n";
	Git(repo, { "add", "." });
	Git(repo, { "commit", "-q", "-m", "chore(repo): start" });
	Git(repo, { "checkout", "-q", "-b", "feature/soft-limit" });
	std::ofstream(repo / "src" / "a.cpp", std::ios::binary | std::ios::app) << "const char* token = \"abcdefgh123\";\n";
	Git(repo, { "commit", "-q", "-am", "add a token", "-m", "Body line" });
	const PrGitRange range = ReadGitRange(repo, "");
	ASSERT_EQ(range.error, "");
	EXPECT_EQ(range.base, "main");
	EXPECT_EQ(range.branch, "feature/soft-limit");
	ASSERT_EQ(range.commits.size(), 1u);
	EXPECT_EQ(range.commits[0].subject, "add a token");
	EXPECT_EQ(range.commits[0].body, "Body line");
	const RuleSet set = With(R"({ "rules": [ { "id": "commit-subject", "kind": "pr" }, { "id": "diff-content", "kind": "pr" },
		{ "id": "tests-touched", "kind": "pr" } ] })");
	const std::vector<StaticFinding> findings = CheckPullRequest({}, range.commits, range.diff, set, range.branch);
	EXPECT_EQ(Of(findings, "commit-subject").size(), 1u);
	ASSERT_EQ(Of(findings, "diff-content").size(), 1u);
	EXPECT_EQ(Of(findings, "diff-content")[0].line, 2);
	EXPECT_EQ(Of(findings, "tests-touched").size(), 1u);
	EXPECT_NE(ReadGitRange(repo, "main..no-such-branch").error, "");
	EXPECT_NE(ReadGitRange(repo, "--output=x..HEAD").error, "");
	std::filesystem::remove_all(repo);
}

TEST(PrCheck, TheBaseIsTheUpstreamOriginHeadOrAMainBranch)
{
	const std::filesystem::path server = TestRepo();
	Git(server, { "init", "-q", "-b", "main" });
	Git(server, { "config", "user.name", "Example" });
	Git(server, { "config", "user.email", "example@example.invalid" });
	std::ofstream(server / "src" / "a.cpp", std::ios::binary) << "int a = 1;\n";
	Git(server, { "add", "." });
	Git(server, { "commit", "-q", "-m", "chore(repo): start" });
	Git(server, { "branch", "develop" });
	const std::filesystem::path clone = server.parent_path() / "rs_prcheck_clone";
	std::filesystem::remove_all(clone);
	Git(server.parent_path(), { "clone", "-q", server.string(), clone.string() });
	Git(clone, { "config", "user.name", "Example" });
	Git(clone, { "config", "user.email", "example@example.invalid" });
	Git(clone, { "checkout", "-q", "-b", "feature/x", "--track", "origin/develop" });
	std::ofstream(clone / "src" / "a.cpp", std::ios::binary | std::ios::app) << "int b = 2;\n";
	Git(clone, { "commit", "-q", "-am", "feat(a): add b" });

	const std::vector<BaseCandidate> bases = FindBaseCandidates(clone);
	ASSERT_GE(bases.size(), 3u);
	EXPECT_EQ(bases[0].name, "origin/develop");   // the upstream comes first
	EXPECT_EQ(bases[0].why, "upstream");
	EXPECT_EQ(bases[0].commits, 1);
	EXPECT_EQ(bases[1].name, "origin/main");      // then origin/HEAD
	EXPECT_EQ(PickBase(bases), "origin/develop");
	EXPECT_EQ(ReadGitRange(clone, "").base, "origin/develop");

	// The branch pushed to its own name on the server is not a base.
	Git(clone, { "push", "-q", "-u", "origin", "feature/x" });
	EXPECT_EQ(FindBaseCandidates(clone)[0].name, "origin/main");

	// No main branch at all: a friendly problem, not a request to type a range.
	const std::filesystem::path lonely = TestRepo();
	Git(lonely, { "init", "-q", "-b", "trunk" });
	Git(lonely, { "config", "user.name", "Example" });
	Git(lonely, { "config", "user.email", "example@example.invalid" });
	std::ofstream(lonely / "src" / "a.cpp", std::ios::binary) << "int a = 1;\n";
	Git(lonely, { "add", "." });
	Git(lonely, { "commit", "-q", "-m", "chore(repo): start" });
	EXPECT_TRUE(FindBaseCandidates(lonely).empty());
	EXPECT_NE(ReadGitRange(lonely, "").error.find("pick a base branch"), std::string::npos);
	std::filesystem::remove_all(lonely);
	std::filesystem::remove_all(clone);
}

TEST(PrCheck, ARemoteTrackingMainWithoutARemoteBeatsAStaleLocalMain)
{
	const std::filesystem::path repo = TestRepo();
	Git(repo, { "init", "-q", "-b", "master" });
	Git(repo, { "config", "user.name", "Example" });
	Git(repo, { "config", "user.email", "example@example.invalid" });
	std::ofstream(repo / "src" / "a.cpp", std::ios::binary) << "int a = 1;\n";
	Git(repo, { "add", "." });
	Git(repo, { "commit", "-q", "-m", "chore(repo): start" });
	std::ofstream(repo / "src" / "b.cpp", std::ios::binary) << "int b = 1;\n";
	Git(repo, { "add", "." });
	Git(repo, { "commit", "-q", "-m", "feat(b): merged work" });
	Git(repo, { "update-ref", "refs/remotes/origin/master", "HEAD" });
	Git(repo, { "checkout", "-q", "-b", "feature/x" });
	std::ofstream(repo / "src" / "c.cpp", std::ios::binary) << "int c = 1;\n";
	Git(repo, { "add", "." });
	Git(repo, { "commit", "-q", "-m", "feat(c): add c" });
	Git(repo, { "branch", "-f", "master", "master~1" });   // the local main is behind the remote-tracking one
	EXPECT_EQ(PickBase(FindBaseCandidates(repo)), "origin/master");
	std::filesystem::remove_all(repo);
}

TEST(PrCheck, WithoutARemoteTheBaseIsALocalMainMasterOrDevelop)
{
	for (const std::string& mainName : { std::string("main"), std::string("master"), std::string("develop") })
	{
		const std::filesystem::path repo = TestRepo();
		Git(repo, { "init", "-q", "-b", mainName });
		Git(repo, { "config", "user.name", "Example" });
		Git(repo, { "config", "user.email", "example@example.invalid" });
		std::ofstream(repo / "src" / "a.cpp", std::ios::binary) << "int a = 1;\n";
		Git(repo, { "add", "." });
		Git(repo, { "commit", "-q", "-m", "chore(repo): start" });
		Git(repo, { "checkout", "-q", "-b", "feature/x" });
		std::ofstream(repo / "src" / "a.cpp", std::ios::binary | std::ios::app) << "int b = 2;\n";
		Git(repo, { "commit", "-q", "-am", "feat(a): add b" });
		const std::vector<BaseCandidate> bases = FindBaseCandidates(repo);
		ASSERT_EQ(bases.size(), 1u);
		EXPECT_EQ(bases[0].name, mainName);
		EXPECT_EQ(PickBase(bases), mainName);
		EXPECT_EQ(ReadGitRange(repo, "").base, mainName);
		std::filesystem::remove_all(repo);
	}
}

TEST(PrCheck, TheCommandLineTakesDashC)
{
	const CliOptions options = ParseCommandLine({ "-C", "/work/example", "prcheck", "main..HEAD" });
	EXPECT_EQ(options.error, "");
	EXPECT_EQ(options.repository, std::filesystem::path("/work/example"));
	EXPECT_EQ(options.command, "prcheck");
	EXPECT_EQ(options.values, std::vector<std::string>{ "main..HEAD" });
}

TEST(PrCheck, QuotedPathsTabsAndBinaryFilesAreRead)
{
	const std::string diff =
		"diff --git \"a/src/caf\\303\\251 x.cpp\" \"b/src/caf\\303\\251 x.cpp\"\n"
		"--- \"a/src/caf\\303\\251 x.cpp\"\n"
		"+++ \"b/src/caf\\303\\251 x.cpp\"\n"
		"@@ -0,0 +1 @@\n"
		"+const char* token = \"abcdefgh123\";\n"
		"diff --git a/docs/with space.md b/docs/with space.md\n"
		"--- a/docs/with space.md\t\n"
		"+++ b/docs/with space.md\t\n"
		"@@ -1 +1 @@\n"
		"-old\n"
		"+new\n"
		"diff --git a/img/logo.png b/img/logo.png\n"
		"Binary files a/img/logo.png and b/img/logo.png differ\n"
		"diff --git a/old.cpp b/old.cpp\n"
		"deleted file mode 100644\n"
		"--- a/old.cpp\n"
		"+++ /dev/null\n"
		"@@ -1 +0,0 @@\n"
		"-int gone;\n";
	EXPECT_EQ(DiffPaths(diff), (std::vector<std::string>{ "docs/with space.md", "img/logo.png", "old.cpp", "src/caf\xC3\xA9 x.cpp" }));
	const RuleSet set = With(R"({ "rules": [ { "id": "diff-content", "kind": "pr" } ] })");
	const std::vector<StaticFinding> found = CheckPullRequest({}, {}, diff, set);
	ASSERT_EQ(found.size(), 1u);
	EXPECT_EQ(found[0].path, "src/caf\xC3\xA9 x.cpp");
	EXPECT_EQ(found[0].line, 1);
}

TEST(PrCheck, SubjectsWithSecretsAreHiddenAndLongTextsAreCut)
{
	const RuleSet set = With(R"({ "rules": [ { "id": "commit-subject", "kind": "pr" }, { "id": "work-item", "kind": "pr" } ] })");
	const std::vector<PrCommit> commits = { { "5555555", "set password = \"hunter2hunter2\" for the demo", "" },
		{ "6666666", std::string(200000, 'a'), std::string(200000, '#') } };
	const std::vector<StaticFinding> found = Of(CheckPullRequest({}, commits, "", set, "feature/x"), "commit-subject");
	ASSERT_EQ(found.size(), 2u);
	EXPECT_EQ(found[0].message.find("hunter2"), std::string::npos);
	EXPECT_NE(found[0].message.find("hidden"), std::string::npos);
	EXPECT_LT(found[1].message.size(), 400u);   // a long subject is shortened in the finding
}

TEST(PrCheck, GitSettingsDoNotChangeWhatIsReadAndOnlyLocalBranchesAreNamed)
{
	const std::filesystem::path repo = TestRepo();
	Git(repo, { "init", "-q", "-b", "main" });
	Git(repo, { "config", "user.name", "Example" });
	Git(repo, { "config", "user.email", "example@example.invalid" });
	Git(repo, { "config", "diff.noprefix", "true" });
	Git(repo, { "config", "diff.mnemonicPrefix", "true" });
	Git(repo, { "config", "color.diff", "always" });
	std::ofstream(repo / "src" / "a.cpp", std::ios::binary) << "int a = 1;\n";
	Git(repo, { "add", "." });
	Git(repo, { "commit", "-q", "-m", "chore(repo): start" });
	Git(repo, { "checkout", "-q", "-b", "Feature_Bad" });
	std::ofstream(repo / "src" / "b c.cpp", std::ios::binary) << "const char* token = \"abcdefgh123\";\n";
	Git(repo, { "add", "." });
	Git(repo, { "commit", "-q", "-m", "feat(repo): add b" });
	const PrGitRange range = ReadGitRange(repo, "main..HEAD");
	ASSERT_EQ(range.error, "");
	EXPECT_EQ(range.paths, std::vector<std::string>{ "src/b c.cpp" });
	EXPECT_EQ(DiffPaths(range.diff), std::vector<std::string>{ "src/b c.cpp" });
	EXPECT_EQ(range.branch, "Feature_Bad");
	const RuleSet set = With(R"({ "rules": [ { "id": "diff-content", "kind": "pr" }, { "id": "branch-name", "kind": "pr", "pattern": "^feature/" } ] })");
	const std::vector<StaticFinding> found = CheckPullRequest({}, range.commits, range.diff, set, range.branch, 3, nullptr, &range.paths);
	ASSERT_EQ(Of(found, "diff-content").size(), 1u);
	EXPECT_EQ(Of(found, "diff-content")[0].path, "src/b c.cpp");
	EXPECT_EQ(Of(found, "branch-name").size(), 1u);
	// A commit, not a branch: no branch name to check, and a note says so.
	bool ok = false;
	const ProcessResult head = RunProcess("git", { "rev-parse", "HEAD" }, repo);
	ok = head.Succeeded();
	ASSERT_TRUE(ok);
	std::string hash = head.output.substr(0, 40);
	const PrGitRange detached = ReadGitRange(repo, "main.." + hash);
	ASSERT_EQ(detached.error, "");
	EXPECT_EQ(detached.branch, "");
	std::vector<std::string> notes;
	EXPECT_TRUE(Of(CheckPullRequest({}, detached.commits, detached.diff, set, detached.branch, 3, &notes), "branch-name").empty());
	EXPECT_FALSE(notes.empty());
	std::filesystem::remove_all(repo);
}

TEST(PrCheck, ABuiltInRuleSetChecksPullRequestsWithoutAnyRulesFile)
{
	const RuleSet rules = LoadRules({}, {});
	ASSERT_NE(rules.Find("commit-subject"), nullptr);
	EXPECT_EQ(rules.Find("commit-subject")->kind, RuleKind::Pr);
	EXPECT_EQ(rules.Find("tests-touched")->severity, "note");
	PrCommit bad;
	bad.hash = "1234567890abcdef";
	bad.subject = "Fixed some stuff and then more stuff, with a very long subject that goes past the seventy-two character limit";
	PrCommit good;
	good.hash = "abcdef1234567890";
	good.subject = "feat(a): add b";
	good.body = "AB#1234";
	const std::string diff = "diff --git a/src/a.cpp b/src/a.cpp\n--- a/src/a.cpp\n+++ b/src/a.cpp\n@@ -1 +1,2 @@\n int a;\n+int b;\n";
	std::vector<std::string> notes;
	const std::vector<StaticFinding> findings = CheckPullRequest(PrData(), { bad, good }, diff, rules, "feature/x", 3, &notes, nullptr);
	const auto count = [&findings](const char* id) { return std::count_if(findings.begin(), findings.end(), [id](const StaticFinding& f) { return f.check == id; }); };
	EXPECT_EQ(count("commit-subject"), 1);
	EXPECT_EQ(count("subject-length"), 1);
	EXPECT_EQ(count("work-item"), 0);   // the second commit names AB#1234
	EXPECT_EQ(count("tests-touched"), 1);
	for (const StaticFinding& finding : findings)
		if (finding.check == "tests-touched")
			EXPECT_EQ(finding.severity, "note");
	good.body.clear();
	const std::vector<StaticFinding> noItem = CheckPullRequest(PrData(), { good }, diff, rules, "feature/x", 3, nullptr, nullptr);
	EXPECT_EQ(std::count_if(noItem.begin(), noItem.end(), [](const StaticFinding& f) { return f.check == "work-item"; }), 1);
	const std::vector<StaticFinding> byBranch = CheckPullRequest(PrData(), { good }, diff, rules, "story/1234-gripper", 3, nullptr, nullptr);
	EXPECT_EQ(std::count_if(byBranch.begin(), byBranch.end(), [](const StaticFinding& f) { return f.check == "work-item"; }), 0);
	const auto fires = [&](const std::string& branch, const char* id, const PrData& data)
	{
		const std::vector<StaticFinding> got = CheckPullRequest(data, { good }, diff, rules, branch, 3, nullptr, nullptr);
		return std::count_if(got.begin(), got.end(), [id](const StaticFinding& f) { return f.check == id; });
	};
	EXPECT_EQ(fires("story/1234-gripper-retrigger", "branch-name", PrData()), 0);
	EXPECT_EQ(fires("bugfix/77-x", "branch-name", PrData()), 0);
	EXPECT_EQ(fires("feature/x", "branch-name", PrData()), 1);
	EXPECT_EQ(fires("story/1234-" + std::string(60, 'a'), "branch-name", PrData()), 1);   // longer than 60
	PrData toMain;
	toMain.known = true;
	toMain.targetBranch = "main";
	EXPECT_EQ(fires("story/1-a", "target-branch", toMain), 1);
	toMain.targetBranch = "master";
	EXPECT_EQ(fires("story/1-a", "target-branch", toMain), 0);
	// A team rule with the same id overrides the built-in one.
	RuleSet team = LoadRules({}, {});
	ApplyRulesFile(team, R"({"rules":[{"id":"subject-length","kind":"pr","level":1,"severity":"error","options":{"limit":20}}]})", RuleSource::Team);
	EXPECT_EQ(team.Find("subject-length")->limit, 20);
	EXPECT_EQ(team.Find("subject-length")->severity, "error");
}

TEST(PrCheck, DefaultsFollowTheTeamWorkflow)
{
	const RuleSet rules = LoadRules({}, {});
	for (const char* id : { "commit-subject", "subject-length", "branch-name", "target-branch", "work-item", "work-item-title", "pr-description", "tests-touched" })
		EXPECT_NE(rules.Find(id), nullptr) << id;
	EXPECT_EQ(rules.Find("work-item-title")->severity, "note");
	EXPECT_EQ(rules.Find("pr-description")->severity, "note");
	PrCommit commit;
	commit.hash = "abcdef1234567890";
	commit.subject = "feat(axis): add synchronized movement";
	commit.body = "AB#68";
	const auto fires = [&](const PrData& data, const std::string& branch, const char* id)
	{
		const std::vector<StaticFinding> got = CheckPullRequest(data, { commit }, "", rules, branch, 3, nullptr, nullptr);
		return std::count_if(got.begin(), got.end(), [id](const StaticFinding& f) { return f.check == id; });
	};
	// Prefixes story/ bugfix/ refactor/ docs/, at most 60 characters.
	for (const char* branch : { "story/68-axis-synchronized-movement", "bugfix/60-imgui-temp-file-issue", "refactor/209-logging-cleanup", "docs/141-readme-update" })
		EXPECT_EQ(fires(PrData(), branch, "branch-name"), 0) << branch;
	for (const char* branch : { "feature/68-axis", "hotfix/1-x", "story/axis-movement", "Story/68-Axis" })
		EXPECT_EQ(fires(PrData(), branch, "branch-name"), 1) << branch;
	// Work item titles: <Component> - <Short description>; titles are only checked when the copy has them.
	PrData data;
	data.known = true;
	data.id = 7;
	data.description = "What: adds the retrigger. Why: the stage stopped between moves. Please look at the stop path.";
	data.workItemTitles = { "Node Editor - Reorganize node categories", "Profiler - Show node names instead of IDs" };
	EXPECT_EQ(fires(data, "story/1-a", "work-item-title"), 0);
	data.workItemTitles = { "Reorganize node categories", "-Profiler", "Axis -" };
	EXPECT_EQ(fires(data, "story/1-a", "work-item-title"), 3);
	data.workItemTitles.clear();
	std::vector<std::string> notes;
	const std::vector<StaticFinding> unknown = CheckPullRequest(data, { commit }, "", rules, "story/1-a", 3, &notes, nullptr);
	EXPECT_EQ(std::count_if(unknown.begin(), unknown.end(), [](const StaticFinding& f) { return f.check == "work-item-title"; }), 0);
	EXPECT_FALSE(notes.empty());
	// The description: too short to say what, why and what to check is a note.
	data.description = "fix";
	EXPECT_EQ(fires(data, "story/1-a", "pr-description"), 1);
	data.description = "Adds the retrigger so a running move can be replaced. Please check the stop path.";
	EXPECT_EQ(fires(data, "story/1-a", "pr-description"), 0);
	// The merge request targets master.
	data.targetBranch = "develop";
	EXPECT_EQ(fires(data, "story/1-a", "target-branch"), 1);
}

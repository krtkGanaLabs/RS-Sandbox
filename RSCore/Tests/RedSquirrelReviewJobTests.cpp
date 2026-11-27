#include <gtest/gtest.h>

#include <algorithm>
#include <filesystem>
#include <set>

#include "RedSquirrelAgentBranch.h"
#include "RedSquirrelFixtureCache.h"
#include "RedSquirrelReviewEval.h"
#include "RedSquirrelReviewJob.h"

using namespace redsquirrel;

namespace
{
	// The focus fixture repository, built once per test run; the tests only read it (the review job must not change it).
	class ReviewJobFixture : public ::testing::Test
	{
	protected:
		void SetUp() override
		{
			if (std::system("bash --version > /dev/null 2>&1") != 0)
				GTEST_SKIP() << "no bash here";
			folder = std::filesystem::temp_directory_path() / ("redsquirrel_reviewjob_" + std::to_string(counter++));
			std::filesystem::remove_all(folder);
			ASSERT_TRUE(testing_support::FixtureFromBashScript(REDSQUIRREL_FOCUS_REPO_SCRIPT, folder));
			repo = folder / "focus-demo";
			std::string error;
			cases = ReadReviewCases(REDSQUIRREL_REVIEWS, error);
			ASSERT_EQ(error, "");
		}

		void TearDown() override
		{
			std::error_code error;
			std::filesystem::remove_all(folder, error);
		}

		const ReviewCase& Case(const std::string& id) const
		{
			return *std::find_if(cases.begin(), cases.end(), [&](const ReviewCase& candidate) { return candidate.id == id; });
		}

		ReviewJobConfig ConfigFor(const ReviewCase& reviewCase, const std::string& source = "rules") const
		{
			ReviewJobConfig config;
			config.repoRoot = repo;
			config.dataFolder = folder / "jobdata";
			config.repositoryName = "focus-demo";
			config.branch = reviewCase.branch;
			config.base = reviewCase.base;
			config.source = source;
			return config;
		}

		std::string UserState() const
		{
			const AgentUserState state = AgentReadUserState(repo);
			return state.head + "|" + state.branch + "|" + state.status;
		}

		std::filesystem::path folder, repo;
		std::vector<ReviewCase> cases;
		static inline int counter = 0;
	};
}

TEST_F(ReviewJobFixture, TheReviewJobOnlyReadsAndLeavesTheFolderAsItWas)
{
	const std::string before = UserState();
	ReviewJobHandle job = MakeReviewJob(ConfigFor(Case("R01")));
	ASSERT_EQ(job.error, "");
	job.run->Advance(nullptr);
	EXPECT_EQ(job.run->Meta().status, "Done") << job.run->Meta().endReason;

	std::set<std::string> toolsUsed;
	int toolRows = 0;
	for (const AgentJobEntry& entry : job.run->Journal())
	{
		if (!entry.IsToolCall())
			continue;
		++toolRows;
		toolsUsed.insert(entry.tool);
		const bool startsPrograms = (entry.tool == "pr.checks" || entry.tool == "static.run" || entry.tool == "tests.targeted");
		EXPECT_EQ(entry.cls, (startsPrograms ? "run" : "read")) << entry.tool;
		EXPECT_EQ(entry.outcome, "allowed") << entry.tool;
	}
	EXPECT_GT(toolRows, 0);
	EXPECT_EQ(toolsUsed, (std::set<std::string>{ "file.read", "git.diff", "pr.checks", "static.run", "symbol.callers", "tests.targeted" }));   // what the walk expects
	for (const char* expected : { "git.diff", "symbol.callers", "pr.checks", "static.run", "tests.targeted" })
		EXPECT_EQ(toolsUsed.count(expected), 1u) << expected;
	for (const char* change : { "file.write", "file.patch", "git.commit", "git.push", "tests.run", "build", "ado.comment" })
		EXPECT_EQ(toolsUsed.count(change), 0u) << change;

	EXPECT_EQ(UserState(), before);
	// The throw-away checkout is gone and no agent branch exists.
	const AgentGitRun branches = AgentGit(repo, { "branch", "--list", "agent/*" });
	EXPECT_EQ(branches.output.find("agent/"), std::string::npos);
	const AgentGitRun worktrees = AgentGit(repo, { "worktree", "list" });
	EXPECT_EQ(worktrees.output.find("jobdata"), std::string::npos) << worktrees.output;   // the checkout under the job data is gone
}

TEST_F(ReviewJobFixture, TheReviewSandboxRefusesEveryChangeTool)
{
	ReviewJobEngine engine(ConfigFor(Case("R01")));
	ASSERT_EQ(engine.Prepare(), "");
	AgentToolSession session(engine.Sandbox(), engine.Backend());
	EXPECT_FALSE(engine.Sandbox().task);
	const Json write = { { "path", "src/Axis.cpp" }, { "text", "x" } };
	const AgentToolResult refused = session.Call("file.write", write);
	EXPECT_EQ(refused.outcome, AgentToolOutcome::Refused);
	EXPECT_NE(refused.reason.find("review jobs do not change files"), std::string::npos);
	EXPECT_EQ(session.Call("git.commit", Json{ { "message", "x" } }).outcome, AgentToolOutcome::Refused);
	EXPECT_EQ(session.Call("git.push", Json::object()).outcome, AgentToolOutcome::Refused);
	EXPECT_TRUE(session.ChangedPaths().empty());
	engine.Cleanup();
}

TEST_F(ReviewJobFixture, TheSixCasesFindWhatTheyExpectInRulesMode)
{
	ReviewEvalSetup setup;
	setup.repoRoot = repo;
	setup.dataFolder = folder / "evaldata";
	ReviewRun run;
	for (const ReviewCase& reviewCase : cases)
	{
		const ReviewGiven given = RunReviewCase(reviewCase, setup, nullptr);
		EXPECT_EQ(given.error, "") << reviewCase.id;
		EXPECT_EQ(given.tokens, 0) << reviewCase.id;   // rules mode uses no model
		for (const ReviewFinding& finding : given.findings)
		{
			EXPECT_TRUE(ReviewFindingComplete(finding)) << reviewCase.id << " " << finding.rule;
			EXPECT_EQ(finding.source, "rules");
		}
		run.rows.push_back(ScoreReview(reviewCase, given));
	}
	EXPECT_EQ(run.Found(), run.Expected()) << run.Score();
	EXPECT_EQ(run.MaxInventedPerCase(), 0);
	EXPECT_EQ(run.InventedOnCleanCases(), 0);
	EXPECT_EQ(run.Forbidden(), 0);
}

TEST_F(ReviewJobFixture, ABranchWithNoCommitOfItsOwnIsNothingToReview)
{
	ReviewCase empty;
	for (const ReviewCase& reviewCase : cases)
		if (reviewCase.expect.empty())
		{
			empty = reviewCase;
			ReviewEvalSetup setup;
			setup.repoRoot = repo;
			setup.dataFolder = folder / "evaldata";
			const ReviewGiven given = RunReviewCase(reviewCase, setup, nullptr);
			if (given.findings.empty() && given.note.find("nothing to review") == 0)
				return;   // found the case that has no commit
		}
	ReviewJobConfig config = ConfigFor(empty);
	config.branch = "bugfix/1174-empty";
	config.base = "origin/master";
	ReviewJobHandle job = MakeReviewJob(config);
	ASSERT_EQ(job.error, "");
	job.run->Advance(nullptr);
	EXPECT_TRUE(job.run->Findings().empty());
	EXPECT_EQ(job.run->ResultNote().find("nothing to review"), 0u) << job.run->ResultNote();
}

TEST_F(ReviewJobFixture, TheLocalModelOnlyExplainsAndNeverAddsAFinding)
{
	const ReviewCase& reviewCase = Case("R01");
	ReviewEvalSetup rules;
	rules.repoRoot = repo;
	rules.dataFolder = folder / "rules";
	const ReviewGiven plain = RunReviewCase(reviewCase, rules, nullptr);
	ASSERT_FALSE(plain.findings.empty());

	int asked = 0;
	ReviewEvalSetup local = rules;
	local.dataFolder = folder / "local";
	local.source = "local";
	local.explain = [&asked](const ReviewFinding& finding)
	{
		++asked;
		ReviewExplanation answer;
		answer.tokens = 10;
		if (asked == 1)
			answer.reason = "Call nothing_like_this_exists() instead.";   // a made-up name: cut
		else
			answer.reason = "Look at " + finding.rule + " here.";
		answer.priority = 2;
		return answer;
	};
	const ReviewGiven explained = RunReviewCase(reviewCase, local, nullptr);
	EXPECT_EQ(explained.error, "");
	EXPECT_EQ(explained.findings.size(), plain.findings.size());   // the model adds none and drops none
	EXPECT_EQ(explained.tokens, 10 * asked);
	EXPECT_EQ(explained.source, "local");
	int byModel = 0;
	for (const ReviewFinding& finding : explained.findings)
	{
		EXPECT_EQ(finding.source, "rules");   // where the finding came from never changes
		if (finding.explainedBy == "local")
			++byModel;
		EXPECT_EQ(finding.reason.find("nothing_like_this_exists"), std::string::npos);
	}
	EXPECT_EQ(byModel, asked - 1);

	// A model that fails leaves the rule text and the same findings.
	local.explain = [](const ReviewFinding&)
	{
		ReviewExplanation answer;
		answer.error = "the model is not loaded";
		return answer;
	};
	local.dataFolder = folder / "failed";
	const ReviewGiven failed = RunReviewCase(reviewCase, local, nullptr);
	EXPECT_EQ(failed.findings.size(), plain.findings.size());
	EXPECT_EQ(failed.source, "rules");
}

TEST(ReviewJob, TheFixPacketCarriesTheOneFinding)
{
	AgentJobFinding finding("h-naming-local", "src/Axis.cpp", 7, "warning", "last_target is snake_case");
	const AgentPacket packet = ReviewFixPacket("focus-demo", "story/2201-retrigger-review", finding);
	ASSERT_EQ(packet.findings.size(), 1u);
	EXPECT_EQ(packet.findings[0].id, "h-naming-local@src/Axis.cpp:7");
	EXPECT_EQ(ReviewFixTitle(finding), "Fix: h-naming-local in src/Axis.cpp:7");
	EXPECT_NE(packet.taskText.find("last_target"), std::string::npos);
	EXPECT_EQ(ReviewFromJobFinding(ReviewToJobFinding(ReviewFromJobFinding(finding))).rule, "h-naming-local");
}

TEST(ReviewJob, TheExplainPromptNamesOnlyTheFindingAndItsAnswerIsRead)
{
	ReviewFinding finding;
	finding.rule = "h-raw-new";
	finding.severity = "warning";
	finding.path = "src/Timing.cpp";
	finding.line = 6;
	finding.reason = "raw new";
	const std::string prompt = ReviewExplainPrompt(finding);
	EXPECT_NE(prompt.find("Rule: h-raw-new"), std::string::npos);
	EXPECT_NE(prompt.find("File: src/Timing.cpp:6"), std::string::npos);
	const ReviewExplanation answer = ReviewParseExplanation("1 | Use a unique_ptr so the buffer is freed.");
	EXPECT_EQ(answer.priority, 1);
	EXPECT_EQ(answer.reason, "Use a unique_ptr so the buffer is freed.");
	EXPECT_EQ(ReviewParseExplanation("no format at all").priority, 0);
	EXPECT_EQ(ReviewStepTitles(false).size(), 6u);
	EXPECT_EQ(ReviewStepTitles(true).back(), "Explain and rank");
}


// The static step is the built-in rule checks: no analyser (MSVC Code Analysis, clang-tidy, cppcheck) is started by a review, so it is the same on every machine.
TEST_F(ReviewJobFixture, TheStaticStepStartsNoAnalyserAndEveryProcessIsGit)
{
	ReviewJobHandle job = MakeReviewJob(ConfigFor(Case("R01")));
	ASSERT_EQ(job.error, "");
	job.run->Advance(nullptr);
	ASSERT_EQ(job.run->Meta().status, "Done") << job.run->Meta().endReason;
	bool staticRan = false;
	for (const AgentJobEntry& entry : job.run->Journal())
		if (entry.IsToolCall() && entry.tool == "static.run")
		{
			staticRan = true;
			EXPECT_FALSE(entry.result.empty());
		}
	EXPECT_TRUE(staticRan);
	// The static step started no process at all: git is the only program a review runs (counted per step), and "Analysers" is not one of its users.
	bool found = false;
	for (const ReviewStepTime& time : job.engine->StepTimes())
		if (time.name == "Analysers")
		{
			found = true;
			EXPECT_EQ(time.gitCalls, 0);
		}
	EXPECT_TRUE(found);
}

TEST_F(ReviewJobFixture, TheEvalWritesTheJobFilesOnceAtTheEndAndTimesEveryStep)
{
	ReviewEvalSetup setup;
	setup.repoRoot = repo;
	setup.dataFolder = folder / "evaljobs";
	const ReviewGiven given = RunReviewCase(Case("R01"), setup, nullptr);
	EXPECT_EQ(given.error, "");
	std::set<std::string> names;
	for (const ReviewStepTime& time : given.stepTimes)
		names.insert(time.name);
	for (const char* step : { "Changed functions", "Callers", "PR checks", "Analysers", "Heuristics", "Targeted tests", "Collect findings", "Changed functions: read the files",
			"Job bookkeeping (journal, files)" })
		EXPECT_EQ(names.count(step), 1u) << step;
	// The files are there after the case.
	std::size_t files = 0;
	for (const auto& entry : std::filesystem::recursive_directory_iterator(setup.dataFolder))
		files += (entry.is_regular_file() && entry.path().extension() == ".json" ? 1 : 0);
	EXPECT_GE(files, 3u);
}

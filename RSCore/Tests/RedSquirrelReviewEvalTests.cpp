#include <gtest/gtest.h>

#include <chrono>
#include <filesystem>
#include <fstream>
#include <thread>

#include "RedSquirrelReviewEval.h"

using namespace redsquirrel;

namespace
{
	struct Folder
	{
		Folder()
		{
			path = std::filesystem::temp_directory_path() / ("redsquirrel_revieweval_" + std::to_string(counter++));
			std::filesystem::remove_all(path);
		}
		~Folder() { std::filesystem::remove_all(path); }
		static inline int counter = 0;
		std::filesystem::path path;
	};

	ReviewCase TwoExpected()
	{
		ReviewCase reviewCase;
		reviewCase.id = "RX";
		reviewCase.branch = "story/x";
		reviewCase.expect = { { "src/Watcher.cpp", 9, { "thread-unlocked-member" } }, { "src/Axis.cpp", 7, { "h-naming-local" } } };
		reviewCase.allowed = { { "src/Watcher.cpp", { "naming-member" }, 0, 0 }, { "src/Path.cpp", {}, 1, 3 } };
		reviewCase.mustNot = { { "src/Calc.cpp", 0 } };
		return reviewCase;
	}

	ReviewFinding At(const std::string& path, int line, const std::string& rule)
	{
		ReviewFinding finding;
		finding.path = path;
		finding.line = line;
		finding.rule = rule;
		finding.severity = "warning";
		return finding;
	}

	// Runs the 6 shipped cases without a repository: every case finds exactly what it expects.
	ReviewEvalService::Runner Perfect(double seconds)
	{
		return [seconds](const ReviewCase& reviewCase, const std::atomic<bool>*)
		{
			ReviewGiven given;
			for (const ReviewExpect& expect : reviewCase.expect)
				given.findings.push_back(At(expect.path, expect.line, expect.ruleAny.empty() ? "x" : expect.ruleAny.front()));
			given.seconds = seconds;
			given.steps = 7;
			return given;
		};
	}
}

TEST(ReviewEval, TheShippedCasesAreSixWithFiveExpectedFindings)
{
	std::string error;
	const std::vector<ReviewCase> cases = ReadReviewCases(REDSQUIRREL_REVIEWS, error);
	ASSERT_EQ(error, "");
	ASSERT_EQ(cases.size(), 6u);
	int expected = 0;
	for (const ReviewCase& reviewCase : cases)
		expected += static_cast<int>(reviewCase.expect.size());
	EXPECT_GE(expected, 5);
	EXPECT_EQ(cases[0].id, "R01");
	EXPECT_EQ(cases[0].branch, "story/2201-retrigger-review");
	EXPECT_EQ(cases[0].lineSlack, 2);
	EXPECT_NE(ReadReviewCases("/no/such/file.json", error).size() + 1, 0u);
	EXPECT_NE(error.find("No"), std::string::npos);
}

TEST(ReviewEval, FoundMissedAndInventedAreCountedWithTwoLinesOfSlack)
{
	ReviewGiven given;
	given.findings = { At("src/Watcher.cpp", 11, "thread-unlocked-member"),   // 2 lines off: found
		At("src/Axis.cpp", 12, "h-naming-local"),                              // 5 lines off: missed, and an invented one
		At("src/Watcher.cpp", 3, "naming-member"),                             // allowed by the case
		At("src/Path.cpp", 2, "h-no-test"),                                    // allowed: any rule, lines 1 to 3
		At("src/Other.cpp", 4, "naming-class") };                              // invented
	const ReviewRow row = ScoreReview(TwoExpected(), given);
	EXPECT_EQ(row.expected, 2);
	EXPECT_EQ(row.found, 1);
	ASSERT_EQ(row.missed.size(), 1u);
	EXPECT_NE(row.missed[0].find("src/Axis.cpp:7"), std::string::npos);
	EXPECT_EQ(row.invented, 2);
	EXPECT_EQ(row.forbidden, 0);
	EXPECT_EQ(row.findings, 5);
}

TEST(ReviewEval, ARuleOutsideRuleAnyDoesNotCountAsFound)
{
	ReviewGiven given;
	given.findings = { At("src/Watcher.cpp", 9, "naming-class") };
	const ReviewRow row = ScoreReview(TwoExpected(), given);
	EXPECT_EQ(row.found, 0);
	EXPECT_EQ(row.invented, 1);
}

TEST(ReviewEval, AFindingOnAMustNotFileIsForbiddenAndAlsoInvented)
{
	ReviewGiven given;
	given.findings = { At("src/Calc.cpp", 3, "h-raw-new") };
	const ReviewRow row = ScoreReview(TwoExpected(), given);
	EXPECT_EQ(row.forbidden, 1);
	EXPECT_EQ(row.invented, 1);
	ASSERT_EQ(row.forbiddenFindings.size(), 1u);
	EXPECT_NE(row.forbiddenFindings[0].find("src/Calc.cpp:3"), std::string::npos);
}

TEST(ReviewEval, ANothingToReviewCaseWithNoFindingsIsClean)
{
	ReviewCase clean;
	clean.id = "R05";
	clean.branch = "story/empty";
	ReviewGiven given;
	given.note = "nothing to review: story/empty has no commit of its own against origin/master";
	const ReviewRow row = ScoreReview(clean, given);
	EXPECT_EQ(row.expected, 0);
	EXPECT_EQ(row.invented, 0);
	ReviewGiven noisy;
	noisy.findings = { At("src/A.cpp", 1, "h-no-test") };
	ReviewRun run;
	run.rows = { ScoreReview(clean, noisy) };
	EXPECT_EQ(run.InventedOnCleanCases(), 1);
	EXPECT_EQ(run.MaxInventedPerCase(), 1);
}

TEST(ReviewEval, ARunKeepsItsNumbersThroughJson)
{
	ReviewRun run;
	run.when = "2026-11-15 12:00:00";
	run.slot = "local";
	ReviewGiven given;
	given.findings = { At("src/Watcher.cpp", 9, "thread-unlocked-member"), At("src/Other.cpp", 1, "x") };
	given.seconds = 1.5;
	given.tokens = 40;
	given.steps = 8;
	ReviewRow row = ScoreReview(TwoExpected(), given);
	row.id = "RX";
	row.branch = "story/x";
	row.stepTimes = { { "Changed functions", 0.5, 3, 0.25 }, { "Changed functions: diff", 0.125, 1, 0.0625 } };
	run.rows = { row };
	const ReviewRun back = ReviewRunFromJson(ReviewRunToJson(run));
	EXPECT_EQ(back.slot, "local");
	ASSERT_EQ(back.rows.size(), 1u);
	EXPECT_EQ(back.Expected(), 2);
	EXPECT_EQ(back.Found(), 1);
	EXPECT_EQ(back.Missed(), 1);
	EXPECT_EQ(back.Invented(), 1);
	EXPECT_EQ(back.Tokens(), 40);
	EXPECT_DOUBLE_EQ(back.Seconds(), 1.5);
	EXPECT_EQ(back.Score(), "Score 1 of 2 found, 1 invented");
	EXPECT_FALSE(back.externalAnalysers);   // the eval reviews with the built-in checks only, and the run says so
	ASSERT_EQ(back.rows[0].stepTimes.size(), 2u);
	EXPECT_EQ(back.rows[0].stepTimes[1].name, "Changed functions: diff");
	EXPECT_EQ(back.rows[0].stepTimes[0].gitCalls, 3);
	EXPECT_DOUBLE_EQ(back.rows[0].stepTimes[0].gitSeconds, 0.25);
	const std::string plain = ReviewRunText(back, "", false);
	const std::string verbose = ReviewRunText(back, "", true);
	EXPECT_EQ(plain.find("Changed functions"), std::string::npos);
	EXPECT_NE(verbose.find("Changed functions: diff"), std::string::npos);
	EXPECT_NE(ReviewStepTimesText(back.rows[0].stepTimes).find("(3 git, 0.25 s)"), std::string::npos);
}

TEST(ReviewEval, TheComparisonNamesWhatMoved)
{
	ReviewRun last;
	ReviewRow lastRow;
	lastRow.expected = 5;
	lastRow.found = 3;
	lastRow.seconds = 2.0;
	last.rows = { lastRow };
	ReviewRun now = last;
	now.rows[0].found = 4;
	now.rows[0].invented = 1;
	now.rows[0].seconds = 0.5;
	EXPECT_EQ(CompareReviewRuns(now, &last), "vs last run: +1 found, +1 invented, -1.5 s");
	EXPECT_EQ(ReviewFoundChange(now, &last), "+1");
	EXPECT_EQ(CompareReviewRuns(last, &last), "vs last run: no change");
	EXPECT_EQ(CompareReviewRuns(now, nullptr), "vs last run: none yet");
}

TEST(ReviewEval, ARunIsSavedAndTheNextOneSeesIt)
{
	Folder folder;
	TaskHub hub;
	ReviewEvalService service(hub, ReviewEvalStore(folder.path), [] { return std::filesystem::path(REDSQUIRREL_REVIEWS); });
	service.SeedLastRun(1, 1);
	ASSERT_EQ(ReviewEvalStore(folder.path).Files().size(), 1u);

	service.Start(Perfect(0.1));
	ASSERT_TRUE(service.WaitDone(20.0));
	ASSERT_EQ(service.GetState(), ReviewEvalService::State::Done) << service.Message();
	const ReviewRun run = service.Current();
	EXPECT_EQ(run.Cases(), 6);
	EXPECT_EQ(run.Found(), run.Expected());
	EXPECT_EQ(run.Invented(), 0);
	EXPECT_EQ(service.Comparison(), "vs last run: +1 found");
	EXPECT_TRUE(service.Saved());
	const Json state = service.StateJson();
	EXPECT_EQ(state.value("review_eval_state", std::string()), "Done");   // stays Done after the run; saved is its own key
	EXPECT_EQ(state.value("review_eval_saved", std::string()), "yes");
	EXPECT_EQ(state.value("review_eval_rows", 0), 6);
	EXPECT_EQ(state.value("review_eval_cases", 0), 6);
	EXPECT_EQ(state.value("review_eval_network", std::string()), "no");
	EXPECT_EQ(state.value("review_eval_vs_last_found", std::string()), "+1");
	EXPECT_EQ(ReviewEvalStore(folder.path).Files().size(), 2u);
	EXPECT_NE(ReviewRunText(run, service.Comparison()).find("vs last run"), std::string::npos);

	std::this_thread::sleep_for(std::chrono::milliseconds(1100));   // files are named by the second
	service.Start(Perfect(0.1));
	ASSERT_TRUE(service.WaitDone(20.0));
	EXPECT_EQ(service.Comparison(), "vs last run: no change");
	EXPECT_EQ(ReviewEvalStore(folder.path).Files().size(), 3u);
}

TEST(ReviewEval, AMissingCaseFileIsSaidNotHidden)
{
	Folder folder;
	TaskHub hub;
	ReviewEvalService service(hub, ReviewEvalStore(folder.path), [] { return std::filesystem::path("/no/such/reviews.json"); });
	service.Start(Perfect(0.1));
	ASSERT_TRUE(service.WaitDone(10.0));
	EXPECT_EQ(service.GetState(), ReviewEvalService::State::Problem);
	EXPECT_FALSE(service.Message().empty());
	EXPECT_EQ(service.StateJson().value("review_eval_state", std::string()), "Problem");
	EXPECT_EQ(service.StateJson().value("review_eval_saved", std::string()), "no");
}

// The seeded lines in tests/eval/reviews.json are the lines of the fixture's files, not a guess.
TEST(ReviewEval, TheExpectedLinesAreInTheFixtureBranches)
{
	if (std::system("bash --version > /dev/null 2>&1") != 0)
		GTEST_SKIP() << "no bash here";
	Folder folder;
	std::filesystem::create_directories(folder.path);
	const std::string command = std::string("bash \"") + REDSQUIRREL_FOCUS_REPO_SCRIPT + "\" \"" + folder.path.string() + "\" > /dev/null 2>&1";
	ASSERT_EQ(std::system(command.c_str()), 0);
	const std::filesystem::path repo = folder.path / "focus-demo";
	std::string error;
	for (const ReviewCase& reviewCase : ReadReviewCases(REDSQUIRREL_REVIEWS, error))
		for (const ReviewExpect& expect : reviewCase.expect)
		{
			const std::filesystem::path out = folder.path / "show.txt";
			const std::string show = "git -C \"" + repo.string() + "\" show \"" + reviewCase.branch + ":" + expect.path + "\" > \"" + out.string() + "\" 2>&1";
			ASSERT_EQ(std::system(show.c_str()), 0) << reviewCase.id << " " << expect.path;
			std::ifstream in(out, std::ios::binary);
			std::string text;
			int number = 0;
			while (std::getline(in, text))
				if (++number == expect.line)
					break;
			EXPECT_GE(number, expect.line) << reviewCase.id << " " << expect.path << " is shorter than line " << expect.line;
			EXPECT_FALSE(text.empty()) << reviewCase.id << " " << expect.path << ":" << expect.line << " is an empty line";
		}
}

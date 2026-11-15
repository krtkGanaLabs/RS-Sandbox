#include <gtest/gtest.h>

#include <filesystem>
#include <fstream>

#include "RedSquirrelAnswerEval.h"
#include "RedSquirrelFakeLlama.h"

using namespace redsquirrel;

namespace
{
	AnswerEvalService::Answerer Canned(double seconds)
	{
		return [seconds](const AnswerCase& question, const std::atomic<bool>*)
		{
			AnswerGiven given;
			given.text = FakeLlamaServer::CannedAnswer(question.question);
			given.source = "local";
			given.seconds = seconds;
			given.tokens = 20;
			return given;
		};
	}

	struct Folder
	{
		Folder()
		{
			path = std::filesystem::temp_directory_path() / ("redsquirrel_answereval_" + std::to_string(counter++));
			std::filesystem::remove_all(path);
		}
		~Folder() { std::filesystem::remove_all(path); }
		static inline int counter = 0;
		std::filesystem::path path;
	};
}

TEST(AnswerEval, TheShippedQuestionsAreThreeWithFacts)
{
	std::string error;
	const std::vector<AnswerCase> cases = ReadAnswerCases(REDSQUIRREL_ANSWERS, error);
	ASSERT_EQ(error, "");
	ASSERT_EQ(cases.size(), 3u);
	EXPECT_EQ(cases[0].question, "what does llama_decode do");
	EXPECT_FALSE(cases[2].forbid.empty());
	EXPECT_NE(ReadAnswerCases("/no/such/file.json", error).size() + 1, 0u);
	EXPECT_NE(error.find("No question file"), std::string::npos);
}

TEST(AnswerEval, FactsHitAndMadeUpNamesAreCounted)
{
	AnswerCase question{ "free", "which function frees a llama_context", { "llama_free", "llama_context", "llama_kv_cache" }, { "llama_context_destroy" } };
	AnswerGiven given;
	given.text = "LLAMA_FREE releases a llama_context. Newer code calls llama_context_destroy.";
	given.source = "local";
	given.seconds = 1.5;
	given.tokens = 12;
	const AnswerRow row = ScoreAnswer(question, given);
	EXPECT_EQ(row.expected, 3);
	EXPECT_EQ(row.hits, 2);   // without regard to case
	EXPECT_EQ(row.missing, std::vector<std::string>{ "llama_kv_cache" });
	EXPECT_EQ(row.madeUp, 1);
	EXPECT_EQ(row.madeUpFacts, std::vector<std::string>{ "llama_context_destroy" });
	EXPECT_EQ(row.source, "local");

	// With the index at hand a name it does not know is made up too, and so is a file that is not there.
	given.text = "llama_free is in llama_made_up.cpp and llama_context is real.";
	const auto known = [](const std::string& name) { return name == "llama_free" || name == "llama_context"; };
	const AnswerRow checked = ScoreAnswer(question, given, known);
	EXPECT_EQ(checked.madeUpFacts, std::vector<std::string>{ "llama_made_up.cpp" });

	given.error = "The local model is off";
	EXPECT_EQ(ScoreAnswer(question, given).hits, 0);   // an error answers nothing
}

TEST(AnswerEval, TheRunIsComparedWithTheLastOne)
{
	AnswerRun last;
	last.rows.push_back({ "a", "q", "local", 3, 2, {}, 0, {}, 2.0, 10, {} });
	AnswerRun now;
	now.rows.push_back({ "a", "q", "local", 3, 3, {}, 0, {}, 1.6, 10, {} });
	EXPECT_EQ(CompareAnswerRuns(now, &last), "vs last run: +1 fact, -0.4 s");
	EXPECT_EQ(CompareAnswerRuns(now, nullptr), "vs last run: none yet");
	now.rows[0].seconds = 2.0;
	now.rows[0].madeUp = 1;
	now.rows[0].hits = 0;
	EXPECT_EQ(CompareAnswerRuns(now, &last), "vs last run: -2 facts, +1 made up");
	EXPECT_EQ(CompareAnswerRuns(last, &last), "vs last run: no change");
	EXPECT_EQ(now.Score(), "Score 0 of 3 facts, 1 made up");

	const AnswerRun back = AnswerRunFromJson(AnswerRunToJson(last));
	EXPECT_EQ(back.rows.size(), 1u);
	EXPECT_EQ(back.Hits(), 2);
	EXPECT_DOUBLE_EQ(back.Seconds(), 2.0);
}

TEST(AnswerEval, ARunIsSavedAndTheNextOneSeesIt)
{
	Folder folder;
	TaskHub hub;
	AnswerEvalService service(hub, AnswerEvalStore(folder.path), [] { return std::filesystem::path(REDSQUIRREL_ANSWERS); });

	// An earlier result with one fact fewer than today, seeded for the walk.
	service.SeedLastRun(Canned(2.0), 1, 1, 2.0);
	ASSERT_EQ(AnswerEvalStore(folder.path).Files().size(), 1u);

	service.Start(Canned(1.6));
	ASSERT_TRUE(service.WaitDone(10.0));
	ASSERT_EQ(service.GetState(), AnswerEvalService::State::Done) << service.Message();
	const AnswerRun run = service.Current();
	EXPECT_EQ(run.rows.size(), 3u);
	EXPECT_EQ(run.Expected(), 9);
	EXPECT_EQ(run.Hits(), 9);
	EXPECT_EQ(run.MadeUp(), 1);   // llama_context_destroy
	EXPECT_EQ(service.Questions(), 3);
	EXPECT_EQ(service.Comparison(), "vs last run: +1 fact, -1.2 s");
	const Json state = service.StateJson();
	EXPECT_EQ(state.value("eval_questions", 0), 3);
	EXPECT_EQ(state.value("eval_hits", 0), 9);
	EXPECT_EQ(state.value("eval_madeup", 0), 1);
	EXPECT_EQ(AnswerEvalStore(folder.path).Files().size(), 2u);

	// Run it again: the run just saved is now the last one, and nothing moved.
	std::this_thread::sleep_for(std::chrono::milliseconds(1100));   // files are named by the second
	service.Start(Canned(1.6));
	ASSERT_TRUE(service.WaitDone(10.0));
	EXPECT_EQ(service.Comparison(), "vs last run: no change");
	EXPECT_EQ(AnswerEvalStore(folder.path).Files().size(), 3u);
}

TEST(AnswerEval, AMissingQuestionFileIsSaidNotHidden)
{
	Folder folder;
	TaskHub hub;
	AnswerEvalService service(hub, AnswerEvalStore(folder.path), [] { return std::filesystem::path("/no/such/answers.json"); });
	service.Start(Canned(1.0));
	ASSERT_TRUE(service.WaitDone(10.0));
	EXPECT_EQ(service.GetState(), AnswerEvalService::State::Problem);
	EXPECT_NE(service.Message().find("No question file"), std::string::npos);
}

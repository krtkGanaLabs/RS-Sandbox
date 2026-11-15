#pragma once

// AnswerEval: a small offline set of questions, each with the facts a right answer names (expect) and the made-up names a wrong
// one invents (forbid). Per answer: facts hit / expected, made-up facts, seconds, tokens, and where the answer came from (the local
// model or the rule-based path). A run is saved under the app data (answereval/<date and time>.json) and compared with the run before.

#include <atomic>
#include <condition_variable>
#include <ctime>
#include <filesystem>
#include <functional>
#include <mutex>
#include <optional>
#include <string>
#include <vector>

#include "RedSquirrelChat.h"
#include "RedSquirrelTaskHub.h"

namespace redsquirrel
{
	struct AnswerCase
	{
		std::string id;
		std::string question;
		std::vector<std::string> expect;
		std::vector<std::string> forbid;
	};

	// What answered a question, and how long it took.
	struct AnswerGiven
	{
		std::string text;
		std::string source;   // "local" or "rules"
		double seconds = 0.0;
		int tokens = 0;
		std::string error;
	};

	struct AnswerRow
	{
		std::string id;
		std::string question;
		std::string source;
		int expected = 0;
		int hits = 0;
		std::vector<std::string> missing;
		int madeUp = 0;
		std::vector<std::string> madeUpFacts;
		double seconds = 0.0;
		int tokens = 0;
		std::string error;
	};

	struct AnswerRun
	{
		std::string when;   // "2026-11-15 12:03:41"
		std::vector<AnswerRow> rows;
		int Expected() const;
		int Hits() const;
		int MadeUp() const;
		double Seconds() const;
		int Tokens() const;
		std::string Score() const;   // "Score 7 of 9 facts, 1 made up"
	};

	std::vector<AnswerCase> ReadAnswerCases(const std::filesystem::path& file, std::string& error);
	// Facts are found without regard to case; a made-up name is a forbid entry in the answer, or (isKnown set) a name_with_underscores
	// or file.cpp / file.h that the index does not know.
	AnswerRow ScoreAnswer(const AnswerCase& question, const AnswerGiven& answer, const std::function<bool(const std::string&)>& isKnown = nullptr);
	// The snake_case words and source file names a text mentions: the things a made-up answer invents (also used by the PR review job's model step).
	std::vector<std::string> AnswerNamedThings(const std::string& text);
	Json AnswerRunToJson(const AnswerRun& run);
	AnswerRun AnswerRunFromJson(const Json& json);
	// "vs last run: +1 fact, -0.4 s" (made up and seconds when they moved); "vs last run: no change"; "vs last run: none yet".
	std::string CompareAnswerRuns(const AnswerRun& now, const AnswerRun* last);

	// The saved runs, one file per run, oldest to newest by name.
	class AnswerEvalStore
	{
	public:
		explicit AnswerEvalStore(std::filesystem::path folder) : folder(std::move(folder)) {}
		static std::filesystem::path DefaultFolder();   // <app data>/answereval
		// Writes the run; the file is named by its time, so two runs on one day both stay.
		std::filesystem::path Save(const AnswerRun& run) const;
		std::optional<AnswerRun> Latest() const;
		std::vector<std::filesystem::path> Files() const;

	private:
		std::filesystem::path folder;
	};

	// The runs with the file name's time stamp: "2026-11-15_120341".
	std::string AnswerEvalStamp(std::time_t when);
	// Where tests/eval/answers.json is: next to the program (data/eval) or in the source tree.
	std::filesystem::path AnswerCasesFile();

	// Runs the questions one after the other on the Background lane and keeps the outcome for the screen. Cases come from a file read at Start.
	class AnswerEvalService
	{
	public:
		using Answerer = std::function<AnswerGiven(const AnswerCase& question, const std::atomic<bool>* cancel)>;
		enum class State { Idle, Running, Done, Problem };

		AnswerEvalService(TaskHub& hub, AnswerEvalStore store, std::function<std::filesystem::path()> casesFile = AnswerCasesFile);
		~AnswerEvalService();
		static AnswerEvalService& Shared();

		// Starts a run; ignored while one runs. The answerer is called off the UI thread.
		void Start(Answerer answerer, std::function<bool(const std::string&)> isKnown = nullptr);
		void Cancel();
		// Saves one earlier run as "last run": every question scored with `answerer`, then `fewer` facts taken away (the first hit of the
		// first rows), at `secondsEach` seconds per question. Deterministic; the walk uses it. `runs` earlier runs are written, each one older.
		void SeedLastRun(const Answerer& answerer, int runs, int fewer, double secondsEach);

		State GetState() const;
		std::string Message() const;       // the problem, or "Question 2 of 3"
		AnswerRun Current() const;         // rows done so far, or the whole run
		std::optional<AnswerRun> Last() const;   // the run before the current one
		std::string Comparison() const;    // vs last run: ...
		int Questions() const;             // the number of questions of the last (or running) run
		bool WaitDone(double seconds) const;
		Json StateJson() const;            // eval_state, eval_questions, eval_hits, eval_madeup

	private:
		void Run(Answerer answerer, std::function<bool(const std::string&)> isKnown, TaskContext& task);

		TaskHub& hub;
		AnswerEvalStore store;
		std::function<std::filesystem::path()> casesFile;
		mutable std::mutex mutex;
		State state = State::Idle;
		std::string message;
		AnswerRun current;
		std::optional<AnswerRun> last;
		int questions = 0;
		std::shared_ptr<std::atomic<bool>> cancel = std::make_shared<std::atomic<bool>>(false);
		std::mutex flightMutex;
		std::condition_variable flightDone;
		int inFlight = 0;
	};
}

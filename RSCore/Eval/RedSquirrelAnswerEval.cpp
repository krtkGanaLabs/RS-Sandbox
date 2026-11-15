#include "RedSquirrelAnswerEval.h"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <cstdio>
#include <fstream>
#include <set>
#include <thread>
#include <sstream>

#include "RedSquirrelPaths.h"

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#endif

namespace redsquirrel
{
	namespace
	{
		std::string Lower(std::string text)
		{
			std::transform(text.begin(), text.end(), text.begin(), [](unsigned char letter) { return static_cast<char>(std::tolower(letter)); });
			return text;
		}

		std::filesystem::path ProgramFolder()
		{
#ifdef _WIN32
			wchar_t path[MAX_PATH] = {};
			const DWORD length = GetModuleFileNameW(nullptr, path, MAX_PATH);
			return (length > 0 ? std::filesystem::path(path).parent_path() : std::filesystem::path());
#else
			std::error_code error;
			const std::filesystem::path self = std::filesystem::read_symlink("/proc/self/exe", error);
			return (error ? std::filesystem::path() : self.parent_path());
#endif
		}

		std::tm LocalTime(std::time_t when)
		{
			std::tm parts{};
#ifdef _WIN32
			localtime_s(&parts, &when);
#else
			localtime_r(&when, &parts);
#endif
			return parts;
		}

		std::string Format(std::time_t when, const char* pattern)
		{
			const std::tm parts = LocalTime(when);
			char text[40] = {};
			std::strftime(text, sizeof(text), pattern, &parts);
			return text;
		}

		bool IsNameCharacter(char letter)
		{
			return std::isalnum(static_cast<unsigned char>(letter)) != 0 || letter == '_' || letter == '.';
		}

		bool IsFileName(const std::string& word)
		{
			for (const char* ending : { ".cpp", ".hpp", ".h", ".c", ".cc" })
			{
				const std::string tail(ending);
				if (word.size() > tail.size() && word.compare(word.size() - tail.size(), tail.size(), tail) == 0)
					return true;
			}
			return false;
		}

		// The names an answer mentions that look like symbols or files: snake_case words and source file names.
		std::vector<std::string> NamedThings(const std::string& text)
		{
			std::vector<std::string> names;
			std::set<std::string> seen;
			std::size_t index = 0;
			while (index < text.size())
			{
				if (!IsNameCharacter(text[index]))
				{
					++index;
					continue;
				}
				std::size_t end = index;
				while (end < text.size() && IsNameCharacter(text[end]))
					++end;
				std::string word = text.substr(index, end - index);
				index = end;
				while (!word.empty() && word.back() == '.')   // a full stop after the name
					word.pop_back();
				const bool snake = word.find('_') != std::string::npos && std::any_of(word.begin(), word.end(), [](unsigned char letter) { return std::isalpha(letter) != 0; });
				if ((snake || IsFileName(word)) && seen.insert(word).second)
					names.push_back(word);
			}
			return names;
		}

		Json Strings(const std::vector<std::string>& values)
		{
			return Json(values);
		}

		std::vector<std::string> StringsOf(const Json& json)
		{
			std::vector<std::string> values;
			if (json.is_array())
				for (const Json& item : json)
					if (item.is_string())
						values.push_back(item.get<std::string>());
			return values;
		}

		std::string OneDecimal(double value)
		{
			char text[32] = {};
			std::snprintf(text, sizeof(text), "%+.1f", value);
			return text;
		}
	}

	std::vector<std::string> AnswerNamedThings(const std::string& text)
	{
		return NamedThings(text);
	}

	int AnswerRun::Expected() const
	{
		int total = 0;
		for (const AnswerRow& row : rows)
			total += row.expected;
		return total;
	}

	int AnswerRun::Hits() const
	{
		int total = 0;
		for (const AnswerRow& row : rows)
			total += row.hits;
		return total;
	}

	int AnswerRun::MadeUp() const
	{
		int total = 0;
		for (const AnswerRow& row : rows)
			total += row.madeUp;
		return total;
	}

	double AnswerRun::Seconds() const
	{
		double total = 0.0;
		for (const AnswerRow& row : rows)
			total += row.seconds;
		return total;
	}

	int AnswerRun::Tokens() const
	{
		int total = 0;
		for (const AnswerRow& row : rows)
			total += row.tokens;
		return total;
	}

	std::string AnswerRun::Score() const
	{
		return "Score " + std::to_string(Hits()) + " of " + std::to_string(Expected()) + " facts, " + std::to_string(MadeUp()) + " made up";
	}

	std::vector<AnswerCase> ReadAnswerCases(const std::filesystem::path& file, std::string& error)
	{
		std::vector<AnswerCase> cases;
		error.clear();
		std::ifstream input(file, std::ios::binary);
		if (!input)
		{
			error = "No question file at " + ToUtf8(file);
			return cases;
		}
		std::stringstream text;
		text << input.rdbuf();
		const Json json = Json::parse(text.str(), nullptr, false);
		if (!json.is_object() || !json.contains("questions") || !json["questions"].is_array())
		{
			error = ToUtf8(file.filename()) + " is not a question file (it needs a \"questions\" list)";
			return cases;
		}
		for (const Json& item : json["questions"])
		{
			if (!item.is_object() || !item.contains("question") || !item["question"].is_string())
				continue;
			AnswerCase one;
			one.question = item["question"].get<std::string>();
			one.id = item.contains("id") && item["id"].is_string() ? item["id"].get<std::string>() : "q" + std::to_string(cases.size() + 1);
			one.expect = StringsOf(item.value("expect", Json::array()));
			one.forbid = StringsOf(item.value("forbid", Json::array()));
			cases.push_back(std::move(one));
		}
		if (cases.empty())
			error = ToUtf8(file.filename()) + " has no questions";
		return cases;
	}

	AnswerRow ScoreAnswer(const AnswerCase& question, const AnswerGiven& answer, const std::function<bool(const std::string&)>& isKnown)
	{
		AnswerRow row;
		row.id = question.id;
		row.question = question.question;
		row.source = answer.source;
		row.expected = static_cast<int>(question.expect.size());
		row.seconds = answer.seconds;
		row.tokens = answer.tokens;
		row.error = answer.error;
		const std::string text = Lower(answer.text);
		for (const std::string& fact : question.expect)
		{
			if (!answer.error.empty() || text.find(Lower(fact)) == std::string::npos)
				row.missing.push_back(fact);
			else
				++row.hits;
		}
		std::set<std::string> found;
		for (const std::string& fact : question.forbid)
			if (!fact.empty() && text.find(Lower(fact)) != std::string::npos && found.insert(Lower(fact)).second)
				row.madeUpFacts.push_back(fact);
		if (isKnown)
			for (const std::string& name : NamedThings(answer.text))
				if (!found.count(Lower(name)) && !isKnown(name))
				{
					found.insert(Lower(name));
					row.madeUpFacts.push_back(name);
				}
		row.madeUp = static_cast<int>(row.madeUpFacts.size());
		return row;
	}

	Json AnswerRunToJson(const AnswerRun& run)
	{
		Json rows = Json::array();
		for (const AnswerRow& row : run.rows)
			rows.push_back({ { "id", row.id }, { "question", row.question }, { "source", row.source }, { "expected", row.expected }, { "hits", row.hits },
				{ "missing", Strings(row.missing) }, { "made_up", row.madeUp }, { "made_up_facts", Strings(row.madeUpFacts) }, { "seconds", row.seconds },
				{ "tokens", row.tokens }, { "error", row.error } });
		return { { "when", run.when }, { "rows", rows } };
	}

	AnswerRun AnswerRunFromJson(const Json& json)
	{
		AnswerRun run;
		if (!json.is_object())
			return run;
		run.when = json.value("when", std::string());
		for (const Json& item : json.value("rows", Json::array()))
		{
			if (!item.is_object())
				continue;
			AnswerRow row;
			row.id = item.value("id", std::string());
			row.question = item.value("question", std::string());
			row.source = item.value("source", std::string());
			row.expected = item.value("expected", 0);
			row.hits = item.value("hits", 0);
			row.missing = StringsOf(item.value("missing", Json::array()));
			row.madeUp = item.value("made_up", 0);
			row.madeUpFacts = StringsOf(item.value("made_up_facts", Json::array()));
			row.seconds = item.value("seconds", 0.0);
			row.tokens = item.value("tokens", 0);
			row.error = item.value("error", std::string());
			run.rows.push_back(std::move(row));
		}
		return run;
	}

	std::string CompareAnswerRuns(const AnswerRun& now, const AnswerRun* last)
	{
		if (last == nullptr || last->rows.empty())
			return "vs last run: none yet";
		std::vector<std::string> parts;
		if (const int facts = now.Hits() - last->Hits(); facts != 0)
			parts.push_back((facts > 0 ? "+" : "") + std::to_string(facts) + (std::abs(facts) == 1 ? " fact" : " facts"));
		if (const int madeUp = now.MadeUp() - last->MadeUp(); madeUp != 0)
			parts.push_back((madeUp > 0 ? "+" : "") + std::to_string(madeUp) + " made up");
		if (const double seconds = now.Seconds() - last->Seconds(); std::abs(seconds) >= 0.05)
			parts.push_back(OneDecimal(seconds) + " s");
		if (parts.empty())
			return "vs last run: no change";
		std::string text = "vs last run: ";
		for (std::size_t index = 0; index < parts.size(); ++index)
			text += (index > 0 ? ", " : "") + parts[index];
		return text;
	}

	std::string AnswerEvalStamp(std::time_t when)
	{
		return Format(when, "%Y-%m-%d_%H%M%S");
	}

	std::filesystem::path AnswerCasesFile()
	{
		std::vector<std::filesystem::path> candidates;
		if (const std::filesystem::path program = ProgramFolder(); !program.empty())
			candidates.push_back(program / "data" / "eval" / "answers.json");
#ifdef REDSQUIRREL_SOURCE_ANSWERS
		candidates.push_back(FromUtf8(REDSQUIRREL_SOURCE_ANSWERS));
#endif
		std::error_code error;
		for (const std::filesystem::path& candidate : candidates)
			if (std::filesystem::is_regular_file(candidate, error))
				return candidate;
		return candidates.empty() ? std::filesystem::path() : candidates.front();
	}

	std::filesystem::path AnswerEvalStore::DefaultFolder()
	{
		return DefaultDataFolder() / "answereval";
	}

	std::vector<std::filesystem::path> AnswerEvalStore::Files() const
	{
		std::vector<std::filesystem::path> files;
		std::error_code error;
		for (const auto& entry : std::filesystem::directory_iterator(folder, error))
			if (entry.is_regular_file(error) && entry.path().extension() == ".json")
				files.push_back(entry.path());
		std::sort(files.begin(), files.end());
		return files;
	}

	std::filesystem::path AnswerEvalStore::Save(const AnswerRun& run) const
	{
		std::error_code error;
		std::filesystem::create_directories(folder, error);
		std::string name = run.when;
		std::replace(name.begin(), name.end(), ' ', '_');
		name.erase(std::remove(name.begin(), name.end(), ':'), name.end());
		if (name.empty())
			name = AnswerEvalStamp(std::time(nullptr));
		std::filesystem::path file = folder / (name + ".json");
		for (int copy = 2; std::filesystem::exists(file, error); ++copy)
			file = folder / (name + "_" + std::to_string(copy) + ".json");
		std::ofstream output(file, std::ios::binary | std::ios::trunc);
		output << AnswerRunToJson(run).dump(1);
		return file;
	}

	std::optional<AnswerRun> AnswerEvalStore::Latest() const
	{
		const std::vector<std::filesystem::path> files = Files();
		for (auto file = files.rbegin(); file != files.rend(); ++file)
		{
			std::ifstream input(*file, std::ios::binary);
			std::stringstream text;
			text << input.rdbuf();
			const Json json = Json::parse(text.str(), nullptr, false);
			if (json.is_object())
				return AnswerRunFromJson(json);
		}
		return std::nullopt;
	}

	AnswerEvalService::AnswerEvalService(TaskHub& hub, AnswerEvalStore store, std::function<std::filesystem::path()> casesFile)
		: hub(hub), store(std::move(store)), casesFile(std::move(casesFile))
	{
	}

	AnswerEvalService::~AnswerEvalService()
	{
		{
			const std::scoped_lock lock(mutex);
			cancel->store(true);
		}
		std::unique_lock<std::mutex> lock(flightMutex);
		flightDone.wait(lock, [this] { return inFlight == 0; });
	}

	AnswerEvalService& AnswerEvalService::Shared()
	{
		static AnswerEvalService service(TaskHub::Instance(), AnswerEvalStore(AnswerEvalStore::DefaultFolder()));
		return service;
	}

	void AnswerEvalService::Start(Answerer answerer, std::function<bool(const std::string&)> isKnown)
	{
		{
			const std::scoped_lock lock(mutex);
			if (state == State::Running)
				return;
			state = State::Running;
			message = "Starting";
			current = {};
			cancel = std::make_shared<std::atomic<bool>>(false);
		}
		{
			const std::scoped_lock lock(flightMutex);
			++inFlight;
		}
		SubmitOptions options;
		options.lane = TaskLane::Background;
		hub.Submit("AnswerEval", TaskKind::Model, [this, answerer = std::move(answerer), isKnown = std::move(isKnown)](TaskContext& task) mutable
		{
			struct Done
			{
				AnswerEvalService& self;
				~Done()
				{
					const std::scoped_lock lock(self.flightMutex);
					--self.inFlight;
					self.flightDone.notify_all();
				}
			} done{ *this };
			Run(std::move(answerer), std::move(isKnown), task);
		}, options);
	}

	void AnswerEvalService::Cancel()
	{
		const std::scoped_lock lock(mutex);
		cancel->store(true);
	}

	void AnswerEvalService::Run(Answerer answerer, std::function<bool(const std::string&)> isKnown, TaskContext& task)
	{
		std::shared_ptr<std::atomic<bool>> stop;
		{
			const std::scoped_lock lock(mutex);
			stop = cancel;
		}
		std::string error;
		const std::vector<AnswerCase> cases = ReadAnswerCases(casesFile ? casesFile() : std::filesystem::path(), error);
		if (!error.empty())
		{
			const std::scoped_lock lock(mutex);
			state = State::Problem;
			message = error;
			return;
		}
		AnswerRun run;
		run.when = Format(std::time(nullptr), "%Y-%m-%d %H:%M:%S");
		{
			const std::scoped_lock lock(mutex);
			last = store.Latest();   // before this run is saved
			questions = static_cast<int>(cases.size());
			current = run;
		}
		for (std::size_t index = 0; index < cases.size(); ++index)
		{
			if (stop->load() || task.Cancelled())
			{
				const std::scoped_lock lock(mutex);
				state = State::Idle;
				message = "Cancelled";
				return;
			}
			{
				const std::scoped_lock lock(mutex);
				message = "Question " + std::to_string(index + 1) + " of " + std::to_string(cases.size());
			}
			task.Progress(static_cast<int>(index), static_cast<int>(cases.size()), cases[index].question);
			AnswerGiven given;
			const auto begin = std::chrono::steady_clock::now();
			try
			{
				given = answerer(cases[index], stop.get());
			}
			catch (const std::exception& problem)
			{
				given.error = problem.what();
			}
			if (given.seconds <= 0.0)
				given.seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - begin).count();
			run.rows.push_back(ScoreAnswer(cases[index], given, isKnown));
			const std::scoped_lock lock(mutex);
			current = run;
		}
		store.Save(run);
		const std::scoped_lock lock(mutex);
		state = State::Done;
		message.clear();
		current = run;
	}

	void AnswerEvalService::SeedLastRun(const Answerer& answerer, int runs, int fewer, double secondsEach)
	{
		std::string error;
		const std::vector<AnswerCase> cases = ReadAnswerCases(casesFile ? casesFile() : std::filesystem::path(), error);
		if (!error.empty())
			return;
		const std::time_t now = std::time(nullptr);
		for (int copy = 0; copy < (std::max)(runs, 1); ++copy)
		{
			AnswerRun run;
			const std::time_t when = now - 2 * ((std::max)(runs, 1) - copy);
			run.when = Format(when, "%Y-%m-%d %H:%M:%S");
			for (const AnswerCase& question : cases)
			{
				AnswerGiven given = answerer(question, nullptr);
				given.seconds = secondsEach;
				run.rows.push_back(ScoreAnswer(question, given));
			}
			// The earlier run knew less: the last facts found are taken away, one more for every older run.
			int remove = fewer + ((std::max)(runs, 1) - 1 - copy);
			for (AnswerRow& row : run.rows)
			{
				while (remove > 0 && row.hits > 0)
				{
					row.missing.push_back("(a fact the earlier run did not find)");
					--row.hits;
					--remove;
				}
			}
			store.Save(run);
		}
		const std::scoped_lock lock(mutex);
		last = store.Latest();
	}

	AnswerEvalService::State AnswerEvalService::GetState() const
	{
		const std::scoped_lock lock(mutex);
		return state;
	}

	std::string AnswerEvalService::Message() const
	{
		const std::scoped_lock lock(mutex);
		return message;
	}

	AnswerRun AnswerEvalService::Current() const
	{
		const std::scoped_lock lock(mutex);
		return current;
	}

	std::optional<AnswerRun> AnswerEvalService::Last() const
	{
		const std::scoped_lock lock(mutex);
		return last;
	}

	std::string AnswerEvalService::Comparison() const
	{
		const std::scoped_lock lock(mutex);
		return CompareAnswerRuns(current, last ? &*last : nullptr);
	}

	int AnswerEvalService::Questions() const
	{
		const std::scoped_lock lock(mutex);
		return questions;
	}

	bool AnswerEvalService::WaitDone(double seconds) const
	{
		const auto until = std::chrono::steady_clock::now() + std::chrono::duration<double>(seconds);
		while (GetState() == State::Running)
		{
			if (std::chrono::steady_clock::now() > until)
				return false;
			std::this_thread::sleep_for(std::chrono::milliseconds(5));
		}
		return true;
	}

	Json AnswerEvalService::StateJson() const
	{
		static const char* const names[] = { "Idle", "Running", "Done", "Problem" };
		const std::scoped_lock lock(mutex);
		return { { "eval_state", names[static_cast<int>(state)] }, { "eval_questions", questions }, { "eval_hits", current.Hits() }, { "eval_madeup", current.MadeUp() } };
	}
}

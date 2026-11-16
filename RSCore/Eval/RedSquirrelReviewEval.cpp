#include "RedSquirrelReviewEval.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <fstream>
#include <set>
#include <sstream>
#include <thread>

#include "RedSquirrelAgentBranch.h"
#include "RedSquirrelAnswerEval.h"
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

		bool RuleIn(const std::vector<std::string>& rules, const std::string& rule)
		{
			return std::find(rules.begin(), rules.end(), rule) != rules.end();
		}

		std::string Place(const std::string& path, int line, const std::string& rule)
		{
			return path + ":" + std::to_string(line) + " " + rule;
		}

		std::string Signed(int value)
		{
			return (value > 0 ? "+" : "") + std::to_string(value);
		}
	}

	int ReviewRun::Expected() const
	{
		int total = 0;
		for (const ReviewRow& row : rows)
			total += row.expected;
		return total;
	}

	int ReviewRun::Found() const
	{
		int total = 0;
		for (const ReviewRow& row : rows)
			total += row.found;
		return total;
	}

	int ReviewRun::Missed() const
	{
		return Expected() - Found();
	}

	int ReviewRun::Invented() const
	{
		int total = 0;
		for (const ReviewRow& row : rows)
			total += row.invented;
		return total;
	}

	int ReviewRun::Forbidden() const
	{
		int total = 0;
		for (const ReviewRow& row : rows)
			total += row.forbidden;
		return total;
	}

	double ReviewRun::Seconds() const
	{
		double total = 0.0;
		for (const ReviewRow& row : rows)
			total += row.seconds;
		return total;
	}

	int ReviewRun::Tokens() const
	{
		int total = 0;
		for (const ReviewRow& row : rows)
			total += row.tokens;
		return total;
	}

	int ReviewRun::Steps() const
	{
		int total = 0;
		for (const ReviewRow& row : rows)
			total += row.steps;
		return total;
	}

	int ReviewRun::MaxInventedPerCase() const
	{
		int most = 0;
		for (const ReviewRow& row : rows)
			most = (std::max)(most, row.invented);
		return most;
	}

	int ReviewRun::InventedOnCleanCases() const
	{
		int total = 0;
		for (const ReviewRow& row : rows)
			if (row.expected == 0)
				total += row.invented;
		return total;
	}

	std::string ReviewRun::Score() const
	{
		return "Score " + std::to_string(Found()) + " of " + std::to_string(Expected()) + " found, " + std::to_string(Invented()) + " invented";
	}

	std::vector<ReviewCase> ReadReviewCases(const std::filesystem::path& file, std::string& error)
	{
		std::vector<ReviewCase> cases;
		error.clear();
		std::ifstream input(file, std::ios::binary);
		if (!input)
		{
			error = "No review case file at " + ToUtf8(file);
			return cases;
		}
		std::stringstream text;
		text << input.rdbuf();
		const Json json = Json::parse(text.str(), nullptr, false);
		if (!json.is_object() || !json.contains("cases") || !json["cases"].is_array())
		{
			error = ToUtf8(file.filename()) + " is not a review case file (it needs a \"cases\" list)";
			return cases;
		}
		for (const Json& item : json["cases"])
		{
			if (!item.is_object() || !item.contains("branch") || !item["branch"].is_string())
				continue;
			ReviewCase one;
			one.id = item.value("id", "R" + std::to_string(cases.size() + 1));
			one.repo = item.value("repo", std::string());
			one.base = item.value("base", std::string());
			one.branch = item["branch"].get<std::string>();
			one.lineSlack = item.value("line_slack", 2);
			for (const Json& entry : item.value("expect", Json::array()))
				if (entry.is_object())
					one.expect.push_back({ entry.value("path", std::string()), entry.value("line", 0), StringsOf(entry.value("rule_any", Json::array())) });
			for (const Json& entry : item.value("allowed", Json::array()))
				if (entry.is_object())
					one.allowed.push_back({ entry.value("path", std::string()), StringsOf(entry.value("rule_any", Json::array())), entry.value("line_from", 0), entry.value("line_to", 0) });
			for (const Json& entry : item.value("must_not", Json::array()))
				if (entry.is_object())
					one.mustNot.push_back({ entry.value("path", std::string()), entry.value("line", 0) });
			cases.push_back(std::move(one));
		}
		if (cases.empty())
			error = ToUtf8(file.filename()) + " has no cases";
		return cases;
	}

	bool ReviewMatchesExpect(const ReviewCase& reviewCase, const ReviewExpect& expect, const ReviewFinding& finding)
	{
		return (finding.path == expect.path && std::abs(finding.line - expect.line) <= reviewCase.lineSlack && RuleIn(expect.ruleAny, finding.rule));
	}

	bool ReviewMatchesAllowed(const ReviewAllowed& allowed, const ReviewFinding& finding)
	{
		if (finding.path != allowed.path)
			return false;
		if (!allowed.ruleAny.empty() && !RuleIn(allowed.ruleAny, finding.rule))
			return false;
		if (allowed.lineFrom > 0 || allowed.lineTo > 0)
			return (finding.line >= allowed.lineFrom && finding.line <= (allowed.lineTo > 0 ? allowed.lineTo : allowed.lineFrom));
		return true;
	}

	bool ReviewOnMustNot(const ReviewCase& reviewCase, const ReviewFinding& finding)
	{
		return std::any_of(reviewCase.mustNot.begin(), reviewCase.mustNot.end(), [&](const ReviewMustNot& place)
			{ return (place.path == finding.path && (place.line == 0 || std::abs(finding.line - place.line) <= reviewCase.lineSlack)); });
	}

	ReviewRow ScoreReview(const ReviewCase& reviewCase, const ReviewGiven& given)
	{
		ReviewRow row;
		row.id = reviewCase.id;
		row.branch = reviewCase.branch;
		row.source = given.source;
		row.expected = static_cast<int>(reviewCase.expect.size());
		row.findings = static_cast<int>(given.findings.size());
		row.seconds = given.seconds;
		row.stepTimes = given.stepTimes;
		row.steps = given.steps;
		row.tokens = given.tokens;
		row.error = given.error;
		for (const ReviewExpect& expect : reviewCase.expect)
		{
			const bool hit = given.error.empty() && std::any_of(given.findings.begin(), given.findings.end(),
				[&](const ReviewFinding& finding) { return ReviewMatchesExpect(reviewCase, expect, finding); });
			if (hit)
				++row.found;
			else
				row.missed.push_back(Place(expect.path, expect.line, expect.ruleAny.empty() ? std::string("?") : expect.ruleAny.front()));
		}
		for (const ReviewFinding& finding : given.findings)
		{
			if (ReviewOnMustNot(reviewCase, finding))
			{
				++row.forbidden;
				++row.invented;
				row.forbiddenFindings.push_back(Place(finding.path, finding.line, finding.rule));
				row.inventedFindings.push_back(Place(finding.path, finding.line, finding.rule));
				continue;
			}
			const bool wanted = std::any_of(reviewCase.expect.begin(), reviewCase.expect.end(), [&](const ReviewExpect& expect) { return ReviewMatchesExpect(reviewCase, expect, finding); });
			const bool tolerated = std::any_of(reviewCase.allowed.begin(), reviewCase.allowed.end(), [&](const ReviewAllowed& allowed) { return ReviewMatchesAllowed(allowed, finding); });
			if (!wanted && !tolerated)
			{
				++row.invented;
				row.inventedFindings.push_back(Place(finding.path, finding.line, finding.rule));
			}
		}
		return row;
	}

	Json ReviewRunToJson(const ReviewRun& run)
	{
		Json rows = Json::array();
		for (const ReviewRow& row : run.rows)
		{
			Json times = Json::array();
			for (const ReviewStepTime& time : row.stepTimes)
				times.push_back({ { "name", time.name }, { "seconds", time.seconds }, { "git_calls", time.gitCalls }, { "git_seconds", time.gitSeconds } });
			rows.push_back({ { "id", row.id }, { "branch", row.branch }, { "source", row.source }, { "expected", row.expected }, { "found", row.found }, { "missed", row.missed },
				{ "invented", row.invented }, { "invented_findings", row.inventedFindings }, { "forbidden", row.forbidden }, { "forbidden_findings", row.forbiddenFindings },
				{ "findings", row.findings }, { "seconds", row.seconds }, { "steps", row.steps }, { "tokens", row.tokens }, { "error", row.error }, { "step_times", times } });
		}
		return { { "when", run.when }, { "slot", run.slot }, { "external_analysers", run.externalAnalysers }, { "rows", rows } };
	}

	ReviewRun ReviewRunFromJson(const Json& json)
	{
		ReviewRun run;
		if (!json.is_object())
			return run;
		run.when = json.value("when", std::string());
		run.slot = json.value("slot", std::string("rules"));
		run.externalAnalysers = json.value("external_analysers", false);
		for (const Json& item : json.value("rows", Json::array()))
		{
			if (!item.is_object())
				continue;
			ReviewRow row;
			row.id = item.value("id", std::string());
			row.branch = item.value("branch", std::string());
			row.source = item.value("source", std::string("rules"));
			row.expected = item.value("expected", 0);
			row.found = item.value("found", 0);
			row.missed = StringsOf(item.value("missed", Json::array()));
			row.invented = item.value("invented", 0);
			row.inventedFindings = StringsOf(item.value("invented_findings", Json::array()));
			row.forbidden = item.value("forbidden", 0);
			row.forbiddenFindings = StringsOf(item.value("forbidden_findings", Json::array()));
			row.findings = item.value("findings", 0);
			row.seconds = item.value("seconds", 0.0);
			row.steps = item.value("steps", 0);
			row.tokens = item.value("tokens", 0);
			row.error = item.value("error", std::string());
			for (const Json& time : item.value("step_times", Json::array()))
				if (time.is_object())
					row.stepTimes.push_back({ time.value("name", std::string()), time.value("seconds", 0.0), time.value("git_calls", 0), time.value("git_seconds", 0.0) });
			run.rows.push_back(std::move(row));
		}
		return run;
	}

	std::string ReviewFoundChange(const ReviewRun& now, const ReviewRun* last)
	{
		if (last == nullptr || last->rows.empty())
			return std::string();
		const int change = now.Found() - last->Found();
		return (change == 0 ? std::string("0") : Signed(change));
	}

	std::string CompareReviewRuns(const ReviewRun& now, const ReviewRun* last)
	{
		if (last == nullptr || last->rows.empty())
			return "vs last run: none yet";
		std::vector<std::string> parts;
		if (const int found = now.Found() - last->Found(); found != 0)
			parts.push_back(Signed(found) + " found");
		if (const int invented = now.Invented() - last->Invented(); invented != 0)
			parts.push_back(Signed(invented) + " invented");
		if (last->Seconds() > 0.0 && now.Seconds() > 0.0)
			if (const double seconds = now.Seconds() - last->Seconds(); std::abs(seconds) >= 0.5 && std::abs(seconds) >= 0.2 * last->Seconds())
				parts.push_back(OneDecimal(seconds) + " s");
		if (parts.empty())
			return "vs last run: no change";
		std::string text = "vs last run: ";
		for (std::size_t index = 0; index < parts.size(); ++index)
			text += (index > 0 ? ", " : "") + parts[index];
		return text;
	}

	std::filesystem::path ReviewEvalStore::DefaultFolder()
	{
		return DefaultDataFolder() / "revieweval";
	}

	std::vector<std::filesystem::path> ReviewEvalStore::Files() const
	{
		std::vector<std::filesystem::path> files;
		std::error_code error;
		for (const auto& entry : std::filesystem::directory_iterator(folder, error))
			if (entry.is_regular_file(error) && entry.path().extension() == ".json")
				files.push_back(entry.path());
		std::sort(files.begin(), files.end());
		return files;
	}

	std::filesystem::path ReviewEvalStore::Save(const ReviewRun& run) const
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
		output << ReviewRunToJson(run).dump(1);
		return file;
	}

	std::optional<ReviewRun> ReviewEvalStore::Latest() const
	{
		const std::vector<std::filesystem::path> files = Files();
		for (auto file = files.rbegin(); file != files.rend(); ++file)
		{
			std::ifstream input(*file, std::ios::binary);
			std::stringstream text;
			text << input.rdbuf();
			const Json json = Json::parse(text.str(), nullptr, false);
			if (json.is_object())
				return ReviewRunFromJson(json);
		}
		return std::nullopt;
	}

	std::filesystem::path ReviewCasesFile()
	{
		std::vector<std::filesystem::path> candidates;
		if (const std::filesystem::path program = ProgramFolder(); !program.empty())
			candidates.push_back(program / "data" / "eval" / "reviews.json");
#ifdef REDSQUIRREL_SOURCE_REVIEWS
		candidates.push_back(FromUtf8(REDSQUIRREL_SOURCE_REVIEWS));
#endif
		std::error_code error;
		for (const std::filesystem::path& candidate : candidates)
			if (std::filesystem::is_regular_file(candidate, error))
				return candidate;
		return candidates.empty() ? std::filesystem::path() : candidates.front();
	}

	ReviewGiven RunReviewCase(const ReviewCase& reviewCase, const ReviewEvalSetup& setup, const std::atomic<bool>* cancel)
	{
		ReviewGiven given;
		given.source = setup.source;
		if (!reviewCase.repo.empty() && ToUtf8(setup.repoRoot.filename()) != reviewCase.repo)
		{
			given.error = "The repository " + reviewCase.repo + " is not the open one (" + ToUtf8(setup.repoRoot.filename()) + ")";
			return given;
		}
		ReviewJobConfig config;
		config.repoRoot = setup.repoRoot;
		config.dataFolder = setup.dataFolder;
		config.repositoryName = ToUtf8(setup.repoRoot.filename());
		config.branch = reviewCase.branch;
		config.base = reviewCase.base;
		config.title = "Review " + reviewCase.branch;
		config.source = setup.source;
		config.explain = setup.explain;
		config.saveOnlyAtEnd = true;   // a case's files are written once; the eval has no use for them while the case runs
		const auto madeAt = std::chrono::steady_clock::now();
		ReviewJobHandle job = MakeReviewJob(config);
		if (!job.error.empty())
		{
			given.error = job.error;
			return given;
		}
		const auto began = std::chrono::steady_clock::now();
		job.run->Advance(cancel);
		given.seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - began).count();
		given.stepTimes = job.engine->StepTimes();
		// What the steps do not account for is the job's own bookkeeping (its journal and saved files) and the making of the job.
		double inSteps = 0.0;
		for (const ReviewStepTime& time : given.stepTimes)
			if (time.name.find(": ") == std::string::npos)
				inSteps += time.seconds;
		given.stepTimes.push_back({ "Job bookkeeping (journal, files)", (std::max)(given.seconds - inSteps, 0.0), 0, 0.0 });
		given.stepTimes.push_back({ "Making the job", std::chrono::duration<double>(began - madeAt).count(), 0, 0.0 });
		const AgentJobMeta meta = job.run->Meta();
		given.steps = meta.budget.stepsUsed;
		given.tokens = meta.budget.tokensUsed;
		given.note = job.run->ResultNote();
		if (meta.status != "Done")
			given.error = (meta.endReason.empty() ? meta.status : meta.endReason);
		for (const AgentJobFinding& finding : job.run->Findings())
			given.findings.push_back(ReviewFromJobFinding(finding));
		if (setup.source == "local" && std::none_of(given.findings.begin(), given.findings.end(), [](const ReviewFinding& finding) { return finding.explainedBy == "local"; }))
			given.source = (given.findings.empty() ? setup.source : "rules");
		return given;
	}

	// ---- the service ---------------------------------------------------------------------------------------------------------------

	ReviewEvalService::ReviewEvalService(TaskHub& hub, ReviewEvalStore store, std::function<std::filesystem::path()> casesFile)
		: hub(hub), store(std::move(store)), casesFile(std::move(casesFile))
	{
	}

	ReviewEvalService::~ReviewEvalService()
	{
		{
			const std::scoped_lock lock(mutex);
			cancel->store(true);
		}
		std::unique_lock<std::mutex> lock(flightMutex);
		flightDone.wait(lock, [this] { return inFlight == 0; });
	}

	ReviewEvalService& ReviewEvalService::Shared()
	{
		static ReviewEvalService service(TaskHub::Instance(), ReviewEvalStore(ReviewEvalStore::DefaultFolder()));
		return service;
	}

	void ReviewEvalService::Start(Runner runner, const std::string& slot)
	{
		{
			const std::scoped_lock lock(mutex);
			if (state == State::Running)
				return;
			state = State::Running;
			message = "Starting";
			current = {};
			savedFile.clear();
			cancel = std::make_shared<std::atomic<bool>>(false);
		}
		{
			const std::scoped_lock lock(flightMutex);
			++inFlight;
		}
		SubmitOptions options;
		options.lane = TaskLane::Background;
		hub.Submit("ReviewEval", TaskKind::Model, [this, runner = std::move(runner), slot](TaskContext& task) mutable
		{
			struct Done
			{
				ReviewEvalService& self;
				~Done()
				{
					const std::scoped_lock lock(self.flightMutex);
					--self.inFlight;
					self.flightDone.notify_all();
				}
			} done{ *this };
			Run(std::move(runner), slot, task);
		}, options);
	}

	void ReviewEvalService::Cancel()
	{
		const std::scoped_lock lock(mutex);
		cancel->store(true);
	}

	void ReviewEvalService::Run(Runner runner, std::string slot, TaskContext& task)
	{
		std::shared_ptr<std::atomic<bool>> stop;
		{
			const std::scoped_lock lock(mutex);
			stop = cancel;
		}
		std::string error;
		const std::vector<ReviewCase> reviewCases = ReadReviewCases(casesFile ? casesFile() : std::filesystem::path(), error);
		if (!error.empty())
		{
			const std::scoped_lock lock(mutex);
			state = State::Problem;
			message = error;
			return;
		}
		ReviewRun run;
		run.when = Format(std::time(nullptr), "%Y-%m-%d %H:%M:%S");
		run.slot = slot;
		{
			const std::scoped_lock lock(mutex);
			last = store.Latest();   // before this run is saved
			cases = static_cast<int>(reviewCases.size());
			current = run;
		}
		for (std::size_t index = 0; index < reviewCases.size(); ++index)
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
				message = "Case " + std::to_string(index + 1) + " of " + std::to_string(reviewCases.size());
			}
			task.Progress(static_cast<int>(index), static_cast<int>(reviewCases.size()), reviewCases[index].id + " " + reviewCases[index].branch);
			ReviewGiven given;
			try
			{
				given = runner(reviewCases[index], stop.get());
			}
			catch (const std::exception& problem)
			{
				given.error = problem.what();
			}
			run.rows.push_back(ScoreReview(reviewCases[index], given));
			const std::scoped_lock lock(mutex);
			current = run;
		}
		const std::filesystem::path file = store.Save(run);
		const std::scoped_lock lock(mutex);
		state = State::Done;
		message.clear();
		current = run;
		savedFile = file;
	}

	void ReviewEvalService::SeedLastRun(int runs, int fewer)
	{
		std::string error;
		const std::vector<ReviewCase> reviewCases = ReadReviewCases(casesFile ? casesFile() : std::filesystem::path(), error);
		if (!error.empty())
			return;
		const int count = (std::max)(runs, 1);
		const std::time_t now = std::time(nullptr);
		for (int copy = 0; copy < count; ++copy)
		{
			ReviewRun run;
			run.when = Format(now - 2 * (count - copy), "%Y-%m-%d %H:%M:%S");
			run.slot = "rules";
			for (const ReviewCase& reviewCase : reviewCases)
			{
				ReviewGiven given;
				for (const ReviewExpect& expect : reviewCase.expect)
				{
					ReviewFinding finding;
					finding.path = expect.path;
					finding.line = expect.line;
					finding.rule = expect.ruleAny.empty() ? std::string("?") : expect.ruleAny.front();
					given.findings.push_back(finding);
				}
				run.rows.push_back(ScoreReview(reviewCase, given));
			}
			// The earlier run knew less: the first findings found are taken away, one more for every older run.
			int remove = fewer + (count - 1 - copy);
			for (ReviewRow& row : run.rows)
			{
				while (remove > 0 && row.found > 0)
				{
					row.missed.push_back("(a finding the earlier run did not find)");
					--row.found;
					--remove;
				}
			}
			store.Save(run);
		}
		const std::scoped_lock lock(mutex);
		last = store.Latest();
	}

	ReviewEvalService::State ReviewEvalService::GetState() const
	{
		const std::scoped_lock lock(mutex);
		return state;
	}

	std::string ReviewEvalService::Message() const
	{
		const std::scoped_lock lock(mutex);
		return message;
	}

	ReviewRun ReviewEvalService::Current() const
	{
		const std::scoped_lock lock(mutex);
		return current;
	}

	std::optional<ReviewRun> ReviewEvalService::Last() const
	{
		const std::scoped_lock lock(mutex);
		return last;
	}

	std::string ReviewEvalService::Comparison() const
	{
		const std::scoped_lock lock(mutex);
		return CompareReviewRuns(current, last ? &*last : nullptr);
	}

	int ReviewEvalService::Cases() const
	{
		const std::scoped_lock lock(mutex);
		return cases;
	}

	bool ReviewEvalService::Saved() const
	{
		const std::scoped_lock lock(mutex);
		std::error_code error;
		return (!savedFile.empty() && std::filesystem::is_regular_file(savedFile, error) && AgentIsInside(store.Folder(), savedFile));
	}

	std::filesystem::path ReviewEvalService::SavedFile() const
	{
		const std::scoped_lock lock(mutex);
		return savedFile;
	}

	bool ReviewEvalService::WaitDone(double seconds) const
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

	Json ReviewEvalService::StateJson() const
	{
		static const char* const names[] = { "Idle", "Running", "Done", "Problem" };
		const std::scoped_lock lock(mutex);
		const bool done = (state == State::Done);
		const std::string change = ReviewFoundChange(current, last ? &*last : nullptr);
		Json json = { { "review_eval_state", names[static_cast<int>(state)] }, { "review_eval_cases", cases }, { "review_eval_expected", current.Expected() },
			{ "review_eval_found", current.Found() }, { "review_eval_missed", current.Missed() }, { "review_eval_invented", current.Invented() },
			{ "review_eval_forbidden", current.Forbidden() }, { "review_eval_seconds", std::round(current.Seconds() * 10.0) / 10.0 }, { "review_eval_tokens", current.Tokens() },
			{ "review_eval_network", "no" },
			{ "review_eval_message", message }, { "review_eval_rows", static_cast<int>(current.rows.size()) } };   // message and rows: where a Running run is
		json["review_eval_found_ok"] = (done && current.Expected() > 0 && current.Found() * 5 >= current.Expected() * 4) ? "yes" : "no";
		json["review_eval_invented_ok"] = (done && current.MaxInventedPerCase() <= 1 && current.InventedOnCleanCases() == 0) ? "yes" : "no";
		json["review_eval_vs_last_found"] = change;
		std::error_code fileError;
		json["review_eval_saved"] = (!savedFile.empty() && std::filesystem::is_regular_file(savedFile, fileError) && AgentIsInside(store.Folder(), savedFile)) ? "yes" : "no";
		return json;
	}

	std::string ReviewStepTimesText(const std::vector<ReviewStepTime>& times)
	{
		std::string text;
		for (const ReviewStepTime& time : times)
		{
			char line[160] = {};
			std::snprintf(line, sizeof(line), "%.2f s  (%d git, %.2f s)", time.seconds, time.gitCalls, time.gitSeconds);
			text += (text.empty() ? "" : "\n") + time.name + "  " + line;
		}
		return text;
	}

	std::string ReviewRunText(const ReviewRun& run, const std::string& comparison, bool verbose)
	{
		std::string text;
		for (const ReviewRow& row : run.rows)
		{
			char seconds[32] = {};
			std::snprintf(seconds, sizeof(seconds), "%.1f s", row.seconds);
			text += row.id + "  " + row.branch + "  found " + std::to_string(row.found) + " of " + std::to_string(row.expected) + "  missed " + std::to_string(row.expected - row.found)
				+ "  invented " + std::to_string(row.invented) + "  " + seconds + "  " + std::to_string(row.tokens) + " tokens  steps " + std::to_string(row.steps)
				+ (row.error.empty() ? "" : "  ERROR: " + row.error) + "\n";
			if (verbose)
			{
				for (const ReviewStepTime& time : row.stepTimes)
				{
					char line[160] = {};
					std::snprintf(line, sizeof(line), "%7.3f s  %2d git %7.3f s", time.seconds, time.gitCalls, time.gitSeconds);
					text += std::string("      ") + line + "  " + time.name + "\n";
				}
			}
			for (const std::string& missed : row.missed)
				text += "      missed: " + missed + "\n";
			for (const std::string& invented : row.inventedFindings)
				text += "      invented: " + invented + "\n";
		}
		text += run.Score() + "\n" + comparison + "\n";
		return text;
	}
}

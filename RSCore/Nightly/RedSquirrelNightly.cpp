#include "RedSquirrelNightly.h"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cstdio>
#include <ctime>
#include <fstream>
#include <set>
#include <sstream>

namespace redsquirrel
{
	namespace
	{
		constexpr std::int64_t kMinutesPerDay = 24 * 60;
		constexpr int kStepCount = 5;
		const char* const kDayNames[7] = { "Mon", "Tue", "Wed", "Thu", "Fri", "Sat", "Sun" };
		const char* const kMonthNames[12] = { "Jan", "Feb", "Mar", "Apr", "May", "Jun", "Jul", "Aug", "Sep", "Oct", "Nov", "Dec" };

		// Days since 1970-01-01 of a calendar date (proleptic Gregorian).
		std::int64_t DaysFromCivil(int year, int month, int day)
		{
			year -= (month <= 2) ? 1 : 0;
			const std::int64_t era = (year >= 0 ? year : year - 399) / 400;
			const std::int64_t yearOfEra = year - era * 400;
			const std::int64_t dayOfYear = (153 * (month + (month > 2 ? -3 : 9)) + 2) / 5 + day - 1;
			const std::int64_t dayOfEra = yearOfEra * 365 + yearOfEra / 4 - yearOfEra / 100 + dayOfYear;
			return era * 146097 + dayOfEra - 719468;
		}

		void CivilFromDays(std::int64_t days, int& year, int& month, int& day)
		{
			days += 719468;
			const std::int64_t era = (days >= 0 ? days : days - 146096) / 146097;
			const std::int64_t dayOfEra = days - era * 146097;
			const std::int64_t yearOfEra = (dayOfEra - dayOfEra / 1460 + dayOfEra / 36524 - dayOfEra / 146096) / 365;
			const std::int64_t dayOfYear = dayOfEra - (365 * yearOfEra + yearOfEra / 4 - yearOfEra / 100);
			const std::int64_t shifted = (5 * dayOfYear + 2) / 153;
			day = static_cast<int>(dayOfYear - (153 * shifted + 2) / 5 + 1);
			month = static_cast<int>(shifted < 10 ? shifted + 3 : shifted - 9);
			year = static_cast<int>(yearOfEra + era * 400 + (month <= 2 ? 1 : 0));
		}

		std::int64_t FloorDiv(std::int64_t value, std::int64_t divisor)
		{
			std::int64_t quotient = value / divisor;
			if ((value % divisor != 0) && ((value < 0) != (divisor < 0)))
				--quotient;
			return quotient;
		}

		std::string Lower(std::string text)
		{
			std::transform(text.begin(), text.end(), text.begin(), [](unsigned char letter) { return static_cast<char>(std::tolower(letter)); });
			return text;
		}

		std::string Number(int value, int width)
		{
			char text[16];
			std::snprintf(text, sizeof(text), "%0*d", width, value);
			return text;
		}

		std::string Seconds(double seconds)
		{
			char text[32];
			std::snprintf(text, sizeof(text), "%.1f s", seconds);
			return text;
		}

		std::string Ref(const NightlyTestRef& test)
		{
			return test.suite.empty() ? test.name : test.suite + "/" + test.name;
		}

		bool Contains(const std::vector<NightlyTestRef>& list, const NightlyTestRef& wanted)
		{
			return std::any_of(list.begin(), list.end(), [&wanted](const NightlyTestRef& test) { return test.suite == wanted.suite && test.name == wanted.name; });
		}

		double SecondsSince(const std::chrono::steady_clock::time_point& start)
		{
			return std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
		}
	}

	std::int64_t NightlyMinutes(const NightlyTime& time)
	{
		return DaysFromCivil(time.year, time.month, time.day) * kMinutesPerDay + time.hour * 60 + time.minute;
	}

	NightlyTime NightlyFromMinutes(std::int64_t minutes)
	{
		const std::int64_t days = FloorDiv(minutes, kMinutesPerDay);
		const int inDay = static_cast<int>(minutes - days * kMinutesPerDay);
		NightlyTime time;
		CivilFromDays(days, time.year, time.month, time.day);
		time.hour = inDay / 60;
		time.minute = inDay % 60;
		return time;
	}

	int NightlyWeekday(const NightlyTime& time)
	{
		const std::int64_t days = DaysFromCivil(time.year, time.month, time.day);
		return static_cast<int>(((days % 7) + 7 + 3) % 7);   // 1970-01-01 was a Thursday
	}

	// Reads digits at text[at...] into value; false when there are none. No sscanf: MSVC flags it (C4996) and warnings are errors.
	static bool ReadDigits(const std::string& text, std::size_t& at, int& value)
	{
		const std::size_t start = at;
		value = 0;
		while (at < text.size() && at - start < 6 && text[at] >= '0' && text[at] <= '9')
			value = value * 10 + (text[at++] - '0');
		return at > start;
	}

	static bool ReadChar(const std::string& text, std::size_t& at, char wanted)
	{
		if (at >= text.size() || text[at] != wanted)
			return false;
		++at;
		return true;
	}

	std::optional<NightlyTime> ParseNightlyTime(const std::string& text)
	{
		int year = 0, month = 0, day = 0, hour = 0, minute = 0;
		std::size_t at = 0;
		if (!ReadDigits(text, at, year) || !ReadChar(text, at, '-') || !ReadDigits(text, at, month) || !ReadChar(text, at, '-') || !ReadDigits(text, at, day))
			return std::nullopt;
		if (!ReadChar(text, at, 'T') && !ReadChar(text, at, ' '))
			return std::nullopt;
		if (!ReadDigits(text, at, hour) || !ReadChar(text, at, ':') || !ReadDigits(text, at, minute))
			return std::nullopt;
		if (month < 1 || month > 12 || day < 1 || day > 31 || hour < 0 || hour > 23 || minute < 0 || minute > 59)
			return std::nullopt;
		NightlyTime time{ year, month, day, hour, minute };
		return (NightlyFromMinutes(NightlyMinutes(time)).day == day ? std::optional<NightlyTime>(time) : std::nullopt);   // 31 Nov is no day
	}

	std::string FormatNightlyTime(const NightlyTime& time)
	{
		return Number(time.year, 4) + "-" + Number(time.month, 2) + "-" + Number(time.day, 2) + " " + Number(time.hour, 2) + ":" + Number(time.minute, 2);
	}

	std::string FormatNightlyDay(const NightlyTime& time)
	{
		return std::string(kDayNames[NightlyWeekday(time)]) + " " + std::to_string(time.day) + " " + kMonthNames[(std::clamp)(time.month, 1, 12) - 1] + " "
			+ Number(time.hour, 2) + ":" + Number(time.minute, 2);
	}

	NightlyTime NightlyNow()
	{
		const std::time_t now = std::time(nullptr);
		std::tm local{};
#ifdef _WIN32
		localtime_s(&local, &now);
#else
		localtime_r(&now, &local);
#endif
		return NightlyTime{ local.tm_year + 1900, local.tm_mon + 1, local.tm_mday, local.tm_hour, local.tm_min };
	}

	std::optional<int> ParseTimeOfDay(const std::string& text)
	{
		int hour = 0, minute = 0;
		std::size_t at = 0;
		if (!ReadDigits(text, at, hour) || !ReadChar(text, at, ':') || !ReadDigits(text, at, minute) || at != text.size() || hour > 23 || minute > 59)
			return std::nullopt;
		return hour * 60 + minute;
	}

	std::string FormatTimeOfDay(int minuteOfDay)
	{
		const int clamped = (std::clamp)(minuteOfDay, 0, 24 * 60 - 1);
		return Number(clamped / 60, 2) + ":" + Number(clamped % 60, 2);
	}

	std::optional<unsigned> ParseNightlyDays(const std::string& text)
	{
		unsigned mask = 0;
		std::string word;
		const auto flush = [&]() -> bool
		{
			if (word.empty())
				return true;
			const std::string wanted = Lower(word);
			word.clear();
			for (int day = 0; day < 7; ++day)
				if (wanted == Lower(kDayNames[day]))
				{
					mask |= (1u << day);
					return true;
				}
			return false;
		};
		for (const char letter : text)
		{
			if (letter == ',' || letter == ' ' || letter == ';')
			{
				if (!flush())
					return std::nullopt;
			}
			else
				word += letter;
		}
		if (!flush() || mask == 0)
			return std::nullopt;
		return mask;
	}

	std::string FormatNightlyDays(unsigned days)
	{
		std::string text;
		for (int day = 0; day < 7; ++day)
			if ((days & (1u << day)) != 0)
				text += (text.empty() ? "" : ",") + std::string(kDayNames[day]);
		return text;
	}

	const char* NightlyDayName(int weekday)
	{
		return kDayNames[(std::clamp)(weekday, 0, 6)];
	}

	std::optional<NightlyTime> NightlyNextRun(const NightlySchedule& schedule, const NightlyTime& now)
	{
		if (!schedule.enabled || (schedule.days & 0x7Fu) == 0)
			return std::nullopt;
		const std::int64_t nowMinutes = NightlyMinutes(now);
		const std::int64_t today = FloorDiv(nowMinutes, kMinutesPerDay);
		for (std::int64_t offset = 0; offset <= 8; ++offset)
		{
			const std::int64_t candidate = (today + offset) * kMinutesPerDay + schedule.minuteOfDay;
			const NightlyTime time = NightlyFromMinutes(candidate);
			if (candidate > nowMinutes && (schedule.days & (1u << NightlyWeekday(time))) != 0)
				return time;
		}
		return std::nullopt;
	}

	std::optional<NightlyTime> NightlyLastDue(const NightlySchedule& schedule, const NightlyTime& now)
	{
		if (!schedule.enabled || (schedule.days & 0x7Fu) == 0)
			return std::nullopt;
		const std::int64_t nowMinutes = NightlyMinutes(now);
		const std::int64_t today = FloorDiv(nowMinutes, kMinutesPerDay);
		for (std::int64_t offset = 0; offset <= 8; ++offset)
		{
			const std::int64_t candidate = (today - offset) * kMinutesPerDay + schedule.minuteOfDay;
			const NightlyTime time = NightlyFromMinutes(candidate);
			if (candidate <= nowMinutes && (schedule.days & (1u << NightlyWeekday(time))) != 0)
				return time;
		}
		return std::nullopt;
	}

	std::optional<NightlyTime> NightlyCatchUp(const NightlySchedule& schedule, const NightlyTime& now, const std::optional<NightlyTime>& lastRun)
	{
		const std::optional<NightlyTime> due = NightlyLastDue(schedule, now);
		if (!due)
			return std::nullopt;
		if (schedule.since && !(*schedule.since < *due))
			return std::nullopt;   // it was switched on after that time: nothing was missed
		if (lastRun && !(*lastRun < *due))
			return std::nullopt;   // a run has happened since
		return due;
	}

	bool NightlyIsSlower(double seconds, double baseline)
	{
		return (baseline > 0.0 && seconds > baseline * 1.2 && seconds - baseline > 0.04);
	}

	const NightlyReport* NightlyBaseline(const std::vector<NightlyReport>& newestFirst)
	{
		for (const NightlyReport& report : newestFirst)
			if (report.overall != kNightlyStopped)
				return &report;
		return nullptr;
	}

	namespace
	{
		// Runs one suite, then the rerun of what failed: failed then passed is flaky, failed twice is failed.
		NightlySuiteReport RunSuite(const NightlySuite& suite, const std::atomic<bool>& cancel, std::vector<NightlyTestRef>& failed, std::vector<NightlyTestRef>& flaky)
		{
			NightlySuiteReport report;
			report.name = suite.name;
			report.tier = suite.tier;
			report.part = suite.part;
			report.log = suite.log;
			const auto start = std::chrono::steady_clock::now();
			if (!suite.approved || !suite.run)
			{
				report.waiting = true;
				return report;
			}
			const auto skip = [&report](const std::string& reason)
			{
				constexpr const char* kWaiting = "waiting for approval";
				if (reason.rfind(kWaiting, 0) == 0)
					report.waiting = true;
				else
					report.skipped = 1;
				report.skipReason = reason;
			};
			if (suite.skipBefore)
				if (const std::string reason = suite.skipBefore(); !reason.empty())
				{
					skip(reason);
					return report;
				}
			const std::vector<NightlyTest> first = suite.run({}, cancel);
			if (suite.skipAfter)
				if (const std::string reason = suite.skipAfter(); !reason.empty())
				{
					skip(reason);
					report.seconds = SecondsSince(start);
					return report;
				}
			std::vector<std::string> failedFirst;
			for (const NightlyTest& test : first)
			{
				if (test.state == NightlyTestState::Passed)
					++report.passed;
				else if (test.state == NightlyTestState::Skipped)
					++report.skipped;
				else
					failedFirst.push_back(test.name);
			}
			if (!failedFirst.empty() && !cancel.load())
			{
				const std::vector<NightlyTest> second = suite.run(failedFirst, cancel);   // one rerun per failed test
				report.rerunLog = suite.rerunLog;
				for (const std::string& name : failedFirst)
				{
					const bool passedNow = std::any_of(second.begin(), second.end(),
						[&name](const NightlyTest& test) { return test.name == name && test.state == NightlyTestState::Passed; });
					if (passedNow)
					{
						++report.flaky;
						report.flakyNames.push_back(name);
						flaky.push_back({ suite.name, name });
					}
					else
					{
						++report.failed;
						report.failedNames.push_back(name);
						failed.push_back({ suite.name, name });
					}
				}
			}
			else
				for (const std::string& name : failedFirst)
				{
					++report.failed;   // stopped before the rerun: it counts as it stands
					report.failedNames.push_back(name);
					failed.push_back({ suite.name, name });
				}
			report.seconds = SecondsSince(start);
			return report;
		}
	}

	namespace
	{
		// The sub-steps of Run suites: the suites of one part together (Unit tests, Click-through tests, TestBench suites).
		std::vector<NightlyStepReport> PartsOf(const std::vector<NightlySuiteReport>& suites, bool stopped)
		{
			static const struct { const char* id; const char* title; } kParts[] = { { "unit", "Unit tests" }, { "ui", "Click-through tests" }, { "testbench", "TestBench suites" } };
			std::vector<NightlyStepReport> parts;
			for (const auto& known : kParts)
			{
				NightlyStepReport part;
				part.id = known.id;
				part.title = known.title;
				int ran = 0, failed = 0, flaky = 0, passed = 0, skipped = 0, waiting = 0, total = 0;
				std::string skipNote;
				for (const NightlySuiteReport& suite : suites)
				{
					if (suite.part != known.id)
						continue;
					++total;
					part.seconds += suite.seconds;
					failed += suite.failed;
					flaky += suite.flaky;
					passed += suite.passed;
					if (suite.waiting)
						++waiting;
					else if (!suite.skipReason.empty())
					{
						++skipped;
						if (skipNote.empty())
							skipNote = suite.skipReason;
					}
					else
						++ran;
				}
				if (total == 0)
					continue;
				part.state = stopped ? "stopped" : failed > 0 ? "failed" : ran == 0 ? "skipped" : "passed";
				part.note = std::to_string(passed) + " passed, " + std::to_string(failed) + " failed";
				if (flaky > 0)
					part.note += ", " + std::to_string(flaky) + " flaky";
				if (skipped > 0)
					part.note += ", " + std::to_string(skipped) + " skipped";
				if (waiting > 0)
					part.note += ", " + std::to_string(waiting) + " waiting for approval";
				if (ran == 0 && !skipNote.empty())
					part.note = skipNote;
				parts.push_back(std::move(part));
			}
			return parts;
		}
	}

	namespace
	{
		const struct { const char* id; const char* title; } kStepTitles[kStepCount] = { { "build", "Build" }, { "suites", "Run suites" },
			{ "static", "Static analysis" }, { "scale", "Scale benchmark" }, { "report", "Morning report" } };
	}

	NightlyRunner::NightlyRunner(NightlyPlan plan, const NightlyReport* previous, const std::atomic<bool>& cancel, NightlyProgress progress)
		: plan(std::move(plan)), cancel(cancel), progress(std::move(progress)), start(std::chrono::steady_clock::now())
	{
		if (previous != nullptr)
			baseline = *previous;
	}

	void NightlyRunner::RunStep(int index)
	{
		if (index < 0 || index >= kStepCount - 1 || index < next || finished)
			return;
		while (next < index)
			RunStep(next);   // the steps before it, in order
		++next;
		NightlyStepReport step;
		step.id = kStepTitles[index].id;
		step.title = kStepTitles[index].title;
		const NightlyStepRun* runner = index == 0 ? &plan.build : index == 2 ? &plan.staticAnalysis : index == 3 ? &plan.scale : nullptr;
		const bool isOff = (index == 1) ? plan.suites.empty() : !(*runner);
		if (isOff)
			step.state = "off";
		else if (cancel.load())
			step.state = "skipped";
		else
		{
			if (progress)
				progress(index + 1, kStepCount, step.title);
			const auto stepStart = std::chrono::steady_clock::now();
			bool ok = true;
			bool skipped = false;
			if (index == 1)
			{
				for (const NightlySuite& suite : plan.suites)
				{
					if (cancel.load())
						break;
					report.suites.push_back(RunSuite(suite, cancel, report.failed, report.flaky));
				}
				ok = report.failed.empty();
				step.note = std::to_string(report.suites.size()) + " of " + std::to_string(plan.suites.size()) + " suites";
				step.parts = PartsOf(report.suites, cancel.load());
			}
			else
			{
				const NightlyStepOutcome outcome = (*runner)(cancel);
				ok = outcome.ok;
				step.note = outcome.note;
				step.log = outcome.log;
				step.details = outcome.details;
				skipped = outcome.skipped;
			}
			step.seconds = SecondsSince(stepStart);
			step.state = cancel.load() ? "stopped" : skipped ? "skipped" : ok ? "passed" : "failed";
		}
		stopped = stopped || (step.state == "stopped");
		stepFailed = stepFailed || (step.state == "failed");
		report.steps.push_back(step);
	}

	NightlyReport NightlyRunner::Finish()
	{
		if (finished)
			return report;
		while (next < kStepCount - 1)
			RunStep(next);
		stopped = stopped || cancel.load();
		const NightlyReport* previous = baseline ? &*baseline : nullptr;

		// The Morning report always runs, also after a failed or stopped step.
		if (progress)
			progress(kStepCount, kStepCount, kStepTitles[kStepCount - 1].title);
		const auto reportStart = std::chrono::steady_clock::now();
		for (const NightlyTestRef& test : report.failed)
			if (previous == nullptr || !Contains(previous->failed, test))
				report.newFailures.push_back(test);
		if (plan.freezes)
			report.freezes = plan.freezes();
		if (plan.screenshots)
			report.screenshots = plan.screenshots();
		if (previous != nullptr)
		{
			const auto compare = [&](const NightlyStepReport& step, const std::vector<NightlyStepReport>& before, const std::string& prefix)
			{
				for (const NightlyStepReport& old : before)
					if (old.id == step.id && step.state == "passed" && NightlyIsSlower(step.seconds, old.seconds))
						report.slowSteps.push_back({ prefix + step.title, step.seconds, old.seconds });
			};
			for (const NightlyStepReport& step : report.steps)
			{
				compare(step, previous->steps, "");
				for (const NightlyStepReport& old : previous->steps)
					if (old.id == step.id)
						for (const NightlyStepReport& part : step.parts)
							compare(part, old.parts, "");
			}
			for (const NightlySuiteReport& suite : report.suites)
				for (const NightlySuiteReport& before : previous->suites)
					if (before.name == suite.name && !suite.waiting && suite.skipReason.empty() && NightlyIsSlower(suite.seconds, before.seconds))
						report.slowSteps.push_back({ "Suite " + suite.name, suite.seconds, before.seconds });
		}
		NightlyStepReport last;
		last.id = kStepTitles[kStepCount - 1].id;
		last.title = kStepTitles[kStepCount - 1].title;
		last.state = "passed";
		last.seconds = SecondsSince(reportStart);
		report.steps.push_back(last);
		report.overall = stopped ? kNightlyStopped : (stepFailed || !report.failed.empty()) ? kNightlyFailed : kNightlyPassed;
		report.seconds = SecondsSince(start);
		finished = true;
		return report;
	}

	NightlyReport RunNightly(const NightlyPlan& plan, const NightlyReport* previous, const std::atomic<bool>& cancel, const NightlyProgress& progress)
	{
		NightlyRunner runner(plan, previous, cancel, progress);
		return runner.Finish();
	}

	// ---- Files ---------------------------------------------------------------------------------------------------------
	namespace
	{
		using Json = nlohmann::json;

		Json RefsToJson(const std::vector<NightlyTestRef>& list)
		{
			Json array = Json::array();
			for (const NightlyTestRef& test : list)
				array.push_back({ { "suite", test.suite }, { "name", test.name } });
			return array;
		}

		std::vector<NightlyTestRef> RefsFromJson(const Json& json, const char* key)
		{
			std::vector<NightlyTestRef> list;
			if (json.contains(key) && json[key].is_array())
				for (const Json& item : json[key])
					list.push_back({ item.value("suite", ""), item.value("name", "") });
			return list;
		}

		Json StepToJson(const NightlyStepReport& step)
		{
			Json json = { { "id", step.id }, { "title", step.title }, { "state", step.state }, { "seconds", step.seconds }, { "note", step.note } };
			if (!step.log.empty())
				json["log"] = step.log;
			if (!step.details.empty())
				json["details"] = step.details;
			if (!step.parts.empty())
			{
				json["parts"] = Json::array();
				for (const NightlyStepReport& part : step.parts)
					json["parts"].push_back(StepToJson(part));
			}
			return json;
		}

		NightlyStepReport StepFromJson(const Json& item)
		{
			NightlyStepReport step;
			step.id = item.value("id", "");
			step.title = item.value("title", "");
			step.state = item.value("state", "");
			step.seconds = item.value("seconds", 0.0);
			step.note = item.value("note", "");
			step.log = item.value("log", "");
			if (item.contains("details") && item["details"].is_array())
				for (const Json& line : item["details"])
					if (line.is_string())
						step.details.push_back(line.get<std::string>());
			if (item.contains("parts") && item["parts"].is_array())
				for (const Json& part : item["parts"])
					step.parts.push_back(StepFromJson(part));
			return step;
		}

		std::vector<std::string> StringsFromJson(const Json& json, const char* key)
		{
			std::vector<std::string> list;
			if (json.contains(key) && json[key].is_array())
				for (const Json& item : json[key])
					if (item.is_string())
						list.push_back(item.get<std::string>());
			return list;
		}
	}

	Json NightlyReportToJson(const NightlyReport& report)
	{
		Json json = { { "version", 1 }, { "seq", report.seq }, { "started", report.started }, { "seconds", report.seconds }, { "overall", report.overall },
			{ "manual", report.manual }, { "caught_up", report.caughtUp }, { "failed", report.FailedCount() }, { "flaky_count", report.FlakyCount() } };
		if (!report.commit.empty())
			json["commit"] = report.commit;
		if (!report.kind.empty())
			json["kind"] = report.kind;
		json["steps"] = Json::array();
		for (const NightlyStepReport& step : report.steps)
			json["steps"].push_back(StepToJson(step));
		json["suites"] = Json::array();
		for (const NightlySuiteReport& suite : report.suites)
			json["suites"].push_back({ { "name", suite.name }, { "tier", suite.tier }, { "passed", suite.passed }, { "failed", suite.failed }, { "flaky", suite.flaky },
				{ "skipped", suite.skipped }, { "seconds", suite.seconds }, { "waiting", suite.waiting }, { "failed_names", suite.failedNames },
				{ "flaky_names", suite.flakyNames }, { "part", suite.part }, { "log", suite.log }, { "rerun_log", suite.rerunLog }, { "skip_reason", suite.skipReason } });
		json["failed_tests"] = RefsToJson(report.failed);
		json["new_failures"] = RefsToJson(report.newFailures);
		json["flaky_tests"] = RefsToJson(report.flaky);
		json["freezes"] = report.freezes;
		json["screenshots"] = report.screenshots;
		json["slow_steps"] = Json::array();
		for (const NightlySlowStep& slow : report.slowSteps)
			json["slow_steps"].push_back({ { "name", slow.name }, { "seconds", slow.seconds }, { "baseline", slow.baseline } });
		return json;
	}

	NightlyReport NightlyReportFromJson(const Json& json)
	{
		NightlyReport report;
		if (!json.is_object())
			return report;
		report.seq = json.value("seq", 0);
		report.started = json.value("started", "");
		report.seconds = json.value("seconds", 0.0);
		report.overall = json.value("overall", "");
		report.manual = json.value("manual", false);
		report.caughtUp = json.value("caught_up", false);
		report.commit = json.value("commit", "");
		report.kind = json.value("kind", "");
		if (json.contains("steps") && json["steps"].is_array())
			for (const Json& item : json["steps"])
				report.steps.push_back(StepFromJson(item));
		if (json.contains("suites") && json["suites"].is_array())
			for (const Json& item : json["suites"])
			{
				NightlySuiteReport suite;
				suite.name = item.value("name", "");
				suite.tier = item.value("tier", "");
				suite.passed = item.value("passed", 0);
				suite.failed = item.value("failed", 0);
				suite.flaky = item.value("flaky", 0);
				suite.skipped = item.value("skipped", 0);
				suite.seconds = item.value("seconds", 0.0);
				suite.waiting = item.value("waiting", false);
				suite.failedNames = StringsFromJson(item, "failed_names");
				suite.flakyNames = StringsFromJson(item, "flaky_names");
				suite.part = item.value("part", "");
				suite.log = item.value("log", "");
				suite.rerunLog = item.value("rerun_log", "");
				suite.skipReason = item.value("skip_reason", "");
				report.suites.push_back(std::move(suite));
			}
		report.failed = RefsFromJson(json, "failed_tests");
		report.newFailures = RefsFromJson(json, "new_failures");
		report.flaky = RefsFromJson(json, "flaky_tests");
		report.freezes = StringsFromJson(json, "freezes");
		report.screenshots = StringsFromJson(json, "screenshots");
		if (json.contains("slow_steps") && json["slow_steps"].is_array())
			for (const Json& item : json["slow_steps"])
				report.slowSteps.push_back({ item.value("name", ""), item.value("seconds", 0.0), item.value("baseline", 0.0) });
		return report;
	}

	std::string NightlyReportToMarkdown(const NightlyReport& report)
	{
		std::ostringstream text;
		text << "# Morning report " << report.started << "\n\n";
		text << "Overall: **" << report.overall << "**, took " << Seconds(report.seconds) << (report.manual ? " (Run now)" : "") << (report.caughtUp ? " (Caught up)" : "") << "\n\n";
		text << "## Suites\n\n| Suite | Tier | Passed | Failed | Flaky | Skipped | Time |\n|---|---|---|---|---|---|---|\n";
		for (const NightlySuiteReport& suite : report.suites)
		{
			if (suite.waiting)
				text << "| " << suite.name << " | " << suite.tier << " | " << (suite.skipReason.empty() ? std::string("waiting for approval") : suite.skipReason) << " | | | | |\n";
			else if (!suite.skipReason.empty())
				text << "| " << suite.name << " | " << suite.tier << " | skipped: " << suite.skipReason << " | | | | |\n";
			else
				text << "| " << suite.name << " | " << suite.tier << " | " << suite.passed << " | " << suite.failed << " | " << suite.flaky << " | " << suite.skipped
					<< " | " << Seconds(suite.seconds) << " |\n";
		}
		if (report.suites.empty())
			text << "| none | | | | | | |\n";
		const auto list = [&text](const char* title, const std::vector<std::string>& lines, const char* none)
		{
			text << "\n## " << title << "\n\n";
			if (lines.empty())
				text << none << "\n";
			for (const std::string& line : lines)
				text << "- " << line << "\n";
		};
		std::vector<std::string> lines;
		for (const NightlyTestRef& test : report.newFailures)
			lines.push_back(Ref(test));
		list("New since last night", lines, "No new failures.");
		lines.clear();
		for (const NightlyTestRef& test : report.flaky)
			lines.push_back(Ref(test) + ": failed, then passed on rerun");
		list("Flaky tests", lines, "None.");
		list("Freezes", report.freezes, "None found.");
		list("Screenshots awaiting approval", report.screenshots, "None.");
		lines.clear();
		for (const NightlySlowStep& slow : report.slowSteps)
			lines.push_back(slow.name + ": " + Seconds(slow.seconds) + " against " + Seconds(slow.baseline));
		list("Slow steps", lines, "None.");
		text << "\n## Steps\n\n";
		const auto stepLine = [&text](const NightlyStepReport& step, const char* indent)
		{
			text << indent << "- " << step.title << ": " << step.state << " in " << Seconds(step.seconds) << (step.note.empty() ? "" : " (" + step.note + ")");
			if (!step.log.empty())
				text << ", log: [" << step.log << "](" << step.log << ")";
			text << "\n";
			for (const std::string& detail : step.details)
				text << indent << "  - " << detail << "\n";
		};
		for (const NightlyStepReport& step : report.steps)
		{
			stepLine(step, "");
			for (const NightlyStepReport& part : step.parts)
				stepLine(part, "  ");
		}
		bool anyLog = false;
		for (const NightlySuiteReport& suite : report.suites)
			if (!suite.log.empty())
			{
				if (!anyLog)
					text << "\n## Logs\n\n";
				anyLog = true;
				text << "- " << suite.name << ": [" << suite.log << "](" << suite.log << ")"
					<< (suite.rerunLog.empty() ? std::string() : ", rerun: [" + suite.rerunLog + "](" + suite.rerunLog + ")") << "\n";
			}
		return text.str();
	}

	namespace
	{
		bool WriteText(const std::filesystem::path& file, const std::string& text)
		{
			std::ofstream stream(file, std::ios::binary | std::ios::trunc);
			stream << text;
			return static_cast<bool>(stream);
		}
	}

	std::vector<NightlyReport> NightlyStore::Load() const
	{
		std::vector<NightlyReport> reports;
		std::error_code error;
		for (const auto& entry : std::filesystem::directory_iterator(root, error))
		{
			if (!entry.is_directory())
				continue;
			std::ifstream stream(entry.path() / "report.json", std::ios::binary);
			if (!stream)
				continue;
			const Json json = Json::parse(stream, nullptr, false);
			if (json.is_discarded() || !json.is_object())
				continue;
			NightlyReport report = NightlyReportFromJson(json);
			report.folder = entry.path().filename().string();
			reports.push_back(std::move(report));
		}
		std::sort(reports.begin(), reports.end(), [](const NightlyReport& a, const NightlyReport& b) { return a.seq > b.seq; });
		return reports;
	}

	std::filesystem::path NightlyStore::FolderFor(const std::string& started) const
	{
		std::string name = started.empty() ? "run" : started;
		for (char& letter : name)
			if (letter == ' ')
				letter = '_';
		name.erase(std::remove(name.begin(), name.end(), ':'), name.end());
		// A folder that holds only the run's logs (no report yet) is the report's own folder; one with a report is taken.
		std::error_code error;
		std::string folder = name;
		for (int suffix = 2; std::filesystem::exists(root / folder / "report.json", error); ++suffix)
			folder = name + "-" + std::to_string(suffix);
		return (root / folder);
	}

	std::filesystem::path NightlyStore::Save(NightlyReport& report) const
	{
		std::error_code error;
		std::filesystem::create_directories(root, error);
		const std::vector<NightlyReport> existing = Load();
		report.seq = existing.empty() ? 1 : existing.front().seq + 1;
		const std::filesystem::path path = FolderFor(report.started);
		const std::string folder = path.filename().string();
		std::filesystem::create_directories(path, error);
		report.folder = folder;
		if (!WriteText(path / "report.json", NightlyReportToJson(report).dump(2)) || !WriteText(path / "report.md", NightlyReportToMarkdown(report)))
			return {};
		// Only the newest `keep` stay.
		for (std::size_t index = static_cast<std::size_t>((std::max)(keep, 1) - 1); index < existing.size(); ++index)
			std::filesystem::remove_all(root / existing[index].folder, error);
		return path;
	}
}

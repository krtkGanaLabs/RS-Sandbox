#include "RedSquirrelNightlySummary.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <map>
#include <set>

namespace redsquirrel
{
	using Json = nlohmann::json;

	namespace
	{
		constexpr double kChangeFraction = 0.20;    // more than 20 % away from the median ...
		constexpr double kChangeSeconds = 0.04;     // ... and more than 40 ms (the scale run's rule)
		constexpr int kMinimumSamples = 3;          // reports with the suite needed for a median
		constexpr int kSlowestShown = 3;

		std::string Plural(int count, const char* one, const char* many)
		{
			return (std::to_string(count) + " " + (count == 1 ? one : many));
		}

		std::string SecondsText(double seconds)
		{
			char buffer[32];
			if (seconds >= 10.0)
				std::snprintf(buffer, sizeof(buffer), "%.0f s", seconds);
			else if (seconds >= 0.1)
				std::snprintf(buffer, sizeof(buffer), "%.1f s", seconds);
			else
				std::snprintf(buffer, sizeof(buffer), "%.2f s", seconds);
			return buffer;
		}

		std::string Join(const std::vector<std::string>& items, const char* separator)
		{
			std::string text;
			for (const std::string& item : items)
				text += (text.empty() ? "" : separator) + item;
			return text;
		}

		bool SuiteRan(const NightlySuiteReport& suite)
		{
			return (!suite.waiting && suite.skipReason.empty() && (suite.passed + suite.failed + suite.flaky) > 0);
		}

		bool SuiteRanIn(const NightlyReport& report, const std::string& name)
		{
			for (const NightlySuiteReport& suite : report.suites)
				if (suite.name == name && SuiteRan(suite))
					return true;
			return false;
		}

		bool SuiteHoldsTime(const NightlySuiteReport& suite)
		{
			return (SuiteRan(suite) && suite.seconds > 0.0);
		}

		// The index of the newest older report that ran (the one the night is compared with), or -1.
		int PreviousIndex(const std::vector<NightlyReport>& older)
		{
			for (std::size_t index = 0; index < older.size(); ++index)
				if (NightlyReportRan(older[index]))
					return static_cast<int>(index);
			return -1;
		}

		std::set<std::string> FailedSet(const NightlyReport& report)
		{
			std::set<std::string> names;
			for (const auto& entry : NightlyFailedTestNames(report))
				names.insert(entry.first);
			return names;
		}

		// How many consecutive reports, newest first from `from`, the test failed in. A report that did not run, or in which none of the suites ran, neither counts nor stops it.
		int FailingStreak(const std::string& test, const std::vector<std::string>& suites, const std::vector<NightlyReport>& older, int from)
		{
			int nights = 0;
			for (std::size_t index = static_cast<std::size_t>((std::max)(from, 0)); index < older.size(); ++index)
			{
				const NightlyReport& report = older[index];
				if (!NightlyReportRan(report))
					continue;
				if (FailedSet(report).count(test) > 0)
				{
					++nights;
					continue;
				}
				bool suiteRan = suites.empty();
				for (const std::string& suite : suites)
					suiteRan = suiteRan || SuiteRanIn(report, suite);
				if (suiteRan)
					break;
			}
			return nights;
		}

		const TriageGroup* GroupOf(const std::vector<TriageGroup>& groups, const std::string& test)
		{
			for (const TriageGroup& group : groups)
				if (TriageNormalizeTest(group.test) == test)
					return &group;
			return nullptr;
		}

		void SortByTest(std::vector<NightlySummaryTest>& items)
		{
			std::sort(items.begin(), items.end(), [](const NightlySummaryTest& a, const NightlySummaryTest& b) { return (a.test < b.test); });
		}
	}

	// ---- small helpers -------------------------------------------------------------------------------------------------------------

	std::string NightlySummaryFlaky::Label() const
	{
		return ("flaky, seen " + std::to_string(seen) + " of " + std::to_string(of));
	}

	std::string NightlySummaryTiming::Text() const
	{
		if (median <= 0.0)
			return (suite + " " + SecondsText(seconds));
		char percentText[32];
		std::snprintf(percentText, sizeof(percentText), "%+.0f", percent);
		return (suite + " " + SecondsText(seconds) + ", " + percentText + " % against " + SecondsText(median));
	}

	bool NightlyReportRan(const NightlyReport& report)
	{
		if (report.overall == kNightlyStopped)
			return false;
		for (const NightlySuiteReport& suite : report.suites)
			if (SuiteRan(suite))
				return true;
		return false;
	}

	NightlySummaryState NightlySummaryStateOf(const NightlyReport& report)
	{
		if (!NightlyReportRan(report))
			return NightlySummaryState::DidNotRun;
		return ((report.FailedCount() > 0 || report.overall == kNightlyFailed) ? NightlySummaryState::Failed : NightlySummaryState::Green);
	}

	std::vector<std::pair<std::string, std::vector<std::string>>> NightlyFailedTestNames(const NightlyReport& report)
	{
		std::map<std::string, std::vector<std::string>> byName;
		for (const NightlyTestRef& ref : report.failed)
		{
			std::vector<std::string>& suites = byName[TriageNormalizeTest(ref.name)];
			if (std::find(suites.begin(), suites.end(), ref.suite) == suites.end())
				suites.push_back(ref.suite);
		}
		return std::vector<std::pair<std::string, std::vector<std::string>>>(byName.begin(), byName.end());
	}

	double NightlyMedian(std::vector<double> values)
	{
		if (values.empty())
			return 0.0;
		std::sort(values.begin(), values.end());
		const std::size_t middle = (values.size() / 2);
		return ((values.size() % 2 == 1) ? values[middle] : ((values[middle - 1] + values[middle]) / 2.0));
	}

	// ---- the stages ----------------------------------------------------------------------------------------------------------------

	void NightlySummaryGroup(NightlySummary& summary, NightlySummaryWork& work, const NightlyReport& report, const TriageReaders& readers)
	{
		summary.reportSeq = report.seq;
		summary.reportStarted = report.started;
		summary.commit = report.commit;
		summary.overall = report.overall;
		summary.state = NightlySummaryStateOf(report);
		const std::vector<TriageFailure> failures = TriageCollect(report, readers);
		work.groups = TriageGroupFailures(failures);
		summary.failures = static_cast<int>(failures.size());
		summary.groups = static_cast<int>(work.groups.size());
	}

	void NightlySummaryCompare(NightlySummary& summary, NightlySummaryWork& work, const NightlyReport& report, const std::vector<NightlyReport>& olderNewestFirst,
		const TriageReaders& readers, int window)
	{
		work.history = TriageHistory(olderNewestFirst, readers);
		TriageMarkFlaky(work.groups, work.history, window);
		summary.newFailures.clear();
		summary.fixed.clear();
		summary.stillFailing.clear();
		summary.flaky.clear();
		const int previous = PreviousIndex(olderNewestFirst);
		summary.hasPrevious = (previous >= 0);
		if (previous >= 0)
		{
			summary.previousSeq = olderNewestFirst[static_cast<std::size_t>(previous)].seq;
			summary.previousStarted = olderNewestFirst[static_cast<std::size_t>(previous)].started;
		}
		const auto tonight = NightlyFailedTestNames(report);
		std::set<std::string> stillNames;
		if (summary.state != NightlySummaryState::DidNotRun && previous >= 0)
		{
			const NightlyReport& before = olderNewestFirst[static_cast<std::size_t>(previous)];
			const auto earlier = NightlyFailedTestNames(before);
			std::set<std::string> earlierNames;
			for (const auto& entry : earlier)
				earlierNames.insert(entry.first);
			std::set<std::string> tonightNames;
			for (const auto& [name, suites] : tonight)
			{
				tonightNames.insert(name);
				NightlySummaryTest item;
				item.test = name;
				item.suites = suites;
				if (const TriageGroup* group = GroupOf(work.groups, name))
				{
					item.location = group->Location();
					item.flakyLabel = group->FlakyLabel();
				}
				if (earlierNames.count(name) > 0)
				{
					item.nights = (1 + FailingStreak(name, suites, olderNewestFirst, previous));
					stillNames.insert(name);
					summary.stillFailing.push_back(std::move(item));
				}
				else
					summary.newFailures.push_back(std::move(item));
			}
			for (const auto& [name, suites] : earlier)
			{
				if (tonightNames.count(name) > 0)
					continue;
				bool suiteRanTonight = false;
				for (const std::string& suite : suites)
					suiteRanTonight = suiteRanTonight || SuiteRanIn(report, suite);
				if (!suiteRanTonight)
					continue;   // it did not run tonight: nothing is claimed
				NightlySummaryTest item;
				item.test = name;
				item.suites = suites;
				item.nights = FailingStreak(name, suites, olderNewestFirst, previous);
				summary.fixed.push_back(std::move(item));
			}
			SortByTest(summary.newFailures);
			SortByTest(summary.fixed);
			SortByTest(summary.stillFailing);
		}

		// Flaky: the failed groups Triage marks, without the streaks (a test that fails night after night is still failing, not flaky) ...
		std::set<std::string> flakyNames;
		if (summary.state != NightlySummaryState::DidNotRun)
		{
			for (const TriageGroup& group : work.groups)
			{
				const std::string name = TriageNormalizeTest(group.test);
				if (group.flaky && stillNames.count(name) == 0 && flakyNames.insert(name).second)
					summary.flaky.push_back({ name, group.flakySeen, group.flakyOf });
			}
			// ... and the tests the report itself lists as flaky (failed, then passed on the rerun), counted the same way.
			NightlyReport reruns = report;
			reruns.failed = report.flaky;
			if (!reruns.failed.empty())
			{
				std::vector<TriageGroup> groups = TriageGroupFailures(TriageCollect(reruns, readers));
				TriageMarkFlaky(groups, work.history, window);
				for (const TriageGroup& group : groups)
				{
					const std::string name = TriageNormalizeTest(group.test);
					if (flakyNames.insert(name).second)
						summary.flaky.push_back({ name, group.flakySeen, group.flakyOf });
				}
			}
			std::sort(summary.flaky.begin(), summary.flaky.end(), [](const NightlySummaryFlaky& a, const NightlySummaryFlaky& b) { return (a.test < b.test); });
		}
	}

	void NightlySummaryTimings(NightlySummary& summary, const NightlyReport& report, const std::vector<NightlyReport>& olderNewestFirst, int reports)
	{
		summary.slowest.clear();
		summary.changes.clear();
		summary.timingReports = reports;
		summary.hasTimings = false;
		std::vector<NightlySummaryTiming> timed;
		for (const NightlySuiteReport& suite : report.suites)
			if (SuiteHoldsTime(suite))
			{
				NightlySummaryTiming timing;
				timing.suite = suite.name;
				timing.seconds = suite.seconds;
				timed.push_back(timing);
			}
		if (timed.empty())
			return;
		summary.hasTimings = true;

		// The last `reports` older reports that ran.
		std::vector<const NightlyReport*> window;
		for (const NightlyReport& older : olderNewestFirst)
		{
			if (static_cast<int>(window.size()) >= reports)
				break;
			if (NightlyReportRan(older))
				window.push_back(&older);
		}
		for (NightlySummaryTiming& timing : timed)
		{
			std::vector<double> samples;
			for (const NightlyReport* older : window)
				for (const NightlySuiteReport& suite : older->suites)
					if (suite.name == timing.suite && SuiteHoldsTime(suite))
						samples.push_back(suite.seconds);
			timing.samples = static_cast<int>(samples.size());
			if (timing.samples < kMinimumSamples)
				continue;
			timing.median = NightlyMedian(samples);
			timing.percent = ((timing.seconds - timing.median) / timing.median * 100.0);
		}
		for (const NightlySummaryTiming& timing : timed)
			if (timing.median > 0.0 && std::fabs(timing.seconds - timing.median) > kChangeSeconds && std::fabs(timing.seconds - timing.median) > (timing.median * kChangeFraction))
				summary.changes.push_back(timing);
		std::stable_sort(summary.changes.begin(), summary.changes.end(), [](const NightlySummaryTiming& a, const NightlySummaryTiming& b)
			{
				if (std::fabs(a.percent) != std::fabs(b.percent))
					return (std::fabs(a.percent) > std::fabs(b.percent));
				return (a.suite < b.suite);
			});
		std::stable_sort(timed.begin(), timed.end(), [](const NightlySummaryTiming& a, const NightlySummaryTiming& b)
			{
				if (a.seconds != b.seconds)
					return (a.seconds > b.seconds);
				return (a.suite < b.suite);
			});
		for (std::size_t index = 0; index < timed.size() && index < static_cast<std::size_t>(kSlowestShown); ++index)
			summary.slowest.push_back(timed[index]);
	}

	void NightlySummaryCommits(NightlySummary& summary, NightlySummaryWork& work, const NightlyReport& report, const std::vector<NightlyReport>& olderNewestFirst,
		const std::function<std::vector<TriageCommit>(const std::string& from, const std::string& to)>& commits)
	{
		summary.commitsInRange = -1;
		summary.rangeBase.clear();
		summary.rangeStarted.clear();
		summary.rangeCommit.clear();
		if (summary.state == NightlySummaryState::Failed)
		{
			if (work.history.empty())
				work.history = TriageHistory(olderNewestFirst, TriageReaders());
			if (const TriageHistoryRun* green = TriageLastGreen(work.history))
			{
				summary.rangeBase = "last green night";
				summary.rangeStarted = green->started;
				summary.rangeCommit = green->commit;
			}
		}
		else
		{
			const int previous = PreviousIndex(olderNewestFirst);
			if (previous >= 0)
			{
				summary.rangeBase = "previous night";
				summary.rangeStarted = olderNewestFirst[static_cast<std::size_t>(previous)].started;
				summary.rangeCommit = olderNewestFirst[static_cast<std::size_t>(previous)].commit;
			}
		}
		if (summary.rangeCommit.empty() || report.commit.empty())
			return;
		if (summary.rangeCommit == report.commit)
			summary.commitsInRange = 0;
		else if (commits)
			summary.commitsInRange = static_cast<int>(commits(summary.rangeCommit, report.commit).size());
	}

	NightlySummary RunNightlySummary(const NightlySummaryInput& input)
	{
		NightlySummary summary;
		NightlySummaryWork work;
		NightlySummaryGroup(summary, work, input.report, input.readers);
		NightlySummaryCompare(summary, work, input.report, input.olderNewestFirst, input.readers, input.window);
		NightlySummaryTimings(summary, input.report, input.olderNewestFirst, input.timingReports);
		NightlySummaryCommits(summary, work, input.report, input.olderNewestFirst, input.commits);
		return summary;
	}

	// ---- text ----------------------------------------------------------------------------------------------------------------------

	std::string NightlySummary::Headline() const
	{
		if (state == NightlySummaryState::DidNotRun)
			return "Didn't run";
		if (state == NightlySummaryState::Green)
			return "Green";
		if (failures == 0)
			return "Failed, no failed test";
		return (Plural(failures, "failure", "failures") + " in " + Plural(groups, "group", "groups"));
	}

	std::string NightlySummary::CommitsText() const
	{
		if (commitsInRange < 0)
			return (rangeBase.empty() ? std::string("Commits in range: not known (no earlier report to start from).") : std::string("Commits in range: not known (no commit recorded or no repository)."));
		return (Plural(commitsInRange, "commit", "commits") + " since the " + rangeBase + " (" + rangeStarted + ")");
	}

	std::string NightlySummary::ChangeLine(const NightlySummaryTest& item, const char* kind) const
	{
		const std::string which = kind;
		std::string text = item.test;
		if (which == "fixed")
			return (text + "  failed for " + Plural(item.nights, "night", "nights"));
		if (!item.suites.empty())
			text += " (" + Join(item.suites, ", ") + ")";
		if (which == "still")
			text += "  " + Plural(item.nights, "night", "nights");
		if (!item.flakyLabel.empty())
			text += "  " + item.flakyLabel;
		return text;
	}

	std::string NightlySummary::Markdown() const
	{
		std::string out = "# Nightly summary " + reportStarted + "\n\n**" + Headline() + "**";
		std::string facts = overall;
		if (!commit.empty())
			facts += (facts.empty() ? "" : ", ") + std::string("commit ") + commit.substr(0, 7);
		if (!facts.empty())
			out += " (" + facts + ")";
		out += "\n\n## Since the previous night" + (hasPrevious ? " (" + previousStarted + ")" : std::string()) + "\n\n";
		if (state == NightlySummaryState::DidNotRun)
			out += "This night did not run, so there is nothing to compare.\n";
		else if (!hasPrevious)
			out += "There is no earlier report to compare with.\n";
		else
		{
			const auto section = [&out, this](const char* title, const std::vector<NightlySummaryTest>& items, const char* kind)
			{
				out += std::string("### ") + title + " (" + std::to_string(items.size()) + ")\n";
				if (items.empty())
					out += "- none\n";
				for (const NightlySummaryTest& item : items)
					out += "- " + ChangeLine(item, kind) + "\n";
			};
			section("New failures", newFailures, "new");
			section("Fixed", fixed, "fixed");
			section("Still failing", stillFailing, "still");
		}
		out += "\n## Flaky\n\n";
		if (flaky.empty())
			out += "No flaky tests.\n";
		for (const NightlySummaryFlaky& item : flaky)
			out += "- " + item.test + ": " + item.Label() + "\n";
		out += "\n## Timings\n\n";
		if (!hasTimings)
			out += "No timings in these reports.\n";
		else
		{
			out += "Slowest suites:\n";
			for (const NightlySummaryTiming& item : slowest)
				out += "- " + item.suite + " " + SecondsText(item.seconds) + "\n";
			if (changes.empty())
				out += "\nNo suite changed by more than 20 % against the median of the last " + std::to_string(timingReports) + " reports.\n";
			else
			{
				out += "\nTiming changes (more than 20 % against the median of the last " + std::to_string(timingReports) + " reports):\n";
				for (const NightlySummaryTiming& item : changes)
					out += "- " + item.Text() + "\n";
			}
		}
		out += "\n## Commits\n\n" + CommitsText() + (commitsInRange >= 0 ? "." : std::string()) + "\n";
		return out;
	}

	// ---- json ----------------------------------------------------------------------------------------------------------------------

	namespace
	{
		Json TestsToJson(const std::vector<NightlySummaryTest>& items)
		{
			Json array = Json::array();
			for (const NightlySummaryTest& item : items)
				array.push_back({ { "test", item.test }, { "suites", item.suites }, { "location", item.location }, { "flaky", item.flakyLabel }, { "nights", item.nights } });
			return array;
		}

		std::vector<NightlySummaryTest> TestsFromJson(const Json& json)
		{
			std::vector<NightlySummaryTest> items;
			if (json.is_array())
				for (const Json& each : json)
				{
					NightlySummaryTest item;
					item.test = each.value("test", "");
					if (each.contains("suites") && each["suites"].is_array())
						for (const Json& suite : each["suites"])
							if (suite.is_string())
								item.suites.push_back(suite.get<std::string>());
					item.location = each.value("location", "");
					item.flakyLabel = each.value("flaky", "");
					item.nights = each.value("nights", 0);
					items.push_back(std::move(item));
				}
			return items;
		}

		Json TimingsToJson(const std::vector<NightlySummaryTiming>& items)
		{
			Json array = Json::array();
			for (const NightlySummaryTiming& item : items)
				array.push_back({ { "suite", item.suite }, { "seconds", item.seconds }, { "median", item.median }, { "percent", item.percent }, { "samples", item.samples } });
			return array;
		}

		std::vector<NightlySummaryTiming> TimingsFromJson(const Json& json)
		{
			std::vector<NightlySummaryTiming> items;
			if (json.is_array())
				for (const Json& each : json)
				{
					NightlySummaryTiming item;
					item.suite = each.value("suite", "");
					item.seconds = each.value("seconds", 0.0);
					item.median = each.value("median", 0.0);
					item.percent = each.value("percent", 0.0);
					item.samples = each.value("samples", 0);
					items.push_back(std::move(item));
				}
			return items;
		}
	}

	Json NightlySummaryToJson(const NightlySummary& summary)
	{
		Json flaky = Json::array();
		for (const NightlySummaryFlaky& item : summary.flaky)
			flaky.push_back({ { "test", item.test }, { "seen", item.seen }, { "of", item.of } });
		return { { "reportSeq", summary.reportSeq }, { "reportStarted", summary.reportStarted }, { "commit", summary.commit }, { "overall", summary.overall },
			{ "state", static_cast<int>(summary.state) }, { "failures", summary.failures }, { "groups", summary.groups }, { "hasPrevious", summary.hasPrevious },
			{ "previousSeq", summary.previousSeq }, { "previousStarted", summary.previousStarted }, { "new", TestsToJson(summary.newFailures) }, { "fixed", TestsToJson(summary.fixed) },
			{ "still", TestsToJson(summary.stillFailing) }, { "flaky", flaky }, { "hasTimings", summary.hasTimings }, { "slowest", TimingsToJson(summary.slowest) },
			{ "changes", TimingsToJson(summary.changes) }, { "timingReports", summary.timingReports }, { "commitsInRange", summary.commitsInRange }, { "rangeBase", summary.rangeBase },
			{ "rangeStarted", summary.rangeStarted }, { "rangeCommit", summary.rangeCommit } };
	}

	NightlySummary NightlySummaryFromJson(const Json& json)
	{
		NightlySummary summary;
		if (!json.is_object())
			return summary;
		summary.reportSeq = json.value("reportSeq", 0);
		summary.reportStarted = json.value("reportStarted", "");
		summary.commit = json.value("commit", "");
		summary.overall = json.value("overall", "");
		const int state = json.value("state", 0);
		summary.state = (state == 1 ? NightlySummaryState::Failed : (state == 2 ? NightlySummaryState::DidNotRun : NightlySummaryState::Green));
		summary.failures = json.value("failures", 0);
		summary.groups = json.value("groups", 0);
		summary.hasPrevious = json.value("hasPrevious", false);
		summary.previousSeq = json.value("previousSeq", 0);
		summary.previousStarted = json.value("previousStarted", "");
		summary.newFailures = TestsFromJson(json.value("new", Json::array()));
		summary.fixed = TestsFromJson(json.value("fixed", Json::array()));
		summary.stillFailing = TestsFromJson(json.value("still", Json::array()));
		if (json.contains("flaky") && json["flaky"].is_array())
			for (const Json& each : json["flaky"])
				summary.flaky.push_back({ each.value("test", ""), each.value("seen", 0), each.value("of", 0) });
		summary.hasTimings = json.value("hasTimings", false);
		summary.slowest = TimingsFromJson(json.value("slowest", Json::array()));
		summary.changes = TimingsFromJson(json.value("changes", Json::array()));
		summary.timingReports = json.value("timingReports", 5);
		summary.commitsInRange = json.value("commitsInRange", -1);
		summary.rangeBase = json.value("rangeBase", "");
		summary.rangeStarted = json.value("rangeStarted", "");
		summary.rangeCommit = json.value("rangeCommit", "");
		return summary;
	}
}

#include "RedSquirrelNightlyDemo.h"

#include <algorithm>
#include <chrono>
#include <memory>
#include <thread>

namespace redsquirrel
{
	namespace
	{
		void SleepUnlessCancelled(double seconds, const std::atomic<bool>& cancel)
		{
			const auto until = std::chrono::steady_clock::now() + std::chrono::duration<double>(seconds);
			while (!cancel.load() && std::chrono::steady_clock::now() < until)
				std::this_thread::sleep_for(std::chrono::milliseconds(20));
		}

		// A stub suite: tests in order, each passing unless named in alwaysFail, or in failFirst (fails once, then passes).
		NightlySuite Stub(const std::string& name, const std::string& tier, std::vector<std::string> tests, std::vector<std::string> alwaysFail,
			std::vector<std::string> failFirst, std::function<double()> seconds)
		{
			NightlySuite suite;
			suite.name = name;
			suite.tier = tier;
			auto firstRun = std::make_shared<bool>(true);
			suite.run = [tests, alwaysFail, failFirst, seconds, firstRun](const std::vector<std::string>& only, const std::atomic<bool>& cancel)
			{
				const bool rerun = !only.empty();
				std::vector<NightlyTest> results;
				const double perSuite = seconds ? seconds() : 0.0;
				for (const std::string& test : tests)
				{
					if (cancel.load())
						break;
					if (rerun && std::find(only.begin(), only.end(), test) == only.end())
						continue;
					SleepUnlessCancelled(perSuite / static_cast<double>(tests.size()), cancel);
					NightlyTest result;
					result.name = test;
					const bool always = std::find(alwaysFail.begin(), alwaysFail.end(), test) != alwaysFail.end();
					const bool once = *firstRun && std::find(failFirst.begin(), failFirst.end(), test) != failFirst.end();
					result.state = (always || once) ? NightlyTestState::Failed : NightlyTestState::Passed;
					results.push_back(result);
				}
				if (!rerun)
					*firstRun = false;
				return results;
			};
			return suite;
		}
	}

	NightlyPlan NightlyDemoPlan(std::function<double()> secondsPerSuite)
	{
		NightlyPlan plan;
		plan.suites.push_back(Stub("stub-core", "fast", { "StubCore.Parses", "StubCore.Indexes", "StubCore.Searches" }, {}, {}, secondsPerSuite));
		plan.suites.push_back(Stub("stub-ui", "merge", { "StubUi.Opens", "StubUi.SavesLayout", "StubUi.Closes" }, { "StubUi.SavesLayout" }, {}, secondsPerSuite));
		plan.suites.push_back(Stub("stub-io", "merge", { "StubIo.WritesSmall", "StubIo.ReadsBackSmall" }, {}, { "StubIo.ReadsBackSmall" }, secondsPerSuite));
		plan.suites.push_back(Stub("stub-static", "fast", { "StubStatic.NoTabs", "StubStatic.NoTodo" }, {}, {}, secondsPerSuite));
		plan.suites.push_back(Stub("stub-merge", "merge", { "StubMerge.Rebases" }, {}, {}, secondsPerSuite));
		plan.staticAnalysis = [secondsPerSuite](const std::atomic<bool>& cancel)
		{
			SleepUnlessCancelled((secondsPerSuite ? secondsPerSuite() : 0.0) * 0.5, cancel);
			NightlyStepOutcome outcome;
			outcome.note = "stub analysis, no findings";
			return outcome;
		};
		return plan;
	}
}

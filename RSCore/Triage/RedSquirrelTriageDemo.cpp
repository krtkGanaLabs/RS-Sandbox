#include "RedSquirrelTriageDemo.h"

#include <fstream>

#include "RedSquirrelPaths.h"

namespace redsquirrel
{
	namespace
	{
		std::string AxisBlock(int target)
		{
			return "[ RUN      ] Axis.Moves\n[       OK ] Axis.Moves (1 ms)\n"
				"[ RUN      ] Axis.RetriggerKeepsTarget\n"
				"tests/AxisTests.cpp:12: Failure\n"
				"Expected equality of these values:\n"
				"  Target()\n"
				"    Which is: " + std::to_string(target) + "\n"
				"  0\n"
				"    at src/Axis.cpp:7 in Retrigger\n"
				"[  FAILED  ] Axis.RetriggerKeepsTarget (14 ms)\n";
		}

		std::string WatcherBlock()
		{
			return "[ RUN      ] Watcher.CountsStarts\n"
				"tests/WatcherTests.cpp:9: Failure\n"
				"Expected: 1 started\n"
				"  Actual: 2 started\n"
				"    at src/Watcher.cpp:9 in Watcher::Start\n"
				"    at src/RetriggerState.h:2 in retrigger_state\n"
				"[  FAILED  ] Watcher.CountsStarts (3 ms)\n";
		}

		std::string IoBlock(int value, const char* time)
		{
			return std::string("[ RUN      ] Io.ReadsBackSmall\n") + time + " reading /tmp/rs-io-" + std::to_string(value) + "/small.bin\n"
				"tests/IoTests.cpp:30: Failure\n"
				"Expected equality of these values:\n"
				"  ReadBack()\n"
				"    Which is: " + std::to_string(value) + "\n"
				"  8\n"
				"    at src/Io.cpp:41 in Io::ReadBack\n"
				"[  FAILED  ] Io.ReadsBackSmall (21 ms)\n";
		}

		std::string NetBlock()
		{
			return "[ RUN      ] Net.Reconnects\n"
				"tests/NetTests.cpp:22: Failure\n"
				"Expected: connected\n"
				"  Actual: closed\n"
				"    at src/Net.cpp:18 in Net::Reconnect\n"
				"[  FAILED  ] Net.Reconnects (8 ms)\n";
		}

		NightlySuiteReport Suite(const std::string& name, int passed, int failed, std::vector<std::string> failedNames, double seconds = 0.4)
		{
			NightlySuiteReport suite;
			suite.name = name;
			suite.tier = "fast";
			suite.part = "unit";
			suite.passed = passed;
			suite.failed = failed;
			suite.seconds = seconds;
			suite.log = "logs/" + name + ".log";
			suite.failedNames = std::move(failedNames);
			return suite;
		}

		TriageDemoReport Night(const std::string& started, const std::string& commit, bool failed)
		{
			TriageDemoReport night;
			night.report.started = started;
			night.report.commit = commit;
			night.report.seconds = 1.0;
			night.report.overall = (failed ? kNightlyFailed : kNightlyPassed);
			return night;
		}
	}

	std::vector<TriageDemoReport> TriageDemoReports(const TriageDemoCommits& commits)
	{
		std::vector<TriageDemoReport> nights;
		// 11-12: everything passed.
		{
			TriageDemoReport night = Night("2026-11-12 02:30", commits.green, false);
			night.report.suites = { Suite("unit-core", 5, 0, {}), Suite("unit-merge", 4, 0, {}) };
			nights.push_back(std::move(night));
		}
		// 11-13: Io.ReadsBackSmall failed on the same commit (with other numbers, another path and another time in its log): the flaky one.
		{
			TriageDemoReport night = Night("2026-11-13 02:30", commits.green, true);
			night.report.suites = { Suite("unit-core", 5, 0, {}), Suite("unit-merge", 3, 1, { "Io.ReadsBackSmall" }) };
			night.report.failed = { { "unit-merge", "Io.ReadsBackSmall" } };
			night.files["logs/unit-core.log"] = "[ RUN      ] Axis.Moves\n[       OK ] Axis.Moves (1 ms)\n";
			night.files["logs/unit-merge.log"] = IoBlock(5, "02:31:07.120");
			nights.push_back(std::move(night));
		}
		for (const char* started : { "2026-11-14 02:30", "2026-11-15 02:30" })
		{
			TriageDemoReport night = Night(started, commits.green, false);
			night.report.suites = { Suite("unit-core", 5, 0, {}), Suite("unit-merge", 4, 0, {}) };
			nights.push_back(std::move(night));
		}
		// 11-16: the failed night.
		{
			TriageDemoReport night = Night("2026-11-16 02:30", commits.failed, true);
			night.report.suites = { Suite("unit-core", 3, 2, { "Axis.RetriggerKeepsTarget", "Watcher.CountsStarts" }),
				Suite("unit-merge", 2, 2, { "Axis.RetriggerKeepsTarget", "Io.ReadsBackSmall" }) };
			night.report.failed = { { "unit-core", "Axis.RetriggerKeepsTarget" }, { "unit-core", "Watcher.CountsStarts" }, { "unit-merge", "Axis.RetriggerKeepsTarget" },
				{ "unit-merge", "Io.ReadsBackSmall" } };
			night.report.newFailures = { { "unit-core", "Axis.RetriggerKeepsTarget" }, { "unit-core", "Watcher.CountsStarts" }, { "unit-merge", "Axis.RetriggerKeepsTarget" } };
			night.files["logs/unit-core.log"] = AxisBlock(12) + WatcherBlock();
			night.files["logs/unit-merge.log"] = AxisBlock(7) + IoBlock(3, "02:31:42.903");
			night.files["screens/Watcher.CountsStarts.png"] = "placeholder: the demo has no picture";
			nights.push_back(std::move(night));
		}
		return nights;
	}

	std::vector<TriageDemoReport> TriageDemoLaterReports(const TriageDemoCommits& commits)
	{
		std::vector<TriageDemoReport> nights;
		// 11-17: the Axis test and the Watcher test still fail (Io passed again).
		{
			TriageDemoReport night = Night("2026-11-17 02:30", commits.failed, true);
			night.report.suites = { Suite("unit-core", 3, 2, { "Axis.RetriggerKeepsTarget", "Watcher.CountsStarts" }), Suite("unit-merge", 4, 0, {}) };
			night.report.failed = { { "unit-core", "Axis.RetriggerKeepsTarget" }, { "unit-core", "Watcher.CountsStarts" } };
			night.files["logs/unit-core.log"] = AxisBlock(12) + WatcherBlock();
			night.files["logs/unit-merge.log"] = "[ RUN      ] Axis.Moves\n[       OK ] Axis.Moves (1 ms)\n";
			nights.push_back(std::move(night));
		}
		// 11-18: the Axis test fails for the third night; the Watcher test is fixed; Net.Reconnects fails for the first time; Io.ReadsBackSmall flakes again;
		// unit-merge took more than twice as long as on the nights before.
		{
			TriageDemoReport night = Night("2026-11-18 02:30", commits.failed, true);
			night.report.suites = { Suite("unit-core", 4, 1, { "Axis.RetriggerKeepsTarget" }), Suite("unit-merge", 2, 2, { "Net.Reconnects", "Io.ReadsBackSmall" }, 0.9) };
			night.report.failed = { { "unit-core", "Axis.RetriggerKeepsTarget" }, { "unit-merge", "Net.Reconnects" }, { "unit-merge", "Io.ReadsBackSmall" } };
			night.report.newFailures = { { "unit-merge", "Net.Reconnects" }, { "unit-merge", "Io.ReadsBackSmall" } };
			night.files["logs/unit-core.log"] = AxisBlock(12);
			night.files["logs/unit-merge.log"] = NetBlock() + IoBlock(9, "02:31:55.001");
			nights.push_back(std::move(night));
		}
		return nights;
	}

	std::string TriageWriteDemoReports(const std::filesystem::path& storeRoot, const TriageDemoCommits& commits, bool withLaterNights)
	{
		const NightlyStore store(storeRoot);
		std::vector<TriageDemoReport> all = TriageDemoReports(commits);
		if (withLaterNights)
			for (TriageDemoReport& night : TriageDemoLaterReports(commits))
				all.push_back(std::move(night));
		for (TriageDemoReport& night : all)
		{
			const std::filesystem::path folder = store.FolderFor(night.report.started);
			for (const auto& [relative, text] : night.files)
			{
				const std::filesystem::path file = folder / FromUtf8(relative);
				std::error_code error;
				std::filesystem::create_directories(file.parent_path(), error);
				std::ofstream output(file, std::ios::binary);
				if (!output)
					return "Could not write " + ToUtf8(file);
				output << text;
			}
			if (store.Save(night.report).empty())
				return "Could not save the report of " + night.report.started;
		}
		return std::string();
	}
}

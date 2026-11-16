#pragma once

// TriageEval: known failed Nightly reports, each with the groups a right triage names (expect) and the tests it must not report (must_not). Per case:
// groups found / missed / invented, wrong labels (the failure count or the flaky flag differs), and whether the expected top suspect commit is among the first
// three. The cases are written inline (tests/eval/triage.json): the report, its older reports with their logs, and the commits in range, so the eval needs no
// git and no disk but the case file. The scorer is pure. Plan: docs/plans/triage.md.

#include <filesystem>
#include <map>
#include <string>
#include <vector>

#include "RedSquirrelTriage.h"

namespace redsquirrel
{
	struct TriageExpect
	{
		std::string test;
		std::string file;
		int line = 0;
		int failures = 0;                 // 0: any
		int flaky = -1;                   // -1: any, 0: not flaky, 1: flaky
		std::string topSuspect;           // a part of the subject of the first suspect; "none": no suspect; empty: not checked
	};

	struct TriageCase
	{
		std::string id;
		std::string title;
		TriageInput input;                // report, older reports (newest first), readers and commits all filled from the file
		std::vector<TriageExpect> expect;
		std::vector<std::string> mustNot; // tests that must not form a group
	};

	struct TriageRow
	{
		std::string id;
		int expected = 0;
		int found = 0;
		std::vector<std::string> missed;           // "Axis.RetriggerKeepsTarget tests/AxisTests.cpp:12"
		int invented = 0;
		std::vector<std::string> inventedGroups;   // a group that matches no expect, or a must_not test
		int wrong = 0;
		std::vector<std::string> wrongLabels;      // "Io.ReadsBackSmall: flaky is no, expected yes"
		int suspectsExpected = 0;
		int suspectsHit = 0;
		int groups = 0;
		int failures = 0;
	};

	struct TriageEvalRun
	{
		std::vector<TriageRow> rows;
		int Cases() const { return static_cast<int>(rows.size()); }
		int Expected() const;
		int Found() const;
		int Missed() const;
		int Invented() const;
		int Wrong() const;
		int SuspectsExpected() const;
		int SuspectsHit() const;
		int InventedOnAnyCase() const { return Invented(); }
		std::string Score() const;        // "Score 6 of 6 groups found, 0 invented, 0 wrong labels, suspects 5 of 5"
	};

	std::vector<TriageCase> ReadTriageCases(const std::filesystem::path& file, std::string& error);
	// found: test, file and line equal. A found group whose failure count or flaky flag differs is also a wrong label.
	TriageRow ScoreTriage(const TriageCase& triageCase, const TriageResult& result);
	TriageRow RunTriageCase(const TriageCase& triageCase);
	TriageEvalRun RunTriageEval(const std::vector<TriageCase>& cases);
	// Where tests/eval/triage.json is: next to the program (data/eval) or in the source tree.
	std::filesystem::path TriageCasesFile();
}

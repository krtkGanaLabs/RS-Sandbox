#pragma once

#include <filesystem>
#include <functional>
#include <string>
#include <vector>

#include "RedSquirrelCommandRegistry.h"

namespace redsquirrel
{
	// One question with a known answer. command + arguments test a tool directly; the question itself
	// tests what Ask would start with (the context seed). Names are matched as written, case-sensitive.
	struct EvalCase
	{
		std::string id;
		std::string kind;                // definition, callers, callees, hierarchy, impact, flow, free
		std::string question;
		std::string branch;              // the branch the answer is true on; empty for any
		std::string command;             // empty: only the seed is checked
		Json arguments = Json::object();
		std::vector<std::string> expect;      // all must appear in the command's answer
		std::vector<std::string> absent;      // none may appear (wrong hits)
		std::vector<std::string> seed;        // must appear in the context built from the question
		std::vector<std::string> bonus;       // nice to have, counted but not required
	};

	struct EvalCheck
	{
		bool ran = false;
		std::vector<std::string> missing;
		std::vector<std::string> unwanted;
		std::string error;
		bool Passed() const { return ran && error.empty() && missing.empty() && unwanted.empty(); }
	};

	struct EvalOutcome
	{
		EvalCheck command;
		EvalCheck seed;
		int bonusFound = 0;
		bool otherBranch = false;
	};

	// A JSON array of cases; error says which entry is wrong.
	std::vector<EvalCase> ReadEvalCases(const std::filesystem::path& file, std::string& error);
	// seedFor builds the context Ask would start with; empty function skips the seed checks.
	EvalOutcome RunEvalCase(const EvalCase& evalCase, const CommandRegistry& registry,
		const std::function<std::string(const std::string& question)>& seedFor, const std::string& currentBranch);
	// A Markdown table with one row per case and the totals, to paste into the tracker.
	std::string EvalReport(const std::vector<EvalCase>& cases, const std::vector<EvalOutcome>& outcomes, const std::string& currentBranch);
}

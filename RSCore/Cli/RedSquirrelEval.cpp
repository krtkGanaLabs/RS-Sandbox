#include "RedSquirrelEval.h"

#include <fstream>
#include <iterator>

namespace redsquirrel
{
	namespace
	{
		std::vector<std::string> Strings(const Json& entry, const char* key)
		{
			std::vector<std::string> values;
			if (entry.contains(key) && entry[key].is_array())
				for (const Json& value : entry[key])
					if (value.is_string())
						values.push_back(value.get<std::string>());
			return values;
		}

		void Check(const std::string& answer, const std::vector<std::string>& expect, const std::vector<std::string>& absent, EvalCheck& check)
		{
			check.ran = true;
			for (const std::string& name : expect)
				if (answer.find(name) == std::string::npos)
					check.missing.push_back(name);
			for (const std::string& name : absent)
				if (answer.find(name) != std::string::npos)
					check.unwanted.push_back(name);
		}

		std::string Joined(const std::vector<std::string>& names)
		{
			std::string joined;
			for (const std::string& name : names)
				joined += (joined.empty() ? "" : ", ") + name;
			return joined;
		}

		std::string Cell(const EvalCheck& check)
		{
			if (!check.ran)
				return "-";
			if (!check.error.empty())
				return "error";
			return check.Passed() ? "hit" : "miss";
		}
	}

	std::vector<EvalCase> ReadEvalCases(const std::filesystem::path& file, std::string& error)
	{
		std::ifstream stream(file, std::ios::binary);
		const std::string text((std::istreambuf_iterator<char>(stream)), std::istreambuf_iterator<char>());
		const Json entries = Json::parse(text, nullptr, false);
		std::vector<EvalCase> cases;
		if (!entries.is_array())
		{
			error = stream ? "The file is not a JSON array of cases" : "Could not read the file";
			return cases;
		}
		for (const Json& entry : entries)
		{
			if (!entry.is_object() || !entry.contains("id") || !entry.contains("question"))
			{
				error = "Entry " + std::to_string(cases.size() + 1) + " needs at least id and question";
				return {};
			}
			EvalCase evalCase;
			evalCase.id = entry["id"].is_string() ? entry["id"].get<std::string>() : entry["id"].dump();
			evalCase.kind = entry.value("kind", "");
			evalCase.question = entry.value("question", "");
			evalCase.branch = entry.value("branch", "");
			evalCase.command = entry.value("command", "");
			if (entry.contains("arguments") && entry["arguments"].is_object())
				evalCase.arguments = entry["arguments"];
			evalCase.expect = Strings(entry, "expect");
			evalCase.absent = Strings(entry, "absent");
			evalCase.seed = Strings(entry, "seed");
			evalCase.bonus = Strings(entry, "bonus");
			cases.push_back(std::move(evalCase));
		}
		return cases;
	}

	EvalOutcome RunEvalCase(const EvalCase& evalCase, const CommandRegistry& registry,
		const std::function<std::string(const std::string& question)>& seedFor, const std::string& currentBranch)
	{
		EvalOutcome outcome;
		outcome.otherBranch = !evalCase.branch.empty() && currentBranch.rfind(evalCase.branch, 0) != 0;
		std::string everything;
		if (!evalCase.command.empty())
		{
			const CommandResult result = registry.Run(evalCase.command, evalCase.arguments, { "eval", CommandTier::Navigate, {}, {} });
			const std::string answer = result.text + "\n" + result.data.dump(-1, ' ', false, Json::error_handler_t::replace);
			Check(answer, evalCase.expect, evalCase.absent, outcome.command);
			outcome.command.error = result.error;
			everything += answer;
		}
		if (seedFor && !evalCase.seed.empty())
		{
			const std::string seed = seedFor(evalCase.question);
			Check(seed, evalCase.seed, {}, outcome.seed);
			everything += seed;
		}
		for (const std::string& name : evalCase.bonus)
			outcome.bonusFound += everything.find(name) != std::string::npos ? 1 : 0;
		return outcome;
	}

	std::string EvalReport(const std::vector<EvalCase>& cases, const std::vector<EvalOutcome>& outcomes, const std::string& currentBranch)
	{
		std::string report = "Branch: " + (currentBranch.empty() ? std::string("(unknown)") : currentBranch) + "\n\n"
			"| # | kind | command | seed | bonus | missing or wrong |\n| --- | --- | --- | --- | --- | --- |\n";
		int commandRan = 0, commandHits = 0, seedRan = 0, seedHits = 0;
		for (size_t index = 0; index < cases.size() && index < outcomes.size(); ++index)
		{
			const EvalCase& evalCase = cases[index];
			const EvalOutcome& outcome = outcomes[index];
			std::vector<std::string> notes;
			if (!outcome.command.error.empty())
				notes.push_back("error: " + outcome.command.error);
			if (!outcome.command.missing.empty())
				notes.push_back("not found: " + Joined(outcome.command.missing));
			if (!outcome.command.unwanted.empty())
				notes.push_back("wrong hits: " + Joined(outcome.command.unwanted));
			if (!outcome.seed.missing.empty())
				notes.push_back("not in seed: " + Joined(outcome.seed.missing));
			if (outcome.otherBranch)
				notes.push_back("answer is for branch " + evalCase.branch);
			std::string noteText;
			for (const std::string& note : notes)
				noteText += (noteText.empty() ? "" : "; ") + note;
			const std::string bonus = evalCase.bonus.empty() ? "-" : std::to_string(outcome.bonusFound) + "/" + std::to_string(evalCase.bonus.size());
			report += "| " + evalCase.id + " | " + evalCase.kind + " | " + Cell(outcome.command) + " | " + Cell(outcome.seed) + " | " + bonus + " | " + noteText + " |\n";
			commandRan += outcome.command.ran ? 1 : 0;
			commandHits += outcome.command.Passed() ? 1 : 0;
			seedRan += outcome.seed.ran ? 1 : 0;
			seedHits += outcome.seed.Passed() ? 1 : 0;
		}
		return (report + "\nCommands: " + std::to_string(commandHits) + " of " + std::to_string(commandRan) + " hit. Seeds: " +
			std::to_string(seedHits) + " of " + std::to_string(seedRan) + " hit.\n");
	}
}

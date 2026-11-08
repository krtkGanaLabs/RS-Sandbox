#include <gtest/gtest.h>

#include <filesystem>
#include <fstream>

#include "RedSquirrelEval.h"

using namespace redsquirrel;

namespace
{
	Command Echo()
	{
		return { "test", "echo", "Says who calls Home.", {}, CommandTier::Navigate, [](const Json&)
			{
				CommandResult result;
				result.text = "Axis::Home is called by Machine::Start and Gui::OnClick";
				return result;
			} };
	}
}

TEST(RedSquirrelEval, CasesAreScoredOnTheCommandAndTheSeed)
{
	const std::filesystem::path file = std::filesystem::temp_directory_path() / "redsquirrel_eval_cases.json";
	std::ofstream(file, std::ios::binary) << R"([
		{ "id": "1", "kind": "callers", "question": "Who calls Axis::Home?", "command": "echo",
		  "expect": ["Machine::Start", "Gui::OnClick"], "absent": ["Test::Main"], "seed": ["Axis::Home"], "bonus": ["Gui::OnClick", "Script::Run"] },
		{ "id": "2", "kind": "callers", "question": "Who calls Axis::Stop?", "command": "echo", "branch": "story/1031",
		  "expect": ["Machine::Stop"], "absent": ["Gui::OnClick"] },
		{ "id": "3", "kind": "free", "question": "How does homing work?", "seed": ["Axis::Home", "Homing.md"] }
	])";
	std::string error;
	const std::vector<EvalCase> cases = ReadEvalCases(file, error);
	ASSERT_EQ(error, "");
	ASSERT_EQ(cases.size(), 3u);

	CommandRegistry registry({ "repo", std::filesystem::temp_directory_path() }, nullptr);
	registry.Add(Echo());
	const auto seedFor = [](const std::string& question) { return "Axis::Home in motion/Axis.cpp for: " + question; };
	std::vector<EvalOutcome> outcomes;
	for (const EvalCase& evalCase : cases)
		outcomes.push_back(RunEvalCase(evalCase, registry, seedFor, "main"));

	EXPECT_TRUE(outcomes[0].command.Passed());
	EXPECT_TRUE(outcomes[0].seed.Passed());
	EXPECT_EQ(outcomes[0].bonusFound, 1);
	EXPECT_EQ(outcomes[1].command.missing, std::vector<std::string>{ "Machine::Stop" });
	EXPECT_EQ(outcomes[1].command.unwanted, std::vector<std::string>{ "Gui::OnClick" });
	EXPECT_TRUE(outcomes[1].otherBranch);
	EXPECT_FALSE(outcomes[2].command.ran);
	EXPECT_EQ(outcomes[2].seed.missing, std::vector<std::string>{ "Homing.md" });

	const std::string report = EvalReport(cases, outcomes, "main");
	EXPECT_NE(report.find("| 1 | callers | hit | hit | 1/2 |  |"), std::string::npos);
	EXPECT_NE(report.find("not found: Machine::Stop; wrong hits: Gui::OnClick; answer is for branch story/1031"), std::string::npos);
	EXPECT_NE(report.find("| 3 | free | - | miss |"), std::string::npos);
	EXPECT_NE(report.find("Commands: 1 of 2 hit. Seeds: 1 of 2 hit."), std::string::npos);

	std::ofstream(file, std::ios::binary) << R"([{ "kind": "callers" }])";
	ReadEvalCases(file, error);
	EXPECT_EQ(error, "Entry 1 needs at least id and question");
	std::filesystem::remove(file);
}

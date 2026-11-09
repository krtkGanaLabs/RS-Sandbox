#include "AnswerEval/AnswerEval.h"

#include <gtest/gtest.h>

#include <fstream>

using namespace redsquirrel::eval;

namespace
{
    EvalCase CallersCase()
    {
        EvalCase evalCase;
        evalCase.id             = "callers";
        evalCase.question       = "Who calls Axis::Home?";
        evalCase.names          = { { "Axis::Home", "AxisBase::Home" }, { "StartCommand" } };
        evalCase.paths          = { { "src/Axis/Axis.cpp" } };
        evalCase.mustNotContain = { "I don't know" };
        return evalCase;
    }

    std::filesystem::path TempFile(const char* name, const std::string& text)
    {
        const auto file = std::filesystem::temp_directory_path() / name;
        std::ofstream(file, std::ios::binary) << text;
        return file;
    }
}

// ---- scoring ----

TEST(AnswerEvalScore, WholeNamesAndAlternatives)
{
    const Score score = ScoreAnswer(CallersCase(), "AxisBase::Home is called from StartCommand in SRC\\Axis\\Axis.cpp.");
    EXPECT_EQ(score.expected, 3);
    EXPECT_EQ(score.hits, 3);
    EXPECT_TRUE(score.passed) << "alternative name, any slash, any case for paths";
}

TEST(AnswerEvalScore, PartsOfLongerNamesDoNotCount)
{
    const Score score = ScoreAnswer(CallersCase(), "Axis::HomeAll calls TryStartCommand in Axis.cpp.");
    EXPECT_EQ(score.hits, 0);
    EXPECT_EQ(score.missed, (std::vector<std::string>{ "Axis::Home", "StartCommand", "src/Axis/Axis.cpp" }));
    EXPECT_FALSE(score.passed);
}

TEST(AnswerEvalScore, PathTailAndForbiddenText)
{
    EvalCase evalCase = CallersCase();
    evalCase.names.clear();
    evalCase.paths = { { "Axis.cpp" } };
    EXPECT_TRUE(ScoreAnswer(evalCase, "See D:/APACE/src/Axis/Axis.cpp line 12").passed);
    EXPECT_FALSE(ScoreAnswer(evalCase, "See MyAxis.cpp").passed);
    EXPECT_FALSE(ScoreAnswer(evalCase, "See Axis.cpp.bak").passed);
    EXPECT_FALSE(ScoreAnswer(evalCase, "Axis.cpp, but I DON'T KNOW more").passed);
    EXPECT_FALSE(ScoreAnswer(evalCase, "").passed);
}

// ---- reading output ----

TEST(AnswerEvalOutput, JsonFieldsAndPlainText)
{
    Variant variant;
    variant.answerField       = "content.0.text";
    variant.inputTokensField  = "usage.input_tokens";
    variant.outputTokensField = "usage.output_tokens";
    variant.cachedTokensField = "usage.cache_read_input_tokens";
    variant.costField         = "total_cost_usd";

    std::string answer;
    Usage       usage;
    ReadOutput(variant,
               R"({"content":[{"text":"It is StartCommand"}],"usage":{"input_tokens":1200,"output_tokens":80,
                   "cache_read_input_tokens":900},"total_cost_usd":0.012})",
               answer, usage);
    EXPECT_EQ(answer, "It is StartCommand");
    EXPECT_EQ(usage.inputTokens, 1200);
    EXPECT_EQ(usage.outputTokens, 80);
    EXPECT_EQ(usage.cachedTokens, 900);
    EXPECT_DOUBLE_EQ(usage.cost, 0.012);

    ReadOutput(variant, "plain text answer", answer, usage);
    EXPECT_EQ(answer, "plain text answer");
    EXPECT_EQ(usage.inputTokens, 0);

    ReadOutput(variant, R"({"other":1})", answer, usage);
    EXPECT_TRUE(answer.empty()) << "missing answer field is an empty answer, not the raw JSON";
}

// ---- loading ----

TEST(AnswerEvalLoad, CasesAndVariants)
{
    std::string error;
    const auto  cases = LoadCases(TempFile("rseval_cases.json", R"({"cases":[
        {"id":"a","question":"q1","kind":"callers","expect":{"names":["X",["Y","Z"]],"paths":["f.cpp"]}}]})"),
                                  error);
    ASSERT_TRUE(error.empty()) << error;
    ASSERT_EQ(cases.size(), 1u);
    EXPECT_EQ(cases[0].names[1], (Alternatives{ "Y", "Z" }));

    LoadCases(TempFile("rseval_dupes.json", R"([{"id":"a","question":"q"},{"id":"a","question":"q"}])"), error);
    EXPECT_FALSE(error.empty());

    error.clear();
    const auto variants = LoadVariants(TempFile("rseval_variants.json", R"({"variants":[
        {"name":"v","arguments":["echo","{question}"],"answerField":"result"}]})"),
                                       error);
    ASSERT_EQ(variants.size(), 1u);
    EXPECT_EQ(variants[0].timeoutSeconds, 300);
}

// ---- running (POSIX commands; the Windows path is the same code shape with CreateProcessW) ----

#ifndef _WIN32
TEST(AnswerEvalRun, QuestionIsOneArgumentNeverAShellCommand)
{
    Variant variant;
    variant.name      = "echo";
    variant.arguments = { "printf", "%s", "{question}" };

    EvalCase evalCase = CallersCase();
    evalCase.question = "Axis::Home; echo injected $(id) `id` && rm -rf /tmp/x";
    evalCase.names    = { { "Axis::Home" } };
    evalCase.paths.clear();

    const RunResult result = RunCase(evalCase, variant, 1);
    EXPECT_EQ(result.answer, evalCase.question) << "printed back verbatim: nothing was run by a shell";
    EXPECT_TRUE(result.score.passed);
    EXPECT_EQ(result.exitCode, 0);
}

TEST(AnswerEvalRun, TimeoutStopsTheCommand)
{
    const ProcessOutput output = RunProcess({ "sleep", "10" }, {}, std::chrono::seconds(1));
    EXPECT_TRUE(output.timedOut);
    EXPECT_LT(output.durationMs, 5000);
}

TEST(AnswerEvalRun, MissingProgramFailsTheRun)
{
    Variant variant;
    variant.name      = "missing";
    variant.arguments = { "no-such-program-rseval", "{question}" };
    const RunResult result = RunCase(CallersCase(), variant, 1);
    EXPECT_FALSE(result.score.passed);
    EXPECT_NE(result.exitCode, 0);
}
#endif

// ---- results and report ----

TEST(AnswerEvalReport, RoundTripAndDisagreement)
{
    auto make = [](std::string caseId, std::string variant, bool passed, long long input) {
        RunResult result;
        result.caseId            = std::move(caseId);
        result.caseKind          = "callers";
        result.variant           = std::move(variant);
        result.repeat            = 1;
        result.answer            = "line one\nline two | pipe";
        result.usage.inputTokens = input;
        result.score.expected    = 2;
        result.score.hits        = passed ? 2 : 1;
        result.score.passed      = passed;
        if (!passed)
        {
            result.score.missed = { "StartCommand" };
        }
        return result;
    };

    const auto file = std::filesystem::temp_directory_path() / "rseval_results.jsonl";
    {
        std::ofstream out(file, std::ios::binary);
        out << ToJsonLine(make("c1", "with-tools", true, 3000)) << "\n";
        out << ToJsonLine(make("c1", "plain", false, 9000)) << "\n";
        out << ToJsonLine(make("c2", "with-tools", true, 2000)) << "\n";
        out << ToJsonLine(make("c2", "plain", true, 7000)) << "\n";
        out << "not json\n";
    }
    std::string error;
    const auto  results = LoadResults(file, error);
    ASSERT_EQ(results.size(), 4u);
    EXPECT_EQ(results[0].answer, "line one\nline two | pipe");

    const std::string report = BuildReport(results);
    EXPECT_NE(report.find("| with-tools | 2 | 100% |"), std::string::npos) << report;
    EXPECT_NE(report.find("| plain | 2 | 50% |"), std::string::npos) << report;
    EXPECT_NE(report.find("`c1`: passes with with-tools; fails with plain"), std::string::npos) << report;
    EXPECT_NE(report.find("missed `StartCommand`"), std::string::npos);
    EXPECT_NE(report.find("| 2500 |"), std::string::npos) << "mean input tokens with tools";
}

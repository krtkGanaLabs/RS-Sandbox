#pragma once

// AnswerEval: does a model answer better with RedSquirrel's tools, and what does it cost?
// Runs any command-line assistant on a set of questions with known answers, once per variant
// (with tools, without tools, another model...), scores each answer and counts its tokens.
// No model code of its own: it only starts the commands it is given.

#include <chrono>
#include <filesystem>
#include <optional>
#include <string>
#include <vector>

namespace redsquirrel::eval
{
    // One expected item; any of the alternatives counts ("Axis::Home" or "AxisBase::Home").
    using Alternatives = std::vector<std::string>;

    struct EvalCase
    {
        std::string               id;
        std::string               question;
        std::string               kind;          // free label for the report (callers, impact, explain...)
        std::vector<Alternatives> names;         // symbols the answer must name
        std::vector<Alternatives> paths;         // files the answer must name
        std::vector<std::string>  mustNotContain; // e.g. "I don't know", a wrong file
    };

    // How to start one assistant, and where its JSON output keeps the answer and the usage.
    struct Variant
    {
        std::string              name;
        std::vector<std::string> arguments;  // argv; "{question}" is replaced. No shell is involved.
        std::filesystem::path    workingFolder;
        int                      timeoutSeconds = 300;
        // Dotted paths into the JSON output ("usage.input_tokens", "content.0.text").
        // With no answer field, or output that is not JSON, the whole output is the answer.
        std::string answerField;
        std::string inputTokensField;
        std::string outputTokensField;
        std::string cachedTokensField;
        std::string costField;
    };

    struct Usage
    {
        long long inputTokens  = 0;
        long long outputTokens = 0;
        long long cachedTokens = 0;
        double    cost         = 0.0;
    };

    struct Score
    {
        int                      expected = 0;
        int                      hits     = 0;
        std::vector<std::string> missed;    // first alternative of each missed item
        std::vector<std::string> forbidden; // mustNotContain texts that appeared
        bool                     passed = false;
        double Fraction() const { return (expected == 0 ? 1.0 : static_cast<double>(hits) / expected); }
    };

    struct RunResult
    {
        std::string caseId;
        std::string caseKind;
        std::string variant;
        int         repeat     = 0;
        int         exitCode   = 0;
        bool        timedOut   = false;
        long long   durationMs = 0;
        std::string answer;
        Usage       usage;
        Score       score;
    };

    // ---- loading ----
    std::vector<EvalCase> LoadCases(const std::filesystem::path& file, std::string& error);
    std::vector<Variant>  LoadVariants(const std::filesystem::path& file, std::string& error);

    // ---- running ----
    struct ProcessOutput
    {
        int         exitCode   = -1;
        bool        timedOut   = false;
        long long   durationMs = 0;
        std::string output; // stdout
    };

    // Starts argv[0] with the arguments as given (no shell), reads stdout, stops it after the timeout.
    ProcessOutput RunProcess(const std::vector<std::string>& arguments, const std::filesystem::path& workingFolder,
                             std::chrono::seconds timeout);

    RunResult RunCase(const EvalCase& evalCase, const Variant& variant, int repeat);

    // ---- scoring ----
    // Reads the answer and the usage out of a command's output.
    void ReadOutput(const Variant& variant, const std::string& output, std::string& answer, Usage& usage);

    Score ScoreAnswer(const EvalCase& evalCase, const std::string& answer);

    // ---- results and report ----
    std::string ToJsonLine(const RunResult& result);
    std::vector<RunResult> LoadResults(const std::filesystem::path& file, std::string& error);
    std::string BuildReport(const std::vector<RunResult>& results);
}

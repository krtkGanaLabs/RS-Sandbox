// rseval: score assistants on questions with known answers.
//
//   rseval run    <cases.json> <variants.json> <results.jsonl> [--repeat N] [--only caseId] [--variant name]
//   rseval report <results.jsonl> <report.md>
//
// Results are appended one JSON line per run, so a long run can stop and the report can be rebuilt any time.

#include "AnswerEval/AnswerEval.h"

#include <fstream>
#include <iostream>

using namespace redsquirrel::eval;

int main(int argumentCount, char** arguments)
{
    const std::string command = argumentCount > 1 ? arguments[1] : "";
    std::string       error;

    if (command == "report" && argumentCount >= 4)
    {
        const auto results = LoadResults(arguments[2], error);
        if (!error.empty())
        {
            std::cerr << error << "\n";
            return 1;
        }
        std::ofstream(arguments[3], std::ios::binary) << BuildReport(results);
        return 0;
    }

    if (command == "run" && argumentCount >= 5)
    {
        const auto cases    = LoadCases(arguments[2], error);
        const auto variants = error.empty() ? LoadVariants(arguments[3], error) : std::vector<Variant>{};
        if (!error.empty())
        {
            std::cerr << error << "\n";
            return 1;
        }
        int         repeats = 1;
        std::string onlyCase;
        std::string onlyVariant;
        for (int index = 5; index + 1 < argumentCount; index += 2)
        {
            const std::string option = arguments[index];
            if (option == "--repeat")
            {
                repeats = std::max(1, std::atoi(arguments[index + 1]));
            }
            else if (option == "--only")
            {
                onlyCase = arguments[index + 1];
            }
            else if (option == "--variant")
            {
                onlyVariant = arguments[index + 1];
            }
        }

        std::ofstream out(arguments[4], std::ios::binary | std::ios::app);
        int           passed = 0;
        int           runs   = 0;
        for (int repeat = 1; repeat <= repeats; ++repeat)
        {
            for (const EvalCase& evalCase : cases)
            {
                if (!onlyCase.empty() && evalCase.id != onlyCase)
                {
                    continue;
                }
                for (const Variant& variant : variants)
                {
                    if (!onlyVariant.empty() && variant.name != onlyVariant)
                    {
                        continue;
                    }
                    const RunResult result = RunCase(evalCase, variant, repeat);
                    out << ToJsonLine(result) << "\n" << std::flush;
                    ++runs;
                    passed += result.score.passed ? 1 : 0;
                    std::cout << (result.score.passed ? "pass " : "MISS ") << evalCase.id << " · " << variant.name
                              << " · " << result.usage.inputTokens << "+" << result.usage.outputTokens << " tokens · "
                              << result.durationMs / 1000.0 << " s\n";
                }
            }
        }
        std::cout << passed << " of " << runs << " passed\n";
        return 0;
    }

    std::cerr << "usage: rseval run <cases.json> <variants.json> <results.jsonl> [--repeat N] [--only id] [--variant name]\n"
                 "       rseval report <results.jsonl> <report.md>\n";
    return 2;
}

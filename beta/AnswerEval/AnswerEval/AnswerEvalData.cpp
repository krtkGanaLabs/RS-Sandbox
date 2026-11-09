// Cases, variants, result lines and the report.

#include "AnswerEval.h"

#include <nlohmann/json.hpp>

#include <cstdio>
#include <fstream>
#include <map>
#include <set>
#include <sstream>

namespace redsquirrel::eval
{
    namespace
    {
        using nlohmann::json;

        constexpr std::size_t MaxStoredAnswer = 4000;

        std::optional<json> ReadJson(const std::filesystem::path& file, std::string& error)
        {
            std::ifstream stream(file, std::ios::binary);
            if (!stream)
            {
                error = "cannot read " + file.generic_string();
                return std::nullopt;
            }
            json document = json::parse(stream, nullptr, false);
            if (document.is_discarded())
            {
                error = file.generic_string() + " is not valid JSON";
                return std::nullopt;
            }
            return document;
        }

        // "x" or ["x", "y"] -> one expected item with its alternatives.
        std::vector<Alternatives> ReadExpected(const json& items)
        {
            std::vector<Alternatives> expected;
            for (const json& item : items)
            {
                if (item.is_string())
                {
                    expected.push_back({ item.get<std::string>() });
                }
                else if (item.is_array())
                {
                    expected.push_back(item.get<Alternatives>());
                }
            }
            return expected;
        }

        std::string Percent(double fraction)
        {
            char text[16];
            std::snprintf(text, sizeof(text), "%.0f%%", fraction * 100.0);
            return text;
        }

        std::string Number(double value, const char* format = "%.0f")
        {
            char text[32];
            std::snprintf(text, sizeof(text), format, value);
            return text;
        }

        std::string TableCell(std::string text)
        {
            for (char& letter : text)
            {
                if (letter == '|' || letter == '\n' || letter == '\r')
                {
                    letter = ' ';
                }
            }
            return text;
        }
    }

    std::vector<EvalCase> LoadCases(const std::filesystem::path& file, std::string& error)
    {
        std::vector<EvalCase> cases;
        const auto            document = ReadJson(file, error);
        if (!document)
        {
            return cases;
        }
        const json& list = document->is_object() ? document->value("cases", json::array()) : *document;
        std::set<std::string> seen;
        for (const json& item : list)
        {
            EvalCase evalCase;
            evalCase.id       = item.value("id", "");
            evalCase.question = item.value("question", "");
            evalCase.kind     = item.value("kind", "");
            const json expect = item.value("expect", json::object());
            evalCase.names          = ReadExpected(expect.value("names", json::array()));
            evalCase.paths          = ReadExpected(expect.value("paths", json::array()));
            evalCase.mustNotContain = expect.value("mustNotContain", std::vector<std::string>{});
            if (evalCase.id.empty() || evalCase.question.empty() || !seen.insert(evalCase.id).second)
            {
                error = "case without id or question, or a repeated id: " + evalCase.id;
                return {};
            }
            cases.push_back(std::move(evalCase));
        }
        return cases;
    }

    std::vector<Variant> LoadVariants(const std::filesystem::path& file, std::string& error)
    {
        std::vector<Variant> variants;
        const auto           document = ReadJson(file, error);
        if (!document)
        {
            return variants;
        }
        const json& list = document->is_object() ? document->value("variants", json::array()) : *document;
        for (const json& item : list)
        {
            Variant variant;
            variant.name              = item.value("name", "");
            variant.arguments         = item.value("arguments", std::vector<std::string>{});
            variant.workingFolder     = item.value("workingFolder", "");
            variant.timeoutSeconds    = item.value("timeoutSeconds", 300);
            variant.answerField       = item.value("answerField", "");
            variant.inputTokensField  = item.value("inputTokensField", "");
            variant.outputTokensField = item.value("outputTokensField", "");
            variant.cachedTokensField = item.value("cachedTokensField", "");
            variant.costField         = item.value("costField", "");
            if (variant.name.empty() || variant.arguments.empty())
            {
                error = "variant without name or arguments";
                return {};
            }
            variants.push_back(std::move(variant));
        }
        return variants;
    }

    std::string ToJsonLine(const RunResult& result)
    {
        json line = {
            { "case", result.caseId },
            { "kind", result.caseKind },
            { "variant", result.variant },
            { "repeat", result.repeat },
            { "exitCode", result.exitCode },
            { "timedOut", result.timedOut },
            { "durationMs", result.durationMs },
            { "answer", result.answer.substr(0, MaxStoredAnswer) },
            { "usage",
              { { "input", result.usage.inputTokens },
                { "output", result.usage.outputTokens },
                { "cached", result.usage.cachedTokens },
                { "cost", result.usage.cost } } },
            { "score",
              { { "expected", result.score.expected },
                { "hits", result.score.hits },
                { "missed", result.score.missed },
                { "forbidden", result.score.forbidden },
                { "passed", result.score.passed } } },
        };
        return line.dump(-1, ' ', false, json::error_handler_t::replace);
    }

    std::vector<RunResult> LoadResults(const std::filesystem::path& file, std::string& error)
    {
        std::vector<RunResult> results;
        std::ifstream          stream(file, std::ios::binary);
        if (!stream)
        {
            error = "cannot read " + file.generic_string();
            return results;
        }
        std::string text;
        while (std::getline(stream, text))
        {
            const json line = json::parse(text, nullptr, false);
            if (line.is_discarded() || !line.is_object())
            {
                continue;
            }
            RunResult result;
            result.caseId             = line.value("case", "");
            result.caseKind           = line.value("kind", "");
            result.variant            = line.value("variant", "");
            result.repeat             = line.value("repeat", 0);
            result.exitCode           = line.value("exitCode", 0);
            result.timedOut           = line.value("timedOut", false);
            result.durationMs         = line.value("durationMs", 0LL);
            result.answer             = line.value("answer", "");
            const json usage          = line.value("usage", json::object());
            result.usage.inputTokens  = usage.value("input", 0LL);
            result.usage.outputTokens = usage.value("output", 0LL);
            result.usage.cachedTokens = usage.value("cached", 0LL);
            result.usage.cost         = usage.value("cost", 0.0);
            const json score          = line.value("score", json::object());
            result.score.expected     = score.value("expected", 0);
            result.score.hits         = score.value("hits", 0);
            result.score.missed       = score.value("missed", std::vector<std::string>{});
            result.score.forbidden    = score.value("forbidden", std::vector<std::string>{});
            result.score.passed       = score.value("passed", false);
            results.push_back(std::move(result));
        }
        return results;
    }

    std::string BuildReport(const std::vector<RunResult>& results)
    {
        struct Totals
        {
            int       runs = 0, passed = 0, failedToRun = 0;
            double    fractionSum = 0.0, cost = 0.0;
            long long input = 0, output = 0, cached = 0, durationMs = 0;
        };
        std::vector<std::string>      variantOrder;
        std::vector<std::string>      caseOrder;
        std::map<std::string, Totals> totals;
        std::map<std::pair<std::string, std::string>, std::pair<int, int>> passedByCase; // (case, variant) -> passed, runs
        std::map<std::pair<std::string, std::string>, long long>           tokensByCase;
        std::map<std::string, std::string>                                 kindOf;

        for (const RunResult& result : results)
        {
            if (!totals.contains(result.variant))
            {
                variantOrder.push_back(result.variant);
            }
            if (!kindOf.contains(result.caseId))
            {
                caseOrder.push_back(result.caseId);
                kindOf[result.caseId] = result.caseKind;
            }
            Totals& total = totals[result.variant];
            ++total.runs;
            total.passed += result.score.passed ? 1 : 0;
            total.failedToRun += (result.exitCode != 0 || result.timedOut) ? 1 : 0;
            total.fractionSum += result.score.Fraction();
            total.input += result.usage.inputTokens;
            total.output += result.usage.outputTokens;
            total.cached += result.usage.cachedTokens;
            total.cost += result.usage.cost;
            total.durationMs += result.durationMs;
            auto& [casePassed, caseRuns] = passedByCase[{ result.caseId, result.variant }];
            casePassed += result.score.passed ? 1 : 0;
            ++caseRuns;
            tokensByCase[{ result.caseId, result.variant }] += result.usage.inputTokens + result.usage.outputTokens;
        }

        std::ostringstream out;
        out << "# Answer quality\n\n";
        out << "| Variant | Runs | Passed | Mean score | Input tokens / run | Output tokens / run | Cached / run | Cost | Seconds / run | Did not run |\n";
        out << "|---|---|---|---|---|---|---|---|---|---|\n";
        for (const std::string& variant : variantOrder)
        {
            const Totals& total = totals[variant];
            const double  runs  = std::max(1, total.runs);
            out << "| " << TableCell(variant) << " | " << total.runs << " | " << Percent(total.passed / runs) << " | "
                << Percent(total.fractionSum / runs) << " | " << Number(total.input / runs) << " | "
                << Number(total.output / runs) << " | " << Number(total.cached / runs) << " | "
                << Number(total.cost, "%.2f") << " | " << Number(total.durationMs / runs / 1000.0, "%.1f") << " | "
                << total.failedToRun << " |\n";
        }

        out << "\n## Per question\n\nPassed runs out of runs, and tokens (input + output) over all runs.\n\n| Case | Kind |";
        for (const std::string& variant : variantOrder)
        {
            out << " " << TableCell(variant) << " |";
        }
        out << "\n|---|---|";
        for (std::size_t index = 0; index < variantOrder.size(); ++index)
        {
            out << "---|";
        }
        out << "\n";
        for (const std::string& caseId : caseOrder)
        {
            out << "| " << TableCell(caseId) << " | " << TableCell(kindOf[caseId]) << " |";
            for (const std::string& variant : variantOrder)
            {
                const auto found = passedByCase.find({ caseId, variant });
                if (found == passedByCase.end())
                {
                    out << " – |";
                    continue;
                }
                out << " " << found->second.first << "/" << found->second.second << " · "
                    << tokensByCase[{ caseId, variant }] << " |";
            }
            out << "\n";
        }

        // Where variants disagree: the questions worth reading.
        if (variantOrder.size() >= 2)
        {
            out << "\n## Where the variants disagree\n\n";
            bool any = false;
            for (const std::string& caseId : caseOrder)
            {
                std::vector<std::string> passing;
                std::vector<std::string> failing;
                for (const std::string& variant : variantOrder)
                {
                    const auto found = passedByCase.find({ caseId, variant });
                    if (found != passedByCase.end())
                    {
                        (found->second.first * 2 > found->second.second ? passing : failing).push_back(variant);
                    }
                }
                if (!passing.empty() && !failing.empty())
                {
                    any = true;
                    out << "- `" << caseId << "`: passes with";
                    for (const auto& name : passing)
                    {
                        out << " " << name;
                    }
                    out << "; fails with";
                    for (const auto& name : failing)
                    {
                        out << " " << name;
                    }
                    out << "\n";
                }
            }
            if (!any)
            {
                out << "None.\n";
            }
        }

        out << "\n## Misses\n\n";
        bool anyMiss = false;
        for (const RunResult& result : results)
        {
            if (result.score.passed)
            {
                continue;
            }
            anyMiss = true;
            out << "- `" << result.caseId << "` · " << result.variant << " #" << result.repeat << ": ";
            if (result.timedOut)
            {
                out << "timed out";
            }
            else if (result.exitCode != 0)
            {
                out << "exit code " << result.exitCode;
            }
            else
            {
                out << "missed";
                for (const auto& missed : result.score.missed)
                {
                    out << " `" << missed << "`";
                }
                for (const auto& forbidden : result.score.forbidden)
                {
                    out << " · said \"" << forbidden << "\"";
                }
                if (result.answer.empty())
                {
                    out << " (empty answer)";
                }
            }
            out << "\n";
        }
        if (!anyMiss)
        {
            out << "None.\n";
        }
        return out.str();
    }
}

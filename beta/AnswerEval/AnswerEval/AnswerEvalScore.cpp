// Running one case and scoring its answer.

#include "AnswerEval.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <cctype>

namespace redsquirrel::eval
{
    namespace
    {
        using nlohmann::json;

        bool IsNameLetter(char letter)
        {
            return std::isalnum(static_cast<unsigned char>(letter)) || letter == '_';
        }

        std::string Lower(std::string text)
        {
            std::transform(text.begin(), text.end(), text.begin(),
                           [](unsigned char letter) { return static_cast<char>(std::tolower(letter)); });
            return text;
        }

        // A name counts only as a whole name: "Home" is not found in "HomeAll".
        bool ContainsName(const std::string& answer, const std::string& name)
        {
            for (std::size_t found = answer.find(name); found != std::string::npos; found = answer.find(name, found + 1))
            {
                const bool startOk = found == 0 || !IsNameLetter(answer[found - 1]);
                const std::size_t end = found + name.size();
                const bool endOk   = end >= answer.size() || !IsNameLetter(answer[end]);
                if (startOk && endOk)
                {
                    return true;
                }
            }
            return false;
        }

        // A path counts with either slash, any case, and as the tail of a longer path.
        bool ContainsPath(const std::string& normalisedAnswer, std::string path)
        {
            std::replace(path.begin(), path.end(), '\\', '/');
            path = Lower(path);
            for (std::size_t found = normalisedAnswer.find(path); found != std::string::npos;
                 found = normalisedAnswer.find(path, found + 1))
            {
                const bool startOk = found == 0 || normalisedAnswer[found - 1] == '/' ||
                                     !IsNameLetter(normalisedAnswer[found - 1]);
                const std::size_t end = found + path.size();
                // "Axis.cpp." ends a sentence; "Axis.cpp.bak" is another file.
                const bool nextIsExtension = end + 1 < normalisedAnswer.size() && normalisedAnswer[end] == '.' &&
                                             IsNameLetter(normalisedAnswer[end + 1]);
                const bool endOk = end >= normalisedAnswer.size() ||
                                   (!IsNameLetter(normalisedAnswer[end]) && !nextIsExtension);
                if (startOk && endOk)
                {
                    return true;
                }
            }
            return false;
        }

        const json* FindField(const json& document, const std::string& dottedPath)
        {
            const json* node = &document;
            std::size_t start = 0;
            while (start <= dottedPath.size())
            {
                const std::size_t dot  = dottedPath.find('.', start);
                const std::string part = dottedPath.substr(start, dot == std::string::npos ? std::string::npos : dot - start);
                if (node->is_object() && node->contains(part))
                {
                    node = &(*node)[part];
                }
                else if (node->is_array() && !part.empty() &&
                         std::all_of(part.begin(), part.end(), [](unsigned char letter) { return std::isdigit(letter); }) &&
                         std::stoul(part) < node->size())
                {
                    node = &(*node)[std::stoul(part)];
                }
                else
                {
                    return nullptr;
                }
                if (dot == std::string::npos)
                {
                    break;
                }
                start = dot + 1;
            }
            return node;
        }

        long long NumberAt(const json& document, const std::string& field)
        {
            if (field.empty())
            {
                return 0;
            }
            const json* value = FindField(document, field);
            return value && value->is_number() ? value->get<long long>() : 0;
        }
    }

    void ReadOutput(const Variant& variant, const std::string& output, std::string& answer, Usage& usage)
    {
        answer = output;
        usage  = {};
        const json document = json::parse(output, nullptr, false);
        if (document.is_discarded())
        {
            return; // plain text output
        }
        if (!variant.answerField.empty())
        {
            const json* value = FindField(document, variant.answerField);
            answer = value == nullptr ? std::string() : value->is_string() ? value->get<std::string>() : value->dump();
        }
        usage.inputTokens  = NumberAt(document, variant.inputTokensField);
        usage.outputTokens = NumberAt(document, variant.outputTokensField);
        usage.cachedTokens = NumberAt(document, variant.cachedTokensField);
        if (!variant.costField.empty())
        {
            const json* cost = FindField(document, variant.costField);
            usage.cost       = cost && cost->is_number() ? cost->get<double>() : 0.0;
        }
    }

    Score ScoreAnswer(const EvalCase& evalCase, const std::string& answer)
    {
        Score score;
        std::string pathText = Lower(answer);
        std::replace(pathText.begin(), pathText.end(), '\\', '/');

        auto check = [&](const std::vector<Alternatives>& items, bool asPath) {
            for (const Alternatives& alternatives : items)
            {
                if (alternatives.empty())
                {
                    continue;
                }
                ++score.expected;
                const bool found = std::any_of(alternatives.begin(), alternatives.end(), [&](const std::string& item) {
                    return asPath ? ContainsPath(pathText, item) : ContainsName(answer, item);
                });
                if (found)
                {
                    ++score.hits;
                }
                else
                {
                    score.missed.push_back(alternatives.front());
                }
            }
        };
        check(evalCase.names, false);
        check(evalCase.paths, true);

        const std::string lowerAnswer = Lower(answer);
        for (const std::string& text : evalCase.mustNotContain)
        {
            if (lowerAnswer.find(Lower(text)) != std::string::npos)
            {
                score.forbidden.push_back(text);
            }
        }
        score.passed = score.hits == score.expected && score.forbidden.empty() && !answer.empty();
        return score;
    }

    RunResult RunCase(const EvalCase& evalCase, const Variant& variant, int repeat)
    {
        std::vector<std::string> arguments = variant.arguments;
        for (std::string& argument : arguments)
        {
            for (std::size_t found = argument.find("{question}"); found != std::string::npos;
                 found = argument.find("{question}", found + evalCase.question.size()))
            {
                argument.replace(found, 10, evalCase.question);
            }
        }

        const ProcessOutput output =
            RunProcess(arguments, variant.workingFolder, std::chrono::seconds(variant.timeoutSeconds));

        RunResult result;
        result.caseId     = evalCase.id;
        result.caseKind   = evalCase.kind;
        result.variant    = variant.name;
        result.repeat     = repeat;
        result.exitCode   = output.exitCode;
        result.timedOut   = output.timedOut;
        result.durationMs = output.durationMs;
        ReadOutput(variant, output.output, result.answer, result.usage);
        result.score = ScoreAnswer(evalCase, result.answer);
        if (output.exitCode != 0 || output.timedOut)
        {
            result.score.passed = false;
        }
        return result;
    }
}

#include "RedSquirrelIntegrationModel.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>

namespace redsquirrel
{
	namespace
	{
		using Json = nlohmann::json;

		std::string Lowered(std::string text)
		{
			std::transform(text.begin(), text.end(), text.begin(), [](unsigned char letter) { return static_cast<char>(std::tolower(letter)); });
			return text;
		}

		// A difference within the tolerance, the edge included. The small extra absorbs the rounding of decimals (1.1 - 1.0 is not 0.1).
		bool WithinTolerance(double difference, double tolerance)
		{
			return (std::fabs(difference) <= tolerance + 1e-9 * std::max(1.0, std::fabs(tolerance)));
		}

		std::string Quoted(const std::string& text)
		{
			return ("'" + text + "'");
		}

		void Finish(ExpectationResult& result, CheckVerdict verdict, const std::string& detail = {})
		{
			result.verdict = verdict;
			result.detail = detail;
		}

		// The end state names two ways of not finishing: Error and Failed mean the same.
		std::string EndStateClass(const std::string& state)
		{
			const std::string lowered = Lowered(TrimTestText(state));
			return ((lowered == "failed" || lowered == "error") ? "error" : lowered);
		}

		bool PathReached(const TestObservation& observation, const std::string& path)
		{
			return std::any_of(observation.nodePath.begin(), observation.nodePath.end(), [&path](const ObservedNode& node)
			{
				return (node.path == path || (node.path.size() > path.size() && node.path.compare(0, path.size(), path) == 0 && node.path[path.size()] == '/'));
			});
		}

		bool Allowed(const ObservedLogLine& line, const std::vector<std::string>& allow)
		{
			return std::any_of(allow.begin(), allow.end(), [&line](const std::string& known) { return (!known.empty() && line.text.find(known) != std::string::npos); });
		}

		std::string UnavailableReason(const std::string& message)
		{
			return (message + " is not available yet, so this was not checked");
		}

		void EvaluateEndState(const TestExpectation& expectation, const TestObservation& observation, const RowValues& row, ExpectationResult& result)
		{
			const std::string wanted = TrimTestText(ResolveRowText(expectation.expected, row));
			const std::string expectedState = (wanted.empty() ? "Done" : wanted);
			result.expected = "ends " + expectedState;
			if (!observation.ran)
			{
				result.actual = "did not run";
				Finish(result, CheckVerdict::Fail, "the process did not run");
				return;
			}
			result.actual = observation.endState.empty() ? std::string("no end state") : ("ends " + observation.endState);
			if (EndStateClass(observation.endState) == EndStateClass(expectedState))
				Finish(result, CheckVerdict::Pass);
			else
				Finish(result, CheckVerdict::Fail, observation.endDetail);
		}

		void EvaluateAxisPosition(const TestExpectation& expectation, const TestObservation& observation, const RowValues& row, ExpectationResult& result)
		{
			const std::string where = expectation.atStep.empty() ? std::string("at end") : ("at step " + expectation.atStep);
			double expectedPosition = 0.0;
			double tolerance = 0.0;
			const std::string expectedText = ResolveRowText(expectation.expected, row);
			const std::string toleranceText = ResolveRowText(expectation.tolerance, row);
			result.expected = "axis " + expectation.subject + " " + where + " = " + expectedText + (toleranceText.empty() ? std::string() : (" \xC2\xB1 " + toleranceText));
			if (expectation.subject.empty())
			{
				Finish(result, CheckVerdict::Fail, "no axis is named");
				return;
			}
			if (!ParseNumberText(expectedText, expectedPosition))
			{
				Finish(result, CheckVerdict::Fail, "the expected position is not a number: " + Quoted(expectedText));
				return;
			}
			if (!toleranceText.empty() && !ParseNumberText(toleranceText, tolerance))
			{
				Finish(result, CheckVerdict::Fail, "the tolerance is not a number: " + Quoted(toleranceText));
				return;
			}
			tolerance = std::fabs(tolerance);
			result.expected = "axis " + expectation.subject + " " + where + " = " + FormatNumber(expectedPosition) + (tolerance > 0.0 ? (" \xC2\xB1 " + FormatNumber(tolerance)) : std::string());
			if (observation.unavailable.count("axes.state") != 0)
			{
				Finish(result, CheckVerdict::Skipped, UnavailableReason("axes.state"));
				return;
			}
			const AxisReading* reading = nullptr;
			if (expectation.atStep.empty())
			{
				const auto found = observation.axesAtEnd.find(expectation.subject);
				if (found != observation.axesAtEnd.end())
					reading = &found->second;
			}
			else
			{
				const auto step = observation.axesAtStep.find(expectation.atStep);
				if (step != observation.axesAtStep.end())
				{
					const auto found = step->second.find(expectation.subject);
					if (found != step->second.end())
						reading = &found->second;
				}
				if (reading == nullptr && observation.unavailable.count("process.trace") != 0)
				{
					Finish(result, CheckVerdict::Skipped, UnavailableReason("process.trace"));
					return;
				}
			}
			if (reading == nullptr)
			{
				result.actual = "no reading";
				Finish(result, CheckVerdict::Fail, "no reading of axis " + expectation.subject + " " + where);
				return;
			}
			result.actual = FormatNumber(reading->position);
			const double difference = (reading->position - expectedPosition);
			if (WithinTolerance(difference, tolerance))
				Finish(result, CheckVerdict::Pass);
			else
				Finish(result, CheckVerdict::Fail, "off by " + FormatNumber(std::fabs(difference)) + ", the tolerance is " + FormatNumber(tolerance));
		}

		void EvaluateDataValue(const TestExpectation& expectation, const TestObservation& observation, const RowValues& row, ExpectationResult& result)
		{
			const std::string op = expectation.op.empty() ? std::string("==") : expectation.op;
			const std::string expectedText = ResolveRowText(expectation.expected, row);
			const std::string toleranceText = ResolveRowText(expectation.tolerance, row);
			const std::string minimumText = ResolveRowText(expectation.minimum, row);
			const std::string maximumText = ResolveRowText(expectation.maximum, row);
			if (op == "range")
			{
				result.expected = expectation.subject + " in [" + (minimumText.empty() ? std::string("...") : minimumText) + ", " + (maximumText.empty() ? std::string("...") : maximumText) + "]";
			}
			else if (op == "exists")
				result.expected = expectation.subject + " exists";
			else
				result.expected = expectation.subject + " " + op + " " + expectedText + ((toleranceText.empty() || toleranceText == "0") ? std::string() : (" \xC2\xB1 " + toleranceText));
			if (expectation.subject.empty())
			{
				Finish(result, CheckVerdict::Fail, "no data object field is named");
				return;
			}
			if (observation.unavailable.count("data.get") != 0)
			{
				Finish(result, CheckVerdict::Skipped, UnavailableReason("data.get"));
				return;
			}
			const auto found = observation.data.find(expectation.subject);
			if (op == "exists")
			{
				result.actual = (found != observation.data.end()) ? "exists" : "missing";
				Finish(result, (found != observation.data.end()) ? CheckVerdict::Pass : CheckVerdict::Fail);
				return;
			}
			if (found == observation.data.end())
			{
				result.actual = "no value";
				Finish(result, CheckVerdict::Fail, "the value was not read");
				return;
			}
			const std::string actualText = TrimTestText(found->second);
			result.actual = actualText;
			double actualNumber = 0.0;
			const bool actualIsNumber = ParseNumberText(actualText, actualNumber);
			if (op == "contains")
			{
				Finish(result, (actualText.find(expectedText) != std::string::npos) ? CheckVerdict::Pass : CheckVerdict::Fail);
				return;
			}
			double tolerance = 0.0;
			if (!toleranceText.empty() && !ParseNumberText(toleranceText, tolerance))
			{
				Finish(result, CheckVerdict::Fail, "the tolerance is not a number: " + Quoted(toleranceText));
				return;
			}
			tolerance = std::fabs(tolerance);
			if (op == "range")
			{
				double minimum = 0.0;
				double maximum = 0.0;
				const bool hasMinimum = !minimumText.empty();
				const bool hasMaximum = !maximumText.empty();
				if ((hasMinimum && !ParseNumberText(minimumText, minimum)) || (hasMaximum && !ParseNumberText(maximumText, maximum)))
				{
					Finish(result, CheckVerdict::Fail, "a limit of the range is not a number");
					return;
				}
				if (!actualIsNumber)
				{
					Finish(result, CheckVerdict::Fail, "the value is not a number: " + Quoted(actualText));
					return;
				}
				const bool below = hasMinimum && actualNumber < minimum && !WithinTolerance(actualNumber - minimum, 0.0);
				const bool above = hasMaximum && actualNumber > maximum && !WithinTolerance(actualNumber - maximum, 0.0);
				Finish(result, (below || above) ? CheckVerdict::Fail : CheckVerdict::Pass, below ? "below the minimum" : (above ? "above the maximum" : std::string()));
				return;
			}
			double expectedNumber = 0.0;
			const bool expectedIsNumber = ParseNumberText(expectedText, expectedNumber);
			if (op == "==" || op == "!=")
			{
				bool equal = false;
				if (actualIsNumber && expectedIsNumber)
					equal = WithinTolerance(actualNumber - expectedNumber, tolerance);
				else
					equal = (actualText == TrimTestText(expectedText));
				Finish(result, (equal == (op == "==")) ? CheckVerdict::Pass : CheckVerdict::Fail);
				return;
			}
			if (op == "<" || op == "<=" || op == ">" || op == ">=")
			{
				if (!actualIsNumber || !expectedIsNumber)
				{
					Finish(result, CheckVerdict::Fail, "both sides of " + op + " must be numbers");
					return;
				}
				bool holds = false;
				if (op == "<")
					holds = (actualNumber < expectedNumber);
				else if (op == "<=")
					holds = (actualNumber <= expectedNumber || WithinTolerance(actualNumber - expectedNumber, 0.0));
				else if (op == ">")
					holds = (actualNumber > expectedNumber);
				else
					holds = (actualNumber >= expectedNumber || WithinTolerance(actualNumber - expectedNumber, 0.0));
				Finish(result, holds ? CheckVerdict::Pass : CheckVerdict::Fail);
				return;
			}
			Finish(result, CheckVerdict::Fail, "unknown operator " + Quoted(op));
		}

		void EvaluateLogClean(const TestExpectation& expectation, const TestObservation& observation, ExpectationResult& result)
		{
			result.expected = expectation.noWarnings ? "no ERROR or WARN" : "no ERROR";
			if (!expectation.allow.empty())
				result.expected += " (" + std::to_string(expectation.allow.size()) + " allowed)";
			if (observation.unavailable.count("log.tail") != 0)
			{
				Finish(result, CheckVerdict::Skipped, UnavailableReason("log.tail"));
				return;
			}
			std::vector<const ObservedLogLine*> offending;
			for (const ObservedLogLine& line : observation.log)
			{
				const std::string level = Lowered(line.level);
				const bool error = (level == "error");
				const bool warning = (level == "warn" || level == "warning");
				if ((error || (warning && expectation.noWarnings)) && !Allowed(line, expectation.allow))
					offending.push_back(&line);
			}
			if (offending.empty())
			{
				result.actual = "clean";
				Finish(result, CheckVerdict::Pass);
				return;
			}
			result.actual = std::to_string(offending.size()) + (offending.size() == 1 ? " line" : " lines");
			std::string detail;
			for (std::size_t index = 0; index < offending.size() && index < 3; ++index)
				detail += (index == 0 ? "" : " | ") + offending[index]->level + ": " + offending[index]->text;
			Finish(result, CheckVerdict::Fail, detail);
		}

		void EvaluateNodePath(const TestExpectation& expectation, const TestObservation& observation, ExpectationResult& result)
		{
			result.expected = (expectation.reached ? "reached " : "not reached ") + expectation.subject;
			if (observation.unavailable.count("process.trace") != 0)
			{
				Finish(result, CheckVerdict::Skipped, UnavailableReason("process.trace"));
				return;
			}
			const bool reached = PathReached(observation, expectation.subject);
			result.actual = reached ? "reached" : "not reached";
			Finish(result, (reached == expectation.reached) ? CheckVerdict::Pass : CheckVerdict::Fail);
		}

		void EvaluateTiming(const TestExpectation& expectation, const TestCaseSpec& test, const TestObservation& observation, const RowValues& row, ExpectationResult& result)
		{
			const std::string subjectText = expectation.subject.empty() ? std::string("run") : ("step " + expectation.subject);
			std::string limitText = ResolveRowText(expectation.maximum, row);
			double limit = 0.0;
			if (limitText.empty())
			{
				const int budget = EffectiveBudgetMilliseconds(test);
				if (budget <= 0)
				{
					result.expected = subjectText + " within its budget";
					Finish(result, CheckVerdict::Skipped, "the test has no budget and no baseline yet");
					return;
				}
				limit = budget;
			}
			else if (!ParseNumberText(limitText, limit))
			{
				result.expected = subjectText + " <= " + limitText + " ms";
				Finish(result, CheckVerdict::Fail, "the limit is not a number: " + Quoted(limitText));
				return;
			}
			result.expected = subjectText + " <= " + FormatNumber(limit) + " ms";
			int actualMilliseconds = observation.totalMilliseconds;
			if (!expectation.subject.empty())
			{
				const auto step = observation.stepMilliseconds.find(expectation.subject);
				if (step != observation.stepMilliseconds.end())
					actualMilliseconds = step->second;
				else
				{
					const auto node = std::find_if(observation.nodePath.begin(), observation.nodePath.end(), [&expectation](const ObservedNode& each) { return (each.path == expectation.subject); });
					if (node == observation.nodePath.end())
					{
						if (observation.unavailable.count("process.trace") != 0)
							Finish(result, CheckVerdict::Skipped, UnavailableReason("process.trace"));
						else
						{
							result.actual = "step not run";
							Finish(result, CheckVerdict::Fail, "the step was not observed");
						}
						return;
					}
					actualMilliseconds = node->milliseconds;
				}
			}
			result.actual = std::to_string(actualMilliseconds) + " ms";
			Finish(result, (actualMilliseconds <= limit) ? CheckVerdict::Pass : CheckVerdict::Fail,
				(actualMilliseconds <= limit) ? std::string() : ("over by " + FormatNumber(actualMilliseconds - limit) + " ms"));
		}

		// ---- The old assert text --------------------------------------------------------------------------------------
		struct LegacyAssert
		{
			std::string value;
			std::string op = "==";
			std::string expected;
			std::string tolerance;
		};

		// "target" or "row.target" or "target mm" as a reference to a data table column; anything else is a literal.
		std::string ColumnReference(const std::string& text, const std::vector<std::string>& columns)
		{
			std::string trimmed = TrimTestText(text);
			if (trimmed.rfind("row.", 0) == 0)
				trimmed.erase(0, 4);
			const std::string firstWord = trimmed.substr(0, trimmed.find(' '));
			for (const std::string& column : columns)
				if (column == trimmed || column == firstWord)
					return ("row." + firstWord);
			return TrimTestText(text);
		}

		LegacyAssert ParseLegacyAssert(std::string text, const std::vector<std::string>& columns)
		{
			LegacyAssert parsed;
			text = TrimTestText(text);
			if (text.rfind("No ", 0) == 0)
			{
				parsed.value = Lowered(TrimTestText(text.substr(3)));
				parsed.expected = "none";
				return parsed;
			}
			if (const std::size_t plusMinus = text.find("\xC2\xB1"); plusMinus != std::string::npos)
			{
				parsed.tolerance = ColumnReference(text.substr(plusMinus + 2), columns);
				text = text.substr(0, plusMinus);
			}
			const std::vector<std::pair<std::string, std::string>> operators = { { " == ", "==" }, { " != ", "!=" }, { " \xE2\x89\xA4 ", "<=" },
				{ " \xE2\x89\xA5 ", ">=" }, { " < ", "<" }, { " > ", ">" } };
			for (const auto& [written, op] : operators)
				if (const std::size_t at = text.find(written); at != std::string::npos)
				{
					parsed.value = TrimTestText(text.substr(0, at));
					parsed.op = op;
					parsed.expected = ColumnReference(text.substr(at + written.size()), columns);
					return parsed;
				}
			parsed.value = TrimTestText(text);
			parsed.op = "exists";
			return parsed;
		}

		std::string StringOf(const Json& object, const char* key, const std::string& fallback = {})
		{
			if (object.is_object())
			{
				const auto found = object.find(key);
				if (found != object.end() && found->is_string())
					return found->get<std::string>();
			}
			return fallback;
		}

		std::vector<std::string> StringList(const Json& list)
		{
			std::vector<std::string> values;
			if (list.is_array())
				for (const Json& item : list)
					if (item.is_string())
						values.push_back(item.get<std::string>());
			return values;
		}

		int IntegerOf(const Json& object, const char* key)
		{
			if (object.is_object())
			{
				const auto found = object.find(key);
				if (found != object.end() && found->is_number())
					return found->get<int>();
			}
			return 0;
		}
	}

	const char* ExpectationKindName(ExpectationKind kind)
	{
		switch (kind)
		{
		case ExpectationKind::EndState: return "end-state";
		case ExpectationKind::AxisPosition: return "axis-position";
		case ExpectationKind::DataValue: return "data-value";
		case ExpectationKind::LogClean: return "log-clean";
		case ExpectationKind::NodePath: return "node-path";
		case ExpectationKind::Timing: break;
		}
		return "timing";
	}

	bool ParseExpectationKind(const std::string& name, ExpectationKind& kind)
	{
		for (const ExpectationKind each : AllExpectationKinds())
			if (name == ExpectationKindName(each))
			{
				kind = each;
				return true;
			}
		return false;
	}

	const std::vector<ExpectationKind>& AllExpectationKinds()
	{
		static const std::vector<ExpectationKind> kinds = { ExpectationKind::EndState, ExpectationKind::AxisPosition, ExpectationKind::DataValue,
			ExpectationKind::LogClean, ExpectationKind::NodePath, ExpectationKind::Timing };
		return kinds;
	}

	const char* CheckVerdictName(CheckVerdict verdict)
	{
		switch (verdict)
		{
		case CheckVerdict::Pass: return "pass";
		case CheckVerdict::Fail: return "fail";
		case CheckVerdict::Skipped: break;
		}
		return "skipped";
	}

	std::string TrimTestText(const std::string& text)
	{
		const std::size_t first = text.find_first_not_of(" \t\r\n");
		if (first == std::string::npos)
			return {};
		return text.substr(first, text.find_last_not_of(" \t\r\n") - first + 1);
	}

	std::string ResolveRowText(const std::string& text, const RowValues& row)
	{
		const std::string trimmed = TrimTestText(text);
		if (trimmed.rfind("row.", 0) != 0)
			return trimmed;
		const std::string column = trimmed.substr(4);
		if (const auto found = row.find(column); found != row.end())
			return TrimTestText(found->second);
		if (const auto found = row.find(column.substr(0, column.find(' '))); found != row.end())   // "row.target mm"
			return TrimTestText(found->second);
		return trimmed;
	}

	bool ParseNumberText(const std::string& text, double& value)
	{
		const std::string trimmed = TrimTestText(text);
		if (trimmed.empty())
			return false;
		char* end = nullptr;
		const double parsed = std::strtod(trimmed.c_str(), &end);
		if (end == trimmed.c_str() || !std::isfinite(parsed))
			return false;
		const std::string rest = TrimTestText(std::string(end));
		if (!rest.empty())
		{
			const char first = rest.front();
			if (std::isdigit(static_cast<unsigned char>(first)) != 0 || first == '.' || first == '+' || first == '-')
				return false;
		}
		value = parsed;
		return true;
	}

	std::string FormatNumber(double value)
	{
		char text[48];
		std::snprintf(text, sizeof(text), "%.10g", value);
		return text;
	}

	int EffectiveBudgetMilliseconds(const TestCaseSpec& test)
	{
		if (test.budgetMilliseconds > 0)
			return test.budgetMilliseconds;
		if (test.baselineMilliseconds > 0)
			return static_cast<int>(std::ceil(test.baselineMilliseconds * 1.2));
		return 0;
	}

	ExpectationResult EvaluateExpectation(const TestExpectation& expectation, std::size_t index, const TestCaseSpec& test,
		const TestObservation& observation, const RowValues& row)
	{
		ExpectationResult result;
		result.index = index;
		result.kind = expectation.kind;
		result.label = expectation.label;
		switch (expectation.kind)
		{
		case ExpectationKind::EndState: EvaluateEndState(expectation, observation, row, result); break;
		case ExpectationKind::AxisPosition: EvaluateAxisPosition(expectation, observation, row, result); break;
		case ExpectationKind::DataValue: EvaluateDataValue(expectation, observation, row, result); break;
		case ExpectationKind::LogClean: EvaluateLogClean(expectation, observation, result); break;
		case ExpectationKind::NodePath: EvaluateNodePath(expectation, observation, result); break;
		case ExpectationKind::Timing: EvaluateTiming(expectation, test, observation, row, result); break;
		}
		return result;
	}

	CaseEvaluation EvaluateCase(const TestCaseSpec& test, const TestObservation& observation, const RowValues& row)
	{
		CaseEvaluation evaluation;
		std::vector<TestExpectation> expectations = test.expectations;
		if (expectations.empty())
		{
			// A test with no expectation still has to end Done.
			TestExpectation implicit;
			implicit.label = "ends Done";
			expectations.push_back(implicit);
		}
		for (std::size_t index = 0; index < expectations.size(); ++index)
		{
			ExpectationResult result = EvaluateExpectation(expectations[index], index, test, observation, row);
			if (result.verdict == CheckVerdict::Pass)
				++evaluation.passed;
			else if (result.verdict == CheckVerdict::Fail)
				++evaluation.failed;
			else
				++evaluation.skipped;
			evaluation.results.push_back(std::move(result));
		}
		evaluation.overall = (evaluation.failed > 0) ? CheckVerdict::Fail : ((evaluation.skipped > 0) ? CheckVerdict::Skipped : CheckVerdict::Pass);
		return evaluation;
	}

	std::string DescribeExpectation(const TestExpectation& expectation)
	{
		switch (expectation.kind)
		{
		case ExpectationKind::EndState:
			return ("Ends " + (expectation.expected.empty() ? std::string("Done") : expectation.expected));
		case ExpectationKind::AxisPosition:
			return ("Axis " + expectation.subject + (expectation.atStep.empty() ? std::string(" at end") : (" at step " + expectation.atStep)) + " = " + expectation.expected
				+ (expectation.tolerance.empty() ? std::string() : (" \xC2\xB1 " + expectation.tolerance)));
		case ExpectationKind::DataValue:
			if (expectation.op == "range")
				return (expectation.subject + " in [" + expectation.minimum + ", " + expectation.maximum + "]");
			if (expectation.op == "exists")
				return (expectation.subject + " exists");
			return (expectation.subject + " " + expectation.op + " " + expectation.expected + (expectation.tolerance.empty() ? std::string() : (" \xC2\xB1 " + expectation.tolerance)));
		case ExpectationKind::LogClean:
			return (expectation.noWarnings ? "Log has no ERROR or WARN" : "Log has no ERROR");
		case ExpectationKind::NodePath:
			return ((expectation.reached ? "Reaches " : "Does not reach ") + expectation.subject);
		case ExpectationKind::Timing:
			break;
		}
		return ((expectation.subject.empty() ? std::string("Run") : ("Step " + expectation.subject)) + " within " + (expectation.maximum.empty() ? std::string("the budget") : (expectation.maximum + " ms")));
	}

	Json ExpectationToJson(const TestExpectation& expectation)
	{
		Json json = { { "kind", ExpectationKindName(expectation.kind) } };
		const auto put = [&json](const char* key, const std::string& value)
		{
			if (!value.empty())
				json[key] = value;
		};
		put("label", expectation.label);
		put("subject", expectation.subject);
		put("atStep", expectation.atStep);
		if (expectation.op != "==" && !expectation.op.empty())
			json["op"] = expectation.op;
		put("expected", expectation.expected);
		put("tolerance", expectation.tolerance);
		put("minimum", expectation.minimum);
		put("maximum", expectation.maximum);
		if (expectation.noWarnings)
			json["noWarnings"] = true;
		if (!expectation.allow.empty())
			json["allow"] = expectation.allow;
		if (!expectation.reached)
			json["reached"] = false;
		return json;
	}

	bool ExpectationFromJson(const Json& json, TestExpectation& expectation, std::string& problem)
	{
		if (!json.is_object())
		{
			problem = "an expectation is not an object";
			return false;
		}
		const std::string kindName = StringOf(json, "kind");
		TestExpectation read;
		if (!ParseExpectationKind(kindName, read.kind))
		{
			problem = kindName.empty() ? std::string("an expectation has no kind") : ("unknown expectation kind " + Quoted(kindName));
			return false;
		}
		read.label = StringOf(json, "label");
		read.subject = StringOf(json, "subject");
		read.atStep = StringOf(json, "atStep");
		read.op = StringOf(json, "op", "==");
		read.expected = StringOf(json, "expected");
		read.tolerance = StringOf(json, "tolerance");
		read.minimum = StringOf(json, "minimum");
		read.maximum = StringOf(json, "maximum");
		read.noWarnings = json.value("noWarnings", false);
		read.allow = StringList(json.value("allow", Json::array()));
		read.reached = json.value("reached", true);
		expectation = read;
		return true;
	}

	Json TestCaseToJson(const TestCaseSpec& test)
	{
		Json expectations = Json::array();
		for (const TestExpectation& expectation : test.expectations)
			expectations.push_back(ExpectationToJson(expectation));
		Json inputs = Json::array();
		for (const TestInput& input : test.inputs)
			inputs.push_back({ { "module", input.module }, { "name", input.name }, { "value", input.value } });
		Json precondition = { { "simulationOn", test.precondition.simulationOn }, { "homedAxes", test.precondition.homedAxes } };
		if (!test.precondition.config.empty())
			precondition["config"] = test.precondition.config;
		if (!test.precondition.user.empty())
			precondition["user"] = test.precondition.user;
		Json json = { { "name", test.name }, { "tags", test.tags }, { "target", test.target }, { "precondition", precondition },
			{ "inputs", inputs }, { "expectations", expectations } };
		if (test.targetKind == TestTargetKind::Playbook)
			json["targetKind"] = "playbook";
		if (test.budgetMilliseconds > 0)
			json["budgetMs"] = test.budgetMilliseconds;
		if (!test.perRow)
			json["perRow"] = false;
		if (test.baselineMilliseconds > 0)
			json["baselineMs"] = test.baselineMilliseconds;
		return json;
	}

	std::vector<TestExpectation> ExpectationsFromLegacyAssert(const std::string& text, const std::vector<std::string>& dataColumns)
	{
		const LegacyAssert parsed = ParseLegacyAssert(text, dataColumns);
		TestExpectation expectation;
		expectation.label = TrimTestText(text);
		const std::string lowered = Lowered(parsed.value);
		const std::size_t positionAt = lowered.rfind(".position");
		if (positionAt != std::string::npos && positionAt + 9 == lowered.size() && parsed.op == "==")
		{
			expectation.kind = ExpectationKind::AxisPosition;
			expectation.subject = parsed.value.substr(0, positionAt);
			expectation.expected = parsed.expected;
			expectation.tolerance = parsed.tolerance;
			return { expectation };
		}
		if (lowered.find("time") != std::string::npos && (parsed.op == "<=" || parsed.op == "<"))
		{
			expectation.kind = ExpectationKind::Timing;
			expectation.maximum = parsed.expected;
			return { expectation };
		}
		expectation.kind = ExpectationKind::DataValue;
		expectation.subject = parsed.value;
		expectation.op = parsed.op;
		expectation.expected = parsed.expected;
		expectation.tolerance = parsed.tolerance;
		return { expectation };
	}

	TestCaseSpec TestCaseFromJson(const Json& testJson, const std::vector<std::string>& dataColumns, std::vector<std::string>* notes)
	{
		TestCaseSpec test;
		test.name = StringOf(testJson, "name", "test");
		if (testJson.is_object())
			test.tags = StringList(testJson.value("tags", Json::array()));
		test.budgetMilliseconds = IntegerOf(testJson, "budgetMs");
		test.baselineMilliseconds = IntegerOf(testJson, "baselineMs");
		test.perRow = testJson.is_object() ? testJson.value("perRow", true) : true;
		if (testJson.is_object() && testJson.contains("expectations") && testJson["expectations"].is_array())
		{
			test.target = StringOf(testJson, "target");
			test.targetKind = (StringOf(testJson, "targetKind") == "playbook") ? TestTargetKind::Playbook : TestTargetKind::Process;
			const Json precondition = testJson.value("precondition", Json::object());
			test.precondition.simulationOn = precondition.is_object() ? precondition.value("simulationOn", true) : true;
			test.precondition.homedAxes = StringList(precondition.is_object() ? precondition.value("homedAxes", Json::array()) : Json::array());
			test.precondition.config = StringOf(precondition, "config");
			test.precondition.user = StringOf(precondition, "user");
			for (const Json& input : testJson.value("inputs", Json::array()))
				test.inputs.push_back({ StringOf(input, "module"), StringOf(input, "name"), StringOf(input, "value") });
			for (const Json& item : testJson["expectations"])
			{
				TestExpectation expectation;
				std::string problem;
				if (ExpectationFromJson(item, expectation, problem))
					test.expectations.push_back(expectation);
				else if (notes != nullptr)
					notes->push_back(test.name + ": " + problem);
			}
			return test;
		}
		// A test saved before: its steps are nodes. Asserts become expectations; Setup says the mode; a Call of a process is the target.
		int converted = 0;
		bool movedYet = false;
		if (testJson.is_object() && testJson.contains("nodes") && testJson["nodes"].is_array())
			for (const Json& node : testJson["nodes"])
			{
				const std::string kind = StringOf(node, "kind");
				const std::string text = StringOf(node, "text");
				const Json properties = node.is_object() ? node.value("properties", Json::object()) : Json::object();
				if (kind == "Setup")
					test.precondition.simulationOn = (text.find("Real") == std::string::npos);
				else if (kind == "Assert")
				{
					for (const TestExpectation& expectation : ExpectationsFromLegacyAssert(text, dataColumns))
					{
						test.expectations.push_back(expectation);
						++converted;
					}
				}
				else if (kind == "Call")
				{
					const std::string verb = StringOf(properties, "Verb");
					if (verb == "Home" && !movedYet)
					{
						std::string axes = StringOf(properties, "Axes");
						if (axes.empty())
							axes = StringOf(node, "axis");
						for (std::size_t from = 0; from < axes.size();)
						{
							const std::size_t comma = axes.find(',', from);
							const std::string axis = TrimTestText(axes.substr(from, comma == std::string::npos ? std::string::npos : comma - from));
							if (!axis.empty())
								test.precondition.homedAxes.push_back(axis);
							from = (comma == std::string::npos) ? axes.size() : comma + 1;
						}
					}
					else
						movedYet = true;
					if (test.target.empty() && !StringOf(properties, "Process").empty())
						test.target = StringOf(properties, "Process");
				}
			}
		if (notes != nullptr && converted > 0)
			notes->push_back(test.name + ": " + std::to_string(converted) + " assert step(s) read as expectations");
		return test;
	}
}

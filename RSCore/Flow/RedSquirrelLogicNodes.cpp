#include "RedSquirrelLogicNodes.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <regex>
#include <sstream>
#include <thread>

#include "nlohmann/json.hpp"

namespace redsquirrel
{
	namespace
	{
		const std::vector<std::string> kOperators = { "==", "!=", "<", "<=", ">", ">=", "contains", "!contains", "startswith", "endswith",
			"matches", "exists", "empty" };

		std::string Trim(const std::string& text)
		{
			const std::size_t first = text.find_first_not_of(" \t\r\n");
			if (first == std::string::npos)
				return {};
			const std::size_t last = text.find_last_not_of(" \t\r\n");
			return text.substr(first, last - first + 1);
		}

		bool AsNumber(const std::string& text, double& number)
		{
			const std::string trimmed = Trim(text);
			if (trimmed.empty())
				return false;
			char* end = nullptr;
			number = std::strtod(trimmed.c_str(), &end);
			return (end != nullptr && *end == '\0' && std::isfinite(number));
		}

		// 3 rather than 3.000000; other numbers as they print.
		std::string NumberText(double number)
		{
			if (std::floor(number) == number && std::fabs(number) < 1e15)
				return std::to_string(static_cast<long long>(number));
			std::ostringstream text;
			text << number;
			return text.str();
		}

		bool Holds(const std::string* left, const std::string& op, const std::string& right, double tolerance, std::string& why)
		{
			if (op == "exists")
				return (left != nullptr);
			if (op == "empty")
				return (left == nullptr || Trim(*left).empty());
			const std::string value = left != nullptr ? *left : std::string();
			double leftNumber = 0.0;
			double rightNumber = 0.0;
			const bool numbers = AsNumber(value, leftNumber) && AsNumber(right, rightNumber);
			if (op == "==")
				return (numbers ? std::fabs(leftNumber - rightNumber) <= tolerance : value == right);
			if (op == "!=")
				return (numbers ? std::fabs(leftNumber - rightNumber) > tolerance : value != right);
			if (op == "<" || op == "<=" || op == ">" || op == ">=")
			{
				if (!numbers)
				{
					why = "\"" + value + "\" " + op + " \"" + right + "\" needs two numbers";
					return false;
				}
				if (op == "<")
					return (leftNumber < rightNumber - tolerance);
				if (op == "<=")
					return (leftNumber <= rightNumber + tolerance);
				if (op == ">")
					return (leftNumber > rightNumber + tolerance);
				return (leftNumber >= rightNumber - tolerance);
			}
			if (op == "contains")
				return (value.find(right) != std::string::npos);
			if (op == "!contains")
				return (value.find(right) == std::string::npos);
			if (op == "startswith")
				return (value.rfind(right, 0) == 0);
			if (op == "endswith")
				return (value.size() >= right.size() && value.compare(value.size() - right.size(), right.size(), right) == 0);
			if (op == "matches")
			{
				try
				{
					return std::regex_search(value, std::regex(right));
				}
				catch (const std::regex_error&)
				{
					why = "not a valid pattern: " + right;
					return false;
				}
			}
			why = "unknown operator \"" + op + "\"";
			return false;
		}

		const std::string* Lookup(const std::map<std::string, std::string>& values, const std::string& name)
		{
			const auto found = values.find(name);
			return (found == values.end() ? nullptr : &found->second);
		}

		std::string LoopKey(const FlowNode& node)
		{
			return ("_loop." + std::to_string(node.id));
		}

		int RoundOf(const FlowContext& context, const FlowNode& node)
		{
			const auto found = context.values.find(LoopKey(node));
			double round = 0.0;
			return ((found != context.values.end() && AsNumber(found->second, round)) ? static_cast<int>(round) : 0);
		}

		// The checks of a list of conditions: each line must read.
		std::vector<std::string> ConditionProblems(const FlowNode& node, const std::vector<std::string>& lines)
		{
			std::vector<std::string> problems;
			if (lines.empty())
				problems.push_back("no condition");
			for (const std::string& line : lines)
			{
				std::istringstream words(line);
				std::string name;
				std::string op;
				words >> name >> op;
				if (name.empty() || std::find(kOperators.begin(), kOperators.end(), op) == kOperators.end())
					problems.push_back("\"" + line + "\" is not <value> <operator> <text>");
			}
			(void)node;
			return problems;
		}

		// Done on Yes, DoneAlt on No, Error when a line cannot be read.
		NodeResult YesOrNo(bool yes, const std::string& why)
		{
			if (!why.empty())
				return NodeResult(why);
			return (yes ? NodeResult(NodeState::Done, kPin1) : NodeResult(NodeState::DoneAlt, kPin2));
		}
	}

	bool EvaluateCondition(const std::string& line, const std::map<std::string, std::string>& values, double tolerance, std::string& why)
	{
		std::istringstream words(line);
		std::string name;
		std::string op;
		words >> name >> op;
		std::string right;
		std::getline(words, right);
		right = Trim(right);
		if (right.size() >= 2 && right.front() == '"' && right.back() == '"')
			right = right.substr(1, right.size() - 2);
		if (name.empty() || op.empty())
		{
			why = "\"" + line + "\" is not <value> <operator> <text>";
			return false;
		}
		return Holds(Lookup(values, name), op, FillValues(right, values), tolerance, why);
	}

	bool CompareValues(const std::string* value, const std::string& op, const std::string& expected, double tolerance, std::string& why)
	{
		return Holds(value, op, expected, std::fabs(tolerance), why);
	}

	const std::vector<std::string>& ConditionOperators()
	{
		return kOperators;
	}

	std::string ConditionSyntaxHelp()
	{
		return "A condition is one line: <value> <operator> <text>. <value> is the name of a value in the run (question, plan, tests, ...); "
			"<text> may hold {{name}}, replaced by that value, and may be in quotes. Operators: == != < <= > >= (as numbers when both sides are "
			"numbers, within the node's tolerance, else as text), contains, !contains, startswith, endswith, matches (a regular expression), "
			"and exists / empty, which need no text. Examples: tests == passed;  axisX >= 12.5;  log contains \"finished\";  note exists. "
			"And/Or take one condition per line.";
	}

	void RegisterLogicNodes(FlowRegistry& registry)
	{
		registry.Register<NodeCompare>("Logic/Compare");
		registry.Register<NodeAnd>("Logic/And");
		registry.Register<NodeOr>("Logic/Or");
		registry.Register<NodeNot>("Logic/Not");
		registry.Register<NodeSwitch>("Logic/Switch");
		registry.Register<NodeRepeat>("Loop/Repeat");
		registry.Register<NodeForEach>("Loop/ForEach");
		registry.Register<NodeWhile>("Loop/While");
		registry.Register<NodeCounter>("Loop/Counter");
		registry.Register<NodeWait>("Flow/Wait");
		registry.Register<NodeNote>("Flow/Note");
	}

	// ---- conditions ---------------------------------------------------------------------------------

	NodeCompare::NodeCompare()
	{
		AddProperty({ "value", "Value", PropertyKind::Text, "result", {}, "The value to check" });
		AddProperty({ "op", "Is", PropertyKind::Choice, "==", kOperators, "Numbers compare as numbers when both sides are numbers" });
		AddProperty({ "expected", "Expected", PropertyKind::Text, "", {}, "{{name}} is replaced by that value" });
		AddProperty({ "tolerance", "Tolerance", PropertyKind::Text, "0", {}, "For numbers: how far apart still counts as equal" });
		AddProperty({ "writes", "Writes", PropertyKind::Text, "", {}, "Optional: a value that gets true or false" });
	}

	NodeResult NodeCompare::Execute(FlowContext& context)
	{
		double tolerance = 0.0;
		AsNumber(Text("tolerance"), tolerance);
		std::string why;
		const bool yes = Holds(Lookup(context.values, Text("value")), Text("op"), FillValues(Text("expected"), context.values), std::fabs(tolerance), why);
		if (!Text("writes").empty() && why.empty())
			context.values[Text("writes")] = yes ? "true" : "false";
		return YesOrNo(yes, why);
	}

	std::vector<std::string> NodeCompare::Problems() const
	{
		std::vector<std::string> problems;
		if (Text("value").empty())
			problems.push_back("no value to check");
		double tolerance = 0.0;
		if (!Text("tolerance").empty() && !AsNumber(Text("tolerance"), tolerance))
			problems.push_back("the tolerance is not a number");
		return problems;
	}

	NodeAnd::NodeAnd()
	{
		AddProperty({ "conditions", "Conditions", PropertyKind::List, "tests == passed", {}, "One per line: <value> <operator> <text>" });
	}

	NodeResult NodeAnd::Execute(FlowContext& context)
	{
		std::string why;
		for (const std::string& line : List("conditions"))
			if (!EvaluateCondition(line, context.values, 0.0, why))
				return YesOrNo(false, why);
		return YesOrNo(true, why);
	}

	std::vector<std::string> NodeAnd::Problems() const
	{
		return ConditionProblems(*this, List("conditions"));
	}

	NodeOr::NodeOr()
	{
		AddProperty({ "conditions", "Conditions", PropertyKind::List, "tests == passed", {}, "One per line: <value> <operator> <text>" });
	}

	NodeResult NodeOr::Execute(FlowContext& context)
	{
		std::string why;
		for (const std::string& line : List("conditions"))
		{
			if (EvaluateCondition(line, context.values, 0.0, why))
				return YesOrNo(true, {});
			if (!why.empty())
				return YesOrNo(false, why);
		}
		return YesOrNo(false, why);
	}

	std::vector<std::string> NodeOr::Problems() const
	{
		return ConditionProblems(*this, List("conditions"));
	}

	NodeNot::NodeNot()
	{
		AddProperty({ "condition", "Condition", PropertyKind::Text, "tests == passed", {}, "<value> <operator> <text>; Yes when it does not hold" });
	}

	NodeResult NodeNot::Execute(FlowContext& context)
	{
		std::string why;
		const bool holds = EvaluateCondition(Text("condition"), context.values, 0.0, why);
		return YesOrNo(!holds, why);
	}

	std::vector<std::string> NodeNot::Problems() const
	{
		return ConditionProblems(*this, { Text("condition") });
	}

	NodeSwitch::NodeSwitch()
	{
		AddProperty({ "value", "Value", PropertyKind::Text, "kind", {}, "The value to look at" });
		AddProperty({ "cases", "Cases", PropertyKind::List, "", {}, "One per line, up to 8; each gets an output" });
		AddProperty({ "contains", "Contains instead of equals", PropertyKind::Toggle, "false", {}, "" });
	}

	std::vector<PinInfo> NodeSwitch::OutputPins() const
	{
		std::vector<PinInfo> pins;
		const std::vector<std::string> cases = List("cases");
		for (std::size_t index = 0; index < cases.size() && index < static_cast<std::size_t>(kMostCases); ++index)
			pins.push_back({ static_cast<PinId>(index + 1), cases[index] });
		pins.push_back({ static_cast<PinId>(pins.size() + 1), "Other" });
		return pins;
	}

	NodeResult NodeSwitch::Execute(FlowContext& context)
	{
		const std::string* value = Lookup(context.values, Text("value"));
		const std::string text = value != nullptr ? *value : std::string();
		const std::vector<PinInfo> pins = OutputPins();
		for (std::size_t index = 0; index + 1 < pins.size(); ++index)
		{
			const std::string expected = FillValues(pins[index].label, context.values);
			if (Toggle("contains") ? text.find(expected) != std::string::npos : text == expected)
				return { NodeState::Done, pins[index].id };
		}
		return { NodeState::DoneAlt, pins.back().id };
	}

	std::vector<std::string> NodeSwitch::Problems() const
	{
		std::vector<std::string> problems;
		if (List("cases").empty())
			problems.push_back("no cases");
		if (List("cases").size() > static_cast<std::size_t>(kMostCases))
			problems.push_back("more than 8 cases; the rest are left out");
		return problems;
	}

	// ---- loops --------------------------------------------------------------------------------------

	NodeRepeat::NodeRepeat()
	{
		AddProperty({ "times", "Times", PropertyKind::Number, "3", {}, "How many rounds" });
		AddProperty({ "roundTo", "Round goes to", PropertyKind::Text, "round", {}, "The value that holds 1, 2, ... during a round" });
	}

	int NodeRepeat::Rounds() const
	{
		return (std::clamp(Number("times", 3), 0, 10000));
	}

	NodeResult NodeRepeat::Execute(FlowContext& context)
	{
		const int round = RoundOf(context, *this);
		if (round >= Rounds())
		{
			context.values.erase(LoopKey(*this));   // a later pass starts again at 1
			return { NodeState::DoneAlt, kPin2 };
		}
		context.values[LoopKey(*this)] = std::to_string(round + 1);
		if (!Text("roundTo").empty())
			context.values[Text("roundTo")] = std::to_string(round + 1);
		return { NodeState::Done, kPin1 };
	}

	std::vector<std::string> NodeRepeat::Problems() const
	{
		if (Number("times", 3) > 10000)
			return { "more than 10000 rounds" };
		return {};
	}

	NodeForEach::NodeForEach()
	{
		AddProperty({ "items", "Items", PropertyKind::List, "", {}, "One per line; or leave empty and name a value below" });
		AddProperty({ "from", "Or the items of", PropertyKind::Text, "", {}, "A value holding the items: changed files, commits, findings, tags, test cases" });
		AddProperty({ "split", "Items are", PropertyKind::Choice, "lines", { "lines", "commas", "json" },
			"lines: one per line; commas: separated by commas; json: an array (or the array under Path) of a JSON value" });
		AddProperty({ "path", "Path", PropertyKind::Text, "", {}, "json only: where the array is, e.g. findings or data.files; empty: the value is the array" });
		AddProperty({ "itemTo", "Item goes to", PropertyKind::Text, "item", {}, "The value that holds the item during a round; for a JSON object also <name>.<field>" });
		AddProperty({ "indexTo", "Number goes to", PropertyKind::Text, "index", {}, "The value that holds 1, 2, ..." });
		AddProperty({ "most", "At most", PropertyKind::Number, "100", {}, "Items from a value: more than this stops with an error (the iteration cap)" });
		AddProperty({ "onError", "When a step fails", PropertyKind::Choice, "pause", { "pause", "skip", "break" },
			"pause: the run pauses on the step; skip: note it and go on with the next item; break: note it and leave the loop by Done" });
		AddProperty({ "errorsTo", "Failures go to", PropertyKind::Text, "loopErrors", {}, "skip and break: one line per failed item" });
	}

	std::vector<std::string> NodeForEach::Items(const FlowContext& context) const
	{
		std::vector<std::string> items = List("items");
		if (!items.empty() || Text("from").empty())
			return items;
		const std::string* text = Lookup(context.values, Text("from"));
		if (text == nullptr)
			return items;
		const std::string split = Text("split");
		if (split == "json")
		{
			nlohmann::json value = nlohmann::json::parse(*text, nullptr, false);
			std::istringstream path(Text("path"));
			for (std::string step; std::getline(path, step, '.') && value.is_object();)
				value = value.contains(step) ? value[step] : nlohmann::json();
			if (value.is_array())
				for (const nlohmann::json& element : value)
					items.push_back(element.is_string() ? element.get<std::string>() : element.dump());
			return items;
		}
		std::istringstream parts(*text);
		for (std::string part; std::getline(parts, part, split == "commas" ? ',' : '\n');)
			if (!Trim(part).empty())
				items.push_back(Trim(part));
		return items;
	}

	int NodeForEach::Rounds() const
	{
		const std::vector<std::string> items = List("items");
		return (items.empty() ? std::clamp(Number("most", 100), 0, 10000) : static_cast<int>(items.size()));
	}

	NodeResult NodeForEach::Execute(FlowContext& context)
	{
		if (context.values.erase(LoopKey(*this) + ".break") != 0)
		{
			context.values.erase(LoopKey(*this));   // a step of the body failed and the loop breaks
			return { NodeState::DoneAlt, kPin2, "Left the loop after a failed step", true };
		}
		const std::vector<std::string> items = Items(context);
		const int round = RoundOf(context, *this);
		if (round == 0 && static_cast<int>(items.size()) > Rounds())
			return NodeResult(std::to_string(items.size()) + " items; this loop allows at most " + std::to_string(Rounds()));
		if (round >= static_cast<int>(items.size()))
		{
			context.values.erase(LoopKey(*this));
			return { NodeState::DoneAlt, kPin2 };
		}
		context.values[LoopKey(*this)] = std::to_string(round + 1);
		const std::string& item = items[static_cast<std::size_t>(round)];
		if (const std::string itemTo = Text("itemTo"); !itemTo.empty())
		{
			context.values[itemTo] = item;
			// The fields of a JSON object item, so a step can read {{item.path}} or {{item.line}}.
			if (Text("split") == "json" && !item.empty() && item.front() == '{')
			{
				const nlohmann::json object = nlohmann::json::parse(item, nullptr, false);
				if (object.is_object())
					for (const auto& [key, field] : object.items())
						if (field.is_primitive())
							context.values[itemTo + "." + key] = field.is_string() ? field.get<std::string>() : field.dump();
			}
		}
		if (!Text("indexTo").empty())
			context.values[Text("indexTo")] = std::to_string(round + 1);
		return { NodeState::Done, kPin1 };
	}

	std::vector<std::string> NodeForEach::Problems() const
	{
		if (List("items").empty() && Text("from").empty())
			return { "no items and no value to take them from" };
		if (List("items").empty() && Number("most", 100) <= 0)
			return { "at most 0 items: the loop never runs" };
		return {};
	}

	NodeWhile::NodeWhile()
	{
		AddProperty({ "condition", "While", PropertyKind::Text, "status != done", {}, "<value> <operator> <text>, checked before each round" });
		AddProperty({ "most", "At most", PropertyKind::Number, "20", {}, "Rounds before it stops with an error" });
		AddProperty({ "roundTo", "Round goes to", PropertyKind::Text, "round", {}, "The value that holds 1, 2, ..." });
	}

	int NodeWhile::Rounds() const
	{
		return (std::clamp(Number("most", 20), 1, 10000));
	}

	NodeResult NodeWhile::Execute(FlowContext& context)
	{
		std::string why;
		const bool holds = EvaluateCondition(Text("condition"), context.values, 0.0, why);
		if (!why.empty())
			return NodeResult(why);
		const int round = RoundOf(context, *this);
		if (!holds)
		{
			context.values.erase(LoopKey(*this));
			return { NodeState::DoneAlt, kPin2 };
		}
		if (round >= Rounds())
			return NodeResult("ran " + std::to_string(round) + " rounds and \"" + Text("condition") + "\" still holds; the most is " + std::to_string(Rounds()));
		context.values[LoopKey(*this)] = std::to_string(round + 1);
		if (!Text("roundTo").empty())
			context.values[Text("roundTo")] = std::to_string(round + 1);
		return { NodeState::Done, kPin1 };
	}

	std::vector<std::string> NodeWhile::Problems() const
	{
		return ConditionProblems(*this, { Text("condition") });
	}

	// ---- counter, wait, note -------------------------------------------------------------------------

	NodeCounter::NodeCounter()
	{
		AddProperty({ "value", "Value", PropertyKind::Text, "count", {}, "The number value it counts in" });
		AddProperty({ "action", "Does", PropertyKind::Choice, "add", { "add", "set", "reset" }, "add: by the step; set: to the step; reset: to 0" });
		AddProperty({ "step", "Step", PropertyKind::Text, "1", {}, "A number, or {{name}}" });
		AddProperty({ "limit", "Limit", PropertyKind::Text, "", {}, "Optional: Reached once the number is at this or past it" });
	}

	NodeResult NodeCounter::Execute(FlowContext& context)
	{
		if (Text("value").empty())
			return "Counts in nothing: set Value";
		double current = 0.0;
		const std::string* now = Lookup(context.values, Text("value"));
		if (now != nullptr && !Trim(*now).empty() && !AsNumber(*now, current))
			return NodeResult("\"" + Text("value") + "\" holds \"" + *now + "\", not a number");
		double step = 0.0;
		if (Text("action") != "reset" && !AsNumber(FillValues(Text("step"), context.values), step))
			return NodeResult("the step is not a number");
		const double next = Text("action") == "reset" ? 0.0 : Text("action") == "set" ? step : current + step;
		context.values[Text("value")] = NumberText(next);
		double limit = 0.0;
		const std::string limitText = FillValues(Text("limit"), context.values);
		if (!Trim(limitText).empty() && AsNumber(limitText, limit) && next >= limit)
			return { NodeState::DoneAlt, kPin2 };
		return { NodeState::Done, kPin1 };
	}

	std::vector<std::string> NodeCounter::Problems() const
	{
		return (Text("value").empty() ? std::vector<std::string>{ "no value to count in" } : std::vector<std::string>{});
	}

	NodeWait::NodeWait()
	{
		AddProperty({ "seconds", "Seconds", PropertyKind::Number, "5", {}, "Up to 3600" });
	}

	NodeResult NodeWait::Execute(FlowContext& context)
	{
		const int seconds = std::clamp(Number("seconds", 5), 0, kMostSeconds);
		const auto until = std::chrono::steady_clock::now() + std::chrono::seconds(seconds);
		while (std::chrono::steady_clock::now() < until)
		{
			if (context.Cancelled())
				return NodeState::Done;   // the run sees the stop and ends as Cancelled
			std::this_thread::sleep_for(std::chrono::milliseconds(50));
		}
		return NodeState::Done;
	}

	NodeNote::NodeNote()
	{
		AddProperty({ "text", "Note", PropertyKind::MultilineText, "", {}, "For people reading the playbook" });
	}
}

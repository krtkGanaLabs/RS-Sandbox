#include "RedSquirrelModelNodes.h"

#include <algorithm>
#include <cctype>
#include <sstream>

#include "RedSquirrelCommandRegistry.h"
#include "RedSquirrelProcess.h"

namespace redsquirrel
{
	namespace
	{
		std::string Trim(const std::string& text)
		{
			const std::size_t first = text.find_first_not_of(" \t\r\n");
			if (first == std::string::npos)
				return {};
			const std::size_t last = text.find_last_not_of(" \t\r\n");
			return text.substr(first, last - first + 1);
		}

		std::string Lower(std::string text)
		{
			std::transform(text.begin(), text.end(), text.begin(), [](unsigned char letter) { return static_cast<char>(std::tolower(letter)); });
			return text;
		}

		std::string Tail(const std::string& text, std::size_t most)
		{
			return (text.size() > most ? text.substr(text.size() - most) : text);
		}

		void AddModelProperty(std::vector<NodeProperty>& properties)
		{
			properties.push_back({ "provider", "Model", PropertyKind::Text, "small", {},
				"A part (Small, Standard, Strong) or a provider name from the settings; empty for the default" });
		}

		// One model call without tools, the model chosen like the Agent node's. Empty when it answered; else why not.
		std::string AskModel(const FlowNode& node, FlowContext& context, const std::string& system, const std::string& prompt, int maxTokens,
			std::string& reply)
		{
			const AgentServices* services = context.services;
			if (services == nullptr)
				return "This playbook needs a model; start it from the chat";
			std::string providerName = node.Text("provider");
			if (const auto chosen = context.values.find("provider"); providerName.empty() && chosen != context.values.end())
				providerName = chosen->second;
			const ChatProvider* provider = services->Provider(providerName);
			if (provider == nullptr)
				return (providerName.empty() ? std::string("No default model is set. Pick one in Settings \xE2\x80\xBA Models.")
					: "No model called '" + providerName + "' in the settings");
			if (Trim(prompt).empty())
				return "Nothing to send: the text is empty";
			if (context.Cancelled())
				return "Cancelled";
			ChatRequest request;
			request.system = system;
			request.maxTokens = std::clamp(maxTokens, 16, 8192);
			request.messages.push_back({ ChatRole::User, prompt, {}, {}, false });
			const NodeId self = node.id;
			const TextHandler onText = services->onText ? TextHandler([services, self](std::string_view text) { services->onText(self, text); }) : TextHandler();
			const ModelTurn turn = provider->Complete(request, onText, context.cancel);
			if (services->onUsage)
				services->onUsage(self, turn.usage);
			if (!turn.error.empty())
				return turn.error;
			reply = turn.text;
			return {};
		}

		// The first {...} block of a reply (models wrap JSON in ``` fences or a sentence).
		Json FirstJsonObject(const std::string& reply)
		{
			const std::size_t open = reply.find('{');
			const std::size_t close = reply.rfind('}');
			if (open == std::string::npos || close == std::string::npos || close < open)
				return Json();
			const Json parsed = Json::parse(reply.substr(open, close - open + 1), nullptr, false);
			return (parsed.is_object() ? parsed : Json());
		}

		std::string FieldName(const std::string& line)
		{
			return Trim(line.substr(0, line.find(':')));
		}
	}

	void RegisterModelNodes(FlowRegistry& registry)
	{
		registry.Register<NodePrompt>("AI/Prompt");
		registry.Register<NodeClassify>("AI/Classify");
		registry.Register<NodeExtract>("AI/Extract");
		registry.Register<NodeSummarize>("AI/Summarize");
		registry.Register<NodeCommand>("Tools/Command");
		registry.Register<NodeScript>("Tools/Script");
	}

	// ---- model nodes ------------------------------------------------------------------------------------

	NodePrompt::NodePrompt()
	{
		AddModelProperty(properties);
		AddProperty({ "instructions", "Instructions", PropertyKind::MultilineText, "Answer briefly and exactly.", {}, "The system prompt" });
		AddProperty({ "prompt", "Prompt", PropertyKind::MultilineText, "{{question}}", {}, "{{name}} is replaced by that value" });
		AddProperty({ "output", "Writes", PropertyKind::Text, "answer", {}, "The value that gets the answer" });
		AddProperty({ "maxTokens", "Answer tokens at most", PropertyKind::Number, "1024", {}, "" });
	}

	NodeResult NodePrompt::Execute(FlowContext& context)
	{
		std::string reply;
		const std::string error = AskModel(*this, context, Text("instructions"), FillValues(Text("prompt"), context.values), Number("maxTokens", 1024), reply);
		if (!error.empty())
			return NodeResult(error);
		context.values[Text("output")] = reply;
		return NodeState::Done;
	}

	std::vector<std::string> NodePrompt::Problems() const
	{
		std::vector<std::string> problems;
		if (Text("output").empty())
			problems.push_back("the answer goes nowhere (set Writes)");
		if (Trim(Text("prompt")).empty())
			problems.push_back("no prompt");
		return problems;
	}

	NodeClassify::NodeClassify()
	{
		AddModelProperty(properties);
		AddProperty({ "text", "Text", PropertyKind::MultilineText, "{{answer}}", {}, "What to sort; {{name}} is replaced by that value" });
		AddProperty({ "labels", "Labels", PropertyKind::List, "passed\nfailed", {}, "One per line, up to 8; each gets an output" });
		AddProperty({ "hint", "How to decide", PropertyKind::MultilineText, "", {}, "Optional: what each label means" });
		AddProperty({ "output", "Writes", PropertyKind::Text, "label", {}, "The value that gets the label" });
	}

	std::vector<PinInfo> NodeClassify::OutputPins() const
	{
		std::vector<PinInfo> pins;
		const std::vector<std::string> labels = List("labels");
		for (std::size_t index = 0; index < labels.size() && index < static_cast<std::size_t>(kMostLabels); ++index)
			pins.push_back({ static_cast<PinId>(index + 1), labels[index] });
		pins.push_back({ static_cast<PinId>(pins.size() + 1), "Unclear" });
		return pins;
	}

	NodeResult NodeClassify::Execute(FlowContext& context)
	{
		const std::vector<PinInfo> pins = OutputPins();
		std::string choices;
		for (std::size_t index = 0; index + 1 < pins.size(); ++index)
			choices += (choices.empty() ? "" : ", ") + pins[index].label;
		const std::string system = "Sort the text into exactly one of these labels: " + choices +
			". Answer with the label only, nothing else." + (Trim(Text("hint")).empty() ? "" : "\n" + Text("hint"));
		std::string reply;
		const std::string error = AskModel(*this, context, system, FillValues(Text("text"), context.values), 16, reply);
		if (!error.empty())
			return NodeResult(error);
		// The exact label first; else the one the answer holds (a model may add a full stop or a word).
		const std::string answer = Lower(Trim(reply));
		for (int pass = 0; pass < 2; ++pass)
			for (std::size_t index = 0; index + 1 < pins.size(); ++index)
			{
				const std::string label = Lower(pins[index].label);
				if (pass == 0 ? answer == label : answer.find(label) != std::string::npos)
				{
					context.values[Text("output")] = pins[index].label;
					return { index == 0 ? NodeState::Done : NodeState::DoneAlt, pins[index].id };
				}
			}
		context.values[Text("output")] = "unclear";
		return { NodeState::DoneAlt, pins.back().id, "The model answered \"" + Trim(reply).substr(0, 60) + "\"", true };
	}

	std::vector<std::string> NodeClassify::Problems() const
	{
		std::vector<std::string> problems;
		if (List("labels").size() < 2)
			problems.push_back("needs at least two labels");
		if (List("labels").size() > static_cast<std::size_t>(kMostLabels))
			problems.push_back("more than 8 labels; the rest are left out");
		return problems;
	}

	NodeExtract::NodeExtract()
	{
		AddModelProperty(properties);
		AddProperty({ "text", "Text", PropertyKind::MultilineText, "{{answer}}", {}, "Where to read from; {{name}} is replaced by that value" });
		AddProperty({ "fields", "Fields", PropertyKind::List, "axis: the axis name\nposition: the position in mm", {}, "One per line: name: what it is" });
	}

	NodeResult NodeExtract::Execute(FlowContext& context)
	{
		const std::vector<std::string> fields = List("fields");
		std::string wanted;
		for (const std::string& field : fields)
			wanted += "- " + Trim(field) + "\n";
		const std::string system = "Read these fields out of the text and answer with one JSON object only, the field names as keys and "
			"strings as values. Use null for a field the text does not hold; never guess.\n" + wanted;
		std::string reply;
		const std::string error = AskModel(*this, context, system, FillValues(Text("text"), context.values), 1024, reply);
		if (!error.empty())
			return NodeResult(error);
		const Json found = FirstJsonObject(reply);
		if (found.is_null())
			return NodeResult("The model's answer holds no JSON object: " + Trim(reply).substr(0, 80));
		std::string missing;
		for (const std::string& field : fields)
		{
			const std::string name = FieldName(field);
			const auto value = found.find(name);
			if (value == found.end() || value->is_null() || (value->is_string() && Trim(value->get<std::string>()).empty()))
			{
				context.values[name].clear();
				missing += (missing.empty() ? "" : ", ") + name;
				continue;
			}
			context.values[name] = value->is_string() ? value->get<std::string>() : value->dump();
		}
		if (!missing.empty())
			return { NodeState::DoneAlt, kPin2, "Not found: " + missing, true };
		return { NodeState::Done, kPin1 };
	}

	std::vector<std::string> NodeExtract::Problems() const
	{
		std::vector<std::string> problems;
		if (List("fields").empty())
			problems.push_back("no fields");
		for (const std::string& field : List("fields"))
			if (FieldName(field).empty() || FieldName(field).find_first_of(" {}") != std::string::npos)
				problems.push_back("\"" + field + "\" needs a name without spaces before the colon");
		return problems;
	}

	NodeSummarize::NodeSummarize()
	{
		AddModelProperty(properties);
		AddProperty({ "text", "Text", PropertyKind::MultilineText, "{{answer}}", {}, "What to shorten; {{name}} is replaced by that value" });
		AddProperty({ "words", "About this many words", PropertyKind::Number, "80", {}, "" });
		AddProperty({ "output", "Writes", PropertyKind::Text, "summary", {}, "The value that gets the summary" });
	}

	NodeResult NodeSummarize::Execute(FlowContext& context)
	{
		const int words = std::clamp(Number("words", 80), 10, 1000);
		const std::string system = "Shorten the text to about " + std::to_string(words) + " words. Keep names, numbers, file paths and error "
			"messages exactly as they are. Answer with the shortened text only.";
		std::string reply;
		const std::string error = AskModel(*this, context, system, FillValues(Text("text"), context.values), words * 3 + 64, reply);
		if (!error.empty())
			return NodeResult(error);
		context.values[Text("output")] = Trim(reply);
		return NodeState::Done;
	}

	std::vector<std::string> NodeSummarize::Problems() const
	{
		return (Text("output").empty() ? std::vector<std::string>{ "the summary goes nowhere (set Writes)" } : std::vector<std::string>{});
	}

	// ---- commands and scripts ------------------------------------------------------------------------------

	NodeCommand::NodeCommand()
	{
		AddProperty({ "command", "Command", PropertyKind::Text, "search_symbols", {}, "A RedSquirrel command name (rs commands lists them)" });
		AddProperty({ "arguments", "Arguments", PropertyKind::MultilineText, R"({ "query": "{{question}}" })", {}, "JSON; {{name}} is replaced by that value" });
		AddProperty({ "output", "Writes", PropertyKind::Text, "commandResult", {}, "The value that gets the result, or the error" });
		AddProperty({ "dataTo", "Data goes to", PropertyKind::Text, "", {}, "Optional: a value that gets the result's data as JSON (lists for a ForEach)" });
	}

	bool IsSuiteStepOnly(const std::string& name)
	{
		// Steps of a test suite, run by the test bench inside an approved suite; never a tool a flow or an agent may call.
		return (name == "app_start" || name == "app_stop" || name == "apace_process");
	}

	NodeResult NodeCommand::Execute(FlowContext& context)
	{
		if (IsSuiteStepOnly(Text("command")))
			return NodeResult(Text("command") + " is a test suite step, not a command: it runs only inside an approved suite");
		const AgentServices* services = context.services;
		if (services == nullptr || services->commands == nullptr)
			return "This playbook needs RedSquirrel's commands; start it from the app or rs";
		const Command* command = services->commands->Find(Text("command"));
		if (command == nullptr)
			return NodeResult("No command called '" + Text("command") + "'");
		if (command->tier == CommandTier::Approve)
		{
			const auto approved = context.values.find(kApprovedValue);
			if (approved == context.values.end() || approved->second != "yes")
				return NodeResult(Text("command") + " needs a person's approval; put an Approval before this step");
		}
		const Json arguments = Json::parse(FillPlaceholders(Text("arguments"), context.values), nullptr, false);
		if (arguments.is_discarded() || !arguments.is_object())
			return "The arguments are not a JSON object";
		CommandCaller caller = services->caller;
		if (command->tier > caller.maxTier)
			return NodeResult(Text("command") + " is above what this run may do (" + caller.client + ")");
		const CommandResult result = services->commands->Run(Text("command"), arguments, caller);
		if (services->onToolCall)
			services->onToolCall(id, { "", Text("command"), arguments }, { result.error.empty() ? result.text : result.error, !result.error.empty() });
		if (!result.error.empty())
		{
			context.values[Text("output")] = result.error;
			return { NodeState::DoneAlt, kPin2, result.error, true };
		}
		context.values[Text("output")] = result.text.empty() ? result.data.dump() : result.text;
		if (!Text("dataTo").empty())
			context.values[Text("dataTo")] = result.data.is_null() ? std::string("{}") : result.data.dump();
		return { NodeState::Done, kPin1 };
	}

	std::vector<std::string> NodeCommand::Problems() const
	{
		std::vector<std::string> problems;
		if (Text("command").empty())
			problems.push_back("no command chosen");
		else if (IsSuiteStepOnly(Text("command")))
			problems.push_back(Text("command") + " is a test suite step, not a command");
		const Json arguments = Json::parse(FillPlaceholders(Text("arguments"), {}), nullptr, false);
		if (arguments.is_discarded() || !arguments.is_object())
			problems.push_back("the arguments are not a JSON object");
		return problems;
	}

	NodeScript::NodeScript()
	{
		AddProperty({ "path", "Script", PropertyKind::Text, "tools/check.ps1", {}, "A .ps1 file inside the repository" });
		AddProperty({ "arguments", "Arguments", PropertyKind::List, "", {}, "One per line; {{name}} is replaced by that value" });
		AddProperty({ "exitCode", "Passes with exit code", PropertyKind::Number, "0", {}, "" });
		AddProperty({ "seconds", "Seconds at most", PropertyKind::Number, "300", {}, "Up to 3600; then it is stopped" });
		AddProperty({ "output", "Writes", PropertyKind::Text, "scriptOutput", {}, "The value that gets what it printed" });
	}

	std::string ScriptsOffReason()
	{
		return "Scripts are off. Turn on Allow scripts in Settings > Run APACE to use the Run script step.";
	}

	NodeResult NodeScript::Execute(FlowContext& context)
	{
		if (!ScriptsAllowed())
			return NodeResult(ScriptsOffReason());
		const AgentServices* services = context.services;
		if (services == nullptr || services->root.empty())
			return "This playbook needs the repository's folder; start it from the app or rs";
		const auto approved = context.values.find(kApprovedValue);
		if (approved == context.values.end() || approved->second != "yes")
			return "A script runs only after a person approved in this run; put an Approval before this step";
		std::error_code error;
		const std::filesystem::path root = std::filesystem::weakly_canonical(services->root, error);
		const std::filesystem::path script = std::filesystem::weakly_canonical(root / Text("path"), error);
		const auto relative = std::filesystem::relative(script, root, error);
		if (error || relative.empty() || *relative.begin() == ".." || script.extension() != ".ps1")
			return NodeResult(Text("path") + " is not a .ps1 file inside the repository");
		if (!std::filesystem::is_regular_file(script, error))
			return NodeResult("No script at " + Text("path"));

		// No -ExecutionPolicy: the PC's own script policy (AllSigned at a company) decides.
#ifdef _WIN32
		const std::string shell = "powershell";
#else
		const std::string shell = "pwsh";
#endif
		std::vector<std::string> arguments = { "-NoProfile", "-NonInteractive", "-File", script.string() };
		for (const std::string& argument : List("arguments"))
			arguments.push_back(FillValues(argument, context.values));
		const int seconds = std::clamp(Number("seconds", 300), 1, kMostSeconds);
		const ProcessResult result = RunProcess(shell, arguments, root, {}, std::chrono::seconds(seconds));
		const std::string printed = Tail(result.output + (result.errors.empty() ? "" : "\n" + result.errors), 8000);
		context.values[Text("output")] = printed;
		if (result.timedOut)
			return { NodeState::DoneAlt, kPin2, Text("path") + " ran longer than " + std::to_string(seconds) + " s and was stopped", true };
		if (result.exitCode != Number("exitCode", 0))
			return { NodeState::DoneAlt, kPin2, Text("path") + " ended with exit code " + std::to_string(result.exitCode) + ": " + Tail(Trim(printed), 200), true };
		return { NodeState::Done, kPin1 };
	}

	std::vector<std::string> NodeScript::Problems() const
	{
		std::vector<std::string> problems;
		if (!ScriptsAllowed())
			problems.push_back(ScriptsOffReason());
		const std::string path = Text("path");
		if (path.size() < 5 || path.substr(path.size() - 4) != ".ps1")
			problems.push_back("the script must be a .ps1 file");
		return problems;
	}
}

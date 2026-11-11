#include "RedSquirrelHumanNodes.h"

#include <filesystem>

#include "RedSquirrelAgentNodes.h"
#include "RedSquirrelPaths.h"

namespace redsquirrel
{
	namespace
	{
		std::string Trimmed(const std::string& text)
		{
			const std::size_t first = text.find_first_not_of(" \t\r\n");
			if (first == std::string::npos)
				return {};
			return text.substr(first, text.find_last_not_of(" \t\r\n") - first + 1);
		}
	}

	void RegisterHumanNodes(FlowRegistry& registry)
	{
		registry.Register<NodeAsk>("Human/Ask");
		registry.Register<NodeShow>("Human/Show");
	}

	bool CallerIsAi(const CommandCaller& caller)
	{
		return (caller.client.rfind("agent", 0) == 0 || caller.client.rfind("mcp", 0) == 0);
	}

	NodeAsk::NodeAsk()
	{
		AddProperty({ "question", "Question", PropertyKind::MultilineText, "What value should the next step use?", {}, "{{name}} is replaced by that value" });
		AddProperty({ "output", "Writes", PropertyKind::Text, "answer", {}, "The value that gets the typed answer" });
		AddProperty({ "required", "An answer is required", PropertyKind::Toggle, "true", {}, "An empty answer asks again; otherwise it is a valid answer" });
	}

	NodeResult NodeAsk::Execute(FlowContext& context)
	{
		if (Text("output").empty())
			return "Writes nothing: set Writes";
		if (context.services != nullptr && CallerIsAi(context.services->caller))
			return ("Only a person can answer this question; this run was started by " + context.services->caller.client);
		const std::string question = FillValues(Text("question"), context.values);
		if (context.decision.empty())
			return { NodeState::Ready, kPin1, "Waiting for an answer: " + question };
		const bool answered = (context.decision == "approved");
		const std::string answer = context.decisionNote;
		context.decision.clear();
		context.decisionNote.clear();
		if (!answered)
			return { NodeState::DoneAlt, kPin2, "Skipped" };
		if (Toggle("required") && Trimmed(answer).empty())
			return { NodeState::Ready, kPin1, "An answer is needed: " + question };
		context.values[Text("output")] = answer;
		return NodeResult(NodeState::Done, kPin1);
	}

	std::vector<std::string> NodeAsk::Problems() const
	{
		std::vector<std::string> problems;
		if (Trimmed(Text("question")).empty())
			problems.push_back(name + ": no question");
		if (Text("output").empty())
			problems.push_back(name + ": no value to write the answer to");
		return problems;
	}

	NodeShow::NodeShow()
	{
		AddProperty({ "title", "Title", PropertyKind::Text, "Result", {}, "{{name}} is replaced by that value" });
		AddProperty({ "text", "Text", PropertyKind::MultilineText, "{{answer}}", {}, "Markdown; {{name}} is replaced by that value" });
		AddProperty({ "image", "Picture", PropertyKind::Text, "", {}, "Optional: the path of a picture (PNG, SVG) to show; {{name}} is replaced by that value" });
	}

	NodeResult NodeShow::Execute(FlowContext& context)
	{
		const std::string title = FillValues(Text("title"), context.values);
		const std::string text = FillValues(Text("text"), context.values);
		const std::string image = FillValues(Text("image"), context.values);
		if (Trimmed(text).empty() && Trimmed(image).empty())
			return "Nothing to show: the text and the picture are empty";
		std::string note;
		if (!image.empty())
		{
			std::error_code error;
			if (!std::filesystem::is_regular_file(FromUtf8(image), error))
				note = "the picture " + image + " does not exist";
		}
		if (context.services != nullptr && context.services->onShow)
			context.services->onShow(id, title, text, image);
		context.values["_shown." + std::to_string(id)] = (title.empty() ? "" : "## " + title + "\n\n") + text + (image.empty() ? "" : "\n\n![](" + image + ")");
		const std::string logged = title.empty() ? Trimmed(text).substr(0, 120) : title;
		if (!note.empty())
			return { NodeState::Done, kPin1, "Shown (" + note + "): " + logged, true };
		return { NodeState::Done, kPin1, "Shown: " + logged };
	}

	std::vector<std::string> NodeShow::Problems() const
	{
		if (Trimmed(Text("text")).empty() && Trimmed(Text("image")).empty())
			return { name + ": nothing to show" };
		return {};
	}
}

#include "RedSquirrelChatFeed.h"

#include <algorithm>
#include <cctype>

namespace redsquirrel
{
	namespace
	{
		bool Mentions(std::string text, std::string_view word)
		{
			std::transform(text.begin(), text.end(), text.begin(), [](unsigned char character) { return static_cast<char>(std::tolower(character)); });
			return text.find(word) != std::string::npos;
		}

		std::string Shortened(const std::string& text, std::size_t maxCharacters)
		{
			return text.size() <= maxCharacters ? text : text.substr(0, maxCharacters) + "...";
		}
	}

	PendingDecision DecisionFromEvent(const ChatEvent& event)
	{
		PendingDecision decision;
		decision.kind = Mentions(event.nodeName, "plan") ? DecisionKind::Plan : DecisionKind::Change;
		decision.summary = event.nodeName;
		decision.text = event.text;
		return decision;
	}

	bool RedSquirrelChatFeed::EndsWork(ChatEventKind kind)
	{
		return kind == ChatEventKind::Waiting || kind == ChatEventKind::Paused || kind == ChatEventKind::Finished
			|| kind == ChatEventKind::Cancelled;
	}

	const RunTrace* RedSquirrelChatFeed::Trace(const std::string& traceId) const
	{
		for (const auto& [run, trace] : traces)
			if (std::to_string(run) == traceId)
				return &trace;
		return nullptr;
	}

	void RedSquirrelChatFeed::Record(const ChatEvent& event)
	{
		using Clock = std::chrono::steady_clock;
		const auto millisecondsSince = [](Clock::time_point start) {
			return static_cast<int>(std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now() - start).count());
		};
		RunTrace& trace = traces[event.run];
		switch (event.kind)
		{
		case ChatEventKind::Started:
			trace = {};
			trace.flow = event.detail;
			runStarted[event.run] = stepStarted[event.run] = Clock::now();
			break;
		case ChatEventKind::Step:
			if (event.state == NodeState::Running && !event.nodeName.empty())
			{
				trace.steps.push_back({ "node", event.nodeName, {}, {}, {}, 0 });
				stepStarted[event.run] = Clock::now();
			}
			else if (!trace.steps.empty() && trace.steps.back().name == event.nodeName)
				trace.steps.back().durationMs = millisecondsSince(stepStarted[event.run]);
			break;
		case ChatEventKind::ToolCall:
			trace.steps.push_back({ "tool", Shortened(event.text, 60), event.text, event.detail, {}, 0 });
			break;
		case ChatEventKind::Show:
			trace.steps.push_back({ "tool", "Show: " + Shortened(event.nodeName, 50), event.nodeName, Shortened(event.text, 400), {}, 0 });
			break;
		case ChatEventKind::Waiting:
			trace.status = "waiting";
			break;
		case ChatEventKind::Paused:
			trace.status = "paused";
			if (!trace.steps.empty())
				trace.steps.back().error = event.text;
			if (!event.nodeTokens.empty())
				trace.nodeTokens = event.nodeTokens;
			break;
		case ChatEventKind::Finished:
		case ChatEventKind::Cancelled:
			trace.status = event.kind == ChatEventKind::Finished ? "finished" : "cancelled";
			trace.usage = event.usage;
			trace.nodeTokens = event.nodeTokens;
			trace.totalMs = millisecondsSince(runStarted[event.run]);
			break;
		default:
			break;
		}
	}

	bool RedSquirrelChatFeed::Apply(const ChatEvent& event)
	{
		Record(event);
		const bool scroll = ApplyToTimeline(event);
		if (event.kind != ChatEventKind::Started && event.kind != ChatEventKind::Step && event.kind != ChatEventKind::Text &&
			event.kind != ChatEventKind::ToolCall && event.kind != ChatEventKind::Note && event.kind != ChatEventKind::Show)
			timeline.SetTraceId(std::to_string(event.run));   // the reply now exists and shows the trace button
		return scroll;
	}

	bool RedSquirrelChatFeed::ApplyToTimeline(const ChatEvent& event)
	{
		switch (event.kind)
		{
		case ChatEventKind::Started:
			currentNode.clear();
			return false;
		case ChatEventKind::Step:
			if (event.state != NodeState::Running || event.nodeName.empty())
				return false;
			currentNode = event.nodeName;
			timeline.OnStage(currentNode, "");
			return false;
		case ChatEventKind::Text:
			timeline.OnToken(event.text);
			return true;
		case ChatEventKind::ToolCall:
			timeline.OnStage(currentNode, Shortened(event.text, 80) + (event.detail.empty() ? "" : " -> " + Shortened(event.detail, 80)));
			return false;
		case ChatEventKind::Show:
			timeline.OnStage(currentNode, "card: " + Shortened(event.nodeName, 40) + (event.text.empty() ? "" : ": " + Shortened(event.text, 120)));
			return false;
		case ChatEventKind::Note:
			timeline.OnStage(currentNode, "note: " + Shortened(event.text, 60) + " (" + event.detail + ")");
			return false;
		case ChatEventKind::Waiting:
			timeline.OnDecision(DecisionFromEvent(event));
			return true;
		case ChatEventKind::Paused:
			timeline.OnError(event.text.empty() ? "The run stopped with an error; Try again runs the step once more." : event.text);
			return true;
		case ChatEventKind::Finished:
			timeline.OnAnswer(event.text);
			return true;
		case ChatEventKind::Cancelled:
			timeline.OnCancelled();
			return true;
		}
		return false;
	}
}

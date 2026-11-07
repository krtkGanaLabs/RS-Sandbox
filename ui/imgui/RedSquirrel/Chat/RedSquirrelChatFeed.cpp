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

	bool RedSquirrelChatFeed::Apply(const ChatEvent& event)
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

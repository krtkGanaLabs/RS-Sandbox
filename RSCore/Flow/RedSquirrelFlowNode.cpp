#include "RedSquirrelFlowNode.h"

#include <charconv>

namespace redsquirrel
{
	const char* NodeStateName(NodeState state)
	{
		switch (state)
		{
		case NodeState::Idle: return "idle";
		case NodeState::Ready: return "ready";
		case NodeState::Running: return "running";
		case NodeState::Done: return "done";
		case NodeState::DoneAlt: return "done_alt";
		case NodeState::Error: return "error";
		}
		return "idle";
	}

	NodeProperty* FlowNode::Property(const std::string& key)
	{
		for (NodeProperty& property : properties)
			if (property.key == key)
				return &property;
		return nullptr;
	}

	const NodeProperty* FlowNode::Property(const std::string& key) const
	{
		return const_cast<FlowNode*>(this)->Property(key);
	}

	std::string FlowNode::Text(const std::string& key) const
	{
		const NodeProperty* property = Property(key);
		return property ? property->value : std::string();
	}

	int FlowNode::Number(const std::string& key, int fallback) const
	{
		const std::string text = Text(key);
		int value = fallback;
		if (!text.empty())
			std::from_chars(text.data(), text.data() + text.size(), value);
		return value;
	}

	bool FlowNode::Toggle(const std::string& key) const
	{
		return Text(key) == "true";
	}

	std::vector<std::string> FlowNode::List(const std::string& key) const
	{
		std::vector<std::string> items;
		const std::string text = Text(key);
		std::size_t start = 0;
		while (start <= text.size())
		{
			const std::size_t end = (std::min)(text.find('\n', start), text.size());
			if (end > start)
				items.push_back(text.substr(start, end - start));
			start = end + 1;
		}
		return items;
	}
}

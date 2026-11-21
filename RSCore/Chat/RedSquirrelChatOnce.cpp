#include "RedSquirrelChatOnce.h"

#include <thread>

namespace redsquirrel
{
	namespace
	{
		Json UsageToJson(const TokenUsage& usage)
		{
			return { { "input", usage.input }, { "output", usage.output }, { "cacheWrite", usage.cacheWrite }, { "cacheRead", usage.cacheRead } };
		}

		std::string Thousands(int value)
		{
			std::string digits = std::to_string(value);
			for (int position = static_cast<int>(digits.size()) - 3; position > 0; position -= 3)
				digits.insert(static_cast<std::size_t>(position), ",");
			return digits;
		}

		std::string UsageLine(const TokenUsage& usage)
		{
			std::string line = Thousands(usage.input) + " in · " + Thousands(usage.output) + " out";
			if (usage.cacheRead > 0)
				line += " · " + Thousands(usage.cacheRead) + " cached";
			return line;
		}
	}

	ChatOnceResult RunChatOnce(ChatService& chat, const std::string& conversationId, const std::string& flow, const std::string& question,
		const std::string& provider, std::chrono::milliseconds timeout)
	{
		ChatOnceResult result;
		result.flow = flow;
		const auto started = std::chrono::steady_clock::now();
		const auto elapsed = [&started]
		{
			return static_cast<int>(std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - started).count());
		};

		switch (chat.Send(conversationId, flow, question, provider))
		{
		case SendOutcome::Started:
			break;
		case SendOutcome::UnknownFlow:
			result.status = "unknown_flow";
			result.answer = "No playbook named " + flow + "; list_flows names them.";
			return result;
		default:
			result.status = "busy";
			result.answer = "This conversation already has a run that waits or is paused.";
			return result;
		}

		const auto deadline = started + timeout;
		while (std::chrono::steady_clock::now() < deadline)
		{
			for (const ChatEvent& event : chat.TakeEvents())
			{
				if (event.conversationId != conversationId)
					continue;
				if (event.kind == ChatEventKind::Step && event.state == NodeState::Running && !event.nodeName.empty()
					&& (result.steps.empty() || result.steps.back() != event.nodeName))
					result.steps.push_back(event.nodeName);
				const bool ends = event.kind == ChatEventKind::Finished || event.kind == ChatEventKind::Waiting
					|| event.kind == ChatEventKind::Paused || event.kind == ChatEventKind::Cancelled;
				if (!ends)
					continue;
				result.status = event.kind == ChatEventKind::Finished ? "finished" : event.kind == ChatEventKind::Waiting ? "waiting"
					: event.kind == ChatEventKind::Paused ? "paused" : "cancelled";
				result.answer = event.text;
				if (event.kind != ChatEventKind::Waiting)
				{
					result.usage = event.usage;
					result.nodeTokens = event.nodeTokens;
				}
				result.durationMs = elapsed();
				return result;
			}
			std::this_thread::sleep_for(std::chrono::milliseconds(20));
		}

		chat.Cancel(conversationId);
		result.status = "timeout";
		result.answer = "The run took longer than " + std::to_string(std::chrono::duration_cast<std::chrono::seconds>(timeout).count())
			+ " s and was cancelled.";
		result.durationMs = elapsed();
		return result;
	}

	Json ChatOnceToJson(const ChatOnceResult& result)
	{
		Json steps = Json::array();
		int calls = 0;
		for (const NodeTokens& step : result.nodeTokens)
		{
			steps.push_back({ { "node", step.node }, { "name", step.name }, { "calls", step.calls }, { "usage", UsageToJson(step.usage) } });
			calls += step.calls;
		}
		return {
			{ "status", result.status },
			{ "flow", result.flow },
			{ "answer", result.answer },
			{ "steps", result.steps },
			{ "usage", UsageToJson(result.usage) },
			{ "modelCalls", calls },
			{ "nodeTokens", steps },
			{ "durationMs", result.durationMs },
		};
	}

	std::string ChatOnceUsageText(const ChatOnceResult& result)
	{
		int calls = 0;
		for (const NodeTokens& step : result.nodeTokens)
			calls += step.calls;
		std::string text = result.flow + " · " + result.status + " · " + UsageLine(result.usage) + " · " + std::to_string(calls)
			+ (calls == 1 ? " model call" : " model calls") + " · " + std::to_string(result.durationMs / 1000) + "."
			+ std::to_string((result.durationMs % 1000) / 100) + " s\n";
		for (const NodeTokens& step : result.nodeTokens)
			text += "  " + (step.name.empty() ? "step " + std::to_string(step.node) : step.name) + ": " + UsageLine(step.usage) + " · "
				+ std::to_string(step.calls) + (step.calls == 1 ? " call\n" : " calls\n");
		return text;
	}
}

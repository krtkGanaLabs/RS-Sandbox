#pragma once

#include <chrono>
#include <map>
#include <string>
#include <vector>

#include "RedSquirrelChatService.h"
#include "RedSquirrelChatTimeline.h"

namespace redsquirrel
{
	// Turns the chat events of one conversation (RSCore's ChatService) into what the timeline shows:
	// phase pills from the flow's steps, streamed text, tool calls as step details, plan and diff
	// cards for approvals. No ImGui, so it is tested on its own. UI thread only.
	// What one run did, step by step, for the trace window. Kept from the run's events, so it costs nothing.
	struct RunTraceStep
	{
		std::string kind;     // "node" or "tool"
		std::string name;
		std::string input;
		std::string output;
		std::string error;
		int durationMs = 0;
	};

	struct RunTrace
	{
		std::string flow;
		std::string status = "running";   // running, waiting, paused, finished, cancelled
		std::vector<RunTraceStep> steps;
		TokenUsage usage;
		std::vector<NodeTokens> nodeTokens;   // per step that called a model, in flow order (from the run's end)
		int totalMs = 0;
	};

	class RedSquirrelChatFeed
	{
	public:
		explicit RedSquirrelChatFeed(RedSquirrelChatTimeline& timeline) : timeline(timeline) {}

		// True when the chat should scroll to the newest line.
		bool Apply(const ChatEvent& event);
		// The run waits, paused or ended, so the person can act again.
		static bool EndsWork(ChatEventKind kind);
		// The trace of a run by the id its reply carries; null when this window never saw it.
		const RunTrace* Trace(const std::string& traceId) const;

	private:
		void Record(const ChatEvent& event);
		bool ApplyToTimeline(const ChatEvent& event);

		RedSquirrelChatTimeline& timeline;
		std::string currentNode;   // the step a tool call or note belongs to
		std::map<std::uint64_t, RunTrace> traces;
		std::map<std::uint64_t, std::chrono::steady_clock::time_point> stepStarted;
		std::map<std::uint64_t, std::chrono::steady_clock::time_point> runStarted;
	};

	// The approval card for a waiting run: a plan when the approval is about a plan, else a change.
	PendingDecision DecisionFromEvent(const ChatEvent& event);
}

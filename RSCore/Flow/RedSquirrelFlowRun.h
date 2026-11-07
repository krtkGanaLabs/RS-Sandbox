#pragma once

#include <condition_variable>
#include <deque>
#include <functional>
#include <map>
#include <mutex>
#include <optional>
#include <string>
#include <thread>

#include "RedSquirrelDatabase.h"
#include "RedSquirrelFlowGraph.h"

namespace redsquirrel
{
	enum class RunStatus { Idle, Running, Waiting, Paused, Finished, Cancelled };
	const char* RunStatusName(RunStatus status);

	struct RunEvent
	{
		NodeId node = 0;          // 0 for a change of the whole run
		NodeState state = NodeState::Idle;
		RunStatus status = RunStatus::Idle;
		std::string message;
	};

	// Everything needed to carry on later or after a restart.
	struct RunSnapshot
	{
		std::string runId;
		RunStatus status = RunStatus::Idle;
		std::deque<NodeId> pending;            // next to run, front first
		std::map<NodeId, NodeState> states;
		std::map<NodeId, int> visits;
		std::map<std::string, std::string> values;
		std::string message;

		std::string Encode() const;
		static std::optional<RunSnapshot> Decode(const std::string& text);
	};

	// Saved runs, so a waiting approval survives closing the app.
	class FlowRunStore
	{
	public:
		explicit FlowRunStore(Database& database) : database(database) {}

		void Save(const std::string& flowName, const std::string& conversationId, const RunSnapshot& snapshot);
		std::optional<RunSnapshot> Load(const std::string& runId);
		std::optional<RunSnapshot> LatestOpen(const std::string& conversationId);   // waiting or paused
		void Remove(const std::string& runId);

	private:
		Database& database;
	};

	// One run of a flow on its own thread, like a Process in APACE: commands are queued and one node
	// runs at a time. Ready means a node waits for a decision, Error pauses the run until Continue, and
	// every step is saved. Events come from the run's thread.
	class FlowRun
	{
	public:
		using EventHandler = std::function<void(const RunEvent&)>;

		FlowRun(const FlowGraph& flow, FlowContext context, EventHandler onEvent = nullptr, FlowRunStore* store = nullptr,
			std::string conversationId = {});
		~FlowRun();
		FlowRun(const FlowRun&) = delete;
		FlowRun& operator=(const FlowRun&) = delete;

		void Start();
		void Resume(const RunSnapshot& snapshot);         // carries on a saved run where it stopped
		void Decide(bool approved, std::string note = {});
		void Continue();                                  // runs the failed node again
		void Cancel();
		void WaitUntilStopped();                          // until it waits, pauses, finishes or is cancelled

		RunSnapshot Snapshot() const;
		RunStatus Status() const;

	private:
		void Post(std::function<void()> command);
		void Loop(std::stop_token stop);
		void Advance();
		void Finish(RunStatus status, const std::string& message = {});
		void SetNodeState(NodeId node, NodeState state, const std::string& message = {});
		void SaveCheckpoint();
		void Publish();   // copies the run thread's state for readers

		const FlowGraph& flow;
		FlowContext context;
		EventHandler onEvent;
		FlowRunStore* store;
		std::string conversationId;
		std::atomic<bool> cancel{ false };

		mutable std::mutex mutex;
		std::condition_variable_any wake;
		std::condition_variable stopped;
		std::deque<std::function<void()>> commands;
		RunSnapshot working;     // the run thread's own
		RunSnapshot published;   // what readers see, under the mutex
		bool busy = false;
		std::jthread thread;
	};
}

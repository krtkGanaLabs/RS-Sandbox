#pragma once

#include <condition_variable>
#include <deque>
#include <functional>
#include <map>
#include <mutex>
#include <optional>
#include <set>
#include <string>
#include <thread>
#include <variant>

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

	// One round of a loop as the run view shows it: the item, the values the round changed and why it failed, if it did.
	struct LoopRound
	{
		NodeId loop = 0;
		int index = 0;                 // 1, 2, ...
		std::string item;              // ForEach: the item; other loops: empty
		std::vector<std::pair<std::string, std::string>> changed;   // value -> what it held at the end of the round
		std::string error;             // a step that failed in this round (skipped or broke the loop)
		bool open = true;              // the round is still running
	};

	// One visit of a node as the run view shows it: the values it read and wrote through its data ports, and how long it took.
	// Values longer than 4000 characters are cut with an ellipsis.
	struct NodeTrace
	{
		NodeId node = 0;
		int visit = 0;                                  // 1, 2, ... for this node
		std::map<std::string, std::string> inputs;      // input port name -> the context value before Execute
		std::map<std::string, std::string> outputs;     // output port name -> the context value after
		double milliseconds = 0.0;
		NodeState state = NodeState::Idle;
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
		// For the run view only, not saved: the last value each step handed on, and the steps a dry run skipped.
		std::map<NodeId, std::string> outputs;
		std::set<NodeId> stubbed;
		std::vector<LoopRound> rounds;   // every round of every loop, oldest first (at most kMostRounds); only in Snapshot()
		static constexpr std::size_t kMostRounds = 2000;
		// Saved: the values when each open loop round began, so a resumed run closes the round with what it changed.
		std::map<NodeId, std::map<std::string, std::string>> roundStart;

		std::string Encode() const;
		static std::optional<RunSnapshot> Decode(const std::string& text);   // nothing for a damaged text

	private:
		static std::optional<RunSnapshot> DecodeLines(const std::string& text);
	};

	// True for the steps a dry run still runs: Start, End and the Flow, Logic and Loop steps that only look at values
	// (Parallel and Join too). Other steps are skipped and marked as stubbed; a step that needs a model says so.
	bool RunsInDryRun(const std::string& nodeType);
	// The steps that only write values from other values (Value, the prompt assembly) are added by their modules.
	void AllowInDryRun(const std::string& nodeType);

	// What other threads ask a run to do. Queued and handled one by one on the run's thread.
	namespace FlowCmd
	{
		struct Start {};
		struct Resume { RunSnapshot snapshot; };
		struct Decide { bool approved = false; std::string note; };
		struct Continue {};
		struct Cancel {};
	}

	using FlowCommand = std::variant<FlowCmd::Start, FlowCmd::Resume, FlowCmd::Decide, FlowCmd::Continue, FlowCmd::Cancel>;

	// Saved runs, so a waiting approval survives closing the app.
	class FlowRunStore
	{
	public:
		explicit FlowRunStore(Database& database) : database(database) {}

		void Save(const std::string& flowName, const std::string& conversationId, const RunSnapshot& snapshot);
		std::optional<RunSnapshot> Load(const std::string& runId);
		std::optional<RunSnapshot> LatestOpen(const std::string& conversationId);   // waiting or paused
		std::string FlowNameOf(const std::string& runId);                            // empty when unknown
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
		// Lets the working node finish, then pauses before the next one; Continue carries on from there.
		void PauseAfterStep();
		// Steps the run view sets: pause before these nodes (Continue runs the one it paused at), and run one node at a time.
		void SetBreakpoints(std::set<NodeId> nodes);
		void Step();   // runs the next node (starts the run when it has not started), then pauses
		// A note for the node that is working right now (an agent takes it at its next step). Not
		// taken in time, or the run stopped first: the outcome says so and the UI sends it as a new message.
		SteeringMailbox::Result Steer(std::string note, std::chrono::milliseconds wait = std::chrono::milliseconds(500));
		bool NoteWaiting() const;                         // a note waits for the working node to take it
		void WaitUntilStopped();                          // until it waits, pauses, finishes or is cancelled

		std::vector<NodeTrace> Trace() const;   // every node visit so far, oldest first (a copy, safe from any thread)
		RunSnapshot Snapshot() const;   // with the loop rounds
		RunStatus Status() const;
		// The loop rounds from a running count on (rounds dropped by the cap still count), for a view that adds new ones only.
		std::vector<LoopRound> RoundsFrom(std::size_t first, std::size_t* total = nullptr) const;

	private:
		void Post(FlowCommand command);
		void Loop(std::stop_token stop);
		void Handle(const FlowCmd::Start& command);
		void Handle(const FlowCmd::Resume& command);
		void Handle(const FlowCmd::Decide& command);
		void Handle(const FlowCmd::Continue& command);
		void Handle(const FlowCmd::Cancel& command);
		void Advance();
		void Finish(RunStatus status, const std::string& message = {});
		void SetNodeState(NodeId node, NodeState state, const std::string& message = {});
		void SaveCheckpoint();
		void Publish();   // copies the run thread's state for readers
		void NoteRound(const FlowNode& node, const NodeResult& result);   // the run view's rounds, after a loop node ran

		const FlowGraph& flow;
		FlowContext context;
		EventHandler onEvent;
		FlowRunStore* store;
		std::string conversationId;
		std::atomic<bool> cancel{ false };
		std::atomic<bool> pauseAfterStep{ false };
		std::set<NodeId> breakpoints;   // under mutex
		NodeId releasedBreakpoint = 0;  // the breakpoint Continue just ran past; run thread only
		std::vector<LoopRound> rounds;    // under mutex; kept out of `published` so a step does not copy them all
		std::size_t roundsDropped = 0;    // rounds removed by the cap, under mutex
		std::vector<NodeTrace> trace;     // under mutex
		SteeringMailbox steering;

		mutable std::mutex mutex;
		std::condition_variable_any wake;
		std::condition_variable stopped;
		std::deque<FlowCommand> commands;
		RunSnapshot working;     // the run thread's own
		RunSnapshot published;   // what readers see, under the mutex
		bool busy = false;
		std::jthread thread;
	};
}

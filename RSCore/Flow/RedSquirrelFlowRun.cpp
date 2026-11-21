#include "RedSquirrelFlowRun.h"

#include <algorithm>
#include <chrono>
#include <cstdlib>

#include "RedSquirrelFlowControl.h"
#include "RedSquirrelIds.h"
#include "RedSquirrelLog.h"
#include "RedSquirrelTaskHub.h"

namespace redsquirrel
{
	namespace
	{
		std::string Escape(const std::string& text)
		{
			std::string out;
			for (const char character : text)
			{
				switch (character)
				{
				case '\\': out += "\\\\"; break;
				case '\t': out += "\\t"; break;
				case '\n': out += "\\n"; break;
				case '\r': out += "\\r"; break;
				default: out.push_back(character);
				}
			}
			return out;
		}

		std::vector<std::string> SplitEscaped(const std::string& line)
		{
			std::vector<std::string> fields(1);
			for (std::size_t index = 0; index < line.size(); ++index)
			{
				if (line[index] == '\t')
					fields.emplace_back();
				else if (line[index] == '\\' && index + 1 < line.size())
				{
					const char escaped = line[++index];
					fields.back().push_back(escaped == 't' ? '\t' : escaped == 'n' ? '\n' : escaped == 'r' ? '\r' : escaped);
				}
				else
					fields.back().push_back(line[index]);
			}
			return fields;
		}

		template <typename Enum>
		std::optional<Enum> EnumFrom(const std::string& name, const char* (*toName)(Enum), int last)
		{
			for (int value = 0; value <= last; ++value)
				if (name == toName(static_cast<Enum>(value)))
					return static_cast<Enum>(value);
			return std::nullopt;
		}
	}

	namespace
	{
		std::mutex dryRunMutex;

		constexpr std::size_t kMostTraceValue = 4000;

		// Cuts a long value (not inside a multi-byte character) and marks the cut.
		std::string CutValue(const std::string& value)
		{
			if (value.size() <= kMostTraceValue)
				return value;
			std::size_t end = kMostTraceValue;
			while (end > 0 && (static_cast<unsigned char>(value[end]) & 0xC0) == 0x80)
				--end;
			return (value.substr(0, end) + "\xE2\x80\xA6");
		}

		// The context values behind a node's data ports, by port name.
		std::map<std::string, std::string> PortValues(const FlowNode& node, const std::vector<DataPortSpec>& ports, const std::map<std::string, std::string>& values)
		{
			std::map<std::string, std::string> shown;
			for (const DataPortSpec& port : ports)
			{
				const NodeProperty* setting = node.Property(port.settingKey.empty() ? port.name : port.settingKey);
				const std::string key = (setting != nullptr ? setting->value : (port.settingKey.empty() ? port.name : std::string()));
				if (key.empty())
					continue;
				if (const auto found = values.find(key); found != values.end())
					shown[port.name] = CutValue(found->second);
			}
			return shown;
		}

		std::set<std::string>& DryRunTypes()
		{
			static std::set<std::string> logic = { "NodeStart", "NodeEnd", "NodeBranch", "NodeValue", "NodeNote", "NodeCompare", "NodeAnd", "NodeOr",
				"NodeNot", "NodeSwitch", "NodeRepeat", "NodeForEach", "NodeWhile", "NodeCounter", "NodeParallel", "NodeJoin", "NodeMerge" };
			return logic;
		}
	}

	bool RunsInDryRun(const std::string& nodeType)
	{
		std::lock_guard<std::mutex> lock(dryRunMutex);
		return (DryRunTypes().count(nodeType) != 0);
	}

	void AllowInDryRun(const std::string& nodeType)
	{
		std::lock_guard<std::mutex> lock(dryRunMutex);
		DryRunTypes().insert(nodeType);
	}

	const char* RunStatusName(RunStatus status)
	{
		switch (status)
		{
		case RunStatus::Idle: return "idle";
		case RunStatus::Running: return "running";
		case RunStatus::Waiting: return "waiting";
		case RunStatus::Paused: return "paused";
		case RunStatus::Finished: return "finished";
		case RunStatus::Cancelled: return "cancelled";
		}
		return "idle";
	}

	std::string RunSnapshot::Encode() const
	{
		std::string text = "run\t" + Escape(runId) + "\t" + RunStatusName(status) + "\t" + Escape(message) + "\n";
		std::string queue;
		for (const NodeId node : pending)
			queue += (queue.empty() ? "" : ",") + std::to_string(node);
		text += "pending\t" + queue + "\n";
		for (const auto& [node, state] : states)
			text += "state\t" + std::to_string(node) + "\t" + NodeStateName(state) + "\n";
		for (const auto& [node, count] : visits)
			text += "visits\t" + std::to_string(node) + "\t" + std::to_string(count) + "\n";
		for (const auto& [key, value] : values)
			text += "value\t" + Escape(key) + "\t" + Escape(value) + "\n";
		for (const auto& [loop, started] : roundStart)
			for (const auto& [key, value] : started)
				text += "roundvalue\t" + std::to_string(loop) + "\t" + Escape(key) + "\t" + Escape(value) + "\n";
		return text;
	}

	std::optional<RunSnapshot> RunSnapshot::Decode(const std::string& text)
	{
		try
		{
			return DecodeLines(text);
		}
		catch (const std::exception&)
		{
			return std::nullopt;   // a damaged checkpoint (a number that is not one) reads as none
		}
	}

	std::optional<RunSnapshot> RunSnapshot::DecodeLines(const std::string& text)
	{
		RunSnapshot snapshot;
		std::size_t start = 0;
		while (start < text.size())
		{
			const std::size_t end = (std::min)(text.find('\n', start), text.size());
			const std::vector<std::string> fields = SplitEscaped(text.substr(start, end - start));
			start = end + 1;
			const std::string& tag = fields[0];
			if (tag == "run" && fields.size() == 4)
			{
				const auto status = EnumFrom<RunStatus>(fields[2], RunStatusName, static_cast<int>(RunStatus::Cancelled));
				if (!status)
					return std::nullopt;
				snapshot.runId = fields[1];
				snapshot.status = *status;
				snapshot.message = fields[3];
			}
			else if (tag == "pending" && fields.size() == 2)
			{
				for (std::size_t from = 0; from < fields[1].size();)
				{
					const std::size_t comma = (std::min)(fields[1].find(',', from), fields[1].size());
					snapshot.pending.push_back(static_cast<NodeId>(std::stoul(fields[1].substr(from, comma - from))));
					from = comma + 1;
				}
			}
			else if (tag == "state" && fields.size() == 3)
			{
				const auto state = EnumFrom<NodeState>(fields[2], NodeStateName, static_cast<int>(NodeState::Error));
				if (!state)
					return std::nullopt;
				snapshot.states[static_cast<NodeId>(std::stoul(fields[1]))] = *state;
			}
			else if (tag == "visits" && fields.size() == 3)
				snapshot.visits[static_cast<NodeId>(std::stoul(fields[1]))] = std::stoi(fields[2]);
			else if (tag == "value" && fields.size() == 3)
				snapshot.values[fields[1]] = fields[2];
			else if (tag == "roundvalue" && fields.size() == 4)
				snapshot.roundStart[static_cast<NodeId>(std::stoul(fields[1]))][fields[2]] = fields[3];
			else if (!tag.empty())
				return std::nullopt;
		}
		return snapshot;
	}

	void FlowRunStore::Save(const std::string& flowName, const std::string& conversationId, const RunSnapshot& snapshot)
	{
		database.ForThisThread()
			.Prepare("INSERT INTO flow_runs(id, flow_name, conversation_id, status, snapshot, updated_at) VALUES (?, ?, ?, ?, ?, ?) "
				"ON CONFLICT(id) DO UPDATE SET status = excluded.status, snapshot = excluded.snapshot, updated_at = excluded.updated_at")
			.Bind(1, snapshot.runId).Bind(2, flowName).Bind(3, conversationId).Bind(4, RunStatusName(snapshot.status))
			.Bind(5, snapshot.Encode()).Bind(6, NowUtc()).Run();
	}

	std::optional<RunSnapshot> FlowRunStore::Load(const std::string& runId)
	{
		Statement row = database.ForThisThread().Prepare("SELECT snapshot FROM flow_runs WHERE id = ?");
		row.Bind(1, runId);
		return row.Step() ? RunSnapshot::Decode(row.Text(0)) : std::nullopt;
	}

	std::optional<RunSnapshot> FlowRunStore::LatestOpen(const std::string& conversationId)
	{
		Statement row = database.ForThisThread().Prepare("SELECT snapshot FROM flow_runs WHERE conversation_id = ? "
			"AND status IN ('waiting', 'paused') ORDER BY updated_at DESC LIMIT 1");
		row.Bind(1, conversationId);
		return row.Step() ? RunSnapshot::Decode(row.Text(0)) : std::nullopt;
	}

	std::string FlowRunStore::FlowNameOf(const std::string& runId)
	{
		Statement row = database.ForThisThread().Prepare("SELECT flow_name FROM flow_runs WHERE id = ?");
		row.Bind(1, runId);
		return row.Step() ? row.Text(0) : std::string();
	}

	void FlowRunStore::Remove(const std::string& runId)
	{
		database.ForThisThread().Prepare("DELETE FROM flow_runs WHERE id = ?").Bind(1, runId).Run();
	}

	FlowRun::FlowRun(const FlowGraph& flow, FlowContext context, EventHandler onEvent, FlowRunStore* store, std::string conversationId)
		: flow(flow), context(std::move(context)), onEvent(std::move(onEvent)), store(store), conversationId(std::move(conversationId))
	{
		this->context.cancel = &cancel;
		this->context.steering = &steering;
		working.runId = RandomId();
		published = working;
		thread = std::jthread([this](std::stop_token stop) { Loop(stop); });
	}

	FlowRun::~FlowRun()
	{
		cancel.store(true, std::memory_order_release);
		thread.request_stop();
		wake.notify_all();
	}

	void FlowRun::Post(FlowCommand command)
	{
		{
			std::lock_guard<std::mutex> lock(mutex);
			commands.push_back(std::move(command));
			busy = true;
		}
		wake.notify_all();
	}

	void FlowRun::Loop(std::stop_token stop)
	{
		for (;;)
		{
			FlowCommand command;
			{
				std::unique_lock<std::mutex> lock(mutex);
				wake.wait(lock, stop, [this] { return !commands.empty(); });
				if (stop.stop_requested())
					return;
				command = std::move(commands.front());
				commands.pop_front();
			}
			// Commands that run nodes are listed in the Activity drawer; Stop there is the same as Cancel().
			std::optional<ScopedTask> task;
			if (std::holds_alternative<FlowCmd::Start>(command) || std::holds_alternative<FlowCmd::Decide>(command) ||
				std::holds_alternative<FlowCmd::Continue>(command))
				task.emplace(TaskHub::Instance(), "Playbook " + flow.name, TaskKind::Flow, [this] { cancel.store(true, std::memory_order_release); });
			if (task)
				TaskHub::Instance().LogAction(task->Id(), ActionSource::Chain);   // a chain run is one action log entry when it ends
			std::visit([this](const auto& next) { Handle(next); }, command);   // no lock held while nodes run
			if (task)
			{
				// A node that failed leaves the run paused on it; that is how a failed run looks here.
				const bool failed = std::any_of(working.states.begin(), working.states.end(), [](const auto& state) { return state.second == NodeState::Error; });
				if (working.status == RunStatus::Cancelled)
					task->End(TaskState::Cancelled);
				else if (failed && working.status == RunStatus::Paused)
					task->End(TaskState::Failed, working.message);
			}
			std::lock_guard<std::mutex> lock(mutex);
			busy = !commands.empty();
			if (!busy)
				stopped.notify_all();
		}
	}

	void FlowRun::Start()
	{
		Post(FlowCmd::Start{});
	}

	void FlowRun::Resume(const RunSnapshot& snapshot)
	{
		Post(FlowCmd::Resume{ snapshot });
	}

	void FlowRun::Decide(bool approved, std::string note)
	{
		Post(FlowCmd::Decide{ approved, std::move(note) });
	}

	void FlowRun::Continue()
	{
		Post(FlowCmd::Continue{});
	}

	void FlowRun::Cancel()
	{
		cancel.store(true, std::memory_order_release);   // a running node sees it right away
		Post(FlowCmd::Cancel{});
	}

	void FlowRun::SetBreakpoints(std::set<NodeId> nodes)
	{
		std::lock_guard<std::mutex> lock(mutex);
		breakpoints = std::move(nodes);
	}

	void FlowRun::Step()
	{
		pauseAfterStep.store(true, std::memory_order_release);
		const RunStatus status = Status();
		if (status == RunStatus::Paused)
			Continue();
		else if (status == RunStatus::Idle)
			Start();
	}

	void FlowRun::PauseAfterStep()
	{
		pauseAfterStep.store(true, std::memory_order_release);   // read between nodes on the run's thread
	}

	SteeringMailbox::Result FlowRun::Steer(std::string note, std::chrono::milliseconds wait)
	{
		return steering.Send(std::move(note), wait);
	}

	bool FlowRun::NoteWaiting() const
	{
		return steering.HasRequest();
	}

	std::vector<NodeTrace> FlowRun::Trace() const
	{
		std::lock_guard<std::mutex> lock(mutex);
		return trace;
	}

	void FlowRun::Handle(const FlowCmd::Start&)
	{
		{
			std::lock_guard<std::mutex> lock(mutex);
			trace.clear();
		}
		working.values.insert(context.values.begin(), context.values.end());
		working.pending = { kStartNodeId };
		working.status = RunStatus::Running;
		Advance();
	}

	void FlowRun::Handle(const FlowCmd::Resume& command)
	{
		working = command.snapshot;
		for (const auto& [key, value] : context.values)
			working.values.emplace(key, value);   // saved values win over the starting ones
		Publish();
	}

	void FlowRun::Handle(const FlowCmd::Decide& command)
	{
		if (working.status != RunStatus::Waiting)
			return;
		context.decision = command.approved ? "approved" : "rejected";
		context.decisionNote = command.note;
		working.status = RunStatus::Running;
		Advance();
	}

	void FlowRun::Handle(const FlowCmd::Continue&)
	{
		if (working.status != RunStatus::Paused)
			return;
		working.status = RunStatus::Running;
		Advance();
	}

	void FlowRun::Handle(const FlowCmd::Cancel&)
	{
		if (working.status != RunStatus::Finished && working.status != RunStatus::Cancelled)
			Finish(RunStatus::Cancelled, "Stopped");
	}

	void FlowRun::WaitUntilStopped()
	{
		std::unique_lock<std::mutex> lock(mutex);
		stopped.wait(lock, [this] { return !busy; });
	}

	RunSnapshot FlowRun::Snapshot() const
	{
		std::lock_guard<std::mutex> lock(mutex);
		RunSnapshot snapshot = published;
		snapshot.rounds = rounds;
		return snapshot;
	}

	std::vector<LoopRound> FlowRun::RoundsFrom(std::size_t first, std::size_t* total) const
	{
		std::lock_guard<std::mutex> lock(mutex);
		if (total != nullptr)
			*total = roundsDropped + rounds.size();
		const std::size_t start = first > roundsDropped ? first - roundsDropped : 0;
		if (start >= rounds.size())
			return {};
		// The last round may still change (open, an error noted); a view asks again from its count minus one.
		return { rounds.begin() + static_cast<std::ptrdiff_t>(start), rounds.end() };
	}

	RunStatus FlowRun::Status() const
	{
		std::lock_guard<std::mutex> lock(mutex);
		return published.status;
	}

	void FlowRun::Publish()
	{
		// The open rounds' start values are the run thread's (and the checkpoint's); readers do not need a copy every step.
		std::map<NodeId, std::map<std::string, std::string>> starts = std::move(working.roundStart);
		working.roundStart.clear();
		{
			std::lock_guard<std::mutex> lock(mutex);
			published = working;
		}
		working.roundStart = std::move(starts);
	}

	// Runs nodes until one waits, fails, the flow ends or the run is cancelled.
	void FlowRun::Advance()
	{
		SteeringMailbox::OpenScope steeringOpen(steering, "The run has just stopped; send it as a new message");
		context.values = working.values;
		for (;;)
		{
			if (working.pending.empty())
			{
				// A Parallel's later branches wait until nothing else is pending.
				if (!PullDeferred(context.values, working.pending))
					break;
				working.values = context.values;
			}
			if (cancel.load(std::memory_order_acquire))
			{
				Finish(RunStatus::Cancelled, "Stopped");
				return;
			}
			const NodeId nodeId = working.pending.front();
			const FlowNode* node = flow.Find(nodeId);
			if (node == nullptr)
			{
				working.pending.pop_front();
				continue;
			}
			int& visits = working.visits[nodeId];
			const int allowed = flow.VisitLimit(nodeId);   // more inside a loop's body
			if (visits >= allowed && working.states[nodeId] != NodeState::Ready)
			{
				SetNodeState(nodeId, NodeState::Error, "Ran " + std::to_string(visits) + " times; the playbook allows " + std::to_string(allowed));
				Finish(RunStatus::Paused, working.message);
				return;
			}
			bool atBreakpoint = false;
			{
				std::lock_guard<std::mutex> lock(mutex);
				atBreakpoint = breakpoints.count(nodeId) != 0;
			}
			if (atBreakpoint && releasedBreakpoint != nodeId && working.states[nodeId] != NodeState::Ready)
			{
				// Pause before the node; Continue (or Step) runs it.
				releasedBreakpoint = nodeId;
				Finish(RunStatus::Paused, "Breakpoint before " + (node->name.empty() ? node->Type() : node->name) + "; Continue carries on");
				return;
			}
			releasedBreakpoint = 0;
			if (working.states[nodeId] != NodeState::Ready)
				++visits;   // a waiting node answering its decision is the same visit
			SetNodeState(nodeId, NodeState::Running);
			NodeResult result = NodeState::Error;
			const std::map<std::string, std::string> valuesBefore = context.values;
			const NodeSpec* nodeSpec = BuiltInNodeSpecs().Find(node->Type());
			NodeTrace visitTrace;
			visitTrace.node = nodeId;
			visitTrace.visit = visits;
			if (nodeSpec != nullptr)
				visitTrace.inputs = PortValues(*node, nodeSpec->inputs, valuesBefore);
			const auto startedAt = std::chrono::steady_clock::now();
			try
			{
				std::optional<NodeResult> simulated;
				if (context.dryRun && context.simulate && !RunsInDryRun(node->Type()))
					simulated = const_cast<FlowNode*>(node)->Simulate(context);
				if (simulated)
				{
					result = *simulated;
					if (node->Type() != "NodeAssert")
						working.stubbed.insert(nodeId);   // an assert really checks; the machine steps around it are simulated
				}
				else if (context.dryRun && !RunsInDryRun(node->Type()))
				{
					result = NodeResult(NodeState::Done, kPin1, node->NeedsModel() ? "Dry run: needs a model, skipped" : "Dry run: not executed");
					working.stubbed.insert(nodeId);
				}
				else
					result = const_cast<FlowNode*>(node)->Execute(context);
			}
			catch (const std::exception& error)
			{
				result = NodeResult(std::string("Failed: ") + error.what());
			}
			working.values = context.values;
			visitTrace.milliseconds = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - startedAt).count();
			if (nodeSpec != nullptr)
				visitTrace.outputs = PortValues(*node, nodeSpec->outputs, context.values);
			visitTrace.state = result.state;
			visitTrace.message = result.message;
			{
				std::lock_guard<std::mutex> lock(mutex);
				trace.push_back(std::move(visitTrace));
			}
			{
				// What this node handed on, for the label on its links: the first value it changed.
				std::string handed;
				for (const auto& [key, value] : context.values)
				{
					const auto before = valuesBefore.find(key);
					if (before == valuesBefore.end() || before->second != value)
					{
						if (!key.empty() && key.front() == '_')
							continue;   // the loops' and branches' own bookkeeping
						std::string shown = value.substr(0, value.find('\n'));
						if (shown.size() > 24)
							shown = shown.substr(0, 23) + "...";
						handed = key + " = " + shown;
						break;
					}
				}
				working.outputs[nodeId] = handed;
			}
			if (cancel.load(std::memory_order_acquire))   // a node stopped by Cancel did not fail
			{
				SetNodeState(nodeId, NodeState::Idle);
				Finish(RunStatus::Cancelled, "Stopped");
				return;
			}
			if (result.state == NodeState::Ready)
			{
				SetNodeState(nodeId, NodeState::Ready, result.message);
				Finish(RunStatus::Waiting, result.message);
				return;
			}
			if (result.state == NodeState::Error || result.state == NodeState::Idle || result.state == NodeState::Running)
			{
				const std::string message = result.message.empty() ? "Failed" : result.message;
				if (const std::optional<ErrorRoute> route = RouteError(flow, *node, message, context.values))
				{
					// Caught: an on-error link, or the ForEach around it skips the item or breaks the loop.
					working.values = context.values;
					working.pending.pop_front();
					std::erase_if(working.pending, [&](NodeId waiting) { return route->drop.count(waiting) != 0; });
					for (const NodeId target : route->next)
					{
						working.pending.push_back(target);
						if (target != route->loop)
							working.states[target] = NodeState::Idle;
					}
					if (route->loop != 0)
					{
						std::lock_guard<std::mutex> lock(mutex);
						for (auto round = rounds.rbegin(); round != rounds.rend(); ++round)
							if (round->loop == route->loop)
							{
								round->error = (node->name.empty() ? node->Type() : node->name) + ": " + message;
								break;
							}
					}
					SetNodeState(nodeId, NodeState::Error, message + " (" + route->how + ")");
					Log(LogLevel::Warning, node->name + ": " + message + " (" + route->how + ")");
					Publish();
					SaveCheckpoint();
					if (pauseAfterStep.exchange(false, std::memory_order_acq_rel))
					{
						Finish(RunStatus::Paused, "Paused after " + (node->name.empty() ? node->Type() : node->name) + " failed (" + route->how + "); Continue carries on");
						return;
					}
					continue;
				}
				--visits;   // trying again with Continue is not another pass
				SetNodeState(nodeId, NodeState::Error, message);
				Finish(RunStatus::Paused, working.message);
				return;
			}
			working.pending.pop_front();
			std::vector<NodeId> next;
			for (const NodeLink& connection : node->connections)
				if (connection.outputPin == result.outputPin)
					next.push_back(connection.target);
			if (result.endsRun && next.empty())
			{
				NoteRound(*node, result);
				SetNodeState(nodeId, result.state, result.message);
				working.pending.clear();
				Finish(RunStatus::Finished, result.message);
				return;
			}
			if (next.empty() && node->NeedsSuccessor() && result.outputPin != kNoPin)
			{
				working.pending.push_front(nodeId);
				--visits;
				SetNodeState(nodeId, NodeState::Error, (result.message.empty() ? "" : result.message + " - ") + "No next step linked to this output");
				Finish(RunStatus::Paused, working.message);
				return;
			}
			if (result.logWarning && !result.message.empty())
				Log(LogLevel::Warning, node->name + ": " + result.message);
			NoteRound(*node, result);
			SetNodeState(nodeId, result.state, result.message);
			for (const NodeId target : next)
			{
				working.pending.push_back(target);
				working.states[target] = NodeState::Idle;
			}
			Publish();
			SaveCheckpoint();
			if (pauseAfterStep.exchange(false, std::memory_order_acq_rel) && (!working.pending.empty() || working.values.count(kDeferredValue) != 0))
			{
				Finish(RunStatus::Paused, "Paused after " + (node->name.empty() ? node->Type() : node->name) + "; Continue carries on");
				return;
			}
		}
		NodeId parallel = 0;
		if (const std::optional<std::string> open = OpenBranches(flow, working.values, &parallel))
		{
			SetNodeState(parallel, NodeState::Error, *open);
			Finish(RunStatus::Paused, *open);
			return;
		}
		Finish(RunStatus::Finished);
	}

	void FlowRun::NoteRound(const FlowNode& node, const NodeResult& result)
	{
		if (node.Rounds() <= 0)
			return;
		std::map<NodeId, std::map<std::string, std::string>>& starts = working.roundStart;
		// The round that just ended: what it changed.
		const auto started = starts.find(node.id);
		if (started != starts.end())
		{
			std::vector<std::pair<std::string, std::string>> changed;
			for (const auto& [key, value] : context.values)
			{
				if (key.empty() || key.front() == '_')
					continue;
				const auto before = started->second.find(key);
				if (before == started->second.end() || before->second != value)
					changed.push_back({ key, value.size() > 200 ? value.substr(0, 197) + "..." : value });
			}
			std::lock_guard<std::mutex> lock(mutex);
			for (auto round = rounds.rbegin(); round != rounds.rend(); ++round)
				if (round->loop == node.id && round->open)
				{
					round->open = false;
					round->changed = std::move(changed);
					break;
				}
			starts.erase(node.id);
		}
		if (result.outputPin != kPin1 || result.state != NodeState::Done)
			return;
		LoopRound round;
		round.loop = node.id;
		const auto counter = context.values.find("_loop." + std::to_string(node.id));
		round.index = counter != context.values.end() ? std::atoi(counter->second.c_str()) : 0;
		if (node.Type() == "NodeForEach" && !node.Text("itemTo").empty())
		{
			const auto item = context.values.find(node.Text("itemTo"));
			if (item != context.values.end())
				round.item = item->second;
		}
		{
			std::lock_guard<std::mutex> lock(mutex);
			if (rounds.size() >= RunSnapshot::kMostRounds)
			{
				rounds.erase(rounds.begin());
				++roundsDropped;
			}
			rounds.push_back(std::move(round));
		}
		starts[node.id] = context.values;
	}

	void FlowRun::Finish(RunStatus status, const std::string& message)
	{
		working.status = status;
		working.message = message;
		Publish();
		SaveCheckpoint();
		if (onEvent)
			onEvent({ 0, NodeState::Idle, status, message });
	}

	void FlowRun::SetNodeState(NodeId node, NodeState state, const std::string& message)
	{
		working.states[node] = state;
		if (state == NodeState::Error || state == NodeState::Ready)
			working.message = message;
		Publish();
		if (onEvent)
			onEvent({ node, state, working.status, message });
	}

	void FlowRun::SaveCheckpoint()
	{
		if (store == nullptr)
			return;
		try
		{
			store->Save(flow.name, conversationId, working);
		}
		catch (const std::exception& error)
		{
			Log(LogLevel::Warning, std::string("Saving the run failed: ") + error.what());
		}
	}
}

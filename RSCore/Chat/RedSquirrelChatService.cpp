#include "RedSquirrelChatService.h"

#include "RedSquirrelFlowXml.h"

#include <algorithm>
#include <chrono>

namespace redsquirrel
{
	namespace
	{
		constexpr std::chrono::seconds kNoteWait{ 60 };   // an agent takes notes between model calls

		std::string FirstLine(const std::string& text)
		{
			return text.substr(0, (std::min)(text.find('\n'), std::size_t{ 200 }));
		}

		void AddUsage(TokenUsage& total, const TokenUsage& part)
		{
			total.input += part.input;
			total.output += part.output;
			total.cacheWrite += part.cacheWrite;
			total.cacheRead += part.cacheRead;
		}
	}

	ChatService::ChatService(ChatSetup setup) : setup(std::move(setup))
	{
	}

	ChatService::~ChatService()
	{
		std::map<std::uint64_t, std::shared_ptr<ActiveRun>> stopping;
		{
			const std::scoped_lock lock(mutex);
			stopping.swap(runs);
			current.clear();
		}
		// Destroying a run stops a working node; a run that waits for approval stays saved as waiting,
		// so Reopen carries it on next time.
		stopping.clear();   // joins the note senders and the run threads, outside the lock
	}

	std::shared_ptr<ChatService::ActiveRun> ChatService::Find(const std::string& conversationId) const
	{
		const std::scoped_lock lock(mutex);
		const auto latest = current.find(conversationId);
		if (latest == current.end())
			return nullptr;
		const auto found = runs.find(latest->second);
		return found != runs.end() ? found->second : nullptr;
	}

	std::shared_ptr<ChatService::ActiveRun> ChatService::FindRun(std::uint64_t serial) const
	{
		const std::scoped_lock lock(mutex);
		const auto found = runs.find(serial);
		return found != runs.end() ? found->second : nullptr;
	}

	// Runs and decisions in the activity log, beside the commands their agents ran.
	void ChatService::Record(const ActiveRun& active, const std::string& action, const std::string& arguments, const std::string& outcome)
	{
		if (!setup.activity)
			return;
		ActivityEntry entry;
		entry.client = "chat";
		entry.repositoryId = setup.repositoryId;
		entry.conversationId = active.conversationId;
		entry.action = action;
		entry.arguments = arguments.substr(0, setup.activity->Detail() == ActivityDetail::Full ? 20000 : 300);
		entry.outcome = outcome;
		if (action != "flow.started" && action != "flow.approved" && action != "flow.rejected")
		{
			entry.tokens = active.usage;   // the run thread wrote it, and this runs on that thread
			entry.durationMs = static_cast<int>(std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - active.started).count());
		}
		setup.activity->Write(std::move(entry));
	}

	// What every run's services share: the tools, commands, repository and the bench's data folder.
	void ChatService::FillServices(AgentServices& services, const std::string& callerId) const
	{
		services.tools = setup.tools.get();
		services.actions = setup.actions.get();
		services.loadFlow = [this](const std::string& name) { return setup.flows.Load(name); };
		services.commands = setup.commands;
		services.caller = { setup.commandClient, DefaultMaxTier(setup.commandClient), callerId, {} };
		services.root = setup.root;
		services.testData = setup.testData;
	}

	std::vector<EditorRun::Card> EditorRun::TakeCards()
	{
		const std::scoped_lock lock(mutex);
		return std::exchange(cards, {});
	}

	std::vector<std::string> EditorRun::TakeLog()
	{
		const std::scoped_lock lock(mutex);
		return std::exchange(log, {});
	}

	std::unique_ptr<EditorRun> ChatService::StartEditorRun(const FlowGraph& source, const std::string& input, bool dryRun, std::set<NodeId> breakpoints, bool simulate)
	{
		LoadedFlow copy = FlowFromXml(setup.flows.Registry(), FlowToXml(source));
		if (!copy.flow)
			return nullptr;
		auto editorRun = std::make_unique<EditorRun>();
		editorRun->flow = std::move(copy.flow);
		{
			const std::scoped_lock lock(mutex);
			editorRun->services.providers = setup.providers;
			editorRun->services.roles = modelParts;
		}
		FillServices(editorRun->services, "editor");
		EditorRun* owner = editorRun.get();
		editorRun->services.onText = [](NodeId, std::string_view) {};
		editorRun->services.onToolCall = [owner](NodeId, const ToolCall& call, const ToolResult& result)
		{
			const std::scoped_lock lock(owner->mutex);
			owner->log.push_back(call.name + " " + call.arguments.dump() + " -> " + (result.isError ? "error: " : "") + FirstLine(result.content));
		};
		editorRun->services.onShow = [owner](NodeId node, const std::string& title, const std::string& markdown, const std::string& image)
		{
			const std::scoped_lock lock(owner->mutex);
			owner->cards.push_back({ node, title, markdown, image });
		};
		FlowContext context;
		context.values["question"] = input;
		context.dryRun = dryRun;
		context.simulate = simulate && dryRun;
		context.services = &editorRun->services;
		editorRun->run = std::make_unique<FlowRun>(*editorRun->flow, std::move(context));
		editorRun->run->SetBreakpoints(std::move(breakpoints));
		if (!dryRun)
		{
			// Saved like a chat run, in the same store, marked by its title.
			const ConversationRecord record = setup.conversations.Create(setup.repositoryId, "Playbook run: " + editorRun->flow->name);
			editorRun->conversationId = record.id;
			setup.conversations.AddMessage(record.id, "user", input.empty() ? "Run the playbook " + editorRun->flow->name : input);
		}
		return editorRun;
	}

	void ChatService::SyncEditorRun(EditorRun& editorRun)
	{
		if (editorRun.conversationId.empty() || editorRun.saved)
			return;
		const RunStatus status = editorRun.Run().Status();
		if (status != RunStatus::Finished && status != RunStatus::Cancelled)
			return;
		editorRun.saved = true;
		std::string text = "Stopped.";
		if (status == RunStatus::Finished)
		{
			const RunSnapshot snapshot = editorRun.Run().Snapshot();
			const auto answer = snapshot.values.find("answer");
			text = (answer != snapshot.values.end() && !answer->second.empty()) ? answer->second : std::string("Done.");
		}
		setup.conversations.AddMessage(editorRun.conversationId, "assistant", text);
	}

	std::shared_ptr<ChatService::ActiveRun> ChatService::Prepare(const std::string& conversationId, std::unique_ptr<FlowGraph> flow, FlowContext context)
	{
		auto active = std::make_shared<ActiveRun>();
		{
			const std::scoped_lock lock(mutex);
			active->serial = nextSerial++;
		}
		active->conversationId = conversationId;
		active->flow = std::move(flow);

		// The callbacks run on the run's thread and only queue events. They hold a plain pointer:
		// the run stops before the ActiveRun that owns it is destroyed.
		ActiveRun* owner = active.get();
		{
			const std::scoped_lock lock(mutex);
			active->services.providers = setup.providers;
			active->services.roles = modelParts;
		}
		FillServices(active->services, conversationId);
		active->services.onText = [this, owner](NodeId node, std::string_view text)
		{
			Push({ owner->conversationId, ChatEventKind::Text, node, {}, NodeState::Running, std::string(text), {}, {}, owner->serial });
		};
		active->services.onToolCall = [this, owner](NodeId node, const ToolCall& call, const ToolResult& result)
		{
			Push({ owner->conversationId, ChatEventKind::ToolCall, node, {}, NodeState::Running, call.name + " " + call.arguments.dump(),
				(result.isError ? "error: " : "") + FirstLine(result.content), {}, owner->serial });
		};
		active->services.onShow = [this, owner](NodeId node, const std::string& title, const std::string& markdown, const std::string& image)
		{
			Push({ owner->conversationId, ChatEventKind::Show, node, title, NodeState::Done, markdown, image, {}, owner->serial });
		};
		active->services.onUsage = [owner](NodeId node, const TokenUsage& usage)
		{
			AddUsage(owner->usage, usage);
			NodeTokens& step = owner->nodeTokens[node];
			step.node = node;
			AddUsage(step.usage, usage);
			++step.calls;
		};

		context.services = &active->services;
		const FlowRun::EventHandler onEvent = [this, owner](const RunEvent& event)
		{
			if (event.node == 0 && event.status != RunStatus::Running && event.status != RunStatus::Idle)
				Record(*owner, std::string("flow.") + RunStatusName(event.status), owner->flow->name + (event.message.empty() ? "" : ": " + event.message),
					event.status == RunStatus::Paused ? event.message : "ok");
			ChatEvent chat{ owner->conversationId, ChatEventKind::Step, event.node, {}, event.state, event.message, {}, {}, owner->serial };
			if (event.node != 0)
			{
				if (const FlowNode* node = owner->flow->Find(event.node))
					chat.nodeName = node->name;
			}
			else if (event.status == RunStatus::Waiting)
				chat.kind = ChatEventKind::Waiting;
			else if (event.status == RunStatus::Paused)
				chat.kind = ChatEventKind::Paused;
			else if (event.status == RunStatus::Finished)
				chat.kind = ChatEventKind::Finished;
			else if (event.status == RunStatus::Cancelled)
				chat.kind = ChatEventKind::Cancelled;
			else
				return;
			if (chat.kind == ChatEventKind::Finished || chat.kind == ChatEventKind::Paused || chat.kind == ChatEventKind::Cancelled)
			{
				// The run thread wrote the counts and is the one reading them here.
				chat.usage = owner->usage;
				for (const auto& [nodeId, step] : owner->nodeTokens)
				{
					NodeTokens named = step;
					if (const FlowNode* node = owner->flow->Find(nodeId))
						named.name = node->name;
					chat.nodeTokens.push_back(std::move(named));
				}
			}
			Push(std::move(chat));
		};
		active->run = std::make_unique<FlowRun>(*active->flow, std::move(context), onEvent, &setup.runs, conversationId);

		const std::scoped_lock lock(mutex);
		runs[active->serial] = active;
		current[conversationId] = active->serial;
		return active;
	}

	std::string ChatService::History(const std::string& conversationId)
	{
		// The newest messages that fit, oldest first, so a follow-up question knows what "it" is.
		const std::vector<MessageRecord> messages = setup.conversations.Messages(conversationId, 20);
		std::vector<std::string> kept;
		std::size_t used = 0;
		for (auto message = messages.rbegin(); message != messages.rend(); ++message)
		{
			const std::string line = (message->role == "user" ? "Person: " : "Assistant: ") + message->content;
			if (used + line.size() > setup.historyCharacters)
				break;
			used += line.size();
			kept.push_back(line);
		}
		std::string history;
		for (auto line = kept.rbegin(); line != kept.rend(); ++line)
			history += (history.empty() ? "" : "\n\n") + *line;
		return history;
	}

	SendOutcome ChatService::Send(const std::string& conversationId, const std::string& flowName, const std::string& text,
		const std::string& provider)
	{
		if (const std::shared_ptr<ActiveRun> active = Find(conversationId))
		{
			const RunStatus status = active->run->Status();
			if (status == RunStatus::Running || status == RunStatus::Idle)
			{
				setup.conversations.AddMessage(conversationId, "user", text);
				SendNote(active, text);
				return SendOutcome::Steered;
			}
			if (status == RunStatus::Waiting || status == RunStatus::Paused)
				return SendOutcome::Busy;
			// Finished or cancelled: a new run answers; the old one goes once its last event is taken.
		}

		std::unique_ptr<FlowGraph> flow = setup.flows.Load(flowName);
		if (!flow)
			return SendOutcome::UnknownFlow;

		FlowContext context;
		context.values["history"] = History(conversationId);
		setup.conversations.AddMessage(conversationId, "user", text);
		SeedRequest request;
		request.repositoryId = setup.repositoryId;
		request.root = setup.root;
		request.question = text;
		const ContextSeed seed = BuildContextSeed(setup.seed, request);
		context.values["question"] = text;
		if (!provider.empty())
			context.values["provider"] = provider;
		context.values["context"] = seed.text;

		const std::shared_ptr<ActiveRun> active = Prepare(conversationId, std::move(flow), std::move(context));
		Push({ conversationId, ChatEventKind::Started, 0, {}, NodeState::Running, text, active->flow->name, {}, active->serial });
		Record(*active, "flow.started", active->flow->name + (setup.activity && setup.activity->Detail() == ActivityDetail::Full ? ": " + text : ""));
		active->run->Start();
		return SendOutcome::Started;
	}

	void ChatService::SendNote(const std::shared_ptr<ActiveRun>& active, const std::string& text)
	{
		// Steer waits until the agent takes the note, so it waits on its own thread, never the UI's.
		FlowRun* run = active->run.get();
		const std::string conversationId = active->conversationId;
		const std::uint64_t serial = active->serial;
		const std::scoped_lock lock(active->notesMutex);
		active->noteSenders.emplace_back([this, run, conversationId, serial, text]
		{
			// A run that has just started opens its mailbox a moment later; try again while it still runs.
			SteeringMailbox::Result result = run->Steer(text, kNoteWait);
			for (int attempt = 0; attempt < 100 && result.outcome == SteeringMailbox::Outcome::Closed; ++attempt)
			{
				const RunStatus status = run->Status();
				if (status != RunStatus::Running && status != RunStatus::Idle)
					break;
				std::this_thread::sleep_for(std::chrono::milliseconds(20));
				result = run->Steer(text, kNoteWait);
			}
			const bool taken = result.outcome == SteeringMailbox::Outcome::Answered;
			Push({ conversationId, ChatEventKind::Note, 0, {}, NodeState::Idle, text,
				taken ? result.reply : "Not taken (" + result.reply + "); send it again as a new message", {}, serial });
		});
	}

	bool ChatService::Decide(const std::string& conversationId, bool approved, const std::string& note)
	{
		const std::shared_ptr<ActiveRun> active = Find(conversationId);
		// Idle: a reopened run whose saved state the run thread has not taken yet; the decision queues behind it.
		const RunStatus status = active ? active->run->Status() : RunStatus::Finished;
		if (status != RunStatus::Waiting && status != RunStatus::Idle)
			return false;
		if (!note.empty())
			setup.conversations.AddMessage(conversationId, "user", (approved ? "Approved: " : "Rejected: ") + note);
		Record(*active, approved ? "flow.approved" : "flow.rejected", active->flow->name + (note.empty() ? "" : ": " + note));
		active->run->Decide(approved, note);
		return true;
	}

	bool ChatService::Continue(const std::string& conversationId)
	{
		const std::shared_ptr<ActiveRun> active = Find(conversationId);
		const RunStatus status = active ? active->run->Status() : RunStatus::Finished;
		if (status != RunStatus::Paused && status != RunStatus::Idle)
			return false;
		active->run->Continue();
		return true;
	}

	bool ChatService::Cancel(const std::string& conversationId)
	{
		const std::shared_ptr<ActiveRun> active = Find(conversationId);
		if (!active)
			return false;
		active->run->Cancel();
		return true;
	}

	bool ChatService::PauseAfterStep(const std::string& conversationId)
	{
		const std::shared_ptr<ActiveRun> active = Find(conversationId);
		if (!active)
			return false;
		active->run->PauseAfterStep();
		return true;
	}

	bool ChatService::Reopen(const std::string& conversationId)
	{
		if (Find(conversationId))
			return false;
		const std::optional<RunSnapshot> saved = setup.runs.LatestOpen(conversationId);
		if (!saved)
			return false;
		std::unique_ptr<FlowGraph> flow = setup.flows.Load(setup.runs.FlowNameOf(saved->runId));
		if (!flow)
			return false;
		const std::shared_ptr<ActiveRun> active = Prepare(conversationId, std::move(flow), FlowContext{});
		active->run->Resume(*saved);
		ChatEvent event{ conversationId, saved->status == RunStatus::Waiting ? ChatEventKind::Waiting : ChatEventKind::Paused,
			0, {}, NodeState::Idle, saved->message, {}, {}, active->serial };
		if (event.kind == ChatEventKind::Waiting)
			Describe(event, *active, *saved);   // from the saved state: the resumed run may not have published yet
		Push(std::move(event));
		return true;
	}

	void ChatService::Push(ChatEvent event)
	{
		const std::scoped_lock lock(eventsMutex);
		events.push_back(std::move(event));
	}

	void ChatService::Describe(ChatEvent& event, ActiveRun& active, const RunSnapshot& snapshot)
	{
		if (event.kind == ChatEventKind::Waiting)
		{
			// The approval node that waits shows one value: the plan or the diff.
			for (const auto& [nodeId, state] : snapshot.states)
			{
				const FlowNode* node = active.flow->Find(nodeId);
				if (state != NodeState::Ready || node == nullptr)
					continue;
				event.node = nodeId;
				event.nodeName = node->name;
				active.shownValue = node->Text("value");
				const auto value = snapshot.values.find(active.shownValue);
				event.text = value != snapshot.values.end() ? value->second : std::string();
				break;
			}
		}
		else if (event.kind == ChatEventKind::Finished)
		{
			const auto answer = snapshot.values.find("answer");
			const auto applied = snapshot.values.find("applied");
			const auto shown = snapshot.values.find(active.shownValue);
			if (answer != snapshot.values.end() && !answer->second.empty())
				event.text = answer->second;
			else if (applied != snapshot.values.end() && !applied->second.empty())
				event.text = applied->second;
			else if (shown != snapshot.values.end())
				event.text = "Approved:\n" + shown->second;
			else
				event.text = "Done.";
			event.usage = active.usage;
			setup.conversations.AddMessage(active.conversationId, "assistant", event.text);
		}
	}

	void ChatService::Retire(std::uint64_t serial)
	{
		std::shared_ptr<ActiveRun> retired;
		{
			const std::scoped_lock lock(mutex);
			const auto found = runs.find(serial);
			if (found == runs.end())
				return;
			retired = std::move(found->second);
			runs.erase(found);
			const auto latest = current.find(retired->conversationId);
			if (latest != current.end() && latest->second == serial)
				current.erase(latest);
		}
		// Destroyed here, outside the lock: joins the finished run's thread and its note senders.
	}

	std::vector<ChatEvent> ChatService::TakeEvents()
	{
		std::vector<ChatEvent> taken;
		{
			const std::scoped_lock lock(eventsMutex);
			taken.swap(events);
		}
		for (ChatEvent& event : taken)
		{
			if (event.kind != ChatEventKind::Waiting && event.kind != ChatEventKind::Finished && event.kind != ChatEventKind::Cancelled)
				continue;
			const std::shared_ptr<ActiveRun> active = FindRun(event.run);
			if (!active)
				continue;
			const bool described = event.kind == ChatEventKind::Waiting && event.node != 0;
			if (event.kind != ChatEventKind::Cancelled && !described)
				Describe(event, *active, active->run->Snapshot());
			if (event.kind != ChatEventKind::Waiting)
				Retire(event.run);
		}
		return taken;
	}

	bool ChatService::NoteWaiting(const std::string& conversationId) const
	{
		const std::shared_ptr<ActiveRun> active = Find(conversationId);
		return active && active->run->NoteWaiting();
	}

	std::optional<ChatEvent> ChatService::CurrentState(const std::string& conversationId)
	{
		const std::shared_ptr<ActiveRun> active = Find(conversationId);
		if (!active)
			return std::nullopt;
		const RunSnapshot snapshot = active->run->Snapshot();
		ChatEvent event{ conversationId, ChatEventKind::Step, 0, {}, NodeState::Running, {}, {}, {}, active->serial };
		switch (snapshot.status)
		{
		case RunStatus::Waiting:
			event.kind = ChatEventKind::Waiting;
			Describe(event, *active, snapshot);
			return event;
		case RunStatus::Paused:
			event.kind = ChatEventKind::Paused;
			event.text = snapshot.message;
			return event;
		case RunStatus::Idle:
		case RunStatus::Running:
			for (const auto& [nodeId, state] : snapshot.states)
			{
				const FlowNode* node = active->flow->Find(nodeId);
				if (state == NodeState::Running && node != nullptr)
				{
					event.node = nodeId;
					event.nodeName = node->name;
				}
			}
			return event;
		default:
			return std::nullopt;
		}
	}

	std::optional<RunStatus> ChatService::StatusOf(const std::string& conversationId) const
	{
		const std::shared_ptr<ActiveRun> active = Find(conversationId);
		if (!active)
			return std::nullopt;
		return active->run->Status();
	}

	bool ChatService::AnyRunning() const
	{
		std::vector<std::shared_ptr<ActiveRun>> open;
		{
			const std::scoped_lock lock(mutex);
			for (const auto& [serial, active] : runs)
				open.push_back(active);
		}
		for (const std::shared_ptr<ActiveRun>& active : open)   // outside the lock: Status takes the run's own
		{
			const RunStatus status = active->run->Status();
			if (status == RunStatus::Running || status == RunStatus::Idle)
				return true;
		}
		return false;
	}

	void ChatService::SetProviders(std::vector<std::shared_ptr<const ChatProvider>> providers)
	{
		const std::scoped_lock lock(mutex);
		setup.providers = std::move(providers);
	}

	void ChatService::SetModelParts(std::map<std::string, std::string> parts)
	{
		const std::scoped_lock lock(mutex);
		modelParts = std::move(parts);
	}

	std::optional<RunSnapshot> ChatService::RunOf(const std::string& conversationId) const
	{
		const std::shared_ptr<ActiveRun> active = Find(conversationId);
		if (!active)
			return std::nullopt;
		return active->run->Snapshot();
	}
}

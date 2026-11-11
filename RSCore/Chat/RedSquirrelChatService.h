#pragma once

#include <chrono>
#include <cstdint>
#include <filesystem>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <set>
#include <string>
#include <thread>
#include <vector>

#include "RedSquirrelActivityLog.h"
#include "RedSquirrelAgentNodes.h"
#include "RedSquirrelContextSeed.h"
#include "RedSquirrelConversationStore.h"
#include "RedSquirrelFlowLibrary.h"
#include "RedSquirrelFlowRun.h"

namespace redsquirrel
{
	// What the chat shows, in the order it happened. The UI takes them once per frame.
	enum class ChatEventKind
	{
		Started,    // a flow run began for a message
		Step,       // a node changed state: the reply card's phase pills
		Text,       // a piece of the model's answer while it is written
		ToolCall,   // a tool ran: name, arguments, first line of the result
		Waiting,    // an approval node waits: text is the plan or diff to show
		Paused,     // a node failed: text is why; Continue tries again
		Finished,   // text is the reply, already saved as a message
		Cancelled,
		Note,       // a note sent while the run worked: detail says whether the agent took it
		Show,       // a Human/Show card: nodeName is its title, text its markdown, detail a picture's path
	};

	// What one step of a run spent on models: every call of that node added up.
	struct NodeTokens
	{
		NodeId node = 0;
		std::string name;
		TokenUsage usage;
		int calls = 0;   // model calls the step made
	};

	struct ChatEvent
	{
		std::string conversationId;
		ChatEventKind kind = ChatEventKind::Started;
		NodeId node = 0;
		std::string nodeName;
		NodeState state = NodeState::Idle;
		std::string text;
		std::string detail;    // the tool result's first line, or the flow name for Started
		TokenUsage usage;      // total of the run so far, on Finished
		std::uint64_t run = 0; // which run of the conversation the event belongs to
		std::vector<NodeTokens> nodeTokens = {};   // per step that called a model, in flow order; on Finished, Paused and Cancelled
	};

	enum class SendOutcome
	{
		Started,       // a new run answers the message
		Steered,       // handed to the working agent as a note; a Note event says whether it took it
		Busy,          // a run waits for a decision or is paused; decide or continue first
		UnknownFlow,
	};

	// One repository's chat: the models, the tools and where things are read from.
	struct ChatSetup
	{
		std::string repositoryId;
		std::filesystem::path root;
		ConversationStore& conversations;
		FlowRunStore& runs;
		const FlowLibrary& flows;
		SeedSources seed;
		std::vector<std::shared_ptr<const ChatProvider>> providers;
		std::shared_ptr<const ToolRegistry> tools;
		std::shared_ptr<const ToolRegistry> actions;   // run by Tool nodes after an approval, never by a model
		std::size_t historyCharacters = 3000;   // earlier messages handed to follow-up questions
		std::shared_ptr<ActivityLog> activity;   // runs and decisions go to the activity log when set
		const CommandRegistry* commands = nullptr;   // for Command nodes; outlives the service
		std::string commandClient = "ui";            // who the Command nodes run as ("ui", "cli:flow", "mcp:<name>")
		std::filesystem::path testData = {};         // TestBench's data folder, for the Test and APACE steps; empty: they say they need the bench
	};

	// One run for the flow editor: a copy of the flow with the same models, tools and commands as a chat run, driven by the
	// run view (breakpoints, Step once, Dry run). A run that is not a dry run is saved as a conversation titled "Flow run: <flow>"
	// (see ChatService::SyncEditorRun), so it shows under Memory > Chats like a chat run. The cards and log lines it makes are
	// queued for the UI, which takes them once per frame.
	class EditorRun
	{
	public:
		struct Card
		{
			NodeId node = 0;
			std::string title;
			std::string markdown;
			std::string image;
		};

		FlowRun& Run() { return *run; }
		const FlowGraph& Flow() const { return *flow; }
		std::vector<Card> TakeCards();
		std::vector<std::string> TakeLog();

	private:
		friend class ChatService;
		std::unique_ptr<FlowGraph> flow;
		AgentServices services;
		std::string conversationId;   // where the run is saved; empty for a dry run
		bool saved = false;           // the outcome is written
		std::mutex mutex;
		std::vector<Card> cards;
		std::vector<std::string> log;
		std::unique_ptr<FlowRun> run;   // last: it stops first
	};

	// Links the chat to flow runs. A message starts the chosen flow for its conversation with the
	// question, the starting context and the recent history; while that run works, a new message
	// becomes a note for the working agent. Run events are queued on the run's thread and taken by
	// the UI thread, so nothing is drawn from a worker. All methods may be called from any thread.
	class ChatService
	{
	public:
		explicit ChatService(ChatSetup setup);
		~ChatService();   // stops the runs; waiting ones stay saved for Reopen
		ChatService(const ChatService&) = delete;
		ChatService& operator=(const ChatService&) = delete;

		// provider: the model for agents without one of their own; empty for the default.
		SendOutcome Send(const std::string& conversationId, const std::string& flowName, const std::string& text,
			const std::string& provider = {});
		bool Decide(const std::string& conversationId, bool approved, const std::string& note = {});
		bool Continue(const std::string& conversationId);
		bool Cancel(const std::string& conversationId);
		bool PauseAfterStep(const std::string& conversationId);   // the working step finishes, then the run pauses
		// Carries on a run that waited or was paused when the app closed; false when there is none.
		bool Reopen(const std::string& conversationId);

		// A run of a copy of `source` for the editor's run view; null when the copy cannot be made. `input` is the question
		// (or branch). simulate (with dryRun): machine steps answer from their simulated values and asserts really check. The run has not started: the caller starts it (Start or Step) so it can show the states from the first.
		std::unique_ptr<EditorRun> StartEditorRun(const FlowGraph& source, const std::string& input, bool dryRun, std::set<NodeId> breakpoints, bool simulate = false);

		// Writes the outcome of a saved editor run into its conversation once it has finished or stopped. UI thread, once per frame.
		void SyncEditorRun(EditorRun& editorRun);

		std::vector<ChatEvent> TakeEvents();
		std::optional<RunSnapshot> RunOf(const std::string& conversationId) const;
		// The models for runs started from now on; running ones keep theirs.
		void SetProviders(std::vector<std::shared_ptr<const ChatProvider>> providers);
		// Which provider plays each part ("small", "standard", "strong") in runs started from now on.
		void SetModelParts(std::map<std::string, std::string> parts);
		bool NoteWaiting(const std::string& conversationId) const;   // for "note waiting to be read" in the UI

		// Several conversations may run at once. When the UI opens one, this says where its run is,
		// as the event the UI would have seen: Step (working, with the step's name), Waiting (with
		// the plan or diff), Paused (with why). Nothing when no run is open; the messages show the rest.
		std::optional<ChatEvent> CurrentState(const std::string& conversationId);
		std::optional<RunStatus> StatusOf(const std::string& conversationId) const;
		bool AnyRunning() const;   // a run is working right now (not waiting for a person)

	private:
		// One run with everything it uses. Members are destroyed bottom up: the note senders and
		// the run's thread stop before the services and the flow they use go away.
		struct ActiveRun
		{
			std::uint64_t serial = 0;
			std::string conversationId;
			std::unique_ptr<FlowGraph> flow;
			AgentServices services;
			TokenUsage usage;                  // written on the run thread, read after it stopped
			std::map<NodeId, NodeTokens> nodeTokens;   // the same, step by step
			std::chrono::steady_clock::time_point started = std::chrono::steady_clock::now();
			std::string shownValue;            // the value the last approval showed (UI thread)
			std::mutex notesMutex;             // guards noteSenders
			std::unique_ptr<FlowRun> run;
			std::vector<std::jthread> noteSenders;
		};

		void FillServices(AgentServices& services, const std::string& callerId) const;
		std::shared_ptr<ActiveRun> Find(const std::string& conversationId) const;
		void Record(const ActiveRun& active, const std::string& action, const std::string& arguments, const std::string& outcome = "ok");
		std::shared_ptr<ActiveRun> FindRun(std::uint64_t serial) const;
		std::shared_ptr<ActiveRun> Prepare(const std::string& conversationId, std::unique_ptr<FlowGraph> flow, FlowContext context);
		std::string History(const std::string& conversationId);
		void SendNote(const std::shared_ptr<ActiveRun>& active, const std::string& text);
		void Push(ChatEvent event);
		void Describe(ChatEvent& event, ActiveRun& active, const RunSnapshot& snapshot);
		void Retire(std::uint64_t serial);

		ChatSetup setup;
		std::map<std::string, std::string> modelParts;   // guarded by mutex, like setup.providers
		mutable std::mutex mutex;       // guards the maps; never held while a run is created, started or joined
		std::uint64_t nextSerial = 1;
		std::map<std::uint64_t, std::shared_ptr<ActiveRun>> runs;   // until its last event was taken
		std::map<std::string, std::uint64_t> current;               // the conversation's latest run
		std::mutex eventsMutex;         // guards events only; taken by run threads
		std::vector<ChatEvent> events;
	};
}

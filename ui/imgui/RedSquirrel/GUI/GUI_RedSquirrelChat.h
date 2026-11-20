#pragma once
#include <set>

#include <array>
#include <atomic>
#include <memory>
#include <cstdint>
#include <functional>
#include <mutex>
#include <future>
#include <map>
#include <unordered_map>
#include <unordered_set>
#include <string>

#include "GUI_RedSquirrelMarkdown.h"
#include "GUI_RedSquirrelMascot.h"
#include "GUI_RedSquirrelReviewCards.h"
#include "GUI_RedSquirrelSettings.h"
#include "RedSquirrelChatFeed.h"
#include "RedSquirrelChatTimeline.h"
#include "RedSquirrelCoreSession.h"
#include "RedSquirrelTaskHub.h"
#include "RedSquirrelUiBackground.h"
#include "RedSquirrelLocalModelManager.h"

namespace redsquirrel
{
	// A file the next question starts with: pinned by the person or used earlier in the chat.
	struct ContextFile
	{
		std::string relPath;
		bool pinned = false;
		bool edited = false;
	};

	// The chat window: messages with phases and decisions, the pills and the input. Questions run
	// as flows in RSCore (the session's chat service); their events are taken once per frame.
	// Pins, the working set and undo still go through the bridge. UI thread only.
	class GUI_RedSquirrelChat
	{
	public:
		GUI_RedSquirrelChat(RedSquirrelBridge& bridge, const GUI_RedSquirrelSettings& settings, RedSquirrelCoreSession& session);
		~GUI_RedSquirrelChat();   // drops the answers still on their way and waits for the quick tasks that use this chat

		// The repository and its folder; the session opens the folder for the chat.
		// Returns at once: the session opens on its own thread. sessionOpened runs (UI thread) when it is in, or has failed.
		void SetRepository(const std::string& repoId, const std::string& rootPath);
		// Every frame, drawn or not: swaps the opened session in, and says a failure in the timeline.
		void TakeSessionOpened();
		void SetSessionOpened(std::function<void()> callback) { sessionOpened = std::move(callback); }
		void OpenConversation(const std::string& id);
		void StartNewConversation();
		bool ShowRequested() const { return showRequested; }   // a chat was opened or started: the window should show
		const std::string& ConversationId() const { return conversationId; }
		bool IsBusy() const { return timeline.IsBusy(); }   // the shown conversation
		bool AnyRunWorking() const;                          // any conversation of the repository
		// What a run shown in this window did, for the trace window; null when unknown.
		const RunTrace* Trace(const std::string& traceId) const { return feed.Trace(traceId); }
		// An icon for a conversation's run (working, waits for you, failed), or null when it has none.
		const char* RunBadge(const std::string& conversationId) const;
		void Draw(const RedSquirrelTheme& theme);
		void OnEvent(const Event& event);

		// Take back or bring back the newest approved step (Ctrl+Z, Ctrl+Y).
		void Undo();
		void Redo();
		bool CanUndo() const;

		// Font for diffs; null keeps the current font.
		void SetCodeFont(ImFont* font) { codeFont = font; }
		// Puts a question into the input for the person to edit and send.
		void Prefill(const std::string& text);
		// Opens what an offline answer's card is about ("symbol:x", "file:y", "module:z") in the Atlas and the side bar.
		void SetOpenKey(std::function<void(const std::string&)> open) { openKey = std::move(open); }
		// Offline (no model): the question answered from the index, as cards. Also what Send does offline.
		void AskOffline(const std::string& question);
		// The model slot (Settings > Local model, or the walk's model.slot): "local" answers with the model on this PC when it is Ready, "rules" always
		// with the index; either way the answer says which one answered. answer_state (Streaming, Done, Stopped) and answer_source (local, rules).
		Json AnswerStateJson() const;
		// The rule-based answer as plain text (summary and card titles), for AnswerEval; may be called off the UI thread.
		std::string RulesAnswerText(const std::string& question);
		// Gives a file to the current conversation as context.
		void PinFile(const std::string& relPath);
		// Where a citation chip opens its file.
		void SetOpenFile(std::function<void(const std::string&, int)> open) { openFile = std::move(open); }
		// Where a picture's "Open in Atlas" goes: the view kind and its target.
		void SetOpenPicture(std::function<void(const std::string&, const std::string&)> open) { openPicture = std::move(open); }
		void SetOpenDiff(std::function<void(const std::string&, const std::vector<DiffFile>&)> open) { openDiff = std::move(open); }
		void SetOpenTrace(std::function<void(const std::string&)> open) { openTrace = std::move(open); }
		// What keeps running while you chat (an index, a flow run elsewhere): shown as a tray above the input.
		struct BackgroundTask
		{
			std::string label;
			MascotHead state = MascotHead::Working;
			std::function<void()> open;   // a click on it; may be empty
			std::function<void()> cancel;   // stops it; empty when it cannot be stopped
			std::uint64_t taskId = 0;       // its entry in the task hub, when it is one
			float progress = -1.0f;         // 0 to 1 when the hub knows how far it is
			std::string detail;             // the hub's last message, or when it ended
			bool background = false;        // its lane is Background: the drawer marks it
			bool stalled = false;           // running, but silent for longer than its stall limit
		};
		MascotMood Mood() const { return mascot.Mood(); }   // what the answer in progress is doing; the companion shows it
		void SetBackgroundTasks(std::function<std::vector<BackgroundTask>()> tasks) { backgroundTasks = std::move(tasks); }
		// Called when a conversation was created or got a new reply, so lists can refresh.
		void SetConversationsChanged(std::function<void()> changed) { conversationsChanged = std::move(changed); }
		// What the open repository's index run is doing ("Linking calls · 40 s"), empty when none runs. While one runs
		// a question is not asked: the index is half written, so it says so and keeps the question in the box.
		void SetIndexBusy(std::function<std::string()> busy) { indexBusy = std::move(busy); }
		// The run's step when asking already works but the answer may be incomplete (calls still being linked).
		void SetIndexNote(std::function<std::string()> note) { indexNote = std::move(note); }
		const std::string& SelectedModel() const { return selectedModel; }
		// The context panel on the right of the Ask view: what this conversation uses. Shown only where the chat has the
		// centre to itself (the separate Ask view); the session is the header chip's.
		void SetContextPanelAllowed(bool allowed) { contextPanelAllowed = allowed; }
		void SetSession(const std::string& name, const std::string& detail, const std::string& id = "global") { sessionName = name; sessionDetail = detail; sessionId = id; }
		// The conversation as Markdown: each question, its answer and the places cited, for another agent or a note.
		std::string BriefMarkdown() const;

	private:
		void DrawMessages(const RedSquirrelTheme& theme);
		void DrawContextPanel(const RedSquirrelTheme& theme, bool open);
		void KeepText(CardShape shape, const std::string& text);   // a header, footer or context card from text
		struct CitedPlace
		{
			std::string label;    // "path:line" or a name
			std::string relPath;
			int line = 0;
			std::string key;      // an Atlas key when it is not a file
		};
		std::vector<CitedPlace> CitedPlaces() const;
		int EstimatedTokens() const;
		bool contextPanelAllowed = false;
		std::string sessionName;
		std::string sessionDetail;
		std::string panelNotice;
		double panelNoticeUntil = 0.0;
		double promptContextsReadAt = -100.0;
		int headerCount = 0;
		int footerCount = 0;
		int promptContextChars = 0;
		// The headers and footers are read from their files by a task, never in Draw: a slow disk or a virus scan must not freeze the window.
		struct PromptContextCounts
		{
			int headers = 0;
			int footers = 0;
			int characters = 0;
		};
		std::future<PromptContextCounts> promptContextsRead;
		void DrawUserBubble(const RedSquirrelTheme& theme, const ChatEntry& entry);
		void DrawReply(const RedSquirrelTheme& theme, const ChatEntry& entry, size_t index);
		void DrawDecision(const RedSquirrelTheme& theme, const PendingDecision& decision, size_t index);
		void DrawPills(const RedSquirrelTheme& theme);
		void DrawContextRow(const RedSquirrelTheme& theme, const ChatEntry& entry, size_t index, float width);
		void DrawContextChips(const RedSquirrelTheme& theme);
		void RefreshContext();
		void DrawFileChips(const RedSquirrelTheme& theme, const std::vector<ChatCitation>& files, float width);
		void DrawInput(const RedSquirrelTheme& theme);
		void DrawPickers(const RedSquirrelTheme& theme);
		void Send();
		void SendChecked(const std::string& question);   // Send once the index is ready
		void AskWithSlot(const std::string& question, const std::string& slot);
		void StartLocalAnswer(const std::string& question);
		void TakeLocalRun();   // once per frame: the pieces that arrived, then the end (Done or Stopped) with tokens and time
		// One answer of the local model: written on its thread, taken by the UI thread.
		struct LocalRun
		{
			std::mutex mutex;
			std::string pending;          // pieces not yet in the timeline
			bool finished = false;
			LocalAnswer answer;
			std::atomic<bool> stop{ false };
			std::string conversationId;
			~LocalRun() { stop = true; }   // the task ends within a piece
		};
		std::shared_ptr<LocalRun> localRun;
		std::string answerState;     // "", Streaming, Done, Stopped, Error
		std::string answerSource;    // "", local, rules
		int seenRestarts = 0;        // the model's restarts already said in the timeline
		LocalModelManager::Status seenModelStatus = LocalModelManager::Status::Stopped;
		int rulesPending = 0;        // rule-based answers on their way (the meaning cards)
		// Starts the question in a flow; Auto is decided before this.
		void SendTo(const std::string& flow, const std::string& question);
		// Quick tasks (titles, the Auto flow) run on their own threads; their answers come back here and
		// are taken once per frame, so the chat never waits for them.
		struct QuickResult
		{
			std::string kind;   // "title", "flow" or "meaning" (the answer as JSON)
			std::string conversationId;
			std::string question;
			std::string answer;
		};
		void RunQuick(std::function<QuickResult()> task);
		void TakeQuickResults();
		std::mutex quickMutex;
		std::vector<QuickResult> quickResults;
		std::vector<TaskId> quickTaskIds;   // quick tasks that may still run; the destructor waits for them (some use this chat)
		UiTokenSource quickToken;           // bumped by the destructor: an answer that arrives later is dropped
		void Decide(const char* decision);
		void TryAgain();
		void TakeChatEvents();
		void DrawFlowDecision(const RedSquirrelTheme& theme, const PendingDecision& decision, size_t index);
		void ResetView();
		void UpdateMascot(double now);
		void HandleShortcuts();
		const std::vector<MarkdownBlock>& MarkdownFor(size_t index, const std::string& text);
		const std::vector<MarkdownBlock>& DecisionMarkdownFor(size_t index, const std::string& text);

		RedSquirrelBridge& bridge;
		const GUI_RedSquirrelSettings& settings;
		RedSquirrelCoreSession& session;
		RedSquirrelChatTimeline timeline;
		RedSquirrelChatFeed feed{ timeline };
		std::string repoId;
		std::string conversationId;
		UiTokenSource openToken;     // the history read of the conversation being opened; bumped by a newer click or by leaving
		bool openLoading = false;    // true until that history is shown
		void LeaveOpen() { openToken.Bump(); openLoading = false; }   // the person went elsewhere: the answer in flight is dropped
		std::function<void()> sessionOpened;
		std::string sessionError;        // why the repository could not be opened for the chat
		std::string selectedModel;       // a provider name from the settings, empty = the default
		std::string selectedFlow = "Ask";
		bool canTryAgain = false;        // the last run paused on an error
		std::array<char, 8192> input{};
		std::array<char, 1024> revisionNote{};
		bool scrollToBottom = false;
		int scrollSettle = 0;   // frames left at the bottom while a new answer card sizes itself
		GUI_RedSquirrelMascot mascot;
		bool wasBusy = false;
		bool stopping = false;
		std::vector<ContextFile> pinnedFiles;
		std::vector<ContextFile> workingFiles;
		bool historyBusy = false;   // an undo or redo is on its way
		bool focusInput = false;
		bool focusedInput = false;
		bool showRequested = false;
		bool pauseAsked = false;       // Pause after this step was pressed; cleared when the run stops
		bool pausedByPerson = false;   // the last pause was asked for, not a failure: "Carry on", not "Try again"   // the input has the keyboard: the card border turns orange
		std::function<void(const std::string&, int)> openFile;
		std::function<void(const std::string&, const std::string&)> openPicture;
		struct PictureCanvas
		{
			GraphFigure figure;
			GraphView view;
		};
		std::map<std::string, size_t> pendingPictures;   // request tag -> timeline entry
		std::map<size_t, PictureCanvas> pictureCanvases;  // timeline entry -> its laid-out figure
		int pictureSerial = 0;
		void RunExplainCommand(const std::string& text);
		void RequestPicture(const std::string& kind, const std::string& target, int depth);
		void DrawPicture(const RedSquirrelTheme& theme, const ChatEntry& entry, size_t index);
		std::function<void(const std::string&, const std::vector<DiffFile>&)> openDiff;
		std::function<void(const std::string&)> openTrace;
		std::function<std::vector<BackgroundTask>()> backgroundTasks;
		void DrawBackgroundTray(const RedSquirrelTheme& theme);
		std::function<void()> conversationsChanged;
		std::string sessionId = "global";   // the active session's id: a chat started now is kept under it
		std::function<std::string()> indexBusy;
		std::function<std::string()> indexNote;
		std::function<void(const std::string&)> openKey;
		// The Atlas cards under an answer (GUI_RedSquirrelAnswerCards.cpp). Asked once per answer, built from the index on a worker; the UI keeps
		// the finished list as an immutable snapshot and only draws it.
		struct AnswerCardsEntry
		{
			std::size_t stamp = 0;   // the answer's text size when the cards were asked for: a changed answer asks again
			bool asked = false;
			std::shared_ptr<const std::vector<AtlasMiniCard>> cards;   // null until the worker is done
		};
		std::map<size_t, AnswerCardsEntry> answerCards;   // by timeline entry
		void WantAnswerCards(size_t index, std::size_t stamp, const std::function<std::vector<std::string>()>& candidateKeys);
		void DrawAtlasMiniCards(const RedSquirrelTheme& theme, size_t index);
		std::set<std::string> openFamilies;   // meaning cards whose family list is open, as "entry/card"
		void DrawMeaning(const RedSquirrelTheme& theme, const MeaningAnswer& answer, size_t index);
		// The answer's card (GUI_RedSquirrelAnswerCards.cpp): fixed height, folding sections, Open in Atlas, Add to context, Pin.
		void DrawAnswerCard(const RedSquirrelTheme& theme, const AnswerCard& card, size_t index);
		void DrawOfflineChip(const RedSquirrelTheme& theme);
		// The mode pill at the left of the box: Ask, Build, or one of the flows; on hover, the choices in their colours.
		void DrawModePill(const RedSquirrelTheme& theme);

		// The tool palette: "/" at the start of the box opens every command by area (/code/callers), fuzzy, in colour.
		// Up and Down pick, Tab completes, Enter runs; the answer comes back as cards. Offline and connected alike.
		struct PaletteItem
		{
			const Command* command = nullptr;
			int score = 0;
		};
		std::vector<PaletteItem> PaletteMatches(const std::string& line) const;   // best first
		void DrawPalette(const RedSquirrelTheme& theme, float height);
		void RunTool(const std::string& line);
		static int CompleteTool(ImGuiInputTextCallbackData* data);
		float paletteHeight = 0.0f;   // eased toward the palette's rows while "/" leads the box
		int paletteSelected = 0;
		size_t teaching = static_cast<size_t>(-1);   // the not-understood answer whose Teach form is open
		int teachCommand = 0;
		std::array<char, 128> teachSubject{};
		std::string teachMessage;
		ImFont* codeFont = nullptr;
		std::map<size_t, PlanView> plans;                                   // by timeline entry
		std::unordered_map<std::string, std::vector<DiffFile>> diffs;      // by proposal id
		struct ParsedText { size_t length = 0; std::vector<MarkdownBlock> blocks; };
		std::unordered_set<size_t> openContext;                             // replies showing their starting files
		std::unordered_map<size_t, ParsedText> markdown;                    // by timeline entry
		std::unordered_map<size_t, ParsedText> decisionMarkdown;            // plans of flow runs, by timeline entry
		double idleAfter = 0.0;
	};
}

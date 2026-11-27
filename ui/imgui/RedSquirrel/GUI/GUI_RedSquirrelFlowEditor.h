#pragma once

#include <functional>

#include <memory>
#include <optional>
#include <set>
#include <string>
#include <vector>

#include "imgui.h"
#include "RedSquirrelAgentLoop.h"
#include "RedSquirrelCoreSession.h"
#include "RedSquirrelFlowEdit.h"
#include "RedSquirrelTheme.h"
#include "GUI_RedSquirrelFlowLibrary.h"

namespace redsquirrel
{
	// The node editor for flows: pick a flow, move nodes, drag from an output pin to an input pin to
	// link, right-click to add or remove, edit the selected node's settings, and save it for yourself or
	// for the team (.redsquirrel/flows, to commit). Built-in flows are never changed, only copied.
	class GUI_RedSquirrelFlowEditor
	{
	public:
		explicit GUI_RedSquirrelFlowEditor(RedSquirrelCoreSession& session) : session(session) {}

		void Draw(const RedSquirrelTheme& theme, bool* open);
		void SetSessionId(const std::string& id) { sessionId = id; }   // a run's chat is kept under the active session
		void SetDockTarget(unsigned int dockId) { dockTarget = dockId; overlay = false; }   // the reader's place: Flows is a page, not a window on top
		// Or a page over a given area (connected: the chat and the reader together, so the canvas has room).
		// The branches the Run box offers when a flow asks for one (Start: Asks for branch), newest first.
		void SetBranches(std::function<std::vector<std::string>()> list) { branches = std::move(list); }
		void SetOverlay(ImVec2 position, ImVec2 size) { overlayPosition = position; overlaySize = size; overlay = true; dockTarget = 0; }

		void OpenFlow(const std::string& name) { Open(name); }   // a flow by name, from outside (the tour)
		// The Library (ready-made presets) or the editor, at the top of the Flows place.
		enum class View { Library = 0, Editor = 1 };
		View CurrentView() const { return page; }
		void ShowView(View which) { page = which; }
		GUI_RedSquirrelFlowLibrary& PresetLibrary() { return library; }
		// A preset in the editor (a fresh copy; Save keeps it as yours), optionally started as a dry or real run.
		std::string OpenPreset(const std::string& id, int runKind);   // runKind 0 open, 1 dry run, 2 run; empty when done
		// A card of the library ("preset:<id>" or "flow:<name>") in the editor page, run or dry run when asked; empty when done.
		std::string OpenCard(const std::string& key, int runKind, const std::string& input = std::string());
		void NewFlow();   // an empty flow (Start and End) in the editor page
		// A new playbook under `name`, not saved yet: a copy of the card `templateKey`, or blank without one. Empty
		// when it is open in the editor, else why not.
		std::string NewFrom(const std::string& templateKey, const std::string& name);
		// The editor page's side panels: the palette with the run on the left, the inspector on the right.
		bool PaletteShown() const { return showPalette; }
		bool InspectorShown() const { return showInspector; }
		void SetPanels(bool palette, bool inspector) { showPalette = palette; showInspector = inspector; }
		const std::string& OpenPresetId() const { return presetId; }

		// ---- Test mode: this canvas and runner inside Tests > Integration (no flow list; the palette is cut to the Flow,
		// Logic, Loop, Test, APACE and Human steps). Runs there are simulations: tools, models and APACE steps are stubbed.
		void SetTestMode(bool on) { testMode = on; }
		void DrawEmbedded(const RedSquirrelTheme& theme, ImVec2 size);
		// The height DrawEmbedded needed last frame to show its tool rows and a readable canvas (0 before the first
		// frame): the panel that holds it grows to this when the rows wrap, instead of squeezing the canvas.
		float EmbeddedMinHeight() const { return embeddedMinHeight; }
		void LoadGraph(std::unique_ptr<FlowGraph> graph, const std::string& name);   // a flow made elsewhere (a test), tidied
		FlowGraph* Graph() { return flow.get(); }
		bool Dirty() const { return dirty; }
		void ClearDirty() { dirty = false; }
		NodeId SelectedNode() const { return selected; }
		void SelectNode(NodeId node) { selected = node; selection.clear(); if (node != 0) selection.insert(node); linkSelected = false; }

		// ---- Editing (the toolbar, the Del key, Ctrl+Z / Ctrl+Y and the menus use these). Each returns why it did not, or
		// what it did. An edit is checked first: a refused link says why on the canvas and the flow stays as it was.
		std::string DeleteSelection();          // the selected link, else the selected nodes with their links
		std::string UndoEdit();
		std::string RedoEdit();
		bool CanUndo() const { return undo.CanUndo(); }
		bool CanRedo() const { return undo.CanRedo(); }
		const std::set<NodeId>& Selection() const { return selection; }
		bool LinkIsSelected() const { return linkSelected; }
		const std::string& CanvasNote() const { return canvasNote; }
		void DrawNodeSettings(const RedSquirrelTheme& theme) { if (flow) DrawSelected(theme); }

		// ---- Building (the quick-add popup, typed data wires, auto layout, frames, the shortcuts card; also the ui actions
		// flows.quick_add, flows.wire, flows.layout, flows.frame, flows.shortcuts, flows.reopen). Each returns why it did not.
		void OpenQuickAdd(const std::string& query);   // the search popup in the canvas's middle, the text typed already
		// A data wire between two nodes named by their name or title and two ports named by name or label. The reason when
		// refused (also shown on the canvas), empty when made.
		std::string WireByName(const std::string& fromNode, const std::string& fromPort, const std::string& toNode, const std::string& toPort);
		void AutoLayout();                             // nodes in columns from Start to End (FlowGraph::Arrange)
		bool LaidOut() const { return laidOut; }       // auto layout ran and nothing was moved since
		std::string FrameSelection(const std::string& title);   // a titled frame behind the selected nodes
		void ShowShortcuts() { shortcutsRequest = true; }
		std::string Reopen();                          // the saved flow again, from its file
		std::string DuplicateSelection();              // Ctrl+D: copies of the selected nodes with the links and wires between them
		std::string CopySelection();                   // Ctrl+C
		std::string PasteCopied();                     // Ctrl+V

		// ---- The run view (also the ui actions flow.run, flow.dry_run, flow.step, flow.breakpoint). Each returns why
		// it did not, or empty.
		std::string RunNow(bool dry);
		std::string StepOnce();
		std::string ContinueRun();
		std::string StopRun();
		std::string ToggleBreakpoint(NodeId node = 0);   // 0: the selected node
		bool HasFlow() const { return flow != nullptr; }
		bool RunActive() const;                          // a run is going or paused
		bool RunFinished() const;                        // the last run ended (finished, failed or stopped)
		std::string RunState() const;                    // idle, running, paused, waiting, finished, cancelled
		std::size_t BreakpointCount() const { return breakpoints.size(); }
		// The canvas view: which sides of the flow are out of view, and scrolling it by screen pixels (positive x shows
		// more of the right, positive y more of the bottom), as the scroll bars, the wheel and a drag do.
		struct CanvasView { bool hiddenLeft = false; bool hiddenRight = false; bool hiddenTop = false; bool hiddenBottom = false; float zoom = 1.0f; };
		CanvasView CanvasViewNow() const;
		void ScrollCanvas(float x, float y);
		// Fit: the whole playbook in view (down to the smallest zoom, where names no longer read), on the next frame.
		void FitView() { centerView = true; centerFrames = 0; fitAll = true; }
		void ZoomBy(float factor);   // around the middle of the canvas, within the zoom limits
		int ZoomPercent() const { return static_cast<int>(zoom * 100.0f + 0.5f); }
		// The step a problem line is about (by the name it quotes, or its #id when names are shared); 0 when none.
		NodeId NodeOfProblem(const std::string& problem) const;
		// Selects a step and puts it in the middle of the canvas (a click on a problem in the bar under the canvas).
		void JumpToNode(NodeId node);
		void ScrollCanvasPage(float across, float down) { ScrollCanvas(across * canvasSize.x * 0.9f, down * canvasSize.y * 0.9f); }
		// Puts a node in the middle of the canvas, with the pan the scroll bars move.
		void RevealNode(const FlowNode& node) { if (canvasSize.x > 0.0f) pan = ImVec2(canvasSize.x * 0.5f / zoom - node.position.x, canvasSize.y * 0.5f / zoom - node.position.y); }
		bool RunWasDry() const { return viewDry; }
		NodeState StateOf(NodeId node) const;
		std::string LastValueFrom(NodeId node) const;
		int VisitsOf(NodeId node) const;
		const std::string& OpenName() const { return openName; }

		// ---- The Agent loop node (also the ui actions flow.set and flow.answer, and the screen state agent_status, agent_model,
		// agent_network, agent_escalated). Each returns why it did not, or empty.
		// One setting of a node, the node by name or title, the setting by key or label (text: the node's main text field).
		std::string SetNodeSetting(const std::string& node, const std::string& setting, const std::string& value);
		// The escalation banner's two buttons: Continue (one more try) or Stop. Answers the run that waits for the person.
		std::string AnswerEscalation(bool carryOn);
		bool EscalationPending() const;   // an Agent loop of the shown run waits for the person
		std::vector<std::pair<std::string, std::string>> AgentState() const;   // name and value; empty without an Agent loop node
	private:
		float embeddedMinHeight = 0.0f;   // see EmbeddedMinHeight
		void DrawRunBar(const RedSquirrelTheme& theme);
		const FlowNode* FirstAgentLoop() const;
		std::optional<AgentLoopState> AgentLoopOf(NodeId node) const;   // from the shown run; none before one ran
		void DrawAgentLoopRun(const RedSquirrelTheme& theme, const FlowNode& node);   // the inspector: steps, tokens, Journal
		void DrawEscalationBanner(const RedSquirrelTheme& theme);                     // needs you: Continue / Stop
		void PollRun();
		void ResetRun();
		std::string StartLocal(bool dry, bool stepFirst);
		std::string RunInputText() const;
		RunStatus CurrentStatus() const;
		unsigned int dockTarget = 0;
		bool overlay = false;
		ImVec2 overlayPosition{};
		ImVec2 overlaySize{};
		void Open(const std::string& name);
		void DrawToolbar(const RedSquirrelTheme& theme);
		void DrawFlowsPage(const RedSquirrelTheme& theme);
		void DrawEditorPage(const RedSquirrelTheme& theme);
		// groups: the steps in groups that start closed (the side palette); a search opens the groups that have a match.
		void DrawStepPalette(const RedSquirrelTheme& theme, ImVec2 at, std::string& about, bool groups = false);
		void NoteRunEnd();   // tells the library how a run of the open card ended, once
		void DrawRun(const RedSquirrelTheme& theme, bool runnable);
		void DrawCanvas(const RedSquirrelTheme& theme);
		void DrawScrollBars(const RedSquirrelTheme& theme, ImVec2 corner, ImVec2 size);
		bool FlowBounds(ImVec2& low, ImVec2& high) const;   // the nodes' extent with their caps, false when empty
		void DrawSelected(const RedSquirrelTheme& theme);
		void DrawLinksOf(const RedSquirrelTheme& theme, FlowNode& node);   // the inspector's links of the selected node
		void DrawSelectedLink(const RedSquirrelTheme& theme);
		void DrawEditButtons();   // Undo, Redo, Delete
		void Save(FlowOrigin where);
		void ForgetOpenFlow();   // the run, breakpoints, selection and drags of the chain that was open
		void ResetEdits();     // a flow opened: nothing to undo, nothing selected
		void CommitEdits();    // once an edit is over (no mouse button, no field active): one undo step
		void Note(const std::string& text);   // a short message on the canvas (a refused link, a removed one)
		std::string NodeLabel(NodeId id) const;
		void DrawWiresOf(const RedSquirrelTheme& theme, FlowNode& node);   // the inspector's data wires of the selected node
		std::vector<const NodeSpec*> AddableSpecs() const;                 // the node types a person may add, in palette order
		bool QuickFits(const NodeSpec& spec) const;                        // whether a type suits the pin a quick add came from
		FlowNode* AddFromSpec(const NodeSpec& spec, ImVec2 at);            // a node at (or near) `at`, selected
		void QuickAddChosen(const NodeSpec& spec);                         // adds it where the popup was asked and links it
		void DrawQuickAdd(const RedSquirrelTheme& theme);
		void DrawShortcuts();
		void RefuseWire(const std::string& reason);                        // the red tooltip near the mouse and a note on the canvas
		std::string PinLabel(NodeId id, PinId pin, bool output) const;

		RedSquirrelCoreSession& session;
		GUI_RedSquirrelFlowLibrary library{ session };
		bool narrowLayout = false;       // the window is too narrow for the library and the editor side by side
		std::string previewSeen;         // the library's chosen card as last drawn, to show it when it changes
		View page = View::Library;  // the library first; the editor is a page of its own
		bool showPalette = true;
		bool showInspector = true;
		std::string runKey;              // the card the open flow came from, for its last run on the card
		std::string runStateSeen = "idle";
		std::string presetId;            // the preset in the editor, while it is not saved under a name
		bool presetNeedsModel = false;
		void DrawRounds(const RedSquirrelTheme& theme, NodeId loop);
		std::unique_ptr<FlowGraph> flow;
		std::string openName;
		std::string sessionId = "global";
		bool dirty = false;
		bool titleEditing = false;       // the name is an input in the title row
		bool titleFocus = false;         // give that input the keyboard on its first frame
		std::string recentArmed;         // the recent playbook clicked once while this one is not saved
		bool openNeedsModel = true;   // the open flow has a model step
		std::string runInput;
		std::string pendingOpen;
		bool openAddMenu = false;   // open the add menu in the canvas's middle on the next frame
		ImVec2 menuCentre{ 0.0f, 0.0f };   // a flow to open at the start of the next frame (from a menu or a double-click)
		std::function<std::vector<std::string>()> branches;
		std::string runStatus;
		std::string status;

		ImVec2 pan{ 40.0f, 80.0f };
		float zoom = 1.0f;
		bool centerView = false;   // put the flow in view on the next frame (after opening or tidying)
		bool fitAll = false;       // that fit may go down to the smallest zoom (the Fit button)
		bool problemsOpen = false; // the bar under the canvas lists every problem, not just the first
		int centerFrames = 0;
		bool panning = false;            // Ctrl+left-drag (or Space+drag) moves the view
		ImVec2 canvasSize{ 0.0f, 0.0f }; // the canvas as last drawn, without its scroll bars
		// The enabled prompt contexts, drawn as caps on every model step: headers above, footers below. Read every few seconds.
		std::string capHeaders;
		std::string capFooters;
		double capsReadAt = -10.0;
		// The run view: a run of a copy of the flow made for the editor (breakpoints, Step once, Dry run), or a chat run
		// the Run button started; the canvas shows whichever it was, from its snapshot.
		bool testMode = false;
		std::unique_ptr<EditorRun> localRun;
		std::string chatRun;            // the conversation of a chat run, while its states are shown
		RunSnapshot view;               // the states, visits and last values the canvas shows
		bool viewDry = false;
		bool dryOnly = false;           // Step once starts a dry run
		std::set<NodeId> breakpoints;
		std::string runNote;            // what the run view says: paused before, finished, why it could not start
		std::vector<std::string> runLog;
		std::vector<EditorRun::Card> shownCards;
		NodeId selected = 0;
		std::set<NodeId> selection;   // the selected nodes (Shift+click adds); `selected` is the one the inspector shows
		bool linkSelected = false;    // a link clicked on the canvas; Del removes it
		LinkRef selectedLink{};
		bool movingLink = false;      // a link's end picked up from its pin: dropped on another pin it moves, elsewhere it goes
		bool movingSource = false;    // the end on the output (Shift+drag from an output) rather than on the input
		LinkRef moving{};
		LinkRef menuLink{};           // the link the link menu is for
		FlowUndo undo{ 50 };
		bool editsPending = false;    // an edit made since the last undo step
		std::string canvasNote;
		double canvasNoteAt = -100.0;
		NodeId dragging = 0;
		NodeId linkFrom = 0;          // a link is being drawn from this node's output pin
		PinId linkPin = kPin1;
		NodeId menuNode = 0;          // the node the context menu is for
		ImVec2 addAt{ 0.0f, 0.0f };   // where an added node goes, in flow coordinates

		// ---- Building state
		std::string paletteFilter;           // the palette's search box
		bool laidOut = false;
		bool shortcutsRequest = false;
		std::vector<NodeId> copied;          // Ctrl+C
		// Data port being dragged (from an output port, or from an input port to find its source).
		bool dataDrag = false;
		NodeId dataDragNode = 0;
		std::string dataDragPort;
		bool dataDragOutput = true;
		ImVec2 dragStartMouse{ 0.0f, 0.0f };
		// The red refusal tooltip.
		std::string refusalText;
		double refusalAt = -100.0;
		// The quick-add popup: where it opens, what was typed, which row is chosen, and which pin it came from.
		struct QuickSource
		{
			int kind = 0;                    // 0 none, 1 control output pin, 2 data output port, 3 data input port
			NodeId node = 0;
			PinId pin = kPin1;
			std::string port;
			PortType type = PortType::Any;
		};
		QuickSource quickFrom;
		bool quickRequest = false;
		bool quickAtCentre = false;
		std::string quickQuery;
		int quickIndex = 0;
		bool quickFocus = false;
		ImVec2 quickScreen{ 0.0f, 0.0f };
		ImVec2 quickFlowAt{ 0.0f, 0.0f };
	};
}

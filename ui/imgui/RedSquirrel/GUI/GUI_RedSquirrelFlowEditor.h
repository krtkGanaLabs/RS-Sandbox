#pragma once

#include <functional>

#include <memory>
#include <set>
#include <string>
#include <vector>

#include "imgui.h"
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
		// The editor page's side panels: the palette with the run on the left, the inspector on the right.
		bool PaletteShown() const { return showPalette; }
		bool InspectorShown() const { return showInspector; }
		void SetPanels(bool palette, bool inspector) { showPalette = palette; showInspector = inspector; }
		const std::string& OpenPresetId() const { return presetId; }

		// ---- Test mode: this canvas and runner inside Tests > Integration (no flow list; the palette is cut to the Flow,
		// Logic, Loop, Test, APACE and Human steps). Runs there are simulations: tools, models and APACE steps are stubbed.
		void SetTestMode(bool on) { testMode = on; }
		void DrawEmbedded(const RedSquirrelTheme& theme, ImVec2 size);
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
		void ScrollCanvasPage(float across, float down) { ScrollCanvas(across * canvasSize.x * 0.9f, down * canvasSize.y * 0.9f); }
		bool RunWasDry() const { return viewDry; }
		NodeState StateOf(NodeId node) const;
		std::string LastValueFrom(NodeId node) const;
		int VisitsOf(NodeId node) const;
		const std::string& OpenName() const { return openName; }
	private:
		void DrawRunBar(const RedSquirrelTheme& theme);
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
		void DrawStepPalette(const RedSquirrelTheme& theme, ImVec2 at, std::string& about);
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
		void ResetEdits();     // a flow opened: nothing to undo, nothing selected
		void CommitEdits();    // once an edit is over (no mouse button, no field active): one undo step
		void Note(const std::string& text);   // a short message on the canvas (a refused link, a removed one)
		std::string NodeLabel(NodeId id) const;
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
		int centerFrames = 0;
		bool panning = false;            // Ctrl+left-drag moves the view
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
	};
}

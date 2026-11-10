#pragma once

#include <functional>

#include <memory>
#include <string>

#include "imgui.h"
#include "RedSquirrelCoreSession.h"
#include "RedSquirrelTheme.h"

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
		void SetDockTarget(unsigned int dockId) { dockTarget = dockId; overlay = false; }   // the reader's place: Flows is a page, not a window on top
		// Or a page over a given area (connected: the chat and the reader together, so the canvas has room).
		// The branches the Run box offers when a flow asks for one (Start: Asks for branch), newest first.
		void SetBranches(std::function<std::vector<std::string>()> list) { branches = std::move(list); }
		void SetOverlay(ImVec2 position, ImVec2 size) { overlayPosition = position; overlaySize = size; overlay = true; dockTarget = 0; }

		void OpenFlow(const std::string& name) { Open(name); }   // a flow by name, from outside (the tour)
	private:
		unsigned int dockTarget = 0;
		bool overlay = false;
		ImVec2 overlayPosition{};
		ImVec2 overlaySize{};
		void Open(const std::string& name);
		void DrawToolbar(const RedSquirrelTheme& theme);
		void DrawRun(const RedSquirrelTheme& theme, bool runnable);
		void DrawCanvas(const RedSquirrelTheme& theme);
		void DrawSelected(const RedSquirrelTheme& theme);
		void Save(FlowOrigin where);

		RedSquirrelCoreSession& session;
		std::unique_ptr<FlowGraph> flow;
		std::string openName;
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
		// The enabled prompt contexts, drawn as caps on every model step: headers above, footers below. Read every few seconds.
		std::string capHeaders;
		std::string capFooters;
		double capsReadAt = -10.0;
		NodeId selected = 0;
		NodeId dragging = 0;
		NodeId linkFrom = 0;          // a link is being drawn from this node's output pin
		PinId linkPin = kPin1;
		NodeId menuNode = 0;          // the node the context menu is for
		ImVec2 addAt{ 0.0f, 0.0f };   // where an added node goes, in flow coordinates
	};
}

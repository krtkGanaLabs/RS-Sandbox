#pragma once

#include <memory>

#include "GUI_RedSquirrelAtlas.h"
#include "GUI_RedSquirrelChat.h"
#include "GUI_RedSquirrelSettings.h"
#include "GUI_RedSquirrelCodeViewer.h"
#include "GUI_RedSquirrelNavigator.h"
#include "GUI_RedSquirrelThemeRuntime.h"
#include "RedSquirrelBridge.h"

namespace redsquirrel
{
	// The whole RedSquirrel UI. Standalone it owns the dockspace and menu bar;
	// inside a host (APACE) the host calls DrawWindows() and adds DrawMenuContents()
	// to its own menu. UI thread only.
	class GUI_RedSquirrelMainWindow
	{
	public:
		explicit GUI_RedSquirrelMainWindow(RedSquirrelBridge& bridge);

		void Start();                 // once, after the ImGui context exists
		void Frame();                 // standalone: dockspace, menu bar and all windows
		void DrawWindows();           // hosted: only the RedSquirrel windows
		void DrawMenuContents();      // items for a "RedSquirrel" menu, inside the caller's BeginMenu
		bool WantQuit() const { return quitRequested; }
		void SetCodeFont(ImFont* font) { chat.SetCodeFont(font); code.SetCodeFont(font); }

	private:
		void PumpEvents();
		void BuildDefaultLayout(unsigned int dockspaceId);

		RedSquirrelBridge& bridge;
		std::unique_ptr<GUI_RedSquirrelThemeRuntime> theme;
		GUI_RedSquirrelSettings settings;
		GUI_RedSquirrelChat chat;
		GUI_RedSquirrelCodeViewer code;
		GUI_RedSquirrelNavigator navigator;
		GUI_RedSquirrelAtlas atlas;
		bool showChat = true;
		bool showNavigator = true;
		bool showCode = true;
		bool showAtlas = true;
		bool darkStyle = true;
		bool layoutChecked = false;
		bool quitRequested = false;
	};
}

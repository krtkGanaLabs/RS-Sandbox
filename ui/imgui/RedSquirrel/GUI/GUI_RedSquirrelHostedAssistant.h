#pragma once

#include "GUI_RedSquirrelMainWindow.h"
#include "RedSquirrelBridge.h"
#include "RedSquirrelPythonRuntime.h"

namespace redsquirrel
{
	// RedSquirrel inside someone else's ImGui frame (APACE, or the stub host). The host owns the
	// window, the frame, the menu bar and the dockspace; it calls DrawWindows() every frame and
	// DrawMenuContents() inside its own "RedSquirrel" menu. Create it once an ImGui context exists.
	// Members are declared in shutdown order: the window goes first, Python last. UI thread only.
	class GUI_RedSquirrelHostedAssistant
	{
	public:
		GUI_RedSquirrelHostedAssistant();

		void DrawWindows();
		void DrawMenuContents();
		void SetCodeFont(ImFont* font) { window.SetCodeFont(font); }

	private:
		RedSquirrelPythonRuntime python;
		RedSquirrelBridge bridge;
		GUI_RedSquirrelMainWindow window;
	};
}

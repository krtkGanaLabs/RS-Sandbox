#include "GUI_RedSquirrelHostedAssistant.h"

namespace redsquirrel
{
	GUI_RedSquirrelHostedAssistant::GUI_RedSquirrelHostedAssistant()
		: window(bridge)
	{
		window.Start();
	}

	void GUI_RedSquirrelHostedAssistant::DrawWindows()
	{
		window.DrawWindows();
	}

	void GUI_RedSquirrelHostedAssistant::DrawMenuContents()
	{
		window.DrawMenuContents();
	}
}

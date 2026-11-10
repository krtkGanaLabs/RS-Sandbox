#include "GUI_RedSquirrelHostedAssistant.h"

#include <exception>
#include <string>

#include "RedSquirrelLog.h"
#include "imgui.h"
#include "imgui_internal.h"   // ErrorRecoveryStoreState / TryToRecoverState

namespace redsquirrel
{
	GUI_RedSquirrelHostedAssistant::GUI_RedSquirrelHostedAssistant()
		: window(bridge)
	{
		window.Start();
	}

	namespace
	{
		// Inside a host (APACE) an error thrown while drawing must never reach the host's frame: it is logged and the
		// windows the frame left open are closed again, as the standalone app does in main.cpp.
		template <typename Draw>
		void Guarded(const char* what, Draw draw)
		{
			ImGuiErrorRecoveryState recovery;
			ImGui::ErrorRecoveryStoreState(&recovery);
			try
			{
				draw();
			}
			catch (const std::exception& problem)
			{
				Log(LogLevel::Error, std::string(what) + " stopped: " + problem.what());
				ImGuiIO& io = ImGui::GetIO();
				const bool assertBefore = io.ConfigErrorRecoveryEnableAssert;
				io.ConfigErrorRecoveryEnableAssert = false;   // closing what the frame left open is expected here
				ImGui::ErrorRecoveryTryToRecoverState(&recovery);
				io.ConfigErrorRecoveryEnableAssert = assertBefore;
			}
			catch (...)
			{
				Log(LogLevel::Error, std::string(what) + " stopped: an unknown error");
				ImGuiIO& io = ImGui::GetIO();
				const bool assertBefore = io.ConfigErrorRecoveryEnableAssert;
				io.ConfigErrorRecoveryEnableAssert = false;
				ImGui::ErrorRecoveryTryToRecoverState(&recovery);
				io.ConfigErrorRecoveryEnableAssert = assertBefore;
			}
		}
	}

	void GUI_RedSquirrelHostedAssistant::DrawWindows()
	{
		Guarded("RedSquirrel's windows", [this] { window.DrawWindows(); });
	}

	void GUI_RedSquirrelHostedAssistant::DrawMenuContents()
	{
		Guarded("RedSquirrel's menu", [this] { window.DrawMenuContents(); });
	}
}

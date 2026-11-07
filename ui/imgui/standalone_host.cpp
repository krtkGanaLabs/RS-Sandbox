// A host that acts like APACE: it owns the menu bar and the dock space, RedSquirrel adds its menu
// and windows the way the APACE module does.

#include <cstdio>
#include <string>

#include "imgui.h"

#include "GUI_RedSquirrelFonts.h"
#include "GUI_RedSquirrelHostedAssistant.h"
#include "RedSquirrelAppWindow.h"

int main()
{
	redsquirrel::RedSquirrelAppWindow window;
	std::string error;
	if (!window.Open("Host stub (APACE-like)", 1400, 900, error))
	{
		std::fprintf(stderr, "Host stub: %s\n", error.c_str());
		return 1;
	}
	ImGuiIO& io = ImGui::GetIO();
	io.ConfigFlags |= ImGuiConfigFlags_DockingEnable;
	const redsquirrel::RedSquirrelFonts fonts = redsquirrel::LoadRedSquirrelFonts(io, 16.0f, 15.0f);
	ImGui::StyleColorsLight();

	redsquirrel::GUI_RedSquirrelHostedAssistant assistant;   // what the APACE module holds
	assistant.SetCodeFont(fonts.mono);
	while (window.BeginFrame())
	{
		if (ImGui::BeginMainMenuBar())
		{
			if (ImGui::BeginMenu("File"))
			{
				if (ImGui::MenuItem("Exit"))
					window.RequestClose();
				ImGui::EndMenu();
			}
			if (ImGui::BeginMenu("RedSquirrel"))
			{
				assistant.DrawMenuContents();
				ImGui::EndMenu();
			}
			ImGui::EndMainMenuBar();
		}
		ImGui::DockSpaceOverViewport();
		assistant.DrawWindows();
		const ImVec4 background = ImGui::GetStyle().Colors[ImGuiCol_WindowBg];
		window.EndFrame(background.x, background.y, background.z);
	}
	return 0;
}

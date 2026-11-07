#include "RedSquirrelPlugin.h"

#include <LicenseManager/LicenseManager.h>

#include "GUI_RedSquirrelHostedAssistant.h"
#include "imgui.h"

RedSquirrelPlugin::RedSquirrelPlugin() = default;
RedSquirrelPlugin::~RedSquirrelPlugin() = default;

bool RedSquirrelPlugin::IsAllowed()
{
	// A demo licence is not enough: the feature has to be issued explicitly.
	return (LicenseManager::IsValid() && LicenseManager::HasFeature("ai_assistant"));
}

void RedSquirrelPlugin::DrawGui()
{
	if (!IsAllowed())
		return;   // checked every frame, so a licence change takes effect at once
	if (!assistant)
		assistant = std::make_unique<redsquirrel::GUI_RedSquirrelHostedAssistant>();   // needs the ImGui context
	assistant->DrawWindows();
}

void RedSquirrelPlugin::DrawMenu()
{
	if (!assistant || !IsAllowed())
		return;
	if (ImGui::BeginMenu("RedSquirrel"))
	{
		assistant->DrawMenuContents();
		ImGui::EndMenu();
	}
}

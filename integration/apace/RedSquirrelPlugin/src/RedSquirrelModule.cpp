#include "RedSquirrelModule.h"

#include "GUI_RedSquirrelHostedAssistant.h"
#include "RedSquirrelPlugin.h"
#include "imgui.h"

RedSquirrelModule::RedSquirrelModule(const std::string& name)
	: ModuleBase(name)   // VERIFY: ModuleBase constructor
{
}

RedSquirrelModule::~RedSquirrelModule() = default;

void RedSquirrelModule::DrawGui()
{
	if (!RedSquirrelPlugin::IsAllowed())
		return;   // the licence can change while APACE runs
	if (!assistant)
		assistant = std::make_unique<redsquirrel::GUI_RedSquirrelHostedAssistant>();   // needs the ImGui context
	assistant->DrawWindows();
}

void RedSquirrelModule::DrawMenu()
{
	if (!assistant)
		return;
	if (ImGui::BeginMenu("RedSquirrel"))
	{
		assistant->DrawMenuContents();
		ImGui::EndMenu();
	}
}

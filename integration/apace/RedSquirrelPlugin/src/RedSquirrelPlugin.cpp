#include "RedSquirrelPlugin.h"

#include <memory>

#include <LicenseManager/LicenseManager.h>

#include "RedSquirrelModule.h"

bool RedSquirrelPlugin::IsAllowed()
{
	// A demo licence is not enough: the feature has to be issued explicitly.
	return (LicenseManager::IsValid() && LicenseManager::HasFeature("ai_assistant"));
}

std::vector<ModuleInfo> RedSquirrelPlugin::GetModules() const
{
	if (!IsAllowed())
		return {};
	return { ModuleInfo{ "RedSquirrelAssistant",
		[](const std::string& name) { return std::make_shared<RedSquirrelModule>(name); } } };
}

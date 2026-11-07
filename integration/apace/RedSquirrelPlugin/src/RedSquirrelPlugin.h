#pragma once

#include <PluginManager/PluginManager.h>

// RedSquirrel as an APACE static plugin. It offers one module, and only when the licence carries
// the "ai_assistant" feature. Link it only into the developer variant (see ../README.md).
class RedSquirrelPlugin final : public IPlugin
{
public:
	std::string GetName() const override { return "RedSquirrel"; }
	std::vector<ResourceInfo> GetResources() const override { return {}; }
	std::vector<ModuleInfo> GetModules() const override;

	static bool IsAllowed();
};

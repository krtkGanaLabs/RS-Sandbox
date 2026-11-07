#pragma once

#include <memory>

#include <PluginManager/PluginManager.h>

namespace redsquirrel { class GUI_RedSquirrelHostedAssistant; }

// RedSquirrel as an APACE static plugin. It is a developer tool, not a machine component, so it
// offers no resources, modules or nodes; it only draws its own windows and menu through the
// optional IPlugin UI hooks (see ../../README.md). Link it only into the developer variant.
class RedSquirrelPlugin final : public IPlugin
{
public:
	RedSquirrelPlugin();
	~RedSquirrelPlugin() override;

	std::string GetName() const override { return "RedSquirrel"; }
	std::vector<ResourceInfo> GetResources() const override { return {}; }

	void DrawGui() override;
	void DrawMenu() override;

private:
	static bool IsAllowed();

	std::unique_ptr<redsquirrel::GUI_RedSquirrelHostedAssistant> assistant;   // created on the first allowed frame
};

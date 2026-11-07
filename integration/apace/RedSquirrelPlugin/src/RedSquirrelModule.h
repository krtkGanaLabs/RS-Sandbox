#pragma once

#include <memory>
#include <string>

// VERIFY against APACE's ModuleBase.h: include path, constructor and the two hooks below.
#include <ModuleManager/ModuleBase.h>

namespace redsquirrel { class GUI_RedSquirrelHostedAssistant; }

// The APACE side of RedSquirrel: a thin module that hands APACE's ImGui frame to RedSquirrel.
// All behaviour lives in GUI_RedSquirrelHostedAssistant, which the stub host runs the same way.
class RedSquirrelModule final : public ModuleBase
{
public:
	explicit RedSquirrelModule(const std::string& name);
	~RedSquirrelModule() override;

	// VERIFY: the per-frame GUI hook of ModuleBase. `override` makes a wrong name a compile error.
	void DrawGui() override;
	// VERIFY: where a module adds items to APACE's menu bar, if ModuleBase has such a hook.
	void DrawMenu() override;

private:
	std::unique_ptr<redsquirrel::GUI_RedSquirrelHostedAssistant> assistant;   // created on the first frame
};

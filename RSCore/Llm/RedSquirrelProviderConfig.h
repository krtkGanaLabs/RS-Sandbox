#pragma once

#include <string>
#include <vector>

#include "RedSquirrelChat.h"
#include "RedSquirrelSettings.h"

namespace redsquirrel
{
	// The model list as JSON, as it is saved and as the settings window edits it.
	Json ProvidersToJson(const std::vector<ProviderSettings>& providers);

	// Checked: names are unique and not empty, the kind is known, the address is http(s), a model is
	// named. A reason when the list cannot be used; the list is then left as it was.
	std::string ProvidersFromJson(const Json& rows, std::vector<ProviderSettings>& providers);

	const char* ProviderKindName(ProviderKind kind);   // "anthropic", "chat-completions", "m365-copilot"
}

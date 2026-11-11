#pragma once

#include <string>

#include "GUI_RedSquirrelWidgets.h"
#include "RedSquirrelRuleCitation.h"
#include "RedSquirrelShare.h"
#include "imgui.h"

namespace redsquirrel
{
	// A rule's source on a finding or a card: "Style guide §3.2", a link when the team gave a web or file address.
	// Draws nothing for a rule without a source. key makes the id unique in the window (a row number, a card id).
	inline void CitationLink(const RedSquirrelTheme& theme, const RuleCitation& citation, const std::string& key)
	{
		if (citation.Empty())
			return;
		const std::string label = citation.Label().empty() ? citation.url : citation.Label();
		const bool linkable = citation.url.rfind("https://", 0) == 0 || citation.url.rfind("http://", 0) == 0 || citation.url.rfind("file:", 0) == 0;
		if (!linkable)
		{
			ImGui::TextColored(ToVec4(theme.Get(Token::TextMuted)), "%s", label.c_str());
			return;
		}
		if (Link(theme, (label + "##cite" + key).c_str(), label.c_str()))
		{
			std::string failure;
			OpenWithSystem(citation.url, failure);
		}
		if (ImGui::IsItemHovered())
			ImGui::SetTooltip("%s", citation.url.c_str());
	}
}

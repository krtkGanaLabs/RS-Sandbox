#pragma once

#include <filesystem>
#include <string>
#include <system_error>

#include "GUI_RedSquirrelWidgets.h"
#include "RedSquirrelRuleCitation.h"
#include "RedSquirrelRules.h"
#include "RedSquirrelShare.h"
#include "RedSquirrelUserData.h"
#include "imgui.h"

namespace redsquirrel
{
	// A rule's source on a finding or a card: "Style guide §3.2". The address comes from the repository's rules.json, so it
	// is never opened on a bare click: only an http or https address is a link, and it opens after a popup that shows the
	// whole address. Anything else (file:, a path, a typo) stays plain text. Draws nothing for a rule without a source.
	// key makes the item unique in the window (a row number, a card id).
	inline void CitationLink(const RedSquirrelTheme& theme, const RuleCitation& citation, const std::string& key)
	{
		if (citation.Empty())
			return;
		const std::string label = citation.Label().empty() ? citation.url : citation.Label();
		const bool web = citation.url.rfind("https://", 0) == 0 || citation.url.rfind("http://", 0) == 0;
		if (!web)
		{
			ImGui::TextColored(ToVec4(theme.Get(Token::TextMuted)), "%s", label.c_str());
			return;
		}
		ImGui::PushID(key.c_str());
		// "###cite": the visible label is the text, the id is the literal under the key, whatever the file says.
		if (Link(theme, (label + "###cite").c_str(), label.c_str()))
			ImGui::OpenPopup("##citeConfirm");
		if (ImGui::IsItemHovered())
			ImGui::SetTooltip("%s", citation.url.c_str());
		if (ImGui::BeginPopup("##citeConfirm"))
		{
			ImGui::TextUnformatted("Open this address from the team's rules.json in the browser?");
			ImGui::PushTextWrapPos(ImGui::GetFontSize() * 36.0f);
			ImGui::TextColored(ToVec4(theme.Get(Token::Accent)), "%s", citation.url.c_str());
			ImGui::PopTextWrapPos();
			if (ChipButton(theme, "Open in the browser##citeOpen"))
			{
				std::string failure;
				OpenWithSystem(citation.url, failure);
				ImGui::CloseCurrentPopup();
			}
			ImGui::SameLine();
			if (ChipButton(theme, "Cancel##citeCancel"))
				ImGui::CloseCurrentPopup();
			ImGui::EndPopup();
		}
		ImGui::PopID();
	}

	// Says when the team's or the person's rules file changed, by looking at their time and size at most once a second:
	// the rules are read again only then, not on a timer.
	class RulesFileWatch
	{
	public:
		bool Changed(const std::filesystem::path& root)
		{
			const double now = ImGui::GetTime();
			if (!stamp.empty() && now - checkedAt < 1.0)
				return false;
			checkedAt = now;
			std::string next = "|";
			for (const std::filesystem::path& file : { TeamRulesFile(root), PersonalRulesFile(UserDataFolder()) })
			{
				std::error_code error;
				const auto size = std::filesystem::file_size(file, error);
				const auto time = error ? std::filesystem::file_time_type() : std::filesystem::last_write_time(file, error);
				next += error ? std::string("-|") : std::to_string(size) + ":" + std::to_string(time.time_since_epoch().count()) + "|";
			}
			if (next == stamp)
				return false;
			stamp = next;
			return true;
		}
		void Reset()
		{
			stamp.clear();
			checkedAt = -100.0;
		}

	private:
		std::string stamp;
		double checkedAt = -100.0;
	};
}

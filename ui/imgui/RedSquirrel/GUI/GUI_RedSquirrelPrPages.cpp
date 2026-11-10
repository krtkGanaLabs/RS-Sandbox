#include "GUI_RedSquirrelReviewPanel.h"

#include <algorithm>

#include "GUI_RedSquirrelMarkdown.h"
#include "RedSquirrelMarkdown.h"
#include "GUI_RedSquirrelThemeRuntime.h"
#include "GUI_RedSquirrelWidgets.h"
#include "IconsFontAwesome7.h"
#include "RedSquirrelCapabilities.h"
#include "imgui.h"

namespace redsquirrel
{
	namespace
	{
		struct PacketFlow { const char* name; const char* header; const char* footer; };
		// Packet flows: what the prompts around the packet ask of Copilot or Claude. The person can edit both.
		const PacketFlow kFlows[] = {
			{ "Self-review",
				"Review my change below as a strict senior C++ reviewer. Look for bugs, unsafe changes, threading and lifetime problems, and missing tests.",
				"Answer as a list: file:line, the problem, the fix. Say \"nothing found\" when there is nothing." },
			{ "Describe",
				"Write the pull request description for the change below.",
				"Use the headings Summary, Why, What changed, How it was tested, Risks. Plain language, no marketing." },
			{ "Test plan",
				"Plan the tests for the change below. The callers show what else the change reaches.",
				"List test cases with inputs and expected results, and mark which existing tests already cover them." },
			{ "Risk check",
				"Assess the risk of the change below for a motion-control code base.",
				"Rate each changed function low, medium or high with one reason each, then name the riskiest one." },
		};
		const char* const kSections[] = { "Summary", "Changed functions", "To look at", "Who it reaches" };

		int Resize(ImGuiInputTextCallbackData* data)
		{
			if (data->EventFlag == ImGuiInputTextFlags_CallbackResize)
			{
				auto* text = static_cast<std::string*>(data->UserData);
				text->resize(static_cast<std::size_t>(data->BufTextLen));
				data->Buf = text->data();
			}
			return 0;
		}

		bool PromptBox(const char* id, std::string& text, float height)
		{
			return ImGui::InputTextMultiline(id, text.data(), text.capacity() + 1, ImVec2(-1.0f, height), ImGuiInputTextFlags_CallbackResize, Resize, &text);
		}
	}

	std::vector<std::string> GUI_RedSquirrelReviewPanel::ChangedFiles(const std::string& branch) const
	{
		std::vector<std::string> files;
		if (const auto found = reviews.find(branch); found != reviews.end())
			for (const Json& file : found->second.report.value("files", Json::array()))
				files.push_back(file.value("path", std::string()));
		return files;
	}

	std::string GUI_RedSquirrelReviewPanel::PacketMarkdown(const ReviewData& data, const std::string& branch, int section, bool withPrompts)
	{
		const Json& report = data.report;
		const Json files = report.value("files", Json::array());
		std::string text;
		const auto heading = [&](int which) { if (section < 0) text += "## " + std::string(kSections[which]) + "\n\n"; };
		if (section < 0 || section == 0)
		{
			heading(0);
			int added = 0;
			int removed = 0;
			for (const Json& file : files)
			{
				added += file.value("added", 0);
				removed += file.value("removed", 0);
			}
			text += "Branch `" + branch + "` against `" + report.value("base", std::string("the base")) + "`: " + std::to_string(files.size()) + " files, +"
				+ std::to_string(added) + " −" + std::to_string(removed) + ".\n\n";
			for (const Json& subject : report.value("commits", Json::array()))
				if (subject.is_string())
					text += "- " + subject.get<std::string>() + "\n";
			text += "\n";
		}
		if (section < 0 || section == 1)
		{
			heading(1);
			int count = 0;
			for (const Json& file : files)
				for (const Json& function : file.value("functions", Json::array()))
				{
					text += "- `" + function.value("name", std::string()) + "` in " + file.value("path", std::string()) + ":" + std::to_string(function.value("start", 0))
						+ "-" + std::to_string(function.value("end", 0)) + (function.value("signature_changed", false) ? " (signature changed)" : "") + "\n";
					++count;
				}
			if (count == 0)
				text += "No indexed function is touched.\n";
			text += "\n";
		}
		if (section < 0 || section == 2)
		{
			heading(2);
			const Json checks = report.value("checks", Json::array());
			for (const Json& check : checks)
				text += "- " + check.value("text", std::string()) + "\n";
			if (checks.empty())
				text += "Nothing the checks know of.\n";
			text += "\n";
		}
		if (section < 0 || section == 3)
		{
			heading(3);
			int count = 0;
			for (const Json& file : files)
				for (const Json& function : file.value("functions", Json::array()))
				{
					const Json callers = function.value("callers", Json::array());
					if (callers.empty())
						continue;
					std::string names;
					for (const Json& caller : callers)
					{
						const std::string name = caller.is_string() ? caller.get<std::string>() : caller.value("name", std::string());
						names += (names.empty() ? "" : ", ") + std::string("`") + name + "`";
						if (++count > 60)
							break;
					}
					text += "- `" + function.value("name", std::string()) + "` is called by " + names + "\n";
				}
			if (count == 0)
				text += "No callers outside the change in the index.\n";
			text += "\n";
		}
		if (withPrompts)
			text = packetHeader + "\n\n" + text + packetFooter + "\n";
		return text;
	}

	void GUI_RedSquirrelReviewPanel::DrawHome(const RedSquirrelTheme& theme, const GitSnapshot& snapshot)
	{
		if (!ImGui::BeginChild("##prHome", ImVec2(0.0f, 0.0f)))
		{
			ImGui::EndChild();
			return;
		}
		// The numbers first, each a way in; then what waits for you, then your own branch, then every branch.
		const std::vector<SessionSeed> seeds = adoViews.SessionSeeds();
		int toReview = 0;
		int mine = 0;
		for (const SessionSeed& seed : seeds)
		{
			toReview += seed.reviewer ? 1 : 0;
			mine += seed.mine ? 1 : 0;
		}
		int branches = 0;
		for (const GitBranch& local : snapshot.local)
			branches += local.name != snapshot.base ? 1 : 0;
		struct Tile { int value; const char* label; Token tone; int view; };
		const Tile tiles[] = {
			{ toReview, "waiting for your review", toReview > 0 ? Token::Accent : Token::TextMuted, 2 },
			{ mine, "your pull requests", Token::Info, 1 },
			{ branches, "local branches", Token::TextSecondary, 0 },
			{ static_cast<int>(reviews.size()), "reviews built", Token::Success, 2 },
		};
		const float gap = theme.metrics.Scaled(10.0f);
		const float tileWidth = (std::min)(theme.metrics.Scaled(190.0f), (ImGui::GetContentRegionAvail().x - gap * 3.0f) / 4.0f);
		const float tileHeight = theme.metrics.Scaled(62.0f);
		for (int index = 0; index < 4; ++index)
		{
			const Tile& tile = tiles[index];
			if (index > 0)
				ImGui::SameLine(0.0f, gap);
			const ImVec2 at = ImGui::GetCursorScreenPos();
			ImGui::PushID(index);
			if (ImGui::InvisibleButton((std::string(tile.label) + "##tile").c_str(), ImVec2(tileWidth, tileHeight)) && tile.view != 0)
				prView = tile.view;
			ImGui::PopID();
			const bool hovered = ImGui::IsItemHovered() && tile.view != 0;
			ImDrawList* list = ImGui::GetWindowDrawList();
			list->AddRectFilled(at, ImVec2(at.x + tileWidth, at.y + tileHeight), ToU32(theme.Get(hovered ? Token::Surface2 : Token::Surface1)), theme.metrics.Scaled(10.0f));
			list->AddRect(at, ImVec2(at.x + tileWidth, at.y + tileHeight), ToU32(theme.Get(Token::Border)), theme.metrics.Scaled(10.0f));
			const std::string number = std::to_string(tile.value);
			const float big = ImGui::GetFontSize() * 1.6f;
			list->AddText(ImGui::GetFont(), big, ImVec2(at.x + theme.metrics.Scaled(12.0f), at.y + theme.metrics.Scaled(8.0f)), ToU32(theme.Get(tile.tone)), number.c_str());
			list->AddText(ImVec2(at.x + theme.metrics.Scaled(12.0f), at.y + tileHeight - ImGui::GetTextLineHeight() - theme.metrics.Scaled(8.0f)),
				ToU32(theme.Get(Token::TextMuted)), tile.label);
		}
		ImGui::Dummy(ImVec2(0.0f, theme.metrics.Space(2)));

		// Your own branch: its packet is one click away.
		if (!snapshot.branch.empty() && snapshot.branch != snapshot.base)
		{
			if (BeginFlatCard(theme, "##homeMine"))
			{
				SectionTitle(theme, ICON_FA_USER "  Your branch");
				ImGui::TextUnformatted(snapshot.branch.c_str());
				if (const std::string story = adoViews.StoryLabel(snapshot.branch, 48); !story.empty())
					TextDisabledWrapped("%s", story.c_str());
				if (ChipButton(theme, ICON_FA_BOX_OPEN "  Open my packet"))
					prView = 1;
				ImGui::SameLine();
				if (ChipButton(theme, ICON_FA_MAGNIFYING_GLASS "  Review it"))
				{
					Review(snapshot.branch);
					prView = 2;
				}
			}
			EndFlatCard();
			ImGui::Spacing();
		}

		// The pull requests from Azure DevOps (or the recorded demo): picking one opens its Merge page under Reviews.
		const float before = ImGui::GetCursorPosY();
		adoViews.DrawPullRequestLanes(theme, std::string(), [this](const std::string& branch)
		{
			adoPage = AdoPage::Merge;
			adoBranch = branch;
			prView = 2;
		});
		if (ImGui::GetCursorPosY() == before)
		{
			if (BeginFlatCard(theme, "##homeLanesEmpty"))
			{
				SectionTitle(theme, ICON_FA_CODE_PULL_REQUEST "  Pull requests");
				TextDisabledWrapped("Azure DevOps pull requests show here after a Refresh. To see how it works:");
				if (ChipButton(theme, ICON_FA_CIRCLE_INFO "  Try with recorded data"))
				{
					ShowAdoDemo(false);
					prView = 2;
				}
			}
			EndFlatCard();
		}
		ImGui::Spacing();
		std::vector<GridCard> cards;
		std::vector<std::string> names;
		for (const GitBranch& candidate : snapshot.local)
		{
			if (candidate.name == snapshot.base)
				continue;
			std::string meta = candidate.current ? "checked out" : "";
			if (const std::string story = adoViews.StoryLabel(candidate.name, 28); !story.empty())
				meta = story + (meta.empty() ? "" : " · " + meta);
			std::string text = candidate.when.empty() ? std::string() : "last commit " + candidate.when;
			if (candidate.ahead > 0 || candidate.behind > 0)
				text += (text.empty() ? "" : " · ") + std::to_string(candidate.ahead) + " ahead, " + std::to_string(candidate.behind) + " behind";
			cards.push_back({ candidate.name, meta, text, reviews.count(candidate.name) != 0 ? "reviewed: open it" : "click to review",
				candidate.current ? Token::Accent : Token::Border, {} });
			names.push_back(candidate.name);
		}
		if (!cards.empty())
		{
			SectionTitle(theme, "Branches");
			const int picked = CardGrid(theme, "##homeBranches", cards, 240.0f);
			if (picked >= 0)
			{
				Review(names[static_cast<std::size_t>(picked)]);
				prView = 2;
			}
		}
		ImGui::EndChild();
	}

	void GUI_RedSquirrelReviewPanel::DrawForMe(const RedSquirrelTheme& theme, const GitSnapshot& snapshot)
	{
		if (!ImGui::BeginChild("##prForMe", ImVec2(0.0f, 0.0f)))
		{
			ImGui::EndChild();
			return;
		}
		const std::string branch = snapshot.branch;
		if (branch.empty() || branch == snapshot.base)
		{
			TitleText(theme, "My PRs");
			TextDisabledWrapped("Check out your own branch: its packet (what changed, what to look at, who it reaches) is built here, with prompts to "
				"copy into Copilot or Claude.");
			ImGui::EndChild();
			return;
		}
		const auto found = reviews.find(branch);
		TitleText(theme, ("My PRs  ·  " + branch).c_str());
		TextDisabledWrapped("A curated packet about your change, built without a model. Pick a flow; its header and footer prompts wrap the packet when you copy it.");
		ImGui::Spacing();
		if (found == reviews.end())
		{
			if (building == branch)
				TextDisabledWrapped(ICON_FA_SPINNER "  Building the packet: diff, both sides, callers...");
			else if (ChipButton(theme, ICON_FA_BOX_OPEN "  Build my packet"))
				Review(branch);
			ImGui::EndChild();
			return;
		}
		static const char* const flowNames[] = { kFlows[0].name, kFlows[1].name, kFlows[2].name, kFlows[3].name };
		SegmentedControl(theme, "##packetFlow", flowNames, 4, &packetFlow);
		if (packetPromptsFor != packetFlow)
		{
			packetPromptsFor = packetFlow;
			const std::string key = "packet_prompt_" + std::to_string(packetFlow);
			const std::string savedHeader = RedSquirrelCapabilities::Setting(key + "_header");
			const std::string savedFooter = RedSquirrelCapabilities::Setting(key + "_footer");
			packetHeader = savedHeader.empty() ? kFlows[packetFlow].header : savedHeader;
			packetFooter = savedFooter.empty() ? kFlows[packetFlow].footer : savedFooter;
		}
		ImGui::Spacing();
		const float promptHeight = ImGui::GetTextLineHeight() * 3.2f;
		const std::string key = "packet_prompt_" + std::to_string(packetFlow);
		if (BeginFlatCard(theme, "##packetHeader"))
		{
			ImGui::TextColored(ToVec4(theme.Get(Token::Accent)), ICON_FA_ARROW_UP "  Header prompt");
			if (PromptBox("##header", packetHeader, promptHeight))
				RedSquirrelCapabilities::SetSetting(key + "_header", packetHeader);
		}
		EndFlatCard();
		ImGui::Spacing();
		for (int section = 0; section < 4; ++section)
		{
			ImGui::PushID(section);
			if (BeginFlatCard(theme, "##packetSection"))
			{
				ImGui::TextUnformatted(kSections[section]);
				ImGui::SameLine(ImGui::GetContentRegionMax().x - theme.metrics.Scaled(200.0f));
				if (ChipButton(theme, ICON_FA_COPY "  Copy to Copilot / Claude"))
					ImGui::SetClipboardText(PacketMarkdown(found->second, branch, section, true).c_str());
				if (ImGui::IsItemHovered())
					ImGui::SetTooltip("This section between the header and footer prompts, as Markdown");
				DrawMarkdown(theme, ParseMarkdown(PacketMarkdown(found->second, branch, section, false)), ImGui::GetContentRegionAvail().x, codeFont);
			}
			EndFlatCard();
			ImGui::Spacing();
			ImGui::PopID();
		}
		if (BeginFlatCard(theme, "##packetFooter"))
		{
			ImGui::TextColored(ToVec4(theme.Get(Token::Accent)), ICON_FA_ARROW_DOWN "  Footer prompt");
			if (PromptBox("##footer", packetFooter, promptHeight))
				RedSquirrelCapabilities::SetSetting(key + "_footer", packetFooter);
		}
		EndFlatCard();
		ImGui::Spacing();
		if (ChipButton(theme, ICON_FA_COPY "  Copy the whole packet to Copilot / Claude"))
			ImGui::SetClipboardText(PacketMarkdown(found->second, branch, -1, true).c_str());
		ImGui::SameLine();
		if (ChipButton(theme, ICON_FA_ROTATE_LEFT "  Reset prompts"))
		{
			RedSquirrelCapabilities::SetSetting(key + "_header", "");
			RedSquirrelCapabilities::SetSetting(key + "_footer", "");
			packetPromptsFor = -1;
		}
		ImGui::Dummy(ImVec2(0.0f, theme.metrics.Space(4)));
		ImGui::EndChild();
	}
}

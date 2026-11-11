#include "GUI_RedSquirrelReviewPanel.h"

#include <algorithm>
#include <ctime>
#include <set>

#include "GUI_RedSquirrelMarkdown.h"
#include "RedSquirrelMarkdown.h"
#include "GUI_RedSquirrelThemeRuntime.h"
#include "GUI_RedSquirrelWidgets.h"
#include "IconsFontAwesome7.h"
#include "RedSquirrelCapabilities.h"
#include "RedSquirrelPaths.h"
#include "RedSquirrelPrContext.h"
#include "RedSquirrelReportFiles.h"
#include "RedSquirrelUserData.h"
#include "imgui.h"

namespace redsquirrel
{
	namespace
	{
		std::string LocalTime(const char* format)
		{
			const std::time_t now = std::time(nullptr);
			std::tm local{};
#ifdef _WIN32
			localtime_s(&local, &now);
#else
			localtime_r(&now, &local);
#endif
			char text[32];
			std::strftime(text, sizeof(text), format, &local);
			return text;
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

	void GUI_RedSquirrelReviewPanel::DrawHome(const RedSquirrelTheme& theme, const GitSnapshot& snapshot)
	{
		if (!ImGui::BeginChild("##prHome", ImVec2(0.0f, 0.0f), ImGuiChildFlags_AlwaysUseWindowPadding))
		{
			ImGui::EndChild();
			return;
		}
		// The numbers first, each a way in; then two lists side by side: what waits for your review, and your own work.
		const std::vector<SessionSeed> seeds = adoViews.SessionSeeds();
		std::vector<const SessionSeed*> toReview;
		std::vector<const SessionSeed*> mine;
		std::set<std::string> withPr;
		for (const SessionSeed& seed : seeds)
		{
			if (seed.reviewer)
				toReview.push_back(&seed);
			if (seed.mine)
				mine.push_back(&seed);
			withPr.insert(seed.branch);
		}
		// Local branches with work on them and no pull request yet: the current one first.
		std::vector<const GitBranch*> ready;
		for (const GitBranch& local : snapshot.local)
			if (local.name != snapshot.base && withPr.count(local.name) == 0)
				ready.push_back(&local);
		std::stable_sort(ready.begin(), ready.end(), [](const GitBranch* left, const GitBranch* right) { return left->current && !right->current; });

		const float width = ImGui::GetContentRegionAvail().x;
		ImGui::Dummy(ImVec2(0.0f, theme.metrics.Space(1)));
		TitleText(theme, "Pull requests");
		{
			// Where the pull requests come from, at the right of the title: the recorded demo, the last sync (amber when
			// its last pass failed), or nothing yet.
			std::string syncError;
			const GUI_RedSquirrelAdoViews::Source from = adoViews.PullRequestSource(nullptr, &syncError);
			const std::string source = from == GUI_RedSquirrelAdoViews::Source::Demo ? "Recorded data"
				: from == GUI_RedSquirrelAdoViews::Source::Sync ? (syncError.empty() ? "Azure DevOps" : "Azure DevOps \xC2\xB7 last sync failed")
				: "Azure DevOps \xC2\xB7 offline";
			const Token tone = from == GUI_RedSquirrelAdoViews::Source::Demo ? Token::Info
				: from == GUI_RedSquirrelAdoViews::Source::Sync ? (syncError.empty() ? Token::Success : Token::Warning) : Token::TextMuted;
			const float chipWidth = ImGui::CalcTextSize(source.c_str()).x + theme.metrics.Scaled(34.0f);
			ImGui::SameLine((std::max)(ImGui::GetCursorPosX(), ImGui::GetWindowContentRegionMax().x - chipWidth));
			StatusChip(theme, source.c_str(), tone);
		}
		ImGui::Spacing();

		struct Tile { int value; const char* label; std::string note; Token tone; int view; };
		std::string mineNote;
		if (!mine.empty())
			mineNote = "!" + std::to_string(mine.front()->pullRequest) + " \xC2\xB7 " + mine.front()->title;
		std::string readyNote;
		if (!ready.empty())
			readyNote = ready.front()->name + (ready.front()->ahead > 0 ? " \xC2\xB7 " + std::to_string(ready.front()->ahead) + " commits ahead" : std::string());
		const Tile tiles[] = {
			{ static_cast<int>(toReview.size()), "Waiting for your review", toReview.empty() ? std::string("nothing waits") : std::string(), toReview.empty() ? Token::TextMuted : Token::Accent, 2 },
			{ static_cast<int>(mine.size()), "Yours, open", mineNote, Token::Text, 1 },
			{ static_cast<int>(ready.size()), "Branches ready to become a PR", readyNote, Token::Text, 0 },
			{ static_cast<int>(reviews.size()), "Reviews built", reviews.empty() ? std::string("none this session") : std::string(), Token::Info, 2 },
		};
		const float gap = theme.metrics.Space(3);
		const float tileWidth = (std::max)(1.0f, (width - gap * 3.0f) / 4.0f);
		const float big = RoleSize(theme, TextRole::Display);
		const float pad = theme.metrics.Scaled(16.0f);
		const float tileHeight = pad * 2.0f + ImGui::GetTextLineHeight() * 2.0f + big + theme.metrics.Scaled(10.0f);
		const float rounding = theme.metrics.Scaled(theme.metrics.radiusMedium);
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
			if (hovered)
				ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
			ImDrawList* list = ImGui::GetWindowDrawList();
			list->AddRectFilled(at, ImVec2(at.x + tileWidth, at.y + tileHeight), ToU32(theme.Get(hovered ? Token::Surface2 : Token::Surface1)), rounding);
			list->AddRect(at, ImVec2(at.x + tileWidth, at.y + tileHeight), ToU32(theme.Get(Token::Border)), rounding);
			const float right = at.x + tileWidth - pad;
			DrawFittedText(list, ImVec2(at.x + pad, at.y + pad), ImVec2(right, at.y + pad + ImGui::GetTextLineHeight()), tile.label, ToU32(theme.Get(Token::TextSecondary)));
			const std::string number = std::to_string(tile.value);
			const ImVec2 numberAt(at.x + pad, at.y + pad + ImGui::GetTextLineHeight() + theme.metrics.Scaled(6.0f));
			FittedStyle numberStyle;
			numberStyle.size = big;
			numberStyle.bold = true;
			DrawFittedText(list, numberAt, ImVec2(right, numberAt.y + big + 2.0f), number,
				ToU32(theme.Get(tile.value == 0 && tile.tone != Token::Text ? Token::TextMuted : tile.tone)), numberStyle);
			if (!tile.note.empty())
				DrawFittedText(list, ImVec2(at.x + pad, numberAt.y + big + theme.metrics.Scaled(4.0f)), ImVec2(right, at.y + tileHeight - 2.0f), tile.note,
					ToU32(theme.Get(Token::TextMuted)));
		}
		ImGui::Dummy(ImVec2(0.0f, theme.metrics.Space(2)));

		// A row of a list: a dot in its tone, the title and a muted line under it, the buttons at the right.
		const auto rowFrame = [&theme](Token dot, const std::string& title, const std::string& detail, float buttonsWidth) {
			const float rowWidth = (std::max)(1.0f, ImGui::GetContentRegionAvail().x);
			const float rowHeight = ImGui::GetTextLineHeight() * 2.0f + theme.metrics.Scaled(22.0f);
			const ImVec2 at = ImGui::GetCursorScreenPos();
			ImDrawList* list = ImGui::GetWindowDrawList();
			list->AddRectFilled(at, ImVec2(at.x + rowWidth, at.y + rowHeight), ToU32(theme.Get(Token::Surface0)), theme.metrics.Scaled(8.0f));
			list->AddRect(at, ImVec2(at.x + rowWidth, at.y + rowHeight), ToU32(theme.Get(Token::Border)), theme.metrics.Scaled(8.0f));
			const float pad = theme.metrics.Scaled(12.0f);
			list->AddCircleFilled(ImVec2(at.x + pad + 3.0f, at.y + rowHeight * 0.5f), theme.metrics.Scaled(4.0f), ToU32(theme.Get(dot)), 16);
			const float textX = at.x + pad * 2.0f + 4.0f;
			const float textRight = at.x + rowWidth - buttonsWidth - pad;
			const ImVec2 titleAt(textX, at.y + theme.metrics.Scaled(10.0f));
			FittedStyle titleStyle;
			titleStyle.bold = true;
			DrawFittedText(list, titleAt, ImVec2(textRight, titleAt.y + ImGui::GetTextLineHeight()), title, ToU32(theme.Get(Token::Text)), titleStyle);
			const float detailY = titleAt.y + ImGui::GetTextLineHeight() + theme.metrics.Scaled(2.0f);
			DrawFittedText(list, ImVec2(textX, detailY), ImVec2(textRight, detailY + ImGui::GetTextLineHeight()), detail, ToU32(theme.Get(Token::TextMuted)));
			// The buttons sit level with the row's middle, at its right edge.
			ImGui::SetCursorScreenPos(ImVec2(at.x + rowWidth - buttonsWidth - pad, at.y + (rowHeight - ImGui::GetFrameHeight()) * 0.5f));
			return (ImVec2(at.x, at.y + rowHeight));
		};
		// A button's real width: its shown words and the frame padding the style gives it.
		const auto buttonWidth = [](const char* label) {
			return (ImGui::CalcTextSize(label, nullptr, true).x + ImGui::GetStyle().FramePadding.x * 2.0f);
		};
		const auto endRow = [&theme](ImVec2 bottom) {
			ImGui::SetCursorScreenPos(ImVec2(bottom.x, bottom.y + theme.metrics.Space(2)));
			ImGui::Dummy(ImVec2(0.0f, 0.0f));
		};

		// A list's heading a little larger and heavier, its note muted at the right of the same line.
		const auto heading = [&theme](const char* title, const char* note) {
			const ImVec2 at = ImGui::GetCursorScreenPos();
			PushTextRole(theme, TextRole::Section);
			ImGui::TextUnformatted(title);
			ImGui::GetWindowDrawList()->AddText(nullptr, ImGui::GetFontSize(), ImVec2(at.x + 0.6f, at.y), ToU32(theme.Get(Token::Text)), title);
			PopTextRole();
			const float noteWidth = ImGui::CalcTextSize(note).x;
			if (ImGui::GetContentRegionAvail().x > ImGui::GetItemRectSize().x + noteWidth + theme.metrics.Space(4))
			{
				ImGui::SameLine(ImGui::GetWindowContentRegionMax().x - noteWidth);
				ImGui::AlignTextToFramePadding();
				ImGui::TextDisabled("%s", note);
			}
			ImGui::Dummy(ImVec2(0.0f, theme.metrics.Scaled(4.0f)));
		};
		const bool twoColumns = width > theme.metrics.Scaled(760.0f);
		const float columnWidth = (std::max)(1.0f, twoColumns ? (width - gap) * 0.5f : width);
		ImGui::BeginGroup();
		if (BeginFlatCard(theme, "##homeToReview", columnWidth))
		{
			heading("Reviews \xC2\xB7 to review", "each opens as a review");
			if (toReview.empty())
			{
				// Without the demo build there is no recorded data to offer, so point at the connection instead.
				TextDisabledWrapped(!seeds.empty() ? "Nothing waits for your review."
					: GUI_RedSquirrelAdoViews::DemoAvailable() ? "Azure DevOps pull requests show here after a Refresh. To see how it works:"
					: "Azure DevOps pull requests show here once Azure DevOps is connected and synced (Git \xE2\x80\xBA Overview \xE2\x80\xBA Connections).");
				if (seeds.empty() && GUI_RedSquirrelAdoViews::DemoAvailable() && ChipButton(theme, ICON_FA_CIRCLE_INFO "  Try with recorded data"))
				{
					ShowAdoDemo(false);
					prView = 2;
				}
				if (seeds.empty() && openGit)
				{
					if (GUI_RedSquirrelAdoViews::DemoAvailable())
						ImGui::SameLine();
					if (ChipButton(theme, ICON_FA_CODE_BRANCH "  Connections##prHomeConnections"))
						openGit(0);
				}
			}
			for (std::size_t index = 0; index < toReview.size() && index < 8; ++index)
			{
				const SessionSeed& seed = *toReview[index];
				ImGui::PushID(static_cast<int>(index));
				const std::string story = adoViews.StoryLabel(seed.branch, 40);
				const ImVec2 bottom = rowFrame(Token::Info, "!" + std::to_string(seed.pullRequest) + " \xC2\xB7 " + seed.title,
					seed.branch + (story.empty() ? std::string() : " \xC2\xB7 " + story), buttonWidth("Review"));
				if (index == 0)
				{
					ImGui::PushStyleColor(ImGuiCol_Button, ToVec4(theme.Get(Token::Accent)));
					ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ToVec4(Mix(theme.Get(Token::Accent), Rgba{ 1.0f, 1.0f, 1.0f, 1.0f }, 0.12f)));
					ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(1, 1, 1, 1));
				}
				if (ImGui::Button("Review##reviewSeed"))
				{
					adoPage = AdoPage::Merge;
					adoBranch = seed.branch;
					prView = 2;
				}
				if (index == 0)
					ImGui::PopStyleColor(3);
				endRow(bottom);
				ImGui::PopID();
			}
		}
		EndFlatCard();
		ImGui::EndGroup();
		if (twoColumns)
			ImGui::SameLine(0.0f, gap);
		ImGui::BeginGroup();
		if (BeginFlatCard(theme, "##homeMine", columnWidth))
		{
			heading("My PRs \xC2\xB7 my changes", "a curated packet for each");
			if (mine.empty() && ready.empty())
				TextDisabledWrapped(snapshot.repository ? "No pull request of yours, and no branch with work on it." : "Not a git clone: no branches to show.");
			for (std::size_t index = 0; index < mine.size() && index < 6; ++index)
			{
				const SessionSeed& seed = *mine[index];
				ImGui::PushID(static_cast<int>(index) + 100);
				const ImVec2 bottom = rowFrame(Token::Success, "!" + std::to_string(seed.pullRequest) + " \xC2\xB7 " + seed.title, seed.branch, buttonWidth("Open packet"));
				if (ImGui::Button("Open packet##minePacket"))
				{
					adoPage = AdoPage::Merge;
					adoBranch = seed.branch;
					prView = 2;
				}
				endRow(bottom);
				ImGui::PopID();
			}
			for (std::size_t index = 0; index < ready.size() && index < 6; ++index)
			{
				const GitBranch& branch = *ready[index];
				ImGui::PushID(static_cast<int>(index) + 200);
				std::string detail = branch.current ? "checked out" : "local";
				if (branch.ahead > 0)
					detail += " \xC2\xB7 " + std::to_string(branch.ahead) + " ahead";
				if (branch.behind > 0)
					detail += " \xC2\xB7 " + std::to_string(branch.behind) + " behind";
				if (!branch.when.empty())
					detail += " \xC2\xB7 " + branch.when;
				if (const std::string story = adoViews.StoryLabel(branch.name, 32); !story.empty())
					detail += " \xC2\xB7 " + story;
				detail += " \xC2\xB7 not a PR yet";
				const char* reviewLabel = reviews.count(branch.name) != 0 ? "Open review##selfReview" : "Self-review##selfReview";
				const float buttons = buttonWidth(reviewLabel) + (branch.current ? buttonWidth("Open my packet") + buttonWidth("Update branch")
					+ ImGui::GetStyle().ItemSpacing.x * 2.0f : 0.0f);
				const ImVec2 bottom = rowFrame(branch.current ? Token::Warning : Token::TextMuted, branch.name, detail, buttons);
				if (ImGui::Button(reviewLabel))
				{
					Review(branch.name);
					prView = 2;
				}
				if (branch.current)
				{
					ImGui::SameLine();
					if (ImGui::Button("Open my packet##myPacket"))
						prView = 1;
					// When master moved underneath (a squashed pull request): replay the branch onto it, in the Git place.
					ImGui::SameLine();
					if (ImGui::Button("Update branch##homeUpdate") && openGit)
						openGit(1);
				}
				endRow(bottom);
				ImGui::PopID();
			}
			if (ready.size() > 6)
				ImGui::TextDisabled("and %zu more branches", ready.size() - 6);
		}
		EndFlatCard();
		ImGui::EndGroup();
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
		static const char* const pages[] = { ICON_FA_BOX_OPEN "  Packet", ICON_FA_LIST_CHECK "  Checks" };
		int pickedPage = myPrPage;
		if (SegmentedControl(theme, "##myPrPage", pages, 2, &pickedPage, theme.metrics.Scaled(280.0f)) && pickedPage != myPrPage)
			ChooseVia(uiCall, "pr.view", { { "view", "mine" }, { "page", pickedPage == 1 ? "checks" : "packet" } }, [&] { myPrPage = pickedPage; });
		ImGui::Spacing();
		if (myPrPage == 1)
		{
			// The checks on the lines this change touched; the copy wraps what is left in the flow's prompts.
			TextDisabledWrapped("Copy wraps the findings in the prompts of the packet.");
			prChecks.Draw(theme, branch, found->second.report, &packetHeader, &packetFooter);
			ImGui::Dummy(ImVec2(0.0f, theme.metrics.Space(4)));
			ImGui::EndChild();
			return;
		}
		// Kept under Tests › Reports, where it opens again read-only and can be imported on another PC.
		if (ChipButton(theme, ICON_FA_FILE_EXPORT "  Export packet (JSON)"))
			ExportPacket(branch, snapshot.base, true);
		ImGui::SameLine();
		if (ChipButton(theme, ICON_FA_FILE_EXPORT "  Export packet (Markdown)"))
			ExportPacket(branch, snapshot.base, false);
		if (!exportNotice.empty())
			TextDisabledWrapped("%s", exportNotice.c_str());
		ImGui::Spacing();
		mineStudio.Draw(theme, branch, 0);
		ImGui::EndChild();
	}

	namespace
	{
		const char* const kSections[] = { "Summary", "Changed functions", "To look at", "Who it reaches" };

		// The four sections of a saved packet, from the built review (no index, so the export needs no wait).
		std::string SectionMarkdown(const Json& report, const std::string& branch, int section)
		{
			const Json files = report.value("files", Json::array());
			std::string text;
			if (section == 0)
			{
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
			else if (section == 1)
			{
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
			else if (section == 2)
			{
				const Json checks = report.value("checks", Json::array());
				for (const Json& check : checks)
					text += "- " + check.value("text", std::string()) + "\n";
				if (checks.empty())
					text += "Nothing the checks know of.\n";
				text += "\n";
			}
			else
			{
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
			return text;
		}
	}

	void GUI_RedSquirrelReviewPanel::ExportPacket(const std::string& branch, const std::string& base, bool asJson)
	{
		const std::filesystem::path folder = reportsFolder ? reportsFolder() : DefaultDataFolder() / "Reports" / "unnamed";
		const auto found = reviews.find(branch);
		if (found == reviews.end())
		{
			exportNotice = "The review of this branch is not built yet.";
			return;
		}
		// The saved packet keeps the review's four sections (readable without the index) under the prompts of the flow on show.
		const PrFlow& flow = mineStudio.Flow().name.empty() ? BuiltInPrFlows().front() : mineStudio.Flow();
		std::vector<std::pair<std::string, std::string>> sections;
		for (int section = 0; section < 4; ++section)
			sections.emplace_back(kSections[section], SectionMarkdown(found->second.report, branch, section));
		Json packet = PacketDocument(branch, base, flow.name, flow.header, sections, flow.footer, LocalTime("%Y-%m-%d %H:%M"));
		if (mineStudio.HasPacket())
		{
			const Json studioExport = mineStudio.ExportJson(branch, base, LocalTime("%Y-%m-%d %H:%M"));
			for (const char* key : { "depth", "contents", "notIncluded", "nameOnly" })
				if (studioExport.contains(key))
					packet[key] = studioExport[key];
			packet["version"] = 2;
		}
		const std::filesystem::path file = folder / ("packet-" + LocalTime("%Y%m%d-%H%M%S") + (asJson ? ".json" : ".md"));
		std::string writeError;
		if (WriteFileAtomic(file, asJson ? packet.dump(1) : PacketMarkdownText(packet), writeError, false))
		{
			exportNotice = "Saved " + ToUtf8(file);
			WriteReportIndex(folder, ToUtf8(folder.filename()));
		}
		else
			exportNotice = writeError;
	}

	void GUI_RedSquirrelReviewPanel::DrawPrWidgets(const RedSquirrelTheme& theme, const Json& report)
	{
		// Two small widgets above the review: the flow files this change edits, and the latest TestBench run for its commit.
		std::vector<std::pair<std::string, std::vector<FlowNodeChange>>> flowFiles;
		for (const Json& file : report.value("files", Json::array()))
		{
			const std::string path = file.value("path", std::string());
			const std::string patch = file.value("patch", std::string());
			if (IsFlowXml(path, patch))
				flowFiles.emplace_back(path, FlowNodeChanges(patch));
		}
		const float gap = theme.metrics.Scaled(10.0f);
		const float half = (ImGui::GetContentRegionAvail().x - gap) * 0.5f;
		if (BeginFlatCard(theme, "##prFlowChanges", half))
		{
			SectionTitle(theme, ICON_FA_DIAGRAM_PROJECT "  Flow files in this change");
			if (flowFiles.empty())
				TextDisabledWrapped("No flow XML file is changed.");
			for (const auto& [path, changes] : flowFiles)
			{
				int added = 0;
				int removed = 0;
				for (const FlowNodeChange& change : changes)
					(change.added ? added : removed) += 1;
				ImGui::TextUnformatted(path.c_str());
				TextDisabledWrapped("%d nodes added, %d removed", added, removed);
				for (const FlowNodeChange& change : changes)
				{
					const std::string kind = change.type.rfind("Node", 0) == 0 ? change.type.substr(4) : change.type;
					const std::string line = std::string(change.added ? "+ " : "- ") + kind + (change.name.empty() ? "" : "  " + change.name)
						+ (change.risky ? (kind == "Script" ? "  (runs a script)" : "  (runs a command)") : "");
					ImGui::TextColored(ToVec4(theme.Get(change.risky ? Token::Warning : change.added ? Token::Success : Token::TextMuted)), "%s", line.c_str());
				}
			}
		}
		EndFlatCard();
		ImGui::SameLine(0.0f, gap);
		if (BeginFlatCard(theme, "##prBenchRun", 0.0f))
		{
			SectionTitle(theme, ICON_FA_FLASK "  TestBench for this commit");
			const Json run = report.value("windowsCheck", Json());
			if (!run.is_object())
				TextDisabledWrapped("No TestBench run for commit %s yet (suite windows-check). It shows here once one has run.", report.value("head", std::string("this")).c_str());
			else
			{
				const std::string status = run.value("status", std::string("unknown"));
				ImGui::TextColored(ToVec4(theme.Get(status == "passed" ? Token::Success : Token::Error)), "%s", status.c_str());
				ImGui::SameLine();
				ImGui::TextDisabled("%s · commit %s", run.value("suite", std::string("windows-check")).c_str(), run.value("commit", std::string()).c_str());
				int failingShown = 0;
				for (const Json& test : run.value("tests", Json::array()))
					if (test.value("status", std::string()) != "passed" && failingShown++ < 5)
						TextDisabledWrapped("%s: %s", test.value("name", std::string()).c_str(), test.value("reason", test.value("status", std::string())).c_str());
			}
		}
		EndFlatCard();
		ImGui::Spacing();
	}
}

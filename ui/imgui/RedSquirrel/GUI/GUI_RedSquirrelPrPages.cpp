#include "GUI_RedSquirrelReviewPanel.h"

#include <algorithm>
#include <ctime>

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
			const Json shown = mineStudio.ExportJson(branch, base, LocalTime("%Y-%m-%d %H:%M"));
			for (const char* key : { "depth", "contents", "notIncluded", "nameOnly" })
				if (shown.contains(key))
					packet[key] = shown[key];
			packet["version"] = 2;
		}
		const std::filesystem::path file = folder / ("packet-" + LocalTime("%Y%m%d-%H%M%S") + (asJson ? ".json" : ".md"));
		std::string error;
		if (WriteFileAtomic(file, asJson ? packet.dump(1) : PacketMarkdownText(packet), error, false))
		{
			exportNotice = "Saved " + ToUtf8(file);
			WriteReportIndex(folder, ToUtf8(folder.filename()));
		}
		else
			exportNotice = error;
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
				int shown = 0;
				for (const Json& test : run.value("tests", Json::array()))
					if (test.value("status", std::string()) != "passed" && shown++ < 5)
						TextDisabledWrapped("%s: %s", test.value("name", std::string()).c_str(), test.value("reason", test.value("status", std::string())).c_str());
			}
		}
		EndFlatCard();
		ImGui::Spacing();
	}
}

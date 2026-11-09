#include "GUI_RedSquirrelReviewPanel.h"

#include <algorithm>
#include <ctime>
#include <set>
#include <fstream>
#include <sstream>

#include "GUI_RedSquirrelMarkdown.h"
#include "GUI_RedSquirrelReviewKit.h"
#include "GUI_RedSquirrelThemeRuntime.h"
#include "GUI_RedSquirrelWidgets.h"
#include "IconsFontAwesome7.h"
#include "RedSquirrelCapabilities.h"
#include "RedSquirrelNotes.h"
#include "RedSquirrelWorkState.h"
#include "imgui.h"

namespace redsquirrel
{
	namespace
	{
		std::string Now()
		{
			const std::time_t now = std::time(nullptr);
			std::tm parts{};
#ifdef _WIN32
			localtime_s(&parts, &now);
#else
			localtime_r(&now, &parts);
#endif
			char text[16];
			std::strftime(text, sizeof(text), "%H:%M", &parts);
			return text;
		}

		std::vector<std::string> Lines(const std::string& text)
		{
			std::vector<std::string> lines;
			std::istringstream stream(text);
			for (std::string line; std::getline(stream, line);)
				lines.push_back(line);
			return lines;
		}

		void PushCodeFont(ImFont* font)
		{
			if (font == nullptr)
				return;
#if IMGUI_VERSION_NUM >= 19200
			ImGui::PushFont(font, 0.0f);
#else
			ImGui::PushFont(font);
#endif
		}

		// The hunks of a file's diff that overlap lines first..last of the new file.
		std::string HunksFor(const std::string& patch, int first, int last)
		{
			std::string kept;
			bool keep = false;
			for (const std::string& line : Lines(patch))
			{
				if (line.rfind("@@", 0) == 0)
				{
					const std::size_t plus = line.find('+');
					int start = plus == std::string::npos ? 0 : std::atoi(line.c_str() + plus + 1);
					const std::size_t comma = line.find(',', plus);
					const std::size_t space = line.find(' ', plus);
					int count = comma != std::string::npos && comma < space ? std::atoi(line.c_str() + comma + 1) : 1;
					keep = start <= last && start + (std::max)(count, 1) - 1 >= first;
				}
				else if (line.rfind("diff --git", 0) == 0 || line.rfind("index ", 0) == 0 || line.rfind("---", 0) == 0 || line.rfind("+++", 0) == 0)
					continue;
				if (keep)
					kept += line + "\n";
			}
			return kept;
		}
	}

	GUI_RedSquirrelReviewPanel::GUI_RedSquirrelReviewPanel(RedSquirrelBridge& bridgeToUse) : bridge(bridgeToUse)
	{
	}

	void GUI_RedSquirrelReviewPanel::SetRepository(const std::string& repo)
	{
		if (repo == repoId)
			return;
		repoId = repo;
		reviews.clear();
		shown.clear();
		building.clear();
		lastBranch.clear();
		agentPages.clear();
	}

	GUI_RedSquirrelReviewPanel::Marks GUI_RedSquirrelReviewPanel::CurrentMarks() const
	{
		Marks marks;
		const auto found = reviews.find(shown);
		if (found == reviews.end())
			return marks;
		marks.branch = shown;
		if (found->second.report.contains("files"))
			for (const Json& file : found->second.report.at("files"))
			{
				marks.files.insert(file.value("path", std::string()));
				if (file.contains("functions"))
					for (const Json& function : file.at("functions"))
						marks.functions.insert(function.value("name", std::string()));
			}
		return marks;
	}

	void GUI_RedSquirrelReviewPanel::Review(const std::string& branch)
	{
		if (branch.empty() || repoId.empty())
			return;
		shown = branch;
		selectedFunction = 0;
		if (reviews.count(branch) == 0 && building != branch)
		{
			building = branch;
			error.clear();
			bridge.BuildReviewData(repoId, "", branch);
		}
	}

	void GUI_RedSquirrelReviewPanel::OnEvent(const Event& event)
	{
		if (event.type != EventType::ReviewData || event.ctxRepo != repoId)
			return;
		if (building == event.ctxStr)
			building.clear();
		if (!event.ok)
		{
			error = event.error;
			return;
		}
		reviews[event.ctxStr] = { event.payload, Now() };
		WorkState::Instance().Touch({ "review:" + event.ctxStr, "review", event.ctxStr, "branch review", 0 });
		parsed.erase(event.ctxStr);
	}

	std::string GUI_RedSquirrelReviewPanel::AgentPageId(const std::string& branch) const
	{
		if (const auto found = agentPages.find(branch); found != agentPages.end())
			return found->second;
		// An earlier import for this branch: the newest note that names it.
		const NoteStore notes = bridge.Notes(repoId);
		for (const NoteInfo& note : notes.List())
			if (note.kind == "imported" && (note.title.find(branch) != std::string::npos || notes.Read(note.id).find(branch) != std::string::npos))
				return note.id;
		return {};
	}

	void GUI_RedSquirrelReviewPanel::ImportPage(const std::string& branch)
	{
		const char* clipboard = ImGui::GetClipboardText();
		if (clipboard == nullptr || clipboard[0] == '\0')
		{
			error = "The clipboard is empty: copy the agent's page first, then Import page.";
			return;
		}
		std::string page = CleanImported(clipboard);
		if (page.find(branch) == std::string::npos)
			page += "\n\n<!-- review of " + branch + " -->\n";
		NoteStore notes = bridge.Notes(repoId);
		const std::string id = notes.Save("imported", page);
		if (id.empty())
		{
			error = "Could not save the page under " + ToUtf8(notes.Folder());
			return;
		}
		agentPages[branch] = id;
		parsed.erase(branch);
		error.clear();
		view = 2;
	}

	void GUI_RedSquirrelReviewPanel::Draw(const RedSquirrelTheme& theme, bool* open)
	{
		if (!ImGui::Begin(ICON_FA_CODE_PULL_REQUEST "  PR###RedSquirrel/PR", open))
		{
			ImGui::End();
			return;
		}
		if (repoId.empty())
		{
			ImGui::TextDisabled("Open a repository to review its branches.");
			ImGui::End();
			return;
		}
		// A switch of branch, in RedSquirrel or in Visual Studio, builds that branch's review when asked to.
		const GitSnapshot snapshot = bridge.Git().Snapshot();
		if (snapshot.repository && snapshot.branch != lastBranch)
		{
			const bool first = lastBranch.empty();
			lastBranch = snapshot.branch;
			if (snapshot.branch != snapshot.base && (first ? shown.empty() : true) && RedSquirrelCapabilities::Setting("review_on_switch") != "off")
				Review(snapshot.branch);
		}

		// A branch picked but not built yet (after a restart, or picked elsewhere): build it, so the review shows, not a blank.
		if (!shown.empty() && reviews.count(shown) == 0 && building.empty() && error.empty())
			Review(shown);

		// Two columns with room on both sides of the line between them, so nothing touches it or is cut by it.
		const float sideWidth = theme.metrics.Scaled(330.0f);
		ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(theme.metrics.Scaled(4.0f), theme.metrics.Scaled(4.0f)));
		if (ImGui::BeginChild("##prSide", ImVec2(sideWidth, 0.0f), ImGuiChildFlags_AlwaysUseWindowPadding))
			DrawSide(theme);
		ImGui::EndChild();
		ImGui::PopStyleVar();
		ImGui::SameLine(0.0f, theme.metrics.Scaled(14.0f));
		const ImVec2 lineTop = ImGui::GetCursorScreenPos();
		ImGui::GetWindowDrawList()->AddLine(ImVec2(lineTop.x - theme.metrics.Scaled(7.0f), lineTop.y),
			ImVec2(lineTop.x - theme.metrics.Scaled(7.0f), lineTop.y + ImGui::GetContentRegionAvail().y), ToU32(theme.Get(Token::Border)));
		ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(theme.metrics.Scaled(12.0f), theme.metrics.Scaled(4.0f)));
		const bool mainOpen = ImGui::BeginChild("##prMain", ImVec2(0.0f, 0.0f), ImGuiChildFlags_AlwaysUseWindowPadding);
		ImGui::PopStyleVar();
		if (mainOpen)
		{
			if (!error.empty())
				ImGui::TextColored(ToVec4(theme.Get(Token::Warning)), "%s", error.c_str());
			const auto found = reviews.find(shown);
			if (!building.empty() && building == shown)
				ImGui::TextDisabled(ICON_FA_SPINNER "  Reading %s: diff, both sides, callers...", building.c_str());
			else if (found == reviews.end())
			{
				// The PR panel's first view: what it does in two lines, the branches as cards to review with one click,
				// and the reviews already built.
				ImGui::Dummy(ImVec2(0.0f, theme.metrics.Space(4)));
				TitleText(theme, "Review a branch");
				ImGui::PushTextWrapPos(0.0f);
				ImGui::TextDisabled("RedSquirrel reads the diff against %s, both sides of each changed function and who calls it, then runs the checks. "
					"No model, nothing leaves this PC.", snapshot.base.empty() ? "the base branch" : snapshot.base.c_str());
				ImGui::PopTextWrapPos();
				ImGui::Dummy(ImVec2(0.0f, theme.metrics.Space(2)));
				std::vector<GridCard> branchCards;
				std::vector<std::string> branchNames;
				for (const GitBranch& candidate : snapshot.local)
				{
					if (candidate.name == snapshot.base)
						continue;
					std::string meta = candidate.current ? "checked out" : "";
					std::string text = candidate.when.empty() ? std::string() : "last commit " + candidate.when;
					if (candidate.ahead > 0 || candidate.behind > 0)
						text += (text.empty() ? "" : " · ") + std::to_string(candidate.ahead) + " ahead, " + std::to_string(candidate.behind) + " behind";
					branchCards.push_back({ candidate.name, meta, text, reviews.count(candidate.name) != 0 ? "reviewed: open it" : "click to review",
						candidate.current ? Token::Accent : Token::Border, {} });
					branchNames.push_back(candidate.name);
				}
				if (!branchCards.empty())
				{
					SectionTitle(theme, "Branches");
					const int picked = CardGrid(theme, "##branchCards", branchCards, 240.0f);
					if (picked >= 0)
						Review(branchNames[static_cast<std::size_t>(picked)]);
				}
				else
					ImGui::TextDisabled("Only %s here: make a branch to review it against %s.", snapshot.base.c_str(), snapshot.base.c_str());
				const std::vector<RecentItem> recentReviews = WorkState::Instance().Recent("review", 4);
				if (!recentReviews.empty())
				{
					ImGui::Dummy(ImVec2(0.0f, theme.metrics.Space(2)));
					SectionTitle(theme, "Reviewed lately");
					std::vector<GridCard> reviewCards;
					for (const RecentItem& item : recentReviews)
						reviewCards.push_back({ item.title, "review", item.detail, "", Token::Border, {} });
					const int picked = CardGrid(theme, "##reviewCards", reviewCards, 240.0f);
					if (picked >= 0)
						Review(recentReviews[static_cast<std::size_t>(picked)].title);
				}
			}
			else
			{
				const Json& report = found->second.report;
				// Header: the branch and its numbers, the views, then what to do with it.
				int added = 0;
				int removed = 0;
				for (const Json& file : report.value("files", Json::array()))
				{
					added += file.value("added", 0);
					removed += file.value("removed", 0);
				}
				TitleText(theme, shown.c_str());
				std::string numbers = "against " + report.value("base", std::string()) + " · " + std::to_string(report.value("commits", Json::array()).size()) +
					" commits · " + std::to_string(report.value("files", Json::array()).size()) + " files · +" + std::to_string(added) + " −" + std::to_string(removed);
				const int merges = report.value("merges", -1);
				numbers += merges == 1 ? " · merges cleanly" : merges == 0 ? " · conflicts with " + report.value("base", std::string()) : "";
				numbers += " · built " + found->second.when;
				ImGui::TextDisabled("%s", numbers.c_str());
				ImGui::Spacing();
				const std::string pageId = AgentPageId(shown);
				const char* views[] = { "Review", "Diff", pageId.empty() ? "Agent page (none yet)" : "Agent page" };
				SegmentedControl(theme, "##prView", views, 3, &view);
				ImGui::SameLine();
				const float actions = ImGui::CalcTextSize(ICON_FA_FILE_IMPORT "  Import page").x + ImGui::CalcTextSize("Copy for agent ≈ 999K").x +
					theme.metrics.Scaled(110.0f);
				ImGui::SameLine((std::max)(ImGui::GetCursorPosX(), ImGui::GetContentRegionMax().x - actions));
				if (ImGui::Button(ICON_FA_FILE_IMPORT "  Import page"))
					ImportPage(shown);
				if (ImGui::IsItemHovered())
					ImGui::SetTooltip("Copy the agent's answer, then click: it is kept as a note and opens as the Agent page.");
				ImGui::SameLine();
				const Json reportCopy = report;
				const std::string notes = NotesMarkdown(shown);
				AgentCopyButton(theme, "##prCopy", repoId + "/" + shown + "/" + found->second.when + "/" + std::to_string(std::hash<std::string>{}(notes)),
					[reportCopy, notes](bool full, bool askPage) {
						const char* key = full ? (askPage ? "brief_full_page" : "brief_full") : (askPage ? "brief_small_page" : "brief_small");
						std::string brief = reportCopy.value(key, std::string());
						if (!notes.empty())
						{
							// The reviewer's own notes go before the request for a page, so the agent reads them as part of the task.
							const std::size_t request = brief.find("## What to send back");
							brief.insert(request == std::string::npos ? brief.size() : request, notes + "\n");
						}
						return brief;
					}, ("review-" + shown).c_str());
				ImGui::Separator();
				if (ImGui::BeginChild("##prBody", ImVec2(0.0f, 0.0f), ImGuiChildFlags_None))
				{
					if (view == 0)
						DrawReview(theme, found->second);
					else if (view == 1)
					{
						std::string patch;
						for (const Json& file : report.value("files", Json::array()))
							patch += file.value("patch", std::string());
						DrawDiff(theme, patch, 0.0f);
					}
					else
						DrawAgentPage(theme, found->second);
				}
				ImGui::EndChild();
			}
		}
		ImGui::EndChild();
		ImGui::End();
	}

	void GUI_RedSquirrelReviewPanel::DrawSide(const RedSquirrelTheme& theme)
	{
		if (BeginFlatCard(theme, "##branches"))
		{
			const std::string picked = DrawBranchCard(theme, bridge.Git(), true);
			if (!picked.empty())
				Review(picked);
		}
		EndFlatCard();
		ImGui::Spacing();
		ImGui::TextDisabled("Reviews");
		if (reviews.empty() && building.empty())
			ImGui::TextDisabled("None yet this session.");
		for (const auto& [branch, data] : reviews)
		{
			ImGui::PushID(branch.c_str());
			const int checks = static_cast<int>(data.report.value("checks", Json::array()).size());
			const bool hasPage = !AgentPageId(branch).empty();
			// A row of two lines: the branch, then its state; padded so the highlight holds both.
			const float pad = theme.metrics.Scaled(6.0f);
			const float lineHeight = ImGui::GetTextLineHeight();
			const ImVec2 rowMin = ImGui::GetCursorScreenPos();
			if (ImGui::Selectable("##review", branch == shown, ImGuiSelectableFlags_None, ImVec2(0.0f, lineHeight * 2.0f + pad * 3.0f)))
			{
				shown = branch;
				selectedFunction = 0;
			}
			const std::string state = std::string(hasPage ? "Agent page" : "Offline") + " · " + std::to_string(checks) + " to look at · " + data.when;
			ImDrawList* drawList = ImGui::GetWindowDrawList();
			drawList->AddText(ImVec2(rowMin.x + pad * 1.5f, rowMin.y + pad), ToU32(theme.Get(Token::Text)), branch.c_str());
			drawList->AddText(ImVec2(rowMin.x + pad * 1.5f, rowMin.y + pad * 2.0f + lineHeight), ToU32(theme.Get(hasPage ? Token::Info : Token::TextMuted)), state.c_str());
			ImGui::PopID();
		}
		if (!building.empty() && reviews.count(building) == 0)
			ImGui::TextDisabled(ICON_FA_SPINNER "  %s", building.c_str());
	}

	void GUI_RedSquirrelReviewPanel::DrawReview(const RedSquirrelTheme& theme, const ReviewData& data)
	{
		const Json& report = data.report;
		const float total = ImGui::GetContentRegionAvail().x;
		const bool twoColumns = total > theme.metrics.Scaled(820.0f);
		const float leftWidth = twoColumns ? total * 0.48f : total;

		// The functions as one list, so a row can be selected for the right half.
		struct Changed
		{
			std::string name;
			std::string path;
			int start = 0;
			int end = 0;
			bool signature = false;
			const Json* callers = nullptr;
			const Json* file = nullptr;
		};
		std::vector<Changed> functions;
		std::set<std::string> changedPaths;
		static const Json none = Json::array();
		// References into the report itself: the rows below keep pointers to them.
		const Json& files = report.contains("files") ? report.at("files") : none;
		for (const Json& file : files)
		{
			changedPaths.insert(file.value("path", std::string()));
			for (const Json& function : file.contains("functions") ? file.at("functions") : none)
				functions.push_back({ function.value("name", std::string()), file.value("path", std::string()), function.value("start", 0),
					function.value("end", 0), function.value("signature_changed", false), function.contains("callers") ? &function.at("callers") : nullptr, &file });
		}
		selectedFunction = (std::min)(selectedFunction, (std::max)(0, static_cast<int>(functions.size()) - 1));

		if (ImGui::BeginChild("##reviewLeft", ImVec2(leftWidth, twoColumns ? 0.0f : ImGui::GetContentRegionAvail().y * 0.55f), ImGuiChildFlags_None))
		{
			ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + leftWidth - theme.metrics.Scaled(16.0f));
			const Json checks = report.value("checks", Json::array());
			if (BeginFlatCard(theme, "##checks"))
			{
				ImGui::TextUnformatted("To look at");
				ImGui::SameLine();
				ImGui::TextDisabled("found by checks, not by a model");
				if (checks.empty())
					ImGui::TextColored(ToVec4(theme.Get(Token::Success)), ICON_FA_CHECK "  Nothing the checks know of.");
				for (const Json& check : checks)
				{
					const std::string tone = check.value("tone", std::string());
					const Token color = tone == "watch" ? Token::Warning : tone == "thread" ? Token::Info : Token::TextMuted;
					ImGui::TextColored(ToVec4(theme.Get(color)), "%s", tone == "watch" ? ICON_FA_TRIANGLE_EXCLAMATION : tone == "thread" ? ICON_FA_SHUFFLE : ICON_FA_CIRCLE_INFO);
					ImGui::SameLine();
					DrawMarkdown(theme, ParseMarkdown(check.value("text", std::string())), ImGui::GetContentRegionAvail().x, codeFont);
				}
			}
			EndFlatCard();
			ImGui::Spacing();
			const Json commits = report.value("commits", Json::array());
			if (!commits.empty() && BeginFlatCard(theme, "##commits"))
			{
				ImGui::TextUnformatted("Commits");
				for (const Json& subject : commits)
					ImGui::TextColored(ToVec4(theme.Get(Token::TextSecondary)), "%s", subject.get<std::string>().c_str());
			}
			if (!commits.empty())
				EndFlatCard();
			ImGui::Spacing();
			if (BeginFlatCard(theme, "##functions"))
			{
				ImGui::TextUnformatted("Changed functions");
				if (functions.empty())
					ImGui::TextDisabled("No indexed function is touched (other files only, or the index is behind).");
				for (int index = 0; index < static_cast<int>(functions.size()); ++index)
				{
					const Changed& function = functions[static_cast<std::size_t>(index)];
					ImGui::PushID(index);
					PushCodeFont(codeFont);
					if (ImGui::Selectable(function.name.c_str(), index == selectedFunction))
						selectedFunction = index;
					if (codeFont != nullptr)
						ImGui::PopFont();
					const std::string detail = function.path + ":" + std::to_string(function.start) + (function.signature ? " · signature changed" : "");
					ImGui::TextDisabled("%s", detail.c_str());
					ImGui::PopID();
				}
			}
			EndFlatCard();
			ImGui::Spacing();
			DrawNoteBox(theme, "Your notes on this review", shown, "What you saw, what to ask the author; it goes with Copy for agent and stays with the branch.");
			ImGui::PopTextWrapPos();
		}
		ImGui::EndChild();
		if (twoColumns)
			ImGui::SameLine();
		if (functions.empty())
			return;
		if (ImGui::BeginChild("##reviewRight", ImVec2(0.0f, 0.0f), ImGuiChildFlags_None))
		{
			const Changed& function = functions[static_cast<std::size_t>(selectedFunction)];
			PushCodeFont(codeFont);
			ImGui::TextUnformatted(function.name.c_str());
			if (codeFont != nullptr)
				ImGui::PopFont();
			ImGui::TextDisabled("%s:%d", function.path.c_str(), function.start);
			ImGui::SameLine();
			if (Link(theme, "##openAtlas", "Open in Atlas") && openName)
				openName(function.name);
			const std::string hunks = HunksFor(function.file->value("patch", std::string()), function.start, function.end);
			DrawDiff(theme, hunks.empty() ? function.file->value("patch", std::string()) : hunks, theme.metrics.Scaled(260.0f));
			ImGui::Spacing();
			if (BeginFlatCard(theme, "##reaches"))
			{
				ImGui::TextUnformatted("From the Atlas: who this reaches");
				if (function.callers == nullptr || function.callers->empty())
					ImGui::TextDisabled("No callers outside the change in the index.");
				else
					for (const Json& caller : *function.callers)
					{
						ImGui::PushID(caller.value("name", std::string()).c_str());
						const std::string where = caller.value("path", std::string()) + ":" + std::to_string(caller.value("line", 0));
						if (Link(theme, "##caller", caller.value("name", std::string()).c_str(), codeFont) && openName)
							openName(caller.value("name", std::string()));
						ImGui::SameLine();
						const bool stale = function.signature && changedPaths.count(caller.value("path", std::string())) == 0;
						ImGui::TextColored(ToVec4(theme.Get(stale ? Token::Warning : Token::TextMuted)), "%s%s", where.c_str(),
							stale ? " · still the old signature?" : "");
						ImGui::PopID();
					}
				ImGui::TextDisabled("Callers from the index, outside the change.");
			}
			EndFlatCard();
			ImGui::Spacing();
			DrawNoteBox(theme, ("Your note on " + function.name.substr(function.name.rfind("::") == std::string::npos ? 0 : function.name.rfind("::") + 2)).c_str(),
				shown + "#" + function.name, "What to check or change in this function; it goes with Copy for agent.");
		}
		ImGui::EndChild();
		(void)data;
	}

	void GUI_RedSquirrelReviewPanel::DrawDiff(const RedSquirrelTheme& theme, const std::string& patch, float height)
	{
		if (ImGui::BeginChild("##diffText", ImVec2(0.0f, height), ImGuiChildFlags_Borders, ImGuiWindowFlags_HorizontalScrollbar))
		{
			PushCodeFont(codeFont);
			const Rgba ground = theme.Get(Token::Surface1);
			ImDrawList* drawList = ImGui::GetWindowDrawList();
			const std::vector<std::string> lines = Lines(patch);
			ImGuiListClipper clipper;
			clipper.Begin(static_cast<int>(lines.size()));
			while (clipper.Step())
				for (int index = clipper.DisplayStart; index < clipper.DisplayEnd; ++index)
				{
					const std::string& line = lines[static_cast<std::size_t>(index)];
					Token tone = Token::Text;
					bool band = false;
					if (line.rfind("+++", 0) == 0 || line.rfind("---", 0) == 0 || line.rfind("diff --git", 0) == 0 || line.rfind("index ", 0) == 0)
						tone = Token::TextMuted;
					else if (line.rfind("@@", 0) == 0)
						tone = Token::Info;
					else if (!line.empty() && line[0] == '+')
					{
						tone = Token::Success;
						band = true;
					}
					else if (!line.empty() && line[0] == '-')
					{
						tone = Token::Error;
						band = true;
					}
					if (band)
					{
						const ImVec2 start = ImGui::GetCursorScreenPos();
						drawList->AddRectFilled(start, ImVec2(start.x + ImGui::GetContentRegionAvail().x + ImGui::GetScrollMaxX() + 2000.0f, start.y + ImGui::GetTextLineHeight()),
							ToU32(Mix(ground, theme.Get(tone), 0.16f)));
					}
					ImGui::TextColored(ToVec4(theme.Get(tone)), "%s", line.empty() ? " " : line.c_str());
				}
			if (lines.empty())
				ImGui::TextDisabled("No diff.");
			if (codeFont != nullptr)
				ImGui::PopFont();
		}
		ImGui::EndChild();
	}

	void GUI_RedSquirrelReviewPanel::DrawAgentPage(const RedSquirrelTheme& theme, const ReviewData& data)
	{
		const std::string id = AgentPageId(shown);
		if (id.empty())
		{
			ImGui::Dummy(ImVec2(0.0f, theme.metrics.Space(3)));
			ImGui::TextUnformatted("No agent page for this branch yet.");
			ImGui::TextDisabled("1. Copy for agent (with \"Ask for an Atlas page back\" on) and paste it into Copilot, Claude or any agent.");
			ImGui::TextDisabled("2. Copy the page it answers with, then Import page. It is kept as a note and opens here and in the Atlas.");
			ImGui::Spacing();
			ImGui::TextDisabled("Meanwhile, the review RedSquirrel built:");
			ImGui::Spacing();
			auto& blocks = parsed[shown + "#offline"];
			if (blocks.empty())
				blocks = ParseMarkdown(data.report.value("page", std::string()));
			DrawMarkdown(theme, blocks, (std::min)(ImGui::GetContentRegionAvail().x, theme.metrics.Scaled(1000.0f)), codeFont);
			return;
		}
		auto& blocks = parsed[shown];
		if (blocks.empty())
			blocks = ParseMarkdown(bridge.Notes(repoId).Read(id));
		const float width = (std::min)(ImGui::GetContentRegionAvail().x, theme.metrics.Scaled(1000.0f));
		ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + width);
		const ScopedInlineCodeAction names([this](const std::string& name) { if (openName) openName(name); });
		DrawMarkdown(theme, blocks, width, codeFont);
		ImGui::PopTextWrapPos();
	}

	void GUI_RedSquirrelReviewPanel::LoadNotes()
	{
		if (notesLoadedFor == repoId)
			return;
		notesLoadedFor = repoId;
		reviewNotes.clear();
		std::ifstream file(bridge.Notes(repoId).Folder() / "review-notes.json", std::ios::binary);
		std::stringstream text;
		text << file.rdbuf();
		const Json saved = Json::parse(text.str(), nullptr, false);
		if (saved.is_object())
			for (const auto& [key, value] : saved.items())
				if (value.is_string())
					reviewNotes[key] = value.get<std::string>();
	}

	void GUI_RedSquirrelReviewPanel::SaveNotes()
	{
		Json saved = Json::object();
		for (const auto& [key, value] : reviewNotes)
			if (!value.empty())
				saved[key] = value;
		const std::filesystem::path folder = bridge.Notes(repoId).Folder();
		std::error_code error;
		std::filesystem::create_directories(folder, error);
		std::ofstream(folder / "review-notes.json", std::ios::binary) << saved.dump(1);
	}

	std::string GUI_RedSquirrelReviewPanel::NotesMarkdown(const std::string& branch)
	{
		LoadNotes();
		std::string text;
		if (const auto general = reviewNotes.find(branch); general != reviewNotes.end() && !general->second.empty())
			text += general->second + "\n\n";
		for (const auto& [key, value] : reviewNotes)
			if (key.rfind(branch + "#", 0) == 0 && !value.empty())
				text += "- `" + key.substr(branch.size() + 1) + "`: " + value + "\n";
		return (text.empty() ? std::string() : "## The reviewer's notes\n\n" + text);
	}

	void GUI_RedSquirrelReviewPanel::DrawNoteBox(const RedSquirrelTheme& theme, const char* title, const std::string& key, const char* hint)
	{
		LoadNotes();
		if (BeginFlatCard(theme, ("##note" + key).c_str()))
		{
			ImGui::TextUnformatted(title);
			std::string& text = reviewNotes[key];
			char buffer[4096];
			std::snprintf(buffer, sizeof(buffer), "%s", text.c_str());
			ImGui::PushStyleColor(ImGuiCol_FrameBg, ToVec4(theme.Get(Token::Surface0)));
			if (ImGui::InputTextMultiline("##text", buffer, sizeof(buffer), ImVec2(-1.0f, theme.metrics.Scaled(90.0f))))
			{
				text = buffer;
				SaveNotes();
			}
			ImGui::PopStyleColor();
			if (text.empty())
			{
				ImGui::PushTextWrapPos(0.0f);
				ImGui::PushStyleColor(ImGuiCol_Text, ToVec4(theme.Get(Token::TextMuted)));
				ImGui::TextWrapped("%s", hint);
				ImGui::PopStyleColor();
				ImGui::PopTextWrapPos();
			}
		}
		EndFlatCard();
	}
}

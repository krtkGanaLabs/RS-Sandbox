#include "GUI_RedSquirrelCodeViewer.h"

#include <algorithm>
#include <cstdlib>

#include "GUI_RedSquirrelMarkdown.h"
#include "RedSquirrelFunctionFlow.h"
#include "GUI_RedSquirrelReviewCards.h"
#include "GUI_RedSquirrelThemeRuntime.h"
#include "GUI_RedSquirrelWidgets.h"
#include "IconsFontAwesome7.h"

namespace redsquirrel
{
	namespace
	{
		std::string FileName(const std::string& relPath)
		{
			const size_t slash = relPath.rfind('/');
			return (slash == std::string::npos ? relPath : relPath.substr(slash + 1));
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

		void PopCodeFont(ImFont* font)
		{
			if (font != nullptr)
				ImGui::PopFont();
		}

		std::string LastPart(const std::string& name)
		{
			const size_t split = name.rfind("::");
			return (split == std::string::npos ? name : name.substr(split + 2));
		}

		std::string OwnerOf(const std::string& name)
		{
			const size_t split = name.rfind("::");
			return (split == std::string::npos ? std::string() : name.substr(0, split));
		}

		// The file as context rows of a single hunk, so the diff model converts the spans.
		std::vector<DiffRow> RowsFromView(const Json& view)
		{
			DiffHunkInput hunk;
			hunk.oldStart = 1;
			hunk.newStart = 1;
			const std::string text = view.value("text", "");
			size_t start = 0;
			while (start <= text.size())
			{
				size_t end = text.find('\n', start);
				if (end == std::string::npos)
					end = text.size();
				std::string line = text.substr(start, end - start);
				if (!line.empty() && line.back() == '\r')
					line.pop_back();
				hunk.lines.push_back(" " + line);
				start = end + 1;
			}
			if (hunk.lines.size() > 1 && hunk.lines.back() == " ")
				hunk.lines.pop_back();   // the newline at the end of the file
			for (const Json& line : view.value("spans", Json::array()))
			{
				auto& spans = hunk.spans.emplace_back();
				for (const Json& span : line)
					if (span.is_array() && span.size() == 3)
						spans.push_back({ span[0].get<int>(), span[1].get<int>(), span[2].get<std::string>() });
			}
			return RowsFromHunks({ hunk });
		}
	}

	GUI_RedSquirrelCodeViewer::GUI_RedSquirrelCodeViewer(RedSquirrelBridge& bridgeToUse, GUI_RedSquirrelChat& chatToUse)
		: bridge(bridgeToUse), chat(chatToUse)
	{
	}

	void GUI_RedSquirrelCodeViewer::SetRepository(const std::string& newRepoId)
	{
		if (newRepoId == repoId)
			return;
		repoId = newRepoId;
		tabs.clear();
	}

	void GUI_RedSquirrelCodeViewer::Open(const std::string& relPath, int line)
	{
		if (repoId.empty())
			return;
		auto tab = std::find_if(tabs.begin(), tabs.end(), [&](const CodeTab& open) { return open.relPath == relPath; });
		if (tab == tabs.end())
		{
			CodeTab fresh;
			fresh.relPath = relPath;
			tabs.push_back(std::move(fresh));
			tab = tabs.end() - 1;
			tab->view = line > 0 ? 1 : 0;   // a line to show opens the code; a file alone opens its summary
			bridge.ViewFile(repoId, relPath);
		}
		else if (line > 0)
			tab->view = 1;
		tab->scrollToLine = line;
		tab->highlightLine = line;
		selectRelPath = relPath;
		focusWindow = true;
	}

	void GUI_RedSquirrelCodeViewer::OnEvent(const Event& event)
	{
		if (event.type == EventType::CallerPaths && event.ctxRepo == repoId)
		{
			// Each path as one line of names; the steps it shares with the first path at its end read "…".
			const CallerPaths found = CallerPathsFromJson(event.payload);
			for (CodeTab& tab : tabs)
			{
				const auto entry = tab.entryOf.find(event.ctxStr);
				if (entry == tab.entryOf.end())
					continue;
				OutlineEntry& opened = tab.outline[entry->second];
				opened.pathsReady = true;
				opened.paths.clear();
				for (size_t index = 0; index < found.paths.size(); ++index)
				{
					const std::vector<std::string>& names = found.paths[index].names;
					size_t keep = names.size();
					if (index > 0)
					{
						const std::vector<std::string>& first = found.paths.front().names;
						size_t shared = 0;
						while (shared < names.size() && shared < first.size() && names[names.size() - 1 - shared] == first[first.size() - 1 - shared])
							++shared;
						if (shared >= 3)
							keep = names.size() - shared + 1;   // up to the first shared step, then "…", then the function
					}
					std::string line = found.paths[index].cut ? "… › " : "";
					for (size_t step = 0; step < names.size(); ++step)
					{
						if (step >= keep && step + 1 < names.size())
						{
							if (step == keep)
								line += "… › ";
							continue;
						}
						line += step + 1 == names.size() ? "**" + LastPart(names[step]) + "**" : "`" + names[step] + "` › ";
					}
					if (found.paths[index].test)
						line += "  *(test)*";
					opened.paths.push_back(ParseMarkdown(line));
				}
				opened.pathsNote = found.paths.empty() ? "Nothing in the index calls it: it is a starting point itself (main, a callback, a public API)."
					: found.more > 0 ? "and " + std::to_string(found.more) + " more paths" : "";
			}
			return;
		}
		if (event.type != EventType::ViewFile || event.ctxRepo != repoId)
			return;
		const auto tab = std::find_if(tabs.begin(), tabs.end(), [&](const CodeTab& open) { return open.relPath == event.ctxStr; });
		if (tab == tabs.end())
			return;   // closed while loading
		tab->loading = false;
		if (!event.ok)
		{
			tab->error = event.error;
			return;
		}
		tab->rows = RowsFromView(event.payload);
		tab->truncated = event.payload.value("truncated", false);
		tab->outline.clear();
		for (const Json& symbol : event.payload.value("outline", Json::array()))
		{
			OutlineEntry entry;
			entry.name = symbol.value("name", "");
			entry.kind = symbol.value("kind", "");
			entry.line = symbol.value("start_line", 0);
			entry.endLine = symbol.value("end_line", entry.line);
			entry.description = symbol.value("description", "");
			entry.source = symbol.value("source", "");
			entry.small = symbol.value("small", false);
			entry.blocks = ParseMarkdown(entry.description);
			tab->outline.push_back(std::move(entry));
		}
		tab->map = FileMapFromJson(event.payload.value("map", Json::object()));
		tab->entryOf.clear();
		for (size_t index = 0; index < tab->outline.size(); ++index)
		{
			const OutlineEntry& entry = tab->outline[index];
			const auto known = tab->entryOf.find(entry.name);
			if (known == tab->entryOf.end())
				tab->entryOf.emplace(entry.name, index);
			else if (entry.endLine - entry.line > tab->outline[known->second].endLine - tab->outline[known->second].line)
				known->second = index;   // the definition, not the declaration
		}
		tab->threads.clear();
		tab->picked = {};
		for (const Json& handOver : event.payload.value("threads", Json::array()))
		{
			const int line = handOver.value("line", 0);
			const std::string target = LastPart(handOver.value("target", ""));
			const std::string text = handOver.value("kind", "") == "wakes"
				? "Line " + std::to_string(line) + " wakes `" + target + "`, which runs on its own thread."
				: "Line " + std::to_string(line) + " hands `" + target + "` to another thread; it runs there, not on this one.";
			tab->threads.push_back({ line, ParseMarkdown(text) });
		}
	}

	void GUI_RedSquirrelCodeViewer::DrawTab(const RedSquirrelTheme& theme, CodeTab& tab)
	{
		const ImVec4 muted = ToVec4(theme.Get(Token::TextMuted));
		// The file, then what can be done with it, as plain labelled buttons.
		if (codeFont != nullptr)
		{
#if IMGUI_VERSION_NUM >= 19200
			ImGui::PushFont(codeFont, 0.0f);
#else
			ImGui::PushFont(codeFont);
#endif
		}
		ImGui::AlignTextToFramePadding();
		ImGui::TextUnformatted(tab.relPath.c_str());
		if (codeFont != nullptr)
			ImGui::PopFont();
		if (!tab.rows.empty())
		{
			ImGui::SameLine();
			ImGui::TextColored(muted, "%d lines", static_cast<int>(tab.rows.size()));
		}
		if (showInAtlas)
		{
			if (ImGui::Button(ICON_FA_MAP "  Show in Atlas"))
				showInAtlas(tab.relPath);
			ImGui::SameLine();
		}
		if (ImGui::Button(ICON_FA_COMMENTS "  Ask about this file"))
			chat.Prefill("Explain what " + tab.relPath + " does and how it fits in.");
		ImGui::SameLine();
		if (ImGui::Button(ICON_FA_THUMBTACK "  Pin to chat"))
			chat.PinFile(tab.relPath);
		if (ImGui::IsItemHovered())
			ImGui::SetTooltip("Give this file to the chat as context");
		ImGui::SameLine();
		if (ImGui::Button(ICON_FA_COPY "  Copy path"))
			ImGui::SetClipboardText(tab.relPath.c_str());
		ImGui::SameLine();
		static const char* const views[] = { "Summary", "Code" };
		SegmentedControl(theme, "##view", views, 2, &tab.view);
		if (tab.view == 1)
		{
			ImGui::SameLine();
			if (ImGui::Button(showOutline ? ICON_FA_LIST "  Hide the list" : ICON_FA_LIST "  In this file"))
				showOutline = !showOutline;
		}

		if (tab.loading)
		{
			ImGui::TextColored(muted, "Loading...");
			return;
		}
		if (!tab.error.empty())
		{
			ImGui::TextColored(ToVec4(theme.Get(Token::Error)), "%s", tab.error.c_str());
			return;
		}
		if (tab.truncated)
			ImGui::TextColored(ToVec4(theme.Get(Token::Warning)), "Only the first 2 MB are shown.");

		if (tab.view == 0)
		{
			DrawSummary(theme, tab);
			return;
		}
		const ImVec2 available = ImGui::GetContentRegionAvail();
		if (showOutline && !tab.outline.empty())
		{
			const float outlineWidth = (std::min)(theme.metrics.Scaled(240.0f), available.x * 0.35f);
			if (ImGui::BeginChild("##outline", ImVec2(outlineWidth, available.y)))
			{
				ImGui::TextColored(muted, "In this file");
				for (size_t index = 0; index < tab.outline.size(); ++index)
				{
					const OutlineEntry& symbol = tab.outline[index];
					ImGui::PushID(static_cast<int>(index));
					const char* icon = symbol.kind == "class" || symbol.kind == "struct" ? ICON_FA_CUBE : ICON_FA_CODE;
					if (NavRow(theme, "##symbol", icon, symbol.name.c_str(), std::to_string(symbol.line).c_str(),
						symbol.line == tab.highlightLine))
					{
						tab.scrollToLine = symbol.line;
						tab.highlightLine = symbol.line;
					}
					ImGui::PopID();
				}
				if (!tab.threads.empty())
				{
					ImGui::Dummy(ImVec2(0.0f, theme.metrics.Scaled(8.0f)));
					ImGui::TextColored(ToVec4(theme.Get(Token::Warning)), ICON_FA_SHUFFLE "  Threads");
					for (size_t index = 0; index < tab.threads.size(); ++index)
					{
						ImGui::PushID(static_cast<int>(1000 + index));
						DrawMarkdown(theme, tab.threads[index].blocks, ImGui::GetContentRegionAvail().x, codeFont);
						if (ImGui::IsItemClicked())
						{
							tab.scrollToLine = tab.threads[index].line;
							tab.highlightLine = tab.threads[index].line;
						}
						ImGui::PopID();
					}
				}
			}
			ImGui::EndChild();
			ImGui::SameLine();
		}
		ImGui::BeginGroup();
		DrawPicked(theme, tab);
		DrawCodeRows(theme, tab.rows, codeFont, ImGui::GetContentRegionAvail(), tab.scrollToLine, tab.highlightLine, &tab.picked);
		ImGui::EndGroup();
	}

	// The lines picked in the code, with what can be done with them, and any thread note that falls inside them.
	void GUI_RedSquirrelCodeViewer::DrawPicked(const RedSquirrelTheme& theme, CodeTab& tab)
	{
		const ImVec4 muted = ToVec4(theme.Get(Token::TextMuted));
		if (!tab.picked.Has())
		{
			ImGui::TextColored(muted, "Click a line, or drag over several, to ask about them.");
			return;
		}
		const std::string range = tab.picked.first == tab.picked.last ? "line " + std::to_string(tab.picked.first)
			: "lines " + std::to_string(tab.picked.first) + "-" + std::to_string(tab.picked.last);
		const auto pickedText = [&]
		{
			std::string text;
			for (const DiffRow& row : tab.rows)
				if (tab.picked.Contains(row.newLine))
					text += row.text + "\n";
			return text;
		};
		ImGui::AlignTextToFramePadding();
		ImGui::TextColored(muted, "%s", range.c_str());
		ImGui::SameLine();
		if (ImGui::Button((std::string(ICON_FA_COMMENTS "  Ask about ") + range).c_str()))
			chat.Prefill("About " + tab.relPath + " " + range + ":\n```cpp\n" + pickedText() + "```\n");
		ImGui::SameLine();
		if (ImGui::Button(ICON_FA_COPY "  Copy"))
			ImGui::SetClipboardText(pickedText().c_str());
		ImGui::SameLine();
		if (ImGui::Button(ICON_FA_XMARK "##clear"))
			tab.picked = {};
		if (ImGui::IsItemHovered())
			ImGui::SetTooltip("Clear the selection");
		for (const ThreadNote& note : tab.threads)
			if (tab.picked.Contains(note.line))
			{
				ImGui::PushStyleColor(ImGuiCol_Text, ToVec4(theme.Get(Token::Warning)));
				DrawMarkdown(theme, note.blocks, ImGui::GetContentRegionAvail().x, codeFont);
				ImGui::PopStyleColor();
			}
	}

	void GUI_RedSquirrelCodeViewer::EnsureBody(const CodeTab& tab, OutlineEntry& entry) const
	{
		if (entry.bodyReady)
			return;
		for (const DiffRow& row : tab.rows)
			if (row.newLine >= entry.line && row.newLine <= entry.endLine)
				entry.body.push_back(row);
		entry.bodyReady = true;
	}

	// The file as a picture: one row per job, who calls in on the left, the file's functions in the middle (orange: called
	// from other files), where it goes out on the right. A click on a function opens its row below.
	void GUI_RedSquirrelCodeViewer::DrawFileMap(const RedSquirrelTheme& theme, CodeTab& tab)
	{
		const ImVec4 muted = ToVec4(theme.Get(Token::TextMuted));
		const ImVec4 accent = ToVec4(theme.Get(Token::Accent));
		const float tagWidth = theme.metrics.Scaled(100.0f);
		const float inWidth = theme.metrics.Scaled(220.0f);
		const float gap = theme.metrics.Scaled(12.0f);
		ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, theme.metrics.Scaled(6.0f));
		ImGui::PushStyleVar(ImGuiStyleVar_FrameBorderSize, 1.0f);
		ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(theme.metrics.Scaled(9.0f), theme.metrics.Scaled(4.0f)));
		for (size_t jobIndex = 0; jobIndex < tab.map.jobs.size(); ++jobIndex)
		{
			const FileMapJob& job = tab.map.jobs[jobIndex];
			ImGui::PushID(static_cast<int>(jobIndex));
			if (jobIndex > 0)
				ImGui::Separator();
			const float left = ImGui::GetCursorPosX();
			ImGui::BeginGroup();
			PushCodeFont(codeFont);
			ImGui::TextUnformatted(job.name.c_str());
			PopCodeFont(codeFont);
			ImGui::TextColored(muted, "%d %s", job.functions, job.functions == 1 ? "function" : "functions");
			ImGui::EndGroup();

			ImGui::SameLine(left + tagWidth);
			ImGui::BeginGroup();
			const float inLeft = ImGui::GetCursorPosX();
			PushCodeFont(codeFont);
			for (const std::string& caller : job.callersIn)
			{
				const float width = ImGui::CalcTextSize(caller.c_str()).x;
				ImGui::SetCursorPosX(inLeft + (std::max)(0.0f, inWidth - width));
				ImGui::TextColored(muted, "%s", caller.c_str());
			}
			PopCodeFont(codeFont);
			if (job.moreCallers > 0)
			{
				const std::string more = "+ " + std::to_string(job.moreCallers) + " more";
				ImGui::SetCursorPosX(inLeft + inWidth - ImGui::CalcTextSize(more.c_str()).x);
				ImGui::TextColored(muted, "%s", more.c_str());
			}
			if (job.callersIn.empty() && job.moreCallers == 0)
			{
				const char* none = job.shared ? "used inside" : "nothing outside";
				ImGui::SetCursorPosX(inLeft + inWidth - ImGui::CalcTextSize(none).x);
				ImGui::TextColored(muted, "%s", none);
			}
			ImGui::EndGroup();

			ImGui::SameLine(left + tagWidth + inWidth + gap);
			for (size_t column = 0; column < job.columns.size(); ++column)
			{
				if (column > 0)
				{
					ImGui::SameLine();
					ImGui::TextColored(muted, "->");
					ImGui::SameLine();
				}
				ImGui::BeginGroup();
				for (size_t index = 0; index < job.columns[column].size(); ++index)
				{
					const FileMapBox& box = job.columns[column][index];
					ImGui::PushID(static_cast<int>(column * 100 + index));
					const bool more = box.name.empty() && !box.outside;
					ImGui::PushStyleColor(ImGuiCol_Button, box.outside || more ? ImVec4(0, 0, 0, 0) : ToVec4(theme.Get(Token::Surface2)));
					ImGui::PushStyleColor(ImGuiCol_Border, box.entry && !box.shownBefore ? accent : ToVec4(theme.Get(Token::Border)));
					ImGui::PushStyleColor(ImGuiCol_Text, box.outside || box.shownBefore || more ? muted : ToVec4(theme.Get(Token::Text)));
					PushCodeFont(codeFont);
					const bool clicked = ImGui::Button(box.label.c_str());
					PopCodeFont(codeFont);
					ImGui::PopStyleColor(3);
					if (clicked && !box.name.empty())
					{
						tab.expandName = box.name;
						tab.scrollToExpand = true;
					}
					if (ImGui::IsItemHovered())
						ImGui::SetTooltip("%s", box.outside ? "Called in another file" : box.shownBefore ? "Belongs to an earlier row; click to open it"
							: box.entry ? "Called from other files. Click to open it below" : box.name.empty() ? "Open the list below" : "Click to open it below");
					ImGui::PopID();
				}
				ImGui::EndGroup();
			}
			ImGui::PopID();
		}
		ImGui::PopStyleVar(3);
	}

	void GUI_RedSquirrelCodeViewer::DrawFlow(const RedSquirrelTheme& theme, CodeTab& tab, OutlineEntry& entry)
	{
		EnsureBody(tab, entry);
		if (!entry.flowReady)
		{
			std::string code;
			for (const DiffRow& row : entry.body)
				code += row.text + "\n";
			FunctionFlow flow = BuildFunctionFlow(code, entry.line);
			JoinRepeatedReturns(flow);
			entry.flowBranches = static_cast<int>(std::count_if(flow.steps.begin(), flow.steps.end(),
				[](const FlowStep& step) { return step.kind == "decision" || step.kind == "loop" || step.kind == "jump"; }));
			entry.flow = FigureOfFlow(flow);
			entry.flowReady = true;
		}
		if (entry.flowBranches == 0)
		{
			ImGui::TextDisabled("No branches or loops: it runs straight through.");
			int noScroll = 0;
			const float height = static_cast<float>((std::min)(static_cast<int>(entry.body.size()), 20)) * ImGui::GetTextLineHeightWithSpacing()
				+ theme.metrics.Scaled(12.0f);
			DrawCodeRows(theme, entry.body, codeFont, ImVec2(ImGui::GetContentRegionAvail().x, height), noScroll, 0);
			return;
		}
		ImGui::TextDisabled("Top to bottom; branches step right, dashed lines go back to a loop. Click a box to see its line.");
		float lowest = 0.0f;
		for (const GraphNode& node : entry.flow.nodes)
			lowest = (std::max)(lowest, node.y);
		const float height = (std::min)(theme.metrics.Scaled(520.0f), theme.metrics.Scaled(lowest * 0.75f + 160.0f));
		DrawGraphCanvas(theme, entry.flow, entry.flowCanvas, ImVec2(ImGui::GetContentRegionAvail().x, height), false);
		if (entry.flowCanvas.clicked >= 0 && entry.flowCanvas.clicked < static_cast<int>(entry.flow.nodes.size()))
		{
			const int line = std::atoi(entry.flow.nodes[static_cast<size_t>(entry.flowCanvas.clicked)].detail.c_str() + 5);   // "line N"
			tab.view = 1;
			tab.scrollToLine = line;
			tab.highlightLine = line;
		}
	}

	void GUI_RedSquirrelCodeViewer::DrawPaths(const RedSquirrelTheme& theme, CodeTab& tab, OutlineEntry& entry)
	{
		(void)tab;
		if (!entry.pathsAsked)
		{
			entry.pathsAsked = true;
			bridge.ReadCallerPaths(repoId, entry.name);
		}
		if (!entry.pathsReady)
		{
			ImGui::TextDisabled("Finding the ways in...");
			return;
		}
		ImGui::TextDisabled("From a function nothing calls (main, a test, a public API) down to this one. Click a name to open it.");
		for (size_t index = 0; index < entry.paths.size(); ++index)
		{
			ImGui::PushID(static_cast<int>(index));
			DrawMarkdown(theme, entry.paths[index], ImGui::GetContentRegionAvail().x, codeFont);
			ImGui::PopID();
		}
		if (!entry.pathsNote.empty())
			ImGui::TextDisabled("%s", entry.pathsNote.c_str());
	}

	void GUI_RedSquirrelCodeViewer::DrawFunctionRow(const RedSquirrelTheme& theme, CodeTab& tab, OutlineEntry& entry, const FileMapFunction& stats)
	{
		const ImVec4 muted = ToVec4(theme.Get(Token::TextMuted));
		const bool wanted = tab.expandName == entry.name;
		if (wanted)
			ImGui::SetNextItemOpen(true);
		PushCodeFont(codeFont);
		const bool open = ImGui::TreeNodeEx("##function", ImGuiTreeNodeFlags_SpanAvailWidth | ImGuiTreeNodeFlags_FramePadding, "%s",
			LastPart(entry.name).c_str());
		PopCodeFont(codeFont);
		if (wanted && tab.scrollToExpand)
		{
			ImGui::SetScrollHereY(0.1f);
			tab.scrollToExpand = false;
		}
		ImGui::SameLine();
		ImGui::TextColored(muted, "%d · %d %s · %d %s", entry.line, stats.callers, stats.callers == 1 ? "caller" : "callers", stats.calls,
			stats.calls == 1 ? "call" : "calls");
		const float indent = theme.metrics.Scaled(22.0f);
		if (entry.source == "comment")
		{
			ImGui::Indent(indent);
			ImGui::PushStyleColor(ImGuiCol_Text, muted);
			DrawMarkdown(theme, entry.blocks, ImGui::GetContentRegionAvail().x, codeFont);
			ImGui::PopStyleColor();
			ImGui::Unindent(indent);
		}
		if (!open)
			return;
		ImGui::Indent(indent);
		static const char* const views[] = { "Flow", "How you get here", "Code" };
		SegmentedControl(theme, "##functionView", views, 3, &entry.view);
		ImGui::SameLine();
		if (Link(theme, "##openCode", "Open in the code"))
		{
			tab.view = 1;
			tab.scrollToLine = entry.line;
			tab.highlightLine = entry.line;
		}
		if (entry.view == 0)
			DrawFlow(theme, tab, entry);
		else if (entry.view == 1)
			DrawPaths(theme, tab, entry);
		else
		{
			EnsureBody(tab, entry);
			int noScroll = 0;
			const float height = static_cast<float>((std::min)(static_cast<int>(entry.body.size()), 30)) * ImGui::GetTextLineHeightWithSpacing()
				+ theme.metrics.Scaled(12.0f);
			DrawCodeRows(theme, entry.body, codeFont, ImVec2(ImGui::GetContentRegionAvail().x, height), noScroll, 0);
		}
		ImGui::Unindent(indent);
		ImGui::TreePop();
	}

	// The file read as a picture first, then its functions grouped by the same jobs, each opening to its flowchart, the
	// ways to reach it, or its code.
	void GUI_RedSquirrelCodeViewer::DrawSummary(const RedSquirrelTheme& theme, CodeTab& tab)
	{
		const ImVec4 muted = ToVec4(theme.Get(Token::TextMuted));
		if (!ImGui::BeginChild("##summary", ImGui::GetContentRegionAvail()))
		{
			ImGui::EndChild();
			return;
		}
		if (tab.outline.empty())
		{
			ImGui::TextColored(muted, "Nothing of this file is in the index yet. Index the project, or switch to Code.");
			ImGui::EndChild();
			return;
		}
		ImGui::TextColored(muted, "%d functions · called from %d functions in %d other files", tab.map.functions, tab.map.callingFunctions,
			tab.map.callingFiles);

		if (!tab.map.jobs.empty())
		{
			if (BeginFlatCard(theme, "##fileMap"))
			{
				TitleText(theme, "How this file works");
				ImGui::TextColored(muted, "Each row is one job: functions that call each other. Orange border: called from other files. "
					"Grey text: goes out of the file, or belongs to an earlier row. Click a function to open it below.");
				ImGui::Spacing();
				if (ImGui::BeginChild("##lanes", ImVec2(0.0f, 0.0f), ImGuiChildFlags_AutoResizeY, ImGuiWindowFlags_HorizontalScrollbar))
					DrawFileMap(theme, tab);
				ImGui::EndChild();
			}
			EndFlatCard();
			ImGui::Spacing();
		}

		// Functions by job, in the picture's order; the few-line ones of each job fold into one row.
		std::vector<std::string> jobs;
		for (const FileMapJob& job : tab.map.jobs)
			jobs.push_back(job.name);
		jobs.push_back("other");
		int rowId = 0;
		for (const std::string& job : jobs)
		{
			std::vector<std::pair<OutlineEntry*, const FileMapFunction*>> rows;
			std::vector<std::pair<OutlineEntry*, const FileMapFunction*>> small;
			for (const FileMapFunction& stats : tab.map.byFunction)
			{
				if (stats.job != job)
					continue;
				const auto entry = tab.entryOf.find(stats.name);
				if (entry == tab.entryOf.end())
					continue;
				OutlineEntry& outline = tab.outline[entry->second];
				(outline.small ? small : rows).emplace_back(&outline, &stats);
			}
			if (rows.empty() && small.empty())
				continue;
			ImGui::Dummy(ImVec2(0.0f, theme.metrics.Scaled(4.0f)));
			SectionTitle(theme, (job + " · " + std::to_string(rows.size() + small.size())).c_str());
			for (const auto& [entry, stats] : rows)
			{
				ImGui::PushID(rowId++);
				DrawFunctionRow(theme, tab, *entry, *stats);
				ImGui::PopID();
			}
			if (!small.empty())
			{
				ImGui::PushID(rowId++);
				if (std::any_of(small.begin(), small.end(), [&](const auto& pair) { return pair.first->name == tab.expandName; }))
					ImGui::SetNextItemOpen(true);   // a small function clicked in the picture
				if (ImGui::TreeNodeEx("##small", ImGuiTreeNodeFlags_SpanAvailWidth | ImGuiTreeNodeFlags_FramePadding, "%d small functions",
					static_cast<int>(small.size())))
				{
					for (const auto& [entry, stats] : small)
					{
						ImGui::PushID(rowId++);
						DrawFunctionRow(theme, tab, *entry, *stats);
						ImGui::PopID();
					}
					ImGui::TreePop();
				}
				ImGui::PopID();
			}
		}

		// Types and data members, folded: the picture is about what runs.
		std::vector<OutlineEntry*> types;
		for (OutlineEntry& entry : tab.outline)
			if (entry.kind == "class" || entry.kind == "struct" || entry.kind == "field")
				types.push_back(&entry);
		if (!types.empty())
		{
			ImGui::Dummy(ImVec2(0.0f, theme.metrics.Scaled(4.0f)));
			if (ImGui::TreeNodeEx("##types", ImGuiTreeNodeFlags_SpanAvailWidth | ImGuiTreeNodeFlags_FramePadding, "Types and data · %d",
				static_cast<int>(types.size())))
			{
				for (OutlineEntry* entry : types)
				{
					ImGui::PushID(rowId++);
					if (entry->kind == "field")
						ImGui::Indent(theme.metrics.Scaled(16.0f));
					PushCodeFont(codeFont);
					ImGui::TextUnformatted(entry->kind == "field" ? LastPart(entry->name).c_str() : (entry->kind + " " + LastPart(entry->name)).c_str());
					PopCodeFont(codeFont);
					ImGui::SameLine();
					ImGui::PushStyleColor(ImGuiCol_Text, muted);
					DrawMarkdown(theme, entry->blocks, ImGui::GetContentRegionAvail().x, codeFont);
					ImGui::PopStyleColor();
					if (entry->kind == "field")
						ImGui::Unindent(theme.metrics.Scaled(16.0f));
					ImGui::PopID();
				}
				ImGui::TreePop();
			}
		}
		if (!tab.scrollToExpand)
			tab.expandName.clear();   // opened once; from now on the row keeps its own state
		ImGui::EndChild();
	}

	void GUI_RedSquirrelCodeViewer::Draw(const RedSquirrelTheme& theme)
	{
		if (focusWindow)
		{
			ImGui::SetNextWindowFocus();
			focusWindow = false;
		}
		if (!ImGui::Begin(ICON_FA_FILE_CODE "  Code###RedSquirrel/Code"))
		{
			ImGui::End();
			return;
		}
		if (tabs.empty())
			ImGui::TextColored(ToVec4(theme.Get(Token::TextMuted)), "Open a file from the Explorer, the atlas or a citation.");
		if (!tabs.empty() && ImGui::BeginTabBar("##codeTabs", ImGuiTabBarFlags_Reorderable | ImGuiTabBarFlags_AutoSelectNewTabs |
			ImGuiTabBarFlags_FittingPolicyScroll))
		{
			for (size_t index = 0; index < tabs.size();)
			{
				CodeTab& tab = tabs[index];
				bool open = true;
				const std::string label = FileName(tab.relPath) + "###" + tab.relPath;
				const ImGuiTabItemFlags flags = tab.relPath == selectRelPath ? ImGuiTabItemFlags_SetSelected : 0;
				if (ImGui::BeginTabItem(label.c_str(), &open, flags))
				{
					DrawTab(theme, tab);
					ImGui::EndTabItem();
				}
				if (ImGui::IsItemHovered())
					ImGui::SetTooltip("%s", tab.relPath.c_str());
				if (!open)
					tabs.erase(tabs.begin() + static_cast<std::ptrdiff_t>(index));
				else
					++index;
			}
			selectRelPath.clear();
			ImGui::EndTabBar();
		}
		ImGui::End();
	}
}

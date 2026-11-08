#include "GUI_RedSquirrelCodeViewer.h"

#include <algorithm>

#include "GUI_RedSquirrelMarkdown.h"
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

	// The file as its parts: each class as a heading, each function folded with its one line; opening a function shows
	// its code in place. Read top to bottom, it says what the file does without reading the file.
	void GUI_RedSquirrelCodeViewer::DrawSummary(const RedSquirrelTheme& theme, CodeTab& tab)
	{
		const ImVec4 muted = ToVec4(theme.Get(Token::TextMuted));
		if (!ImGui::BeginChild("##summary", ImGui::GetContentRegionAvail()))
		{
			ImGui::EndChild();
			return;
		}
		if (tab.outline.empty())
			ImGui::TextColored(muted, "Nothing of this file is in the index yet. Index the project, or switch to Code.");
		const float indent = theme.metrics.Scaled(22.0f);
		std::string currentClass;
		const auto description = [&](const OutlineEntry& entry)
		{
			// The author's words in the normal colour; lines made from the structure are muted, so the difference shows.
			ImGui::PushStyleColor(ImGuiCol_Text, entry.source == "comment" ? ToVec4(theme.Get(Token::Text)) : muted);
			DrawMarkdown(theme, entry.blocks, ImGui::GetContentRegionAvail().x, codeFont);
			ImGui::PopStyleColor();
			if (ImGui::IsItemHovered())
				ImGui::SetTooltip(entry.source == "comment" ? "The author's comment" : "Made from what the code calls and changes");
		};
		// Getters, setters and other few-line functions without a comment fold into one row per class.
		std::vector<const OutlineEntry*> small;
		const auto flushSmall = [&](size_t id)
		{
			if (small.empty())
				return;
			ImGui::PushID(static_cast<int>(100000 + id));
			if (ImGui::TreeNodeEx("##small", ImGuiTreeNodeFlags_SpanAvailWidth | ImGuiTreeNodeFlags_FramePadding, "%d small functions",
				static_cast<int>(small.size())))
			{
				for (const OutlineEntry* entry : small)
				{
					PushCodeFont(codeFont);
					ImGui::TextUnformatted(LastPart(entry->name).c_str());
					PopCodeFont(codeFont);
					ImGui::SameLine();
					description(*entry);
				}
				ImGui::TreePop();
			}
			ImGui::PopID();
			small.clear();
		};
		for (size_t index = 0; index < tab.outline.size(); ++index)
		{
			OutlineEntry& entry = tab.outline[index];
			ImGui::PushID(static_cast<int>(index));
			if (entry.kind == "class" || entry.kind == "struct")
			{
				flushSmall(index);
				currentClass = entry.name;
				ImGui::Dummy(ImVec2(0.0f, theme.metrics.Scaled(6.0f)));
				SectionTitle(theme, (entry.kind + " " + LastPart(entry.name)).c_str());
				description(entry);
				ImGui::PopID();
				continue;
			}
			const std::string shown = OwnerOf(entry.name) == currentClass || OwnerOf(entry.name).empty() ? LastPart(entry.name)
				: LastPart(OwnerOf(entry.name)) + "::" + LastPart(entry.name);
			if (entry.kind == "field")
			{
				ImGui::Indent(indent);
				PushCodeFont(codeFont);
				ImGui::TextUnformatted(shown.c_str());
				PopCodeFont(codeFont);
				ImGui::SameLine();
				description(entry);
				ImGui::Unindent(indent);
				ImGui::PopID();
				continue;
			}
			if (entry.small)
			{
				small.push_back(&entry);
				ImGui::PopID();
				continue;
			}
			PushCodeFont(codeFont);
			const bool open = ImGui::TreeNodeEx("##function", ImGuiTreeNodeFlags_SpanAvailWidth | ImGuiTreeNodeFlags_FramePadding, "%s", shown.c_str());
			PopCodeFont(codeFont);
			ImGui::SameLine();
			ImGui::TextColored(muted, "%d", entry.line);
			ImGui::Indent(indent);
			description(entry);
			if (open)
			{
				if (!entry.bodyReady)
				{
					for (const DiffRow& row : tab.rows)
						if (row.newLine >= entry.line && row.newLine <= entry.endLine)
							entry.body.push_back(row);
					entry.bodyReady = true;
				}
				const int shownLines = (std::min)(static_cast<int>(entry.body.size()), 30);
				const float height = static_cast<float>(shownLines) * ImGui::GetTextLineHeightWithSpacing() + theme.metrics.Scaled(12.0f);
				int noScroll = 0;
				DrawCodeRows(theme, entry.body, codeFont, ImVec2(ImGui::GetContentRegionAvail().x, height), noScroll, 0);
				if (Link(theme, "##open", "Open in the code"))
				{
					tab.view = 1;
					tab.scrollToLine = entry.line;
					tab.highlightLine = entry.line;
				}
				ImGui::TreePop();
			}
			ImGui::Unindent(indent);
			ImGui::PopID();
		}
		flushSmall(tab.outline.size());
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

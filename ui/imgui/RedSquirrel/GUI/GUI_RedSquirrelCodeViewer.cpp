#include "GUI_RedSquirrelCodeViewer.h"

#include <algorithm>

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
			bridge.ViewFile(repoId, relPath);
		}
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
			tab->outline.push_back({ symbol.value("name", ""), symbol.value("kind", ""), symbol.value("start_line", 0) });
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
		if (ImGui::Button(showOutline ? ICON_FA_LIST "  Hide the list" : ICON_FA_LIST "  In this file"))
			showOutline = !showOutline;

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
			}
			ImGui::EndChild();
			ImGui::SameLine();
		}
		DrawCodeRows(theme, tab.rows, codeFont, ImGui::GetContentRegionAvail(), tab.scrollToLine, tab.highlightLine);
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

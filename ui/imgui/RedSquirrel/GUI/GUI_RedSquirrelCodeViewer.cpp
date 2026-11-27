#include "GUI_RedSquirrelCodeViewer.h"
#include "RedSquirrelAtlasRules.h"
#include "GUI_RedSquirrelAgentCard.h"
#include "GUI_RedSquirrelAgentCopy.h"
#include "RedSquirrelAgentContext.h"
#include "GUI_RedSquirrelCodeOverlays.h"
#include "RedSquirrelFileKinds.h"
#include "RedSquirrelHtmlPage.h"
#include "RedSquirrelWorkState.h"

#include <algorithm>
#include <cfloat>
#include <cmath>
#include <cstdlib>

#include "GUI_RedSquirrelMarkdown.h"
#include "RedSquirrelFunctionFlow.h"
#include "GUI_RedSquirrelReviewCards.h"
#include "GUI_RedSquirrelThemeRuntime.h"
#include "GUI_RedSquirrelBlocks.h"
#include "GUI_RedSquirrelWidgets.h"
#include "IconsFontAwesome7.h"
#include "RedSquirrelCapabilities.h"
#include "GUI_RedSquirrelGreyed.h"
#include "RedSquirrelUiBackground.h"
#include "GUI_RedSquirrelReviewKit.h"
#include "RedSquirrelReviewBrief.h"

namespace redsquirrel
{
	namespace
	{
		std::string FileName(const std::string& relPath)
		{
			const size_t slash = relPath.rfind('/');
			return (slash == std::string::npos ? relPath : relPath.substr(slash + 1));
		}

		// The file with its folder, "src/llama.cpp", so two files of the same name tell apart.
		std::string ShortPath(const std::string& relPath)
		{
			const size_t slash = relPath.rfind('/');
			if (slash == std::string::npos || slash == 0)
				return relPath;
			const size_t before = relPath.rfind('/', slash - 1);
			return (before == std::string::npos ? relPath : relPath.substr(before + 1));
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
		agentPages.clear();
		agentPagesAsked.clear();
		tabs.clear();
	}

	CodeTab& GUI_RedSquirrelCodeViewer::TabFor(const std::string& relPath)
	{
		auto tab = std::find_if(tabs.begin(), tabs.end(), [&](const CodeTab& open) { return open.relPath == relPath; });
		if (tab != tabs.end())
			return *tab;
		CodeTab fresh;
		fresh.relPath = relPath;
		fresh.folder = IsRepositoryFolder(bridge.Session().Root(), relPath);   // drawn as a folder at once; the answer says for sure
		tabs.push_back(std::move(fresh));
		bridge.ViewFile(repoId, relPath);
		return tabs.back();
	}

	void GUI_RedSquirrelCodeViewer::ApplyPlace(CodeTab& tab, const std::string& place)
	{
		tab.appliedPlace = place;
		if (place.rfind("code:", 0) == 0)
		{
			tab.view = 1;
			tab.scrollToLine = std::atoi(place.c_str() + 5);
			tab.highlightLine = tab.scrollToLine;
			return;
		}
		tab.view = 0;
		for (OutlineEntry& entry : tab.outline)
			entry.open = false;   // the place says which function is open; back closes the one opened after it
		if (place.rfind("fn:", 0) == 0)
		{
			tab.expandName = place.substr(3);
			tab.scrollToExpand = true;
			tab.lastOpened = tab.expandName;
		}
	}

	void GUI_RedSquirrelCodeViewer::Go(CodeTab& tab, const std::string& place)
	{
		if (go)
			go(tab.relPath, place);   // the reader's tab moves there and keeps the way back
		else
			ApplyPlace(tab, place);
	}

	void GUI_RedSquirrelCodeViewer::DrawFile(const RedSquirrelTheme& theme, const std::string& relPath, const std::string& place)
	{
		if (repoId.empty())
			return;
		CodeTab& tab = TabFor(relPath);
		if (!tab.loading && tab.appliedPlace != place)
			ApplyPlace(tab, place);
		shownRelPath = relPath;
		ImGui::PushID(relPath.c_str());
		DrawTab(theme, tab);
		ImGui::PopID();
	}

	void GUI_RedSquirrelCodeViewer::Open(const std::string& relPath, int line)
	{
		if (repoId.empty())
			return;
		if (openElsewhere)
		{
			openElsewhere(relPath, line);   // every file opens in the reader
			return;
		}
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

	std::optional<CodePlace> GUI_RedSquirrelCodeViewer::CurrentPlace() const
	{
		const auto tab = std::find_if(tabs.begin(), tabs.end(), [&](const CodeTab& open) { return open.relPath == shownRelPath; });
		if (tab == tabs.end())
			return std::nullopt;
		return CodePlace{ tab->relPath, tab->view, tab->view == 1 ? tab->highlightLine : 0, tab->view == 0 ? tab->lastOpened : std::string() };
	}

	bool GUI_RedSquirrelCodeViewer::FolderShown() const
	{
		const auto tab = std::find_if(tabs.begin(), tabs.end(), [&](const CodeTab& open) { return open.relPath == shownRelPath; });
		return (tab != tabs.end() && tab->folder && !tab->loading);
	}

	void GUI_RedSquirrelCodeViewer::Restore(const CodePlace& place)
	{
		if (repoId.empty())
			return;
		auto tab = std::find_if(tabs.begin(), tabs.end(), [&](const CodeTab& open) { return open.relPath == place.relPath; });
		if (tab == tabs.end())
		{
			CodeTab fresh;
			fresh.relPath = place.relPath;
			tabs.push_back(std::move(fresh));
			tab = tabs.end() - 1;
			bridge.ViewFile(repoId, place.relPath);
		}
		tab->view = place.view;
		tab->highlightLine = place.line;
		tab->scrollToLine = place.line;
		tab->lastOpened = place.opened;
		if (!place.opened.empty())
		{
			tab->expandName = place.opened;
			tab->scrollToExpand = true;
		}
		selectRelPath = place.relPath;
		shownRelPath = place.relPath;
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
		// ctxInt: 0 the whole answer (a folder), 1 the code text read from the disk, 2 the summary read from the last saved index.
		const long long phase = event.ctxInt;
		if (phase == 2)
		{
			tab->detailPending = false;
			if (!event.ok)
				return;   // the code stays; only its summary is missing
			if (event.payload.value("skipped", false))
			{
				tab->detailSkipped = true;   // a newer file was opened first: asked again when this tab is shown
				return;
			}
			tab->detailSkipped = false;
			tab->appliedPlace = "\x01";   // the outline is new: apply the place again
		}
		else
		{
			tab->loading = false;
			tab->documentRead = false;
			if (tab->reloadPending)
			{
				// The file changed while it was being read: read it once more (the answer below may already be old).
				tab->reloadPending = false;
				tab->loading = true;
				bridge.ViewFile(repoId, tab->relPath);
			}
			tab->appliedPlace = "\x01";   // the outline is new: apply the place again
			if (!event.ok)
			{
				tab->error = event.error;
				return;
			}
			tab->error.clear();
			tab->folder = event.payload.contains("folder");
			if (tab->folder)
			{
				tab->folderSummary = FolderSummaryFromJson(event.payload["folder"]);
				return;
			}
			tab->rows = RowsFromView(event.payload);
			tab->truncated = event.payload.value("truncated", false);
			if (phase == 1)
			{
				tab->detailPending = true;   // the summary follows as the second answer
				return;
			}
		}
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
		tab->page = AtlasPageFromJson(event.payload.value("page", Json::object()));
		tab->usesReady = false;
		tab->jobsReady = false;
		tab->shownInFull.clear();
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
		if (tab.folder)
		{
			DrawFolder(theme, tab);
			return;
		}
		const ImVec4 muted = ToVec4(theme.Get(Token::TextMuted));
		// One toolbar under the Atlas's path: the views on the left, what can be done with the file on the right, all
		// the same height. The path itself is the Atlas's breadcrumb; the file's name heads the summary.
		static const char* const views[] = { "Summary", "Code" };
		static const char* const documentViews[] = { "Read", "Source" };
		int view = tab.view;
		if (SegmentedControl(theme, "##view", IsDocument(tab.relPath) ? documentViews : views, 2, &view) && view != tab.view)
			Go(tab, view == 1 ? "code:" + std::to_string(tab.highlightLine) : std::string());
		const float toolbarTop = ImGui::GetItemRectMin().y;
		const float toolbarHeight = ImGui::GetItemRectSize().y;
		// Buttons as tall as the views beside them.
		const float buttonPadY = (toolbarHeight - ImGui::GetFontSize()) * 0.5f;
		ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(theme.metrics.Space(3), buttonPadY));
		ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, theme.metrics.Scaled(8.0f));
		const auto placeOnRow = [&](float x)
		{
			ImGui::SameLine(x);
			ImGui::SetCursorScreenPos(ImVec2(ImGui::GetCursorScreenPos().x, toolbarTop));
		};
		if (tab.view == 1)
		{
			placeOnRow(0.0f);
			if (MotionButton(showOutline ? ICON_FA_LIST "  Hide the list" : ICON_FA_LIST "  In this file"))
				showOutline = !showOutline;
			if (ImGui::IsItemHovered())
				ImGui::SetTooltip("Show or hide the list of functions and classes of this file");
			if (overlays != nullptr)
			{
				placeOnRow(0.0f);
				if (MotionButton(overlays->Shown() ? ICON_FA_LAYER_GROUP "  Hide context##overlay" : ICON_FA_LAYER_GROUP "  Context##overlay"))
					overlays->Toggle();
				if (ImGui::IsItemHovered())
					ImGui::SetTooltip("Findings, callers, tests and the story beside the code, with marks in the gutter");
			}
		}
		if (ImGui::GetTime() - copiedAt < 3.0)
		{
			placeOnRow(0.0f);
			ImGui::AlignTextToFramePadding();
			TextColoredWrapped(ToVec4(theme.Get(Token::Success)), ICON_FA_CHECK "  Copied: paste it into your agent");
		}

		// The actions, right-aligned: measured first so the row ends at the panel's edge.
		const bool withAtlasButton = showInAtlas && !go;
		const FeatureState modelChat = RedSquirrelCapabilities::Check(Feature::Chat);   // shown always; greyed with the reason when off
		const bool withChat = true;
		const bool withHandoff = RedSquirrelCapabilities::Handoff();
		const ImGuiStyle& style = ImGui::GetStyle();
		const auto buttonWidth = [&](const char* label) { return (ImGui::CalcTextSize(label, nullptr, true).x + style.FramePadding.x * 2.0f); };
		const char* const atlasLabel = ICON_FA_MAP "  Show in Atlas";
		const char* const askLabel = ICON_FA_COMMENTS "  Ask about this file";
		const char* const pinLabel = ICON_FA_THUMBTACK "##pin";
		const char* const agentLabel = ICON_FA_LAYER_GROUP "##ctx";   // the card has its own row under the toolbar; only the context toggle stays here
		const char* const pathLabel = ICON_FA_LINK "##copyPath";
		float actionsWidth = buttonWidth(pathLabel);
		int actionCount = 1;
		if (withAtlasButton) { actionsWidth += buttonWidth(atlasLabel); ++actionCount; }
		if (withChat) { actionsWidth += buttonWidth(askLabel) + buttonWidth(pinLabel); actionCount += 2; }
		if (withHandoff) { actionsWidth += buttonWidth(agentLabel); ++actionCount; }
		actionsWidth += style.ItemSpacing.x * static_cast<float>(actionCount - 1);
		const float actionsX = ImGui::GetContentRegionMax().x - actionsWidth;
		placeOnRow((std::max)(actionsX, ImGui::GetItemRectMax().x - ImGui::GetWindowPos().x + style.ItemSpacing.x));
		if (withAtlasButton)
		{
			if (MotionButton(atlasLabel))
				showInAtlas(tab.relPath);
			placeOnRow(0.0f);
		}
		if (withChat)
		{
			BeginGreyed(modelChat);
			if (MotionButton(askLabel) && modelChat.allowed)
				chat.Prefill("Explain what " + tab.relPath + " does and how it fits in.");
			EndGreyed(modelChat);
			if (modelChat.allowed && ImGui::IsItemHovered())
				ImGui::SetTooltip("Put a question about this file in the chat box");
			placeOnRow(0.0f);
			BeginGreyed(modelChat);
			if (MotionButton(pinLabel) && modelChat.allowed)
				chat.PinFile(tab.relPath);
			EndGreyed(modelChat);
			if (modelChat.allowed && ImGui::IsItemHovered())
				ImGui::SetTooltip("Give this file to the chat as context");
			placeOnRow(0.0f);
		}
		if (withHandoff)
		{
			const std::string context = "File: " + tab.relPath + "\n\n" + FileStoryMarkdown(tab.map, tab.relPath);
			const std::string relPath = tab.relPath;
			placeOnRow(0.0f);
			ContextCardButton(theme, "##fileContext", "file:" + relPath, relPath, [context] { return context; });
			placeOnRow(0.0f);
		}
		if (MotionButton(pathLabel))
			ImGui::SetClipboardText(tab.relPath.c_str());
		if (ImGui::IsItemHovered())
			ImGui::SetTooltip("Copy the path: %s", tab.relPath.c_str());
		ImGui::PopStyleVar(2);
		ImGui::SetCursorScreenPos(ImVec2(ImGui::GetWindowPos().x + ImGui::GetCursorStartPos().x, toolbarTop + toolbarHeight + theme.metrics.Space(2)));
		ImGui::Dummy(ImVec2(0.0f, 0.0f));
		if (RedSquirrelCapabilities::Handoff())
		{
			// The one Agent card for the file: its Atlas page by agent_context; Large adds the code around it. The page to send back is asked for.
			const std::string relPath = tab.relPath;
			AgentCardOptions agentCard = AgentCardPage("code", "file|" + relPath + "|" + std::to_string(tab.rows.size()), [relPath] { return Json{ { "kind", "symbol" }, { "key", "file:" + relPath } }; });
			agentCard.layout = AgentCardLayout::Row;
			agentCard.subject = "file";
			agentCard.saveName = "file";
			agentCard.extras = AgentCopyExtras{ [relPath] { return PageRequest("the file `" + relPath + "`"); }, "file", nullptr };
			agentCard.prefill = [this](const std::string& question) { chat.Prefill(question); };
			AgentCard(theme, "##fileAgent", agentCard);
		}

		if (tab.loading)
		{
			WaitingSpec waiting;
			waiting.key = "codeFileWait";
			waiting.what = "Reading the file";
			waiting.lines = 5;
			waiting.retry = false;   // the index answers by itself; nothing here to start again
			WaitingBlock(theme, waiting);
			return;
		}
		if (tab.detailSkipped && !tab.detailPending)
		{
			tab.detailSkipped = false;
			tab.detailPending = true;
			bridge.ViewFile(repoId, tab.relPath);   // its summary was skipped for a newer file: read it now it is shown
		}
		if (!tab.error.empty())
		{
			TextColoredWrapped(ToVec4(theme.Get(Token::Error)), "%s", tab.error.c_str());
			TextColoredWrapped(muted, "Close this tab and open the file again from the tree, or check that it still exists in the repository.");
			return;
		}
		if (tab.truncated)
			TextColoredWrapped(ToVec4(theme.Get(Token::Warning)), "Only the first 2 MB are shown. Open the file in your editor to see the rest.");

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
				// The left list wears the body text role (one size smaller than before) with tighter rows.
				PushTextRole(theme, TextRole::Body);
				ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(ImGui::GetStyle().ItemSpacing.x, theme.metrics.Scaled(2.0f)));
				TextColoredWrapped(muted, "In this file");
				for (size_t index = 0; index < tab.outline.size(); ++index)
				{
					const OutlineEntry& symbol = tab.outline[index];
					ImGui::PushID(static_cast<int>(index));
					const char* icon = symbol.kind == "class" || symbol.kind == "struct" ? ICON_FA_CUBE : ICON_FA_CODE;
					// A method shows its own name, under its class: "load_backend", not "ggml_backend_registry::lo...".
					const std::size_t split = symbol.name.rfind("::");
					const std::string shown = split == std::string::npos ? symbol.name : "  " + symbol.name.substr(split + 2);
					if (NavRow(theme, "##symbol", icon, shown.c_str(), std::to_string(symbol.line).c_str(),
						symbol.line == tab.highlightLine))
						Go(tab, "code:" + std::to_string(symbol.line));
					if (split != std::string::npos && ImGui::IsItemHovered())
						ImGui::SetTooltip("%s", symbol.name.c_str());
					ImGui::PopID();
				}
				if (!tab.threads.empty())
				{
					ImGui::Dummy(ImVec2(0.0f, theme.metrics.Scaled(8.0f)));
					TextColoredWrapped(ToVec4(theme.Get(Token::Warning)), ICON_FA_SHUFFLE "  Threads");
					for (size_t index = 0; index < tab.threads.size(); ++index)
					{
						ImGui::PushID(static_cast<int>(1000 + index));
						DrawMarkdown(theme, tab.threads[index].blocks, ImGui::GetContentRegionAvail().x, codeFont);
						if (ImGui::IsItemClicked())
							Go(tab, "code:" + std::to_string(tab.threads[index].line));
						ImGui::PopID();
					}
				}
				ImGui::PopStyleVar();
				PopTextRole();
			}
			ImGui::EndChild();
			ImGui::SameLine();
		}
		// The code, and the context rail at its right when the overlays are on.
		const ImVec2 room = ImGui::GetContentRegionAvail();
		const float railWidth = overlays != nullptr ? overlays->RailWidth(theme, room.x) : 0.0f;
		const float gap = railWidth > 0.0f ? ImGui::GetStyle().ItemSpacing.x : 0.0f;
		if (ImGui::BeginChild("##codeColumn", ImVec2(room.x - railWidth - gap, room.y), ImGuiChildFlags_None, ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse))
		{
			if (tab.rows.empty())
			{
				EmptyState(theme, ICON_FA_FILE, "This file has no text to show: it is empty or not a text file. Pick another file from the tree.");
				ImGui::EndChild();
				return;
			}
			DrawPicked(theme, tab);
			DrawCodeRows(theme, tab.rows, codeFont, ImGui::GetContentRegionAvail(), tab.scrollToLine, tab.highlightLine, &tab.picked,
				overlays != nullptr ? &overlays->GutterMarks(tab.relPath) : nullptr);
		}
		ImGui::EndChild();
		if (railWidth > 0.0f)
		{
			ImGui::SameLine();
			const int line = tab.picked.Has() ? tab.picked.first : tab.highlightLine;
			overlays->DrawRail(theme, GUI_RedSquirrelCodeOverlays::View::Code, tab.relPath, SymbolAt(tab.relPath, line), line, ImVec2(railWidth, room.y),
				[this, &tab](int to) { Go(tab, "code:" + std::to_string(to)); });
		}
	}

	void GUI_RedSquirrelCodeViewer::Reload(const std::string& relPath)
	{
		if (repoId.empty())
			return;
		// The file's own tab, and the tabs of the folders it is in: their numbers may have changed with it.
		for (CodeTab& tab : tabs)
		{
			const bool folderOfIt = tab.folder && (tab.relPath.empty() || tab.relPath == "." || relPath.rfind(tab.relPath + "/", 0) == 0);
			if (tab.relPath != relPath && !folderOfIt)
				continue;
			if (tab.loading)
			{
				tab.reloadPending = true;   // asked again once the reading in flight has come back
				continue;
			}
			tab.reloadPending = false;
			// The old text stays on screen until the new arrives; the place (line, opened function) is applied again then.
			tab.scrollToLine = tab.highlightLine;
			bridge.ViewFile(repoId, tab.relPath);
		}
	}

	std::string GUI_RedSquirrelCodeViewer::SymbolAt(const std::string& relPath, int line) const
	{
		const auto tab = std::find_if(tabs.begin(), tabs.end(), [&](const CodeTab& open) { return open.relPath == relPath; });
		if (tab == tabs.end() || line <= 0)
			return {};
		// The innermost entry around the line: a method rather than its class.
		const OutlineEntry* best = nullptr;
		for (const OutlineEntry& entry : tab->outline)
			if (entry.line <= line && line <= (std::max)(entry.endLine, entry.line) && (best == nullptr || entry.line >= best->line))
				best = &entry;
		return (best == nullptr ? std::string() : best->name);
	}

	// The lines picked in the code, with what can be done with them, and any thread note that falls inside them.
	void GUI_RedSquirrelCodeViewer::DrawPicked(const RedSquirrelTheme& theme, CodeTab& tab)
	{
		const ImVec4 muted = ToVec4(theme.Get(Token::TextMuted));
		if (!tab.picked.Has())
		{
			TextColoredWrapped(muted, "Click a line, or drag over several, to copy them for an agent or ask about them.");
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
		TextColoredWrapped(muted, "%s", range.c_str());
		ImGui::SameLine();
		{
			const FeatureState askModel = RedSquirrelCapabilities::Check(Feature::Chat);
			BeginGreyed(askModel);
			if (MotionButton((std::string(ICON_FA_COMMENTS "  Ask about ") + range).c_str()) && askModel.allowed)
				chat.Prefill("About " + tab.relPath + " " + range + ":\n```cpp\n" + pickedText() + "```\n");
			EndGreyed(askModel);
			if (askModel.allowed && ImGui::IsItemHovered())
				ImGui::SetTooltip("Put the picked lines in the chat box with a question");
			ImGui::SameLine();
		}
		if (RedSquirrelCapabilities::Handoff())
			CopyToAgentButton(theme, "##selectionAgent", "selection|" + tab.relPath + "|" + std::to_string(tab.picked.first) + "|" + std::to_string(tab.picked.last),
				[path = tab.relPath, first = tab.picked.first, last = tab.picked.last]
				{ return Json{ { "kind", "selection" }, { "path", path }, { "first_line", first }, { "last_line", last } }; });
		ImGui::SameLine();
		if (MotionButton(ICON_FA_COPY "  Copy"))
			ImGui::SetClipboardText(pickedText().c_str());
		if (ImGui::IsItemHovered())
			ImGui::SetTooltip("Copy the picked lines as plain text");
		ImGui::SameLine();
		if (MotionButton(ICON_FA_XMARK "##clear"))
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
			TidyFlowchart(entry.flow);
			entry.flowReady = true;
		}
		if (entry.flowBranches == 0)
		{
			TextDisabledWrapped("No branches or loops: it runs straight through.");
			int noScroll = 0;
			const float height = static_cast<float>((std::min)(static_cast<int>(entry.body.size()), 20)) * ImGui::GetTextLineHeightWithSpacing()
				+ theme.metrics.Scaled(12.0f);
			DrawCodeRows(theme, entry.body, codeFont, ImVec2(ImGui::GetContentRegionAvail().x, height), noScroll, 0);
			return;
		}
		TextDisabledWrapped("Top to bottom; branches step right, dashed lines go back to a loop. Click a box to see its line.");
		float lowest = 0.0f;
		for (const GraphNode& node : entry.flow.nodes)
			lowest = (std::max)(lowest, node.y);
		const float height = (std::min)(theme.metrics.Scaled(520.0f), theme.metrics.Scaled(lowest * 0.75f + 160.0f));
		entry.flowCanvas.elbows = true;
		DrawGraphCanvas(theme, entry.flow, entry.flowCanvas, ImVec2(ImGui::GetContentRegionAvail().x, height), false);
		if (entry.flowCanvas.clicked >= 0 && entry.flowCanvas.clicked < static_cast<int>(entry.flow.nodes.size()))
		{
			const int line = std::atoi(entry.flow.nodes[static_cast<size_t>(entry.flowCanvas.clicked)].detail.c_str() + 5);   // "line N"
			Go(tab, "code:" + std::to_string(line));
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
			TextDisabledWrapped("Finding the ways in...");
			return;
		}
		TextDisabledWrapped("From a function nothing calls (main, a test, a public API) down to this one. Click a name to open it.");
		for (size_t index = 0; index < entry.paths.size(); ++index)
		{
			ImGui::PushID(static_cast<int>(index));
			DrawMarkdown(theme, entry.paths[index], ImGui::GetContentRegionAvail().x, codeFont);
			ImGui::PopID();
		}
		if (!entry.pathsNote.empty())
			TextDisabledWrapped("%s", entry.pathsNote.c_str());
	}

	namespace
	{
		// The text cut to a width with "..." at its end, never half a UTF-8 letter.
		std::string FitText(const std::string& text, float width)
		{
			if (ImGui::CalcTextSize(text.c_str()).x <= width)
				return text;
			std::string cut = text;
			while (!cut.empty() && ImGui::CalcTextSize((cut + "...").c_str()).x > width)
			{
				cut.pop_back();
				while (!cut.empty() && (static_cast<unsigned char>(cut.back()) & 0xC0) == 0x80)
					cut.pop_back();
				if (!cut.empty() && (static_cast<unsigned char>(cut.back()) & 0x80) != 0)
					cut.pop_back();
			}
			return (cut + "...");
		}
	}

	// "Who uses this file" or "What this file uses": a card of files, the path on the left and how it is used on the right.
	void GUI_RedSquirrelCodeViewer::DrawFileCard(const RedSquirrelTheme& theme, CodeTab& tab, const AtlasSection& section, float width)
	{
		constexpr size_t kShown = 5;
		const ImVec4 muted = ToVec4(theme.Get(Token::TextMuted));
		if (!BeginFlatCard(theme, ("##card" + section.id).c_str(), width))
		{
			EndFlatCard();
			return;
		}
		ImGui::TextUnformatted(section.title.c_str());
		if (!section.note.empty())
			TextColoredWrapped(muted, "%s", section.note.c_str());
		ImGui::Dummy(ImVec2(0.0f, theme.metrics.Scaled(4.0f)));
		const bool full = tab.shownInFull.count(section.id) > 0;
		const float rowHeight = ImGui::GetTextLineHeight() + theme.metrics.Scaled(8.0f);
		for (size_t index = 0; index < section.rows.size() && (full || index < kShown); ++index)
		{
			const AtlasRow& row = section.rows[index];
			ImGui::PushID(static_cast<int>(index));
			const ImVec2 origin = ImGui::GetCursorScreenPos();
			const float rowWidth = ImGui::GetContentRegionAvail().x;
			if (MotionSelectable("##file", false, 0, ImVec2(rowWidth, rowHeight)) && !row.name.empty())
			{
				if (go)
					go(row.name, "");   // like a link: this tab moves to that file, back returns here
				else
					Open(row.name);
			}
			ImDrawList* drawList = ImGui::GetWindowDrawList();
			const float textY = origin.y + (rowHeight - ImGui::GetTextLineHeight()) * 0.5f;
			// The detail ("46 calls · GetA, GetB, ...") at the right, at most a little over half the row and cut with
			// "..."; the path gets the rest. Both stay inside the card; the whole of each is in the tooltip.
			const float gap = theme.metrics.Scaled(12.0f);
			const std::string detail = FitText(row.detail, rowWidth * 0.55f);
			const float detailX = origin.x + rowWidth - ImGui::CalcTextSize(detail.c_str()).x;
			ImFont* font = codeFont != nullptr ? codeFont : ImGui::GetFont();
			PushCodeFont(codeFont);
			const std::string label = FitText(row.label, detailX - gap - origin.x);
			PopCodeFont(codeFont);
			drawList->PushClipRect(origin, ImVec2(detailX - gap, origin.y + rowHeight), true);
			DrawLoggedText(drawList, font, ImGui::GetFontSize(), ImVec2(origin.x, textY), ToU32(theme.Get(Token::Text)), label.c_str());
			drawList->PopClipRect();
			DrawLoggedText(drawList, ImVec2(detailX, textY), ToU32(theme.Get(row.tone == "thread" ? Token::Info : Token::TextMuted)), detail.c_str());
			if (ImGui::IsItemHovered())
				ImGui::SetTooltip("Open %s%s%s", row.name.c_str(), row.detail.empty() ? "" : "\n", row.detail.c_str());
			ImGui::PopID();
		}
		const int more = static_cast<int>(section.rows.size() > kShown ? section.rows.size() - kShown : 0) + section.hidden;
		if (!full && more > 0)
		{
			const std::string label = "Show all " + std::to_string(section.rows.size() + static_cast<size_t>(section.hidden)) + " files";
			if (Link(theme, ("##all" + section.id).c_str(), label.c_str()))
				tab.shownInFull.insert(section.id);
		}
		EndFlatCard();
	}

	// One function under "Inside": its name in code font, what it is for in muted text, a thin line under it. A click
	// opens it in place.
	void GUI_RedSquirrelCodeViewer::DrawInsideRow(const RedSquirrelTheme& theme, CodeTab& tab, const FileMapRow& row, OutlineEntry* entry)
	{
		const float padding = theme.metrics.Scaled(4.0f);
		const float indent = static_cast<float>(row.depth) * theme.metrics.Scaled(22.0f);
		const float rowHeight = ImGui::GetTextLineHeight() + theme.metrics.Scaled(16.0f);
		const ImVec2 origin = ImGui::GetCursorScreenPos();
		const float rowWidth = ImGui::GetContentRegionAvail().x;
		const bool wanted = entry != nullptr && tab.expandName == row.name;
		if (wanted)
		{
			entry->open = true;
			tab.lastOpened = entry->name;
		}
		const bool opened = entry != nullptr && entry->open;
		if (MotionSelectable("##inside", opened, ImGuiSelectableFlags_AllowOverlap, ImVec2(rowWidth, rowHeight)) && entry != nullptr)
		{
			if (!entry->open)
				Go(tab, "fn:" + entry->name);   // opening a function is a place: back closes it again
			else
			{
				entry->open = false;
				if (tab.lastOpened == entry->name)
					tab.lastOpened.clear();
			}
		}
		if (wanted && tab.scrollToExpand)
		{
			ImGui::SetScrollHereY(0.1f);
			tab.scrollToExpand = false;
		}
		if (ImGui::IsItemHovered())
			ImGui::SetTooltip("%s\n%d %s · %d %s · click to open its flowchart, the ways to reach it, or its code", row.name.c_str(), row.callers,
				row.callers == 1 ? "caller" : "callers", row.calls, row.calls == 1 ? "call" : "calls");

		ImDrawList* drawList = ImGui::GetWindowDrawList();
		ImFont* font = codeFont != nullptr ? codeFont : ImGui::GetFont();
		const float textY = origin.y + (rowHeight - ImGui::GetTextLineHeight()) * 0.5f;
		const std::string name = LastPart(row.name);
		const float nameX = origin.x + padding + indent;
		if (row.depth > 0)
			DrawLoggedText(drawList, ImVec2(nameX - theme.metrics.Scaled(16.0f), textY), ToU32(theme.Get(Token::TextMuted)), "-");
		DrawLoggedText(drawList, font, ImGui::GetFontSize(), ImVec2(nameX, textY), ToU32(theme.Get(Token::Text)), name.c_str());
		const float nameWidth = font->CalcTextSizeA(ImGui::GetFontSize(), FLT_MAX, 0.0f, name.c_str()).x;
		const float detailX = (std::max)(origin.x + padding + theme.metrics.Scaled(240.0f), nameX + nameWidth + theme.metrics.Scaled(16.0f));
		drawList->PushClipRect(ImVec2(detailX, origin.y), ImVec2(origin.x + rowWidth - padding, origin.y + rowHeight), true);
		DrawLoggedText(drawList, ImVec2(detailX, textY), ToU32(theme.Get(row.thread ? Token::Info : Token::TextMuted)), row.detail.c_str());
		drawList->PopClipRect();
		drawList->AddLine(ImVec2(origin.x, origin.y + rowHeight), ImVec2(origin.x + rowWidth, origin.y + rowHeight), ToU32(theme.Get(Token::Border)));

		if (opened)
		{
			ImGui::Dummy(ImVec2(0.0f, theme.metrics.Scaled(6.0f)));
			ImGui::Indent(padding + indent);
			DrawOpenedFunction(theme, tab, *entry);
			ImGui::Unindent(padding + indent);
			ImGui::Dummy(ImVec2(0.0f, theme.metrics.Scaled(8.0f)));
		}
	}

	void GUI_RedSquirrelCodeViewer::DrawOpenedFunction(const RedSquirrelTheme& theme, CodeTab& tab, OutlineEntry& entry)
	{
		static const char* const views[] = { "Flow", "How you get here", "Code" };
		SegmentedControl(theme, "##functionView", views, 3, &entry.view);
		ImGui::SameLine();
		ImGui::AlignTextToFramePadding();
		if (Link(theme, "##openCode", "Open in the code"))
			Go(tab, "code:" + std::to_string(entry.line));
		ImGui::SameLine();
		const std::string question = "Explain what " + entry.name + " in " + tab.relPath + " does, who calls it and what can go wrong.";
		{
			const FeatureState askModel = RedSquirrelCapabilities::Check(Feature::Chat);
			BeginGreyed(askModel);
			if (Link(theme, "##ask", "Ask about it") && askModel.allowed)
				chat.Prefill(question);
			EndGreyed(askModel);
			ImGui::SameLine();
		}
		if (RedSquirrelCapabilities::Handoff() && Link(theme, "##copyForAgent", "Copy to agent"))
		{
			std::string context = entry.name + " in " + tab.relPath + ", lines " + std::to_string(entry.line) + "-" + std::to_string(entry.endLine) + "\n";
			if (!entry.description.empty())
				context += "What it does: " + entry.description + "\n";
			if (!entry.paths.empty())
			{
				context += "\nHow you get here:\n";
				for (const std::vector<MarkdownBlock>& path : entry.paths)
					context += "  " + PlainText(path) + "\n";
			}
			context += "\n```cpp\n";
			for (const DiffRow& row : tab.rows)
				if (row.newLine >= entry.line && row.newLine <= entry.endLine)
					context += row.text + "\n";
			context += "```\n";
			ImGui::SetClipboardText(AgentHandoff(question, context).c_str());
			copiedAt = ImGui::GetTime();
		}
		if (RedSquirrelCapabilities::Handoff() && ImGui::GetTime() - copiedAt < 3.0)
		{
			ImGui::SameLine();
			TextColoredWrapped(ToVec4(theme.Get(Token::Success)), "Copied");
		}
		ImGui::Spacing();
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
			DrawCodeRows(theme, entry.body, codeFont, ImVec2(ImGui::GetContentRegionAvail().x - theme.metrics.Scaled(18.0f), height), noScroll, 0);
		}
	}

	// What "Copy to agent" puts on the clipboard: the question and the context RedSquirrel read from the code,
	// ready to paste into any agent or a colleague. Nothing is sent from here; the person carries it over.
	std::string AgentHandoff(const std::string& question, const std::string& context)
	{
		AgentHandoffInput input;
		input.heading = "Context from RedSquirrel";
		input.task = question;
		input.items.push_back({ "The code, read from the index", context });
		return AgentHandoffMarkdown(input);
	}

	std::string PlainText(const std::vector<MarkdownBlock>& blocks)
	{
		std::string text;
		for (const MarkdownBlock& block : blocks)
			for (const InlineRun& run : block.runs)
				text += run.text;
		return text;
	}

	bool IsDocument(const std::string& relPath)
	{
		const FileViewer viewer = DetectFileKind(relPath).viewer;
		return (viewer == FileViewer::Markdown || viewer == FileViewer::Html);
	}

	// The file the way board 2 of the design reads it: what it is, who uses it and what it uses, then what is inside by
	// role, the main work first in reading order. Each function opens in place to its flowchart, its callers or its code.
	void GUI_RedSquirrelCodeViewer::DrawSummary(const RedSquirrelTheme& theme, CodeTab& tab)
	{
		const ImVec4 muted = ToVec4(theme.Get(Token::TextMuted));
		ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(theme.metrics.Scaled(24.0f), theme.metrics.Scaled(20.0f)));
		const bool visible = ImGui::BeginChild("##summary", ImGui::GetContentRegionAvail(), ImGuiChildFlags_AlwaysUseWindowPadding);
		ImGui::PopStyleVar();
		if (!visible)
		{
			ImGui::EndChild();
			return;
		}
		if (IsDocument(tab.relPath))
		{
			// A Markdown file reads as a page: headings, lists, tables and code, links keep their words.
			if (!tab.documentRead && !tab.loading)
			{
				std::string text;
				for (const DiffRow& row : tab.rows)
					text += row.text + "\n";
				// An HTML file is read through the rs-html schema and drawn as cards; what it does not allow is left out.
				if (DetectFileKind(tab.relPath).viewer == FileViewer::Html)
				{
					const CleanedHtml cleaned = CleanHtml(text);
					tab.htmlCards = HtmlToCards(cleaned.html);
					tab.htmlRemoved = cleaned.removed;
				}
				else
					tab.document = ParseMarkdown(text);
				tab.documentRead = true;
			}
			const float pageWidth = (std::min)(ImGui::GetContentRegionAvail().x, theme.metrics.Scaled(900.0f));
			ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + pageWidth);
			if (DetectFileKind(tab.relPath).viewer == FileViewer::Html)
			{
				TextColoredWrapped(muted, "%s", tab.htmlRemoved.empty() ? ICON_FA_CODE "  HTML, shown through the rs-html schema"
					: (std::string(ICON_FA_CODE "  HTML, shown through the rs-html schema; left out: ") + std::to_string(tab.htmlRemoved.size()) + " kinds (Code shows all of it)").c_str());
				DrawHtmlCards(theme, tab.htmlCards, pageWidth, codeFont);
			}
			else
				DrawMarkdown(theme, tab.document, pageWidth, codeFont);
			ImGui::PopTextWrapPos();
			ImGui::EndChild();
			return;
		}
		if (tab.outline.empty() && tab.map.groups.empty())
		{
			TextColoredWrapped(muted, "Nothing of this file is in the index yet. Index the project, or switch to Code.");
			ImGui::EndChild();
			return;
		}
		const float width = (std::min)(ImGui::GetContentRegionAvail().x, theme.metrics.Scaled(1180.0f));
		ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + width);

		// What it is.
		PushCodeFont(codeFont);
		TitleText(theme, FileName(tab.relPath).c_str());
		PopCodeFont(codeFont);
		std::string subtitle = tab.page.subtitle;
		if (tab.map.callingFiles > 0)
			subtitle += (subtitle.empty() ? "" : " · ") + std::string("called from ") + std::to_string(tab.map.callingFiles) + " other files";
		TextColoredWrapped(muted, "%s", subtitle.c_str());
		// In a few lines: what the file is for, then at most five short points. The lists wait behind "Show all".
		const FileDigest digest = BuildFileDigest(tab.map, tab.page);
		ImGui::Dummy(ImVec2(0.0f, theme.metrics.Scaled(4.0f)));
		const bool led = writtenLead && writtenLead(theme, tab.relPath);
		if (!digest.purpose.empty())
		{
			ImGui::PushStyleColor(ImGuiCol_Text, ToVec4(theme.Get(Token::Text)));
			ImGui::TextWrapped("%s", digest.purpose.c_str());
			ImGui::PopStyleColor();
			if (!tab.map.headline.empty())
				TextColoredWrapped(muted, ICON_FA_QUOTE_LEFT "  From the file's opening comment");
		}
		if (!digest.points.empty())
		{
			ImGui::Dummy(ImVec2(0.0f, theme.metrics.Scaled(6.0f)));
			std::string bullets;
			for (const std::string& point : digest.points)
				bullets += "- " + point + "\n";
			const ScopedInlineCodeAction names([this, &tab](const std::string& name) { Go(tab, "fn:" + name); });
			DrawMarkdown(theme, ParseMarkdown(bullets), width, codeFont);
		}
		if (tab.map.headline.empty() && !led)
		{
			if (digest.purpose.empty() && digest.points.empty() && !tab.page.sentences.empty())
			{
				// Nothing to read from the code either: what the index knows, as one honest line (counts, callers, last change).
				std::string known;
				for (const std::string& sentence : tab.page.sentences)
					known += (known.empty() ? "" : " ") + sentence;
				DrawMarkdown(theme, ParseMarkdown(known), width, codeFont);
			}
			else
				TextColoredWrapped(muted, ICON_FA_CIRCLE_INFO "  No opening comment in this file: the line above is read from the code.");
		}
		ImGui::Dummy(ImVec2(0.0f, theme.metrics.Scaled(16.0f)));
		DrawAgentPage(theme, tab.relPath, width);

		// Everything else waits behind "Show all"; a function asked for (a box clicked) opens it by itself.
		const bool asked = tab.scrollToExpand || !tab.expandName.empty();
		if (!tab.summaryShowAll && !asked)
		{
			if (Link(theme, "##summaryShowAll", ("Show all: " + std::to_string(tab.map.functions) + (tab.map.functions == 1 ? " function" : " functions") + ", who uses it, files around it").c_str()))
				tab.summaryShowAll = true;
			ImGui::PopTextWrapPos();
			ImGui::EndChild();
			return;
		}
		if (!asked && Link(theme, "##summaryShowLess", "Show less"))
			tab.summaryShowAll = false;
		ImGui::Spacing();

		// Who uses it and what it uses, side by side when there is room.
		const AtlasSection* usedBy = nullptr;
		const AtlasSection* uses = nullptr;
		for (const AtlasSection& section : tab.page.sections)
		{
			if (section.id == "used_by")
				usedBy = &section;
			else if (section.id == "uses")
				uses = &section;
		}
		const float gap = theme.metrics.Scaled(16.0f);
		const bool sideBySide = width >= theme.metrics.Scaled(700.0f);
		const float cardWidth = sideBySide ? (width - gap) * 0.5f : width;
		static const char* const usesViews[] = { "How it works", "Who uses it", "Files around it" };
		SegmentedControl(theme, "##usesView", usesViews, 3, &tab.usesView);
		ImGui::Spacing();
		if (tab.usesView == 0)
		{
			// One row per job of the file: who calls in from outside, the functions doing the job, and what each
			// runs inside the file. Built from the file's map, so it needs no model.
			if (!tab.jobsReady)
			{
				tab.jobsReady = true;
				tab.jobsFigure = {};
				tab.jobsCanvas = {};
				tab.storyBlocks = ParseMarkdown(FileStoryMarkdown(tab.map, tab.relPath));
				// Columns: the job, who calls in from other files, the job's functions, what each runs here. Every
				// box is joined to its job, so nothing floats.
				constexpr float kRow = 52.0f;
				float y = 0.0f;
				int groupsShown = 0;
				for (const FileMapGroup& group : tab.map.groups)
				{
					if (group.folded || group.rows.empty() || groupsShown >= 5)
						continue;
					++groupsShown;
					tab.jobsFigure.nodes.push_back({ "group:" + group.id, group.title, "module", group.note, 1.0f, 0.0f, y, true });
					const std::size_t groupNode = tab.jobsFigure.nodes.size() - 1;
					int functionsShown = 0;
					for (const FileMapRow& row : group.rows)
					{
						if (row.depth != 0 || functionsShown >= 4)
							continue;
						++functionsShown;
						const auto last = [](const std::string& name) { return name.substr(name.rfind("::") == std::string::npos ? 0 : name.rfind("::") + 2); };
						tab.jobsFigure.nodes.push_back({ row.name, last(row.name), row.thread ? "thread" : "focus", row.comment.empty() ? row.detail : row.comment,
							1.0f, 600.0f, y, true });
						const std::size_t function = tab.jobsFigure.nodes.size() - 1;
						if (!row.calledFrom.empty())
						{
							std::string from = row.calledFrom.front();
							if (row.callers > 1)
								from += " +" + std::to_string(row.callers - 1);
							tab.jobsFigure.nodes.push_back({ "in:" + row.name, from, "caller", row.detail, 1.0f, 300.0f, y, true });
							const std::size_t caller = tab.jobsFigure.nodes.size() - 1;
							tab.jobsFigure.edges.push_back({ groupNode, caller, 1.0f, true, "" });
							tab.jobsFigure.edges.push_back({ caller, function, 1.0f, false, "" });
						}
						else
							tab.jobsFigure.edges.push_back({ groupNode, function, 1.0f, true, "" });
						int runs = 0;
						for (const std::string& run : row.runs)
						{
							if (runs >= 2)
								break;
							tab.jobsFigure.nodes.push_back({ run + "#" + row.name, run, "callee", "", 1.0f, 900.0f, y + kRow * static_cast<float>(runs), true });
							tab.jobsFigure.edges.push_back({ function, tab.jobsFigure.nodes.size() - 1, 1.0f, false, "" });
							++runs;
						}
						y += kRow * static_cast<float>((std::max)(1, runs));
					}
					y += kRow * 0.6f;
				}
			}
			TextDisabledWrapped("Left: who calls in. Middle: the functions doing each job (blue: on another thread). Right: what they run here. Click one to open it.");
			float lowest = 0.0f;
			for (const GraphNode& node : tab.jobsFigure.nodes)
				lowest = (std::max)(lowest, node.y);
			tab.jobsCanvas.elbows = true;
			DrawGraphCanvas(theme, tab.jobsFigure, tab.jobsCanvas, ImVec2(width, (std::min)(theme.metrics.Scaled(lowest + 120.0f), theme.metrics.Scaled(760.0f))), false);
			if (tab.jobsCanvas.clicked >= 0 && tab.jobsCanvas.clicked < static_cast<int>(tab.jobsFigure.nodes.size()))
			{
				const GraphNode& node = tab.jobsFigure.nodes[static_cast<std::size_t>(tab.jobsCanvas.clicked)];
				if (node.kind == "focus" || node.kind == "thread")
					Go(tab, "fn:" + node.id);
				tab.jobsCanvas.clicked = -1;
			}
			// The same in sentences: the comments, who calls each function and what it runs.
			ImGui::Spacing();
			const ScopedInlineCodeAction names([this, &tab](const std::string& name) { Go(tab, "fn:" + name); });
			DrawMarkdown(theme, tab.storyBlocks, width, codeFont);
		}
		else if (tab.usesView == 2)
		{
			// The files around this one: who uses it on the left, what it uses on the right. A click opens a file.
			if (!tab.usesReady)
			{
				tab.usesReady = true;
				tab.usesFigure = {};
				tab.usesCanvas = {};
				tab.usesFigure.nodes.push_back({ tab.relPath, FileName(tab.relPath), "focus", tab.relPath, 1.0f, 380.0f, 0.0f, true });
				const auto side = [&](const AtlasSection* section, const char* kind, float x)
				{
					if (section == nullptr)
						return;
					const size_t shown = (std::min)(section->rows.size(), size_t(8));
					const float top = -0.5f * 56.0f * static_cast<float>(shown - (shown > 0 ? 1 : 0));
					for (size_t index = 0; index < shown; ++index)
					{
						const AtlasRow& row = section->rows[index];
						tab.usesFigure.nodes.push_back({ row.name, ShortPath(row.name), kind, row.name + " · " + row.detail, 1.0f, x,
							top + 56.0f * static_cast<float>(index), true });
						const size_t added = tab.usesFigure.nodes.size() - 1;
						if (std::string(kind) == "caller")
							tab.usesFigure.edges.push_back({ added, 0, 1.0f, false, "" });
						else
							tab.usesFigure.edges.push_back({ 0, added, 1.0f, false, "" });
					}
					const int more = static_cast<int>(section->rows.size() - shown) + section->hidden;
					if (more > 0)
						tab.usesFigure.nodes.push_back({ std::string(), "+ " + std::to_string(more) + " more", kind, "", 1.0f, x,
							top + 56.0f * static_cast<float>(shown), true });
				};
				side(usedBy, "caller", 0.0f);
				side(uses, "callee", 760.0f);
			}
			TextDisabledWrapped("Left: files that call into it. Right: files it calls. Click one to open it.");
			// Tall enough for the longer side, so no box is cut off.
			int rowsShown = 1;
			for (const GraphNode& node : tab.usesFigure.nodes)
				rowsShown = (std::max)(rowsShown, static_cast<int>(std::lround(std::fabs(node.y) / 56.0f)) * 2 + 1);
			DrawGraphCanvas(theme, tab.usesFigure, tab.usesCanvas, ImVec2(width, theme.metrics.Scaled(56.0f * static_cast<float>(rowsShown) + 90.0f)), false);
			if (tab.usesCanvas.clicked > 0 && tab.usesCanvas.clicked < static_cast<int>(tab.usesFigure.nodes.size()))
			{
				const std::string other = tab.usesFigure.nodes[static_cast<size_t>(tab.usesCanvas.clicked)].id;
				if (!other.empty())
				{
					if (go)
						go(other, "");
					else
						Open(other);
				}
			}
		}
		else
		{
			if (usedBy != nullptr)
				DrawFileCard(theme, tab, *usedBy, cardWidth);
			if (uses != nullptr)
			{
				if (usedBy != nullptr && sideBySide)
					ImGui::SameLine(0.0f, gap);
				DrawFileCard(theme, tab, *uses, cardWidth);
			}
		}
		ImGui::Dummy(ImVec2(0.0f, theme.metrics.Scaled(20.0f)));

		// Inside, by role.
		TitleText(theme, "Inside");
		TextColoredWrapped(muted, "%d %s, grouped by what they do. Click one to open it here.", tab.map.functions, (tab.map.functions == 1 ? "function" : "functions"));
		ImGui::Dummy(ImVec2(0.0f, theme.metrics.Scaled(6.0f)));
		constexpr size_t kRowsShown = 12;
		int rowId = 0;
		for (const FileMapGroup& group : tab.map.groups)
		{
			ImGui::PushID(group.id.c_str());
			// Each role has its colour: a stripe down the card and a dot by its name.
			const Token roleColour = group.id == "main" ? Token::Accent : group.id == "setup" ? Token::Info : group.id == "thread" ? Token::Info
				: group.id == "check" ? Token::Success : group.id == "debug" ? Token::Warning : Token::TextMuted;
			// A card out of sight is not drawn at all; when it holds the function asked for, scroll to it first.
			if (tab.scrollToExpand && !tab.expandName.empty() && std::any_of(group.rows.begin(), group.rows.end(),
				[&](const FileMapRow& row) { return row.name == tab.expandName; }) && !ImGui::IsRectVisible(ImVec2(width, theme.metrics.Scaled(40.0f))))
				ImGui::SetScrollHereY(0.0f);
			if (BeginFlatCard(theme, "##group", width))
			{
				{
					const ImVec2 cardPos = ImGui::GetWindowPos();
					const float cardHeight = ImGui::GetWindowHeight();
					ImGui::GetWindowDrawList()->AddRectFilled(ImVec2(cardPos.x + 1.0f, cardPos.y + theme.metrics.Scaled(10.0f)),
						ImVec2(cardPos.x + theme.metrics.Scaled(4.0f), cardPos.y + cardHeight - theme.metrics.Scaled(10.0f)),
						ToU32(theme.Get(roleColour)), theme.metrics.Scaled(2.0f));
					const ImVec2 dot = ImGui::GetCursorScreenPos();
					const float radius = theme.metrics.Scaled(4.0f);
					ImGui::GetWindowDrawList()->AddCircleFilled(ImVec2(dot.x + radius, dot.y + ImGui::GetTextLineHeight() * 0.5f), radius,
						ToU32(theme.Get(roleColour)));
					ImGui::Dummy(ImVec2(radius * 2.0f, 0.0f));
					ImGui::SameLine();
				}
				ImGui::TextUnformatted(group.title.c_str());
				ImGui::SameLine();
				TextColoredWrapped(muted, "%d", static_cast<int>(group.rows.size()));
				TextColoredWrapped(muted, "%s", group.note.c_str());
				ImGui::Dummy(ImVec2(0.0f, theme.metrics.Scaled(4.0f)));
				// A function asked for (a box clicked, back to an opened one) shows even in a long or folded group.
				const bool wanted = !tab.expandName.empty() && std::any_of(group.rows.begin(), group.rows.end(),
					[&](const FileMapRow& row) { return row.name == tab.expandName; });
				const bool full = tab.shownInFull.count(group.id) > 0 || wanted;
				if (group.folded && !full)
				{
					std::string names;
					for (size_t index = 0; index < group.rows.size() && index < 5; ++index)
						names += (index == 0 ? "" : ", ") + LastPart(group.rows[index].name);
					if (group.rows.size() > 5)
						names += ", ...";
					if (Link(theme, "##unfold", ("Show " + std::to_string(group.rows.size()) + " small functions (" + names + ")").c_str()))
						tab.shownInFull.insert(group.id);
				}
				else
				{
					for (size_t index = 0; index < group.rows.size() && (full || index < kRowsShown); ++index)
					{
						const FileMapRow& row = group.rows[index];
						const auto entry = tab.entryOf.find(row.name);
						ImGui::PushID(rowId++);
						DrawInsideRow(theme, tab, row, entry == tab.entryOf.end() ? nullptr : &tab.outline[entry->second]);
						ImGui::PopID();
					}
					if (!full && group.rows.size() > kRowsShown)
					{
						ImGui::Dummy(ImVec2(0.0f, theme.metrics.Scaled(4.0f)));
						if (Link(theme, "##more", ("Show " + std::to_string(group.rows.size() - kRowsShown) + " more").c_str()))
							tab.shownInFull.insert(group.id);
					}
				}
			}
			EndFlatCard();
			ImGui::Dummy(ImVec2(0.0f, theme.metrics.Scaled(12.0f)));
			ImGui::PopID();
		}
		ImGui::PopTextWrapPos();
		if (!tab.scrollToExpand)
			tab.expandName.clear();
		ImGui::EndChild();
	}

	// A folder: what is in it (files with code, classes, functions), its sub-folders, the classes with the most members,
	// the files with the most code and the last static run's findings under it. A row moves this tab there.
	void GUI_RedSquirrelCodeViewer::DrawFolder(const RedSquirrelTheme& theme, CodeTab& tab)
	{
		const ImVec4 muted = ToVec4(theme.Get(Token::TextMuted));
		const FolderSummary& folder = tab.folderSummary;
		ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(theme.metrics.Scaled(24.0f), theme.metrics.Scaled(20.0f)));
		const bool visible = ImGui::BeginChild("##folderSummary", ImGui::GetContentRegionAvail(), ImGuiChildFlags_AlwaysUseWindowPadding);
		ImGui::PopStyleVar();
		if (!visible)
		{
			ImGui::EndChild();
			return;
		}
		const float width = (std::min)(ImGui::GetContentRegionAvail().x, theme.metrics.Scaled(1180.0f));
		ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + width);
		const std::string shownPath = tab.relPath.empty() || tab.relPath == "." ? std::string("the repository") : tab.relPath;
		PageHeader(theme, ICON_FA_FOLDER_OPEN, (tab.relPath.empty() || tab.relPath == "." ? std::string("Repository") : FileName(tab.relPath)).c_str(),
			"What this folder holds: its sub-folders, findings, main classes and biggest files.");
		if (tab.loading)
		{
			WaitingSpec waiting;
			waiting.key = "codeFolderWait";
			waiting.what = "Reading the folder";
			waiting.lines = 3;
			waiting.retry = false;   // the index answers by itself; nothing here to start again
			WaitingBlock(theme, waiting);
		}
		else if (!tab.error.empty())
			TextColoredWrapped(ToVec4(theme.Get(Token::Error)), "%s", tab.error.c_str());
		else
		{
			const auto plural = [](int count, const char* one, const char* many) { return (std::to_string(count) + " " + (count == 1 ? one : many)); };
			std::string facts = "Folder " + shownPath + " · " + plural(folder.files, "file with code", "files with code");
			if (folder.files != folder.filesHere)
				facts += " (" + std::to_string(folder.filesHere) + " right here)";
			if (const std::string counts = CountsLine({ { folder.classes, { "class", "classes" } }, { folder.functions, { "function", "functions" } },
				{ static_cast<int>(folder.subFolders.size()), { "sub-folder", "sub-folders" } } }); !counts.empty())
				facts += " \xC2\xB7 " + counts;   // zero counts are left out
			if (folder.filesOnDisk > folder.filesHere)
				facts += " · " + plural(folder.filesOnDisk - folder.filesHere, "other file", "other files") + " here";
			TextColoredWrapped(muted, "%s", facts.c_str());
			if (folder.files == 0)
				TextColoredWrapped(muted, ICON_FA_CIRCLE_INFO "  Nothing under this folder is in the index yet: index the project, or open a file in it.");
			ImGui::Dummy(ImVec2(0.0f, theme.metrics.Scaled(12.0f)));

			// One row per entry, its name on the left and a detail at the right; a click moves this tab there.
			const auto row = [&](const std::string& label, const std::string& id, const std::string& detail, Token tone)
			{
				const float rowWidth = ImGui::GetContentRegionAvail().x;
				PushCodeFont(codeFont);
				const bool clicked = MotionSelectable((label + "##" + id).c_str(), false, ImGuiSelectableFlags_None, ImVec2(rowWidth, 0.0f));
				PopCodeFont(codeFont);
				if (!detail.empty())
				{
					const ImVec2 at(ImGui::GetItemRectMax().x - ImGui::CalcTextSize(detail.c_str()).x, ImGui::GetItemRectMin().y);
					ImGui::GetWindowDrawList()->AddText(at, ToU32(theme.Get(tone)), detail.c_str());
				}
				return clicked;
			};
			const auto open = [this](const std::string& relPath, int line)
			{
				if (go)
					go(relPath, line > 0 ? "code:" + std::to_string(line) : std::string());   // this tab moves, back returns here
				else
					Open(relPath, line);
			};
			const std::string prefix = folder.relPath.empty() ? std::string() : folder.relPath + "/";
			const auto inside = [&prefix](const std::string& relPath) { return (relPath.compare(0, prefix.size(), prefix) == 0 ? relPath.substr(prefix.size()) : relPath); };
			BeginCardColumns(theme, "##folderCards");
			if (!folder.subFolders.empty())   // a card of "No sub-folders." is left out
			{
			NextCardCell();
			if (BeginSectionCard(theme, "##folderSubs", "Sub-folders",
				{ HeaderChip{ std::to_string(folder.subFolders.size()), ChipState::Info } }))
			{
				for (std::size_t index = 0; index < folder.subFolders.size(); ++index)
				{
					const SubFolder& sub = folder.subFolders[index];
					if (row(inside(sub.relPath), "folderSub" + std::to_string(index), sub.files > 0 ? plural(sub.files, "file", "files") : "no code",
						sub.files > 0 ? Token::TextMuted : Token::TextSecondary))
						open(sub.relPath, 0);
				}
			}
			EndSectionCard();
			}
			NextCardCell();
			if (BeginSectionCard(theme, "##folderFindings", "Findings"))
			{
				if (overlays == nullptr)
					EmptyState(theme, ICON_FA_TRIANGLE_EXCLAMATION, "Not known.");
				else
				{
					const GUI_RedSquirrelCodeOverlays::FolderFindings& findings = overlays->FindingsUnder(folder.relPath);
					if (!findings.known)
						EmptyState(theme, ICON_FA_FLASK, "No static run over the whole repository yet: run the static checks in Tests to see them here.");
					else
					{
						KeyValue(theme, "Findings", std::to_string(findings.count) + " (" + findings.source + ")");
						for (std::size_t index = 0; index < findings.files.size() && index < 8; ++index)
							if (row(inside(findings.files[index].first), "folderFinding" + std::to_string(index), std::to_string(findings.files[index].second),
								Token::Warning))
								open(findings.files[index].first, 0);
						if (findings.files.size() > 8)
							TextColoredWrapped(muted, "and %zu more files", findings.files.size() - 8);
					}
				}
			}
			EndSectionCard();
			if (!folder.mainClasses.empty())   // no card of "No class in the index."
			{
			NextCardCell();
			if (BeginSectionCard(theme, "##folderClasses", "Main classes"))
			{
				for (std::size_t index = 0; index < folder.mainClasses.size(); ++index)
				{
					const FolderClass& type = folder.mainClasses[index];
					if (row(type.name, "folderClass" + std::to_string(index), plural(type.members, "member", "members") + " · " + inside(type.relPath), Token::TextMuted))
						open(type.relPath, type.line);
				}
			}
			EndSectionCard();
			}
			if (!folder.topFiles.empty())
			{
			NextCardCell();
			if (BeginSectionCard(theme, "##folderFiles", "Files with the most code"))
			{
				for (std::size_t index = 0; index < folder.topFiles.size(); ++index)
				{
					const FolderFile& file = folder.topFiles[index];
					if (row(inside(file.relPath), "folderFile" + std::to_string(index), plural(file.symbols, "symbol", "symbols"), Token::TextMuted))
						open(file.relPath, 0);
				}
			}
			EndSectionCard();
			}
			EndCardColumns();
			ImGui::Dummy(ImVec2(0.0f, theme.metrics.Scaled(8.0f)));
			const FeatureState askFolder = RedSquirrelCapabilities::Check(Feature::Chat);
			if (PrimaryButton(theme, ICON_FA_COMMENTS "  Ask about this folder", askFolder.allowed) && askFolder.allowed)
				chat.Prefill("Explain what the folder " + shownPath + " holds and how its parts fit together.");
			if (!askFolder.allowed && ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
				ImGui::SetTooltip("%s", askFolder.reason);
			ImGui::SameLine();
			if (SecondaryButton(theme, ICON_FA_LINK "  Copy the path##copyFolderPath"))
				ImGui::SetClipboardText(tab.relPath.c_str());
		}
		ImGui::PopTextWrapPos();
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
		{
			// The code panel's first view: the files worked on lately, one click to open; the tree is on the left.
			PageHeader(theme, ICON_FA_FILE_CODE, "File viewer", "Open a file from Files on the left, a name in the Atlas, or one you had open.");
			SectionLabel(theme, "Recent files");
			const std::vector<RecentItem> recentFiles = WorkState::Instance().Recent("file", 6);
			std::vector<GridCard> cards;
			if (recentFiles.empty())
				EmptyState(theme, ICON_FA_FOLDER_TREE, "No recent files yet. Pick a file in Files on the left to open it here.");
			for (const RecentItem& item : recentFiles)
				cards.push_back({ item.title, "file", item.detail, "", Token::Border, {} });
			for (std::size_t index = 0; index < cards.size(); ++index)
				cards[index].fade = AgeFade(index, cards.size());   // newest strongest, oldest faintest
			const int picked = CardGrid(theme, "##recentFiles", cards, 220.0f);
			if (picked >= 0)
				Open(recentFiles[static_cast<std::size_t>(picked)].key.substr(5));   // "file:" + path
		}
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
					shownRelPath = tab.relPath;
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

	// An agent's page for the open file as a card: In one line as the lead, then each section, with a chip for whether the page
	// matches the file's current code. Nothing is drawn for a file without a page.
	void GUI_RedSquirrelCodeViewer::DrawAgentPage(const RedSquirrelTheme& theme, const std::string& relPath, float width)
	{
		if (agentPagesAsked.insert(relPath).second)
		{
			const std::filesystem::path root = bridge.Session().Root();
			UiBackground::Instance().Post([this, root, relPath]()
			{
				auto loaded = std::make_shared<const LoadedAgentPage>(LoadAgentPage(root, relPath));
				UiBackground::Instance().ToUi([this, relPath, loaded]()
				{
					agentPages[relPath] = loaded->page.found ? loaded : nullptr;
				});
			});
			return;
		}
		const auto found = agentPages.find(relPath);
		if (found == agentPages.end() || found->second == nullptr)
			return;
		const AgentPage& page = found->second->page;
		const AgentPageState state = found->second->state;
		if (BeginFlatCard(theme, "##agentPage", width))
		{
			ImGui::TextUnformatted(ICON_FA_WAND_MAGIC_SPARKLES "  Agent page");
			ImGui::SameLine();
			StatusChip(theme, "made by an agent", Token::Accent);
			if (state != AgentPageState::Unknown)
			{
				ImGui::SameLine();
				StatusChip(theme, state == AgentPageState::Current ? "matches this code" : "out of date",
					state == AgentPageState::Current ? Token::Success : Token::Warning);
			}
			ImGui::Spacing();
			if (!page.oneLine.empty())
			{
				PushTextRole(theme, TextRole::Section);
				DrawMarkdown(theme, ParseMarkdown(page.oneLine), width - theme.metrics.Scaled(32.0f), codeFont);
				PopTextRole();
				ImGui::Spacing();
			}
			for (const AgentPageSection& section : page.sections)
			{
				if (section.markdown.empty())
					continue;
				ImGui::PushStyleColor(ImGuiCol_Text, ToVec4(theme.Get(Token::TextMuted)));
				ImGui::TextUnformatted(section.title.c_str());
				ImGui::PopStyleColor();
				DrawMarkdown(theme, ParseMarkdown(section.markdown), width - theme.metrics.Scaled(32.0f), codeFont);
				ImGui::Spacing();
			}
		}
		EndFlatCard();
		ImGui::Dummy(ImVec2(0.0f, theme.metrics.Scaled(16.0f)));
	}
}

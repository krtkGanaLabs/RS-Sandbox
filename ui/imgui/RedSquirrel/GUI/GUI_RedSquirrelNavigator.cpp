#include "GUI_RedSquirrelNavigator.h"
#include "GUI_RedSquirrelReviewKit.h"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <ctime>

#include "GUI_RedSquirrelThemeRuntime.h"
#include "GUI_RedSquirrelWidgets.h"
#include "IconsFontAwesome7.h"
#include "RedSquirrelCapabilities.h"

namespace redsquirrel
{
	namespace
	{
		constexpr std::array<const char*, 4> kSectionNames = { "Chats", "Projects", "Explorer", "Memory" };
		constexpr std::array<const char*, 4> kSectionIcons = { ICON_FA_COMMENTS, ICON_FA_CODE_BRANCH, ICON_FA_FOLDER_TREE, ICON_FA_BRAIN };

		std::string Text(const Json& value, const char* key)
		{
			return (value.contains(key) && value[key].is_string() ? value[key].get<std::string>() : std::string());
		}

		std::string ShortDate(const std::string& isoTime)
		{
			return (isoTime.size() >= 16 ? isoTime.substr(0, 10) + " " + isoTime.substr(11, 5) : isoTime);
		}

		// "YYYY-MM-DD" for today minus `daysBack`, in local time.
		std::string LocalDate(int daysBack)
		{
			const std::time_t when = std::chrono::system_clock::to_time_t(std::chrono::system_clock::now() - std::chrono::hours(24 * daysBack));
			std::tm local{};
#ifdef _WIN32
			localtime_s(&local, &when);
#else
			localtime_r(&when, &local);
#endif
			char text[16];
			std::strftime(text, sizeof(text), "%Y-%m-%d", &local);
			return text;
		}

		bool Contains(const std::string& text, const char* query)
		{
			if (query == nullptr || *query == '\0')
				return true;
			std::string lowerText(text), lowerQuery(query);
			auto lower = [](std::string& value) {
				std::transform(value.begin(), value.end(), value.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
			};
			lower(lowerText);
			lower(lowerQuery);
			return (lowerText.find(lowerQuery) != std::string::npos);
		}

		const char* IconFor(ExplorerNodeKind kind, bool open)
		{
			switch (kind)
			{
			case ExplorerNodeKind::Solution: return ICON_FA_CUBES;
			case ExplorerNodeKind::Project:  return ICON_FA_CUBE;
			case ExplorerNodeKind::File:     return ICON_FA_FILE_CODE;
			default:                         return open ? ICON_FA_FOLDER_OPEN : ICON_FA_FOLDER;
			}
		}
	}

	GUI_RedSquirrelNavigator::GUI_RedSquirrelNavigator(RedSquirrelBridge& bridgeToUse, GUI_RedSquirrelChat& chatToUse,
		GUI_RedSquirrelCodeViewer& codeToUse, RedSquirrelCoreSession& sessionToUse, std::function<void()> openSettingsWindow)
		: bridge(bridgeToUse), chat(chatToUse), code(codeToUse), session(sessionToUse), openSettings(std::move(openSettingsWindow))
	{
	}

	void GUI_RedSquirrelNavigator::RefreshConversations()
	{
		conversations.clear();
		if (!session.IsOpen())
			return;
		for (const ConversationRecord& conversation : session.Conversations().List(session.RepositoryId()))
			conversations.push_back({ conversation.id, conversation.title, conversation.updatedAt, false });
	}

	void GUI_RedSquirrelNavigator::Start()
	{
		bridge.ListRepositories();
	}

	void GUI_RedSquirrelNavigator::SelectRepository(const std::string& id)
	{
		if (id == repoId || chat.AnyRunWorking())
			return;   // switching repositories would stop the runs that work right now
		repoId = id;
		conversations.clear();
		memory.clear();
		solutions.clear();
		looseFiles.clear();
		allFiles.clear();
		RebuildExplorer();
		index = {};
		const RepositoryRow* row = CurrentRepository();
		chat.SetRepository(id, row != nullptr ? row->rootPath : std::string());
		code.SetRepository(id);
		RefreshConversations();
		bridge.GetIndexStatus(id);
		bridge.Recall(id, "");
		bridge.GetSolution(id);
		bridge.ListFiles(id, "", 200000);
	}

	const RepositoryRow* GUI_RedSquirrelNavigator::CurrentRepository() const
	{
		const auto found = std::find_if(repositories.begin(), repositories.end(),
			[&](const RepositoryRow& row) { return row.id == repoId; });
		return (found == repositories.end() ? nullptr : &*found);
	}

	void GUI_RedSquirrelNavigator::RebuildExplorer()
	{
		explorerTree = folderView ? BuildFolderTree(allFiles) : BuildSolutionTree(solutions, looseFiles);
		if (explorerTree.children.size() == 1)
			expanded.insert(explorerTree.children[0].id);   // open the only solution
		explorerShown = explorerQuery[0] == '\0' ? explorerTree : FilterTree(explorerTree, explorerQuery.data());
	}

	void GUI_RedSquirrelNavigator::OnEvent(const Event& event)
	{
		switch (event.type)
		{
		case EventType::ListRepositories:
		case EventType::OpenRepository:
		{
			if (!event.ok)
				break;
			const Json list = event.payload.is_array() ? event.payload : Json::array({ event.payload });
			if (event.type == EventType::ListRepositories)
				repositories.clear();   // the whole list: a removed repository must go
			for (const Json& item : list)
			{
				RepositoryRow row{ Text(item, "id"), Text(item, "name"), Text(item, "root_path"), Text(item, "last_indexed_at"),
					item.value("files", 0), item.value("symbols", 0) };
				const auto existing = std::find_if(repositories.begin(), repositories.end(),
					[&](const RepositoryRow& known) { return known.id == row.id; });
				if (existing != repositories.end())
					*existing = row;
				else
					repositories.push_back(row);
			}
			if (event.type == EventType::OpenRepository && !list.empty())
			{
				SelectRepository(Text(list[0], "id"));
				bridge.StartIndex(repoId, false);
			}
			else if (repoId.empty() && !repositories.empty())
			{
				SelectRepository(repositories.front().id);
			}
			break;
		}
		case EventType::StartIndex:
		case EventType::IndexStatus:
			if (event.ctxRepo != repoId)
				break;
			if (!event.ok)
			{
				index.error = event.error;
				break;
			}
			index.running = event.payload.value("running", false) || event.type == EventType::StartIndex;
			if (event.payload.contains("run") && event.payload["run"].is_object())
			{
				const Json& run = event.payload["run"];
				index.filesParsed = run.value("files_parsed", 0);
				index.filesTotal = run.value("files_total", 0);
				index.stage = Text(run, "stage");
				index.error = Text(run, "error");
			}
			nextIndexPoll = index.running ? ImGui::GetTime() + 1.0 : 0.0;
			if (!index.running)
			{
				bridge.ListRepositories();   // fresh counts
				bridge.GetSolution(repoId);   // "indexed" marks may have changed
				bridge.ListFiles(repoId, "", 200000);
			}
			break;
		case EventType::Solution:
			if (event.ctxRepo != repoId || !event.ok)
				break;
			solutions.clear();
			for (const Json& solution : event.payload.value("solutions", Json::array()))
			{
				ExplorerSolutionInput input{ Text(solution, "name"), Text(solution, "rel_path"), {} };
				for (const Json& project : solution.value("projects", Json::array()))
				{
					ExplorerProjectInput projectInput{ Text(project, "name"), Text(project, "rel_path"), Text(project, "solution_folder"), {} };
					for (const Json& file : project.value("files", Json::array()))
						projectInput.files.push_back({ Text(file, "rel_path"), Text(file, "filter"), file.value("indexed", true) });
					input.projects.push_back(std::move(projectInput));
				}
				solutions.push_back(std::move(input));
			}
			looseFiles.clear();
			for (const Json& path : event.payload.value("loose", Json::array()))
				if (path.is_string())
					looseFiles.push_back(path.get<std::string>());
			RebuildExplorer();
			break;
		case EventType::FileList:
			if (event.ctxRepo != repoId || !event.ok || !event.payload.is_array())
				break;
			allFiles.clear();
			for (const Json& file : event.payload)
				allFiles.push_back(Text(file, "rel_path"));
			if (folderView)
				RebuildExplorer();
			break;
		case EventType::Recall:
			if (event.ctxRepo != repoId || !event.ok)
				break;
			memory.clear();
			for (const Json& item : event.payload)
				memory.push_back({ Text(item, "content"), Text(item, "scope"), Text(item, "kind"), item.value("stale", false) });
			break;
		case EventType::Ask:
		case EventType::Resume:
			if (event.ok && !repoId.empty())
				bridge.Recall(repoId, memoryQuery.data());
			break;
		default:
			break;
		}
	}

	void GUI_RedSquirrelNavigator::DrawHeader(const RedSquirrelTheme& theme, NavigatorSection section, bool isPoppedOut)
	{
		const size_t sectionIndex = static_cast<size_t>(section);
		ImGui::TextUnformatted(kSectionNames[sectionIndex]);
		const float buttonWidth = ImGui::GetFrameHeight();
		ImGui::SameLine(ImGui::GetContentRegionMax().x - buttonWidth);
		if (IconButton("##popOut", isPoppedOut ? ICON_FA_XMARK : ICON_FA_UP_RIGHT_FROM_SQUARE,
			isPoppedOut ? "Put back into the side bar" : "Open as its own window"))
		{
			poppedOut[sectionIndex] = !isPoppedOut;
			if (isPoppedOut)
				active = section;
		}
		ImGui::Dummy(ImVec2(0.0f, theme.metrics.Space(1)));
	}

	void GUI_RedSquirrelNavigator::DrawSection(const RedSquirrelTheme& theme, NavigatorSection section, bool isPoppedOut)
	{
		DrawHeader(theme, section, isPoppedOut);
		switch (section)
		{
		case NavigatorSection::Chats:    DrawChats(theme); break;
		case NavigatorSection::Projects: DrawProjects(theme); break;
		case NavigatorSection::Explorer: DrawExplorer(theme); break;
		case NavigatorSection::Memory:   DrawMemory(theme); break;
		default: break;
		}
	}

	void GUI_RedSquirrelNavigator::DrawChats(const RedSquirrelTheme& theme)
	{
		ImGui::BeginDisabled(repoId.empty());
		if (PillButton(theme, ICON_FA_PLUS "  New chat##newChat", PlaceColour(Place::Chat, theme.dark)))
			chat.StartNewConversation();
		ImGui::Spacing();
		ImGui::EndDisabled();
		ImGui::SetNextItemWidth(-1.0f);
		ImGui::InputTextWithHint("##chatSearch", ICON_FA_MAGNIFYING_GLASS "  Search chats", chatQuery.data(), chatQuery.size());

		// Each chat a small tablet. The open one sits on top; the rest by day, newest strongest, older ones fainter.
		const std::string today = LocalDate(0);
		const std::string yesterday = LocalDate(1);
		std::vector<const ConversationRow*> byAge;
		for (const ConversationRow& row : conversations)
			byAge.push_back(&row);
		std::stable_sort(byAge.begin(), byAge.end(), [](const ConversationRow* left, const ConversationRow* right) { return left->updatedAt > right->updatedAt; });
		const auto fadeOf = [&](const ConversationRow& row)
		{
			const auto found = std::find(byAge.begin(), byAge.end(), &row);
			return AgeFade(static_cast<std::size_t>(found - byAge.begin()), byAge.size());
		};
		const auto when = [&](const ConversationRow& row)
		{
			return (row.updatedAt.substr(0, 10) == today && row.updatedAt.size() >= 16 ? row.updatedAt.substr(11, 5) : ShortDate(row.updatedAt));
		};
		const auto tablet = [&](const ConversationRow& row)
		{
			ImGui::PushID(row.id.c_str());
			const char* badge = chat.RunBadge(row.id);
			if (Tablet(theme, "##chat", row.title.empty() ? "Untitled" : row.title.c_str(), when(row).c_str(), badge, row.id == chat.ConversationId(),
				fadeOf(row) * (row.archived ? 0.8f : 1.0f)))
				chat.OpenConversation(row.id);
			ImGui::PopID();
		};
		const std::string openId = chat.ConversationId();
		for (const ConversationRow& row : conversations)
			if (row.id == openId && Contains(row.title, chatQuery.data()))
			{
				ImGui::Dummy(ImVec2(0.0f, theme.metrics.Space(1)));
				TextColoredWrapped(ToVec4(theme.Get(Token::TextMuted)), "Open");
				tablet(row);
			}
		const char* groups[] = { "Today", "Yesterday", "Earlier", "Archived" };
		for (int group = 0; group < 4; ++group)
		{
			if (group == 3 && !showArchived)
				break;
			bool headerShown = false;
			for (const ConversationRow* row : byAge)
			{
				const std::string day = row->updatedAt.substr(0, 10);
				const int rowGroup = row->archived ? 3 : day == today ? 0 : day == yesterday ? 1 : 2;
				if (rowGroup != group || row->id == openId || !Contains(row->title, chatQuery.data()))
					continue;
				if (!headerShown)
				{
					ImGui::Dummy(ImVec2(0.0f, theme.metrics.Space(1)));
					TextColoredWrapped(ToVec4(theme.Get(Token::TextMuted)), "%s", groups[group]);
					headerShown = true;
				}
				tablet(*row);
			}
		}
		ImGui::Dummy(ImVec2(0.0f, theme.metrics.Space(1)));
		Switch(theme, "##archived", &showArchived);
		ImGui::SameLine();
		ImGui::AlignTextToFramePadding();
		ImGui::TextUnformatted("Show archived");
		if (ImGui::IsItemHovered())
			ImGui::SetTooltip("Chats idle for 30 days move here. Writing in one brings it back.");
	}

	void GUI_RedSquirrelNavigator::DrawProjects(const RedSquirrelTheme& theme)
	{
		if (NavRow(theme, "##openProject", ICON_FA_PLUS, "Open a repository") || std::exchange(wantOpenRepository, false))
			ImGui::OpenPopup("OpenRepository");
		DrawOpenRepositoryPopup(theme);
		ImGui::Dummy(ImVec2(0.0f, theme.metrics.Space(1)));
		std::string removeId;
		for (const RepositoryRow& row : repositories)
		{
			ImGui::PushID(row.id.c_str());
			if (row.id == repoId)
				DrawCurrentProject(theme, row);
			else
			{
				const std::string trailing = std::to_string(row.files) + " files" + (row.lastIndexed.empty() ? "" : " · " + ShortDate(row.lastIndexed).substr(0, 10));
				if (NavRow(theme, "##project", ICON_FA_CODE_BRANCH, row.name.c_str(), trailing.c_str(), false))
					SelectRepository(row.id);
				if (ImGui::IsItemHovered())
					ImGui::SetTooltip("%s", row.rootPath.c_str());
			}
			if (ImGui::BeginPopupContextItem("##projectMenu"))
			{
				if (ImGui::MenuItem(ICON_FA_XMARK "  Remove from the list"))
					removeId = row.id;
				if (ImGui::IsItemHovered())
					ImGui::SetTooltip("Forgets it and its index here. The folder on disk is not touched.");
				ImGui::EndPopup();
			}
			ImGui::PopID();
		}
		if (!removeId.empty())
		{
			if (removeId == repoId)
				repoId.clear();
			bridge.RemoveRepository(removeId);
		}
		TextDisabledWrapped("Right-click a project to remove it from the list.");
	}

	void GUI_RedSquirrelNavigator::DrawOpenRepositoryPopup(const RedSquirrelTheme& theme)
	{
		if (ImGui::BeginPopup("OpenRepository"))
		{
			ImGui::SetNextItemWidth(theme.metrics.Scaled(360.0f));
			ImGui::InputTextWithHint("##path", "Folder, e.g. D:\\Code\\APACE", openPath.data(), openPath.size());
			ImGui::SetNextItemWidth(theme.metrics.Scaled(360.0f));
			ImGui::InputTextWithHint("##name", "Name (optional)", openName.data(), openName.size());
			ImGui::BeginDisabled(openPath[0] == '\0');
			if (ImGui::Button(ICON_FA_FOLDER_OPEN "  Open and index"))
			{
				bridge.OpenRepository(openPath.data(), openName.data());
				ImGui::CloseCurrentPopup();
			}
			ImGui::EndDisabled();
			ImGui::EndPopup();
		}
	}

	// The open project as a card: what it is, how far its index is, and what can be done with it.
	void GUI_RedSquirrelNavigator::DrawCurrentProject(const RedSquirrelTheme& theme, const RepositoryRow& row)
	{
		if (BeginFlatCard(theme, "##current"))
		{
			ImGui::TextUnformatted(row.name.c_str());
			ImGui::SameLine(ImGui::GetContentRegionAvail().x + ImGui::GetCursorPosX() - ImGui::CalcTextSize("000000 files").x);
			TextDisabledWrapped("%d files", row.files);
			if (ImGui::IsItemHovered())
				ImGui::SetTooltip("%s", row.rootPath.c_str());
			if (index.running)
			{
				const float fraction = index.filesTotal > 0 ? static_cast<float>(index.filesParsed) / index.filesTotal : 0.0f;
				ThinProgress(theme, fraction, index.Describe().c_str());
				if (ImGui::SmallButton("Stop"))
					bridge.CancelIndex(repoId);
			}
			else
			{
				TextDisabledWrapped("%d symbols · indexed %s", row.symbols, row.lastIndexed.empty() ? "never" : ShortDate(row.lastIndexed).c_str());
				if (ImGui::SmallButton(ICON_FA_ARROWS_ROTATE "  Update"))
					bridge.StartIndex(repoId, false);
				ImGui::SameLine();
				if (ImGui::SmallButton("Full re-index"))
					bridge.StartIndex(repoId, true);
			}
			if (!index.error.empty())
				TextColoredWrapped(ToVec4(theme.Get(Token::Error)), "%s", index.error.c_str());
		}
		EndFlatCard();
	}

	// Files: which project (a picker, so the list of projects never pushes the tree down), its card, then its files.
	void GUI_RedSquirrelNavigator::DrawFiles(const RedSquirrelTheme& theme)
	{
		const RepositoryRow* current = CurrentRepository();
		bool openRepository = false;
		std::string removeId;
		ImGui::SetNextItemWidth(-1.0f);
		if (ImGui::BeginCombo("##projectPicker", current != nullptr ? current->name.c_str() : "Choose a project"))
		{
			for (const RepositoryRow& row : repositories)
			{
				ImGui::PushID(row.id.c_str());
				const std::string label = row.name + "  ·  " + std::to_string(row.files) + " files";
				if (ImGui::Selectable(label.c_str(), row.id == repoId) && row.id != repoId)
					SelectRepository(row.id);
				if (ImGui::IsItemHovered())
					ImGui::SetTooltip("%s\nRight-click to remove it from the list", row.rootPath.c_str());
				if (ImGui::BeginPopupContextItem("##projectMenu"))
				{
					if (ImGui::MenuItem(ICON_FA_XMARK "  Remove from the list"))
						removeId = row.id;
					ImGui::EndPopup();
				}
				ImGui::PopID();
			}
			ImGui::Separator();
			if (ImGui::Selectable(ICON_FA_PLUS "  Open a repository..."))
				openRepository = true;
			ImGui::EndCombo();
		}
		if (openRepository)
			ImGui::OpenPopup("OpenRepository");
		DrawOpenRepositoryPopup(theme);
		if (!removeId.empty())
		{
			if (removeId == repoId)
				repoId.clear();
			bridge.RemoveRepository(removeId);
		}
		if (current != nullptr)
		{
			ImGui::Dummy(ImVec2(0.0f, theme.metrics.Space(1)));
			DrawCurrentProject(theme, *current);
			// The branch, its counts and fetch; a click lists the branches, and picking one reviews it in the PR panel.
			const std::string picked = DrawBranchChip(theme, bridge.Git());
			if (!picked.empty() && reviewBranch)
				reviewBranch(picked);
			ImGui::Dummy(ImVec2(0.0f, theme.metrics.Space(1)));
			// Below the repository: its solution, or the chats about it. The chats and how they are kept change what
			// the other panels show, so they sit here beside the code rather than in a tab of their own.
			if (RedSquirrelCapabilities::ChatPanel())
			{
				static const char* const kBelow[] = { ICON_FA_CUBES "  Solution", ICON_FA_COMMENTS "  Chats" };
				int below = chatsBelow ? 1 : 0;
				if (SegmentedControl(theme, "##below", kBelow, 2, &below))
					chatsBelow = below == 1;
			}
			else
				chatsBelow = false;
			if (chatsBelow)
				DrawChats(theme);
			else
				DrawExplorer(theme);
		}
		else
			TextDisabledWrapped("Pick a project above, or open a folder.");
	}

	// The foot of the side bar: the Atlas, the flows and the settings, always one click away.
	void GUI_RedSquirrelNavigator::DrawFoot(const RedSquirrelTheme& theme)
	{
		ImGui::Separator();
		if (NavRow(theme, "##footAtlas", ICON_FA_MAP, "Atlas") && openAtlas)
			openAtlas();
		if (RedSquirrelCapabilities::Flows() && NavRow(theme, "##footFlows", ICON_FA_DIAGRAM_PROJECT, "Flows") && openFlows)
			openFlows();
		if (NavRow(theme, "##footSettings", ICON_FA_GEAR, "Settings") && openSettings)
			openSettings();
	}

	void GUI_RedSquirrelNavigator::DrawExplorerNode(const RedSquirrelTheme& theme, const ExplorerNode& node, int depth, bool forceOpen)
	{
		const float indent = theme.metrics.Space(3) * static_cast<float>(depth);
		ImGui::PushID(node.id.c_str());
		if (node.kind == ExplorerNodeKind::File)
		{
			const bool selected = node.relPath == selectedPath;
			if (NavRow(theme, "##file", IconFor(node.kind, false), node.label.c_str(), node.indexed ? nullptr : "not indexed", selected, indent + ImGui::GetFontSize(), !node.indexed))
			{
				selectedPath = node.relPath;
				code.Open(node.relPath);
			}
			if (selected && scrollToSelected)
			{
				ImGui::SetScrollHereY(0.35f);
				scrollToSelected = false;
			}
			if (ImGui::IsItemHovered())
				ImGui::SetTooltip("%s%s", node.relPath.c_str(), node.indexed ? "" : "\nNot indexed, so the assistant does not see it");
			if (ImGui::BeginPopupContextItem("##fileMenu"))
			{
				if (ImGui::MenuItem(ICON_FA_FILE_CODE "  Open"))
					code.Open(node.relPath);
				if (showInAtlas && node.indexed && ImGui::MenuItem(ICON_FA_MAP "  Show in Atlas"))
					showInAtlas(node.relPath);
				if (RedSquirrelCapabilities::ChatPanel() && ImGui::MenuItem(ICON_FA_COMMENTS "  Ask about this file"))
					chat.Prefill("Explain what " + node.relPath + " does and how it fits in.");
				if (RedSquirrelCapabilities::Chat() && ImGui::MenuItem(ICON_FA_THUMBTACK "  Pin to chat"))
					chat.PinFile(node.relPath);
				if (ImGui::MenuItem(ICON_FA_COPY "  Copy path"))
					ImGui::SetClipboardText(node.relPath.c_str());
				ImGui::EndPopup();
			}
			ImGui::PopID();
			return;
		}
		const bool open = forceOpen || expanded.count(node.id) > 0;
		const std::string icon = std::string(open ? ICON_FA_CHEVRON_DOWN : ICON_FA_CHEVRON_RIGHT) + "  " + IconFor(node.kind, open);
		const std::string count = node.kind == ExplorerNodeKind::Project ? std::to_string(CountFiles(node)) : std::string();
		if (NavRow(theme, "##group", icon.c_str(), node.label.c_str(), count.c_str(), false, indent))
		{
			if (open)
				expanded.erase(node.id);
			else
				expanded.insert(node.id);
		}
		ImGui::PopID();
		if (open)
			for (const ExplorerNode& child : node.children)
				DrawExplorerNode(theme, child, depth + 1, forceOpen);
	}

	void GUI_RedSquirrelNavigator::Reveal(const std::string& relPath)
	{
		if (relPath.empty() || relPath == selectedPath)
			return;
		selectedPath = relPath;
		revealPending = true;
	}

	void GUI_RedSquirrelNavigator::DrawExplorer(const RedSquirrelTheme& theme)
	{
		// Open the folders above the file on show, once the tree has it.
		if (revealPending && !explorerTree.children.empty())
		{
			std::vector<std::string> above;
			const std::function<bool(const ExplorerNode&)> find = [&](const ExplorerNode& node)
			{
				if (node.kind == ExplorerNodeKind::File)
					return (node.relPath == selectedPath);
				above.push_back(node.id);
				for (const ExplorerNode& child : node.children)
					if (find(child))
						return true;
				above.pop_back();
				return false;
			};
			if (find(explorerTree))
			{
				expanded.insert(above.begin(), above.end());
				scrollToSelected = true;
			}
			revealPending = false;
		}
		if (repoId.empty())
		{
			TextColoredWrapped(ToVec4(theme.Get(Token::TextMuted)), "Open a repository first.");
			return;
		}
		// The search, then the tree's head: what is shown on the left, and a small Solution | Folders switch on the right.
		ImGui::SetNextItemWidth(-1.0f);
		if (ImGui::InputTextWithHint("##explorerSearch", ICON_FA_MAGNIFYING_GLASS "  Find a file", explorerQuery.data(), explorerQuery.size()))
			explorerShown = explorerQuery[0] == '\0' ? explorerTree : FilterTree(explorerTree, explorerQuery.data());
		{
			const RepositoryRow* current = CurrentRepository();
			ImGui::AlignTextToFramePadding();
			ImGui::PushStyleColor(ImGuiCol_Text, ToVec4(theme.Get(Token::TextMuted)));
			ImGui::TextUnformatted(folderView ? ICON_FA_FOLDER_TREE : ICON_FA_CUBES);
			ImGui::SameLine();
			ImGui::TextUnformatted(folderView ? (current != nullptr ? current->name.c_str() : "Folders") : "Solution");
			ImGui::PopStyleColor();
			static const char* const kViews[] = { ICON_FA_CUBES, ICON_FA_FOLDER };
			const float switchWidth = (ImGui::CalcTextSize(ICON_FA_CUBES).x + ImGui::GetStyle().FramePadding.x * 2.0f) * 2.0f + theme.metrics.Scaled(14.0f);
			ImGui::SameLine(ImGui::GetContentRegionMax().x - switchWidth);
			int view = folderView ? 1 : 0;
			if (SegmentedControl(theme, "##explorerView", kViews, 2, &view) && (view == 1) != folderView)
			{
				folderView = view == 1;
				RebuildExplorer();
			}
			if (ImGui::IsItemHovered())
				ImGui::SetTooltip("Solution (Visual Studio projects) or Folders (as on disk)");
		}

		if (ImGui::BeginChild("##explorerTree"))
		{
			const bool searching = explorerQuery[0] != '\0';
			if (explorerShown.children.empty())
				TextColoredWrapped(ToVec4(theme.Get(Token::TextMuted)), "%s", searching ? "No file matches." :
					folderView ? "No files indexed yet." : "No Visual Studio solution found. Try Folders.");
			for (const ExplorerNode& child : explorerShown.children)
				DrawExplorerNode(theme, child, 0, searching);
		}
		ImGui::EndChild();
	}

	void GUI_RedSquirrelNavigator::DrawMemory(const RedSquirrelTheme& theme)
	{
		ImGui::SetNextItemWidth(-1.0f);
		if (ImGui::InputTextWithHint("##memoryQuery", ICON_FA_MAGNIFYING_GLASS "  Search what was remembered", memoryQuery.data(),
			memoryQuery.size(), ImGuiInputTextFlags_EnterReturnsTrue) && !repoId.empty())
			bridge.Recall(repoId, memoryQuery.data());
		const ImVec4 muted = ToVec4(theme.Get(Token::TextMuted));
		for (const MemoryRow& row : memory)
		{
			ImGui::Dummy(ImVec2(0.0f, theme.metrics.Space(1)));
			ImGui::TextWrapped("%s", row.content.c_str());
			TextColoredWrapped(muted, "%s - %s", row.scope.c_str(), row.kind.c_str());
			if (row.stale)
			{
				ImGui::SameLine();
				TextColoredWrapped(ToVec4(theme.Get(Token::Warning)), ICON_FA_TRIANGLE_EXCLAMATION "  file changed since");
			}
		}
		if (memory.empty())
			TextColoredWrapped(muted, "Nothing yet. Say \"remember ...\" in a chat.");
	}

	std::string IndexStatusView::Describe() const
	{
		if (stage == "queued")
			return "Waiting to start";
		if (stage == "scanning")
			return "Looking for files";
		if (stage == "parsing")
			return "Parsing " + std::to_string(filesParsed) + " of " + std::to_string(filesTotal) + " files";
		if (stage == "documents")
			return "Reading documents";
		if (stage == "resolving")
			return "Linking calls";
		if (stage == "graph" || stage == "completed")
			return "Saving";
		return "Indexing";
	}

	void GUI_RedSquirrelNavigator::Draw(const RedSquirrelTheme& theme)
	{
		if (index.running && nextIndexPoll > 0.0 && ImGui::GetTime() >= nextIndexPoll)
		{
			nextIndexPoll = 0.0;
			bridge.GetIndexStatus(repoId);
		}

		if (ImGui::Begin(ICON_FA_FOLDER_TREE "  RedSquirrel###RedSquirrel/Navigator"))
		{
			// Chats | Files | Memory, as in the design; Files holds the projects and the tree. Offline there are no
			// chats, so the side bar starts at Files.
			if (!RedSquirrelCapabilities::ChatPanel() && active == NavigatorSection::Chats)
				active = NavigatorSection::Explorer;
			// One side bar, no tabs: the repository (its picker lists every project and opens new ones), its branch, then
			// its solution or, connected, its chats. Projects and a separate Chats tab said the same things twice.
			active = NavigatorSection::Explorer;
			// Home, back and forward live in the header now, first on the left, for the whole app.
			ImGui::Dummy(ImVec2(0.0f, theme.metrics.Space(1)));
			// The foot's height as drawn last frame (rows and separator vary with the font), so it is never cut.
			// No foot: Atlas, Flows and Settings are in the header. The companion takes the bottom of the side bar.
			const float footHeight = 0.0f;
			const float companion = drawCompanion ? companionHeight : 0.0f;
			if (ImGui::BeginChild("##section", ImVec2(0.0f, -footHeight - companion)))
			{
				if (poppedOut[static_cast<size_t>(active)])
					TextColoredWrapped(ToVec4(theme.Get(Token::TextMuted)), "This section is open in its own window.");
				else if (active == NavigatorSection::Explorer)
					DrawFiles(theme);
				else if (active == NavigatorSection::Projects)
					DrawProjects(theme);
				else if (active == NavigatorSection::Memory)
					DrawMemory(theme);
				else
					DrawChats(theme);
			}
			ImGui::EndChild();
			if (drawCompanion && companion > 0.0f)
			{
				// A clear edge between the list and the squirrel's corner: the list fades out above a line, so a row
				// that runs under the corner reads as "more below", never as covered.
				ImDrawList* drawList = ImGui::GetWindowDrawList();
				const ImVec2 listMin = ImGui::GetItemRectMin();
				const ImVec2 listMax = ImGui::GetItemRectMax();
				const ImU32 ground = ImGui::GetColorU32(ImGuiCol_WindowBg);
				const ImU32 clear = ground & ~IM_COL32_A_MASK;
				const float fade = theme.metrics.Scaled(26.0f);
				drawList->AddRectFilledMultiColor(ImVec2(listMin.x, listMax.y - fade), listMax, clear, clear, ground, ground);
				drawList->AddLine(ImVec2(listMin.x, listMax.y), ImVec2(listMax.x, listMax.y), ToU32(theme.Get(Token::Border)));
				// The corner gets what is really left under the line (spacing and padding differ between fonts and DPI),
				// so the figure and the pill are sized to it and never cut at the window's edge.
				drawCompanion(ImVec2(ImGui::GetContentRegionAvail().x, ImGui::GetContentRegionAvail().y));
			}

		}
		ImGui::End();

		for (size_t sectionIndex = 0; sectionIndex < poppedOut.size(); ++sectionIndex)
		{
			if (!poppedOut[sectionIndex] || (!RedSquirrelCapabilities::ChatPanel() && static_cast<NavigatorSection>(sectionIndex) == NavigatorSection::Chats))
				continue;
			const std::string title = std::string(kSectionIcons[sectionIndex]) + "  " + kSectionNames[sectionIndex] + "###RedSquirrel/" + kSectionNames[sectionIndex];
			if (focusWindow == std::string(kSectionNames[sectionIndex]) + "###RedSquirrel/" + kSectionNames[sectionIndex])
			{
				ImGui::SetNextWindowFocus();
				focusWindow.clear();
			}
			bool open = true;
			if (ImGui::Begin(title.c_str(), &open))
				DrawSection(theme, static_cast<NavigatorSection>(sectionIndex), true);
			ImGui::End();
			if (!open)
				poppedOut[sectionIndex] = false;
		}
	}
}

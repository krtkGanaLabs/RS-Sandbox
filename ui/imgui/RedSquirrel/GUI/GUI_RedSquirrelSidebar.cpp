#include "GUI_RedSquirrelSidebar.h"

#include <algorithm>

#include "GUI_RedSquirrelThemeRuntime.h"
#include "GUI_RedSquirrelWidgets.h"
#include "IconsFontAwesome7.h"

namespace redsquirrel
{
	namespace
	{
		std::string ShortDate(const std::string& isoTime)
		{
			return (isoTime.size() >= 16 ? isoTime.substr(0, 10) + " " + isoTime.substr(11, 5) : isoTime);
		}

		std::string Text(const Json& value, const char* key)
		{
			return (value.contains(key) && value[key].is_string() ? value[key].get<std::string>() : std::string());
		}
	}

	GUI_RedSquirrelSidebar::GUI_RedSquirrelSidebar(RedSquirrelBridge& bridgeToUse, GUI_RedSquirrelChat& chatToUse)
		: bridge(bridgeToUse), chat(chatToUse)
	{
	}

	void GUI_RedSquirrelSidebar::Start()
	{
		bridge.ListRepositories();
	}

	void GUI_RedSquirrelSidebar::SelectRepository(const std::string& id)
	{
		if (id == repoId || chat.IsBusy())
			return;
		repoId = id;
		conversations.clear();
		memory.clear();
		index = {};
		chat.SetRepository(id);
		bridge.ListConversations(id);
		bridge.GetIndexStatus(id);
		bridge.Recall(id, "");
	}

	const RepositoryRow* GUI_RedSquirrelSidebar::CurrentRepository() const
	{
		const auto found = std::find_if(repositories.begin(), repositories.end(),
			[&](const RepositoryRow& row) { return row.id == repoId; });
		return (found == repositories.end() ? nullptr : &*found);
	}

	void GUI_RedSquirrelSidebar::OnEvent(const Event& event)
	{
		switch (event.type)
		{
		case EventType::ListRepositories:
		case EventType::OpenRepository:
		{
			if (!event.ok)
				break;
			const Json list = event.payload.is_array() ? event.payload : Json::array({ event.payload });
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
		{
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
				index.status = Text(run, "status");
				index.error = Text(run, "error");
			}
			nextIndexPoll = index.running ? ImGui::GetTime() + 1.0 : 0.0;
			if (!index.running)
				bridge.ListRepositories();   // fresh file and symbol counts
			break;
		}
		case EventType::NewConversation:
			if (event.ok)
				bridge.ListConversations(repoId);
			break;
		case EventType::ListConversations:
			if (event.ctxRepo != repoId || !event.ok)
				break;
			conversations.clear();
			for (const Json& item : event.payload)
				conversations.push_back({ Text(item, "id"), Text(item, "title"), Text(item, "updated_at"), item.value("archived", false) });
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
			{
				bridge.ListConversations(repoId);   // titles and order change after a run
				bridge.Recall(repoId, memoryQuery.data());
			}
			break;
		default:
			break;
		}
	}

	void GUI_RedSquirrelSidebar::Draw(const RedSquirrelTheme& theme)
	{
		if (index.running && nextIndexPoll > 0.0 && ImGui::GetTime() >= nextIndexPoll)
		{
			nextIndexPoll = 0.0;
			bridge.GetIndexStatus(repoId);
		}
		if (!ImGui::Begin(ICON_FA_FOLDER_TREE "  RedSquirrel###RedSquirrel/Sidebar"))
		{
			ImGui::End();
			return;
		}
		DrawRepositoryCard(theme);
		DrawConversationsCard(theme);
		DrawMemoryCard(theme);
		ImGui::End();
	}

	void GUI_RedSquirrelSidebar::DrawRepositoryCard(const RedSquirrelTheme& theme)
	{
		const ImVec4 muted = ToVec4(theme.Get(Token::TextMuted));
		BeginCard(theme);
		ImGui::TextUnformatted(ICON_FA_CODE_BRANCH "  Repository");
		const RepositoryRow* current = CurrentRepository();
		ImGui::SetNextItemWidth(CardInnerWidth() - ImGui::GetFrameHeight() - ImGui::GetStyle().ItemSpacing.x);
		if (ImGui::BeginCombo("##repository", current ? current->name.c_str() : "Choose a repository"))
		{
			for (const RepositoryRow& row : repositories)
				if (ImGui::Selectable(row.name.c_str(), row.id == repoId))
					SelectRepository(row.id);
			ImGui::EndCombo();
		}
		ImGui::SameLine();
		if (IconButton("##openRepository", ICON_FA_PLUS, "Open a repository"))
			ImGui::OpenPopup("OpenRepository");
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

		if (current != nullptr)
		{
			ImGui::TextColored(muted, "%d files, %d symbols", current->files, current->symbols);
			if (index.running)
			{
				const float fraction = index.filesTotal > 0 ? static_cast<float>(index.filesParsed) / index.filesTotal : 0.0f;
				ImGui::ProgressBar(fraction, ImVec2(CardInnerWidth(), 0.0f), "Indexing...");
			}
			else
			{
				ImGui::TextColored(muted, "Indexed %s", current->lastIndexed.empty() ? "never" : ShortDate(current->lastIndexed).c_str());
				ImGui::SameLine();
				if (ImGui::SmallButton(ICON_FA_ARROWS_ROTATE "  Update"))
					bridge.StartIndex(repoId, false);
				if (ImGui::BeginPopupContextItem("##fullIndex"))
				{
					if (ImGui::MenuItem("Full re-index"))
						bridge.StartIndex(repoId, true);
					ImGui::EndPopup();
				}
			}
			if (!index.error.empty())
				ImGui::TextColored(ToVec4(theme.Get(Token::Error)), "%s", index.error.c_str());
		}
		EndCard(theme);
	}

	void GUI_RedSquirrelSidebar::DrawConversationsCard(const RedSquirrelTheme& theme)
	{
		BeginCard(theme);
		ImGui::TextUnformatted(ICON_FA_COMMENTS "  Conversations");
		ImGui::BeginDisabled(repoId.empty() || chat.IsBusy());
		if (ImGui::SmallButton(ICON_FA_PLUS "  New chat"))
			chat.StartNewConversation();
		ImGui::EndDisabled();
		ImGui::SameLine();
		ImGui::Checkbox("Archived", &showArchived);
		if (ImGui::IsItemHovered())
			ImGui::SetTooltip("Chats idle for 30 days move to the archive. Writing in one brings it back.");

		const ImVec4 muted = ToVec4(theme.Get(Token::TextMuted));
		int shown = 0;
		for (const ConversationRow& row : conversations)
		{
			if (row.archived && !showArchived)
				continue;
			++shown;
			ImGui::PushID(row.id.c_str());
			const std::string label = std::string(row.archived ? ICON_FA_BOX_ARCHIVE "  " : "") + (row.title.empty() ? "Untitled" : row.title);
			if (ImGui::Selectable(label.c_str(), row.id == chat.ConversationId(), 0, ImVec2(CardInnerWidth(), 0.0f)))
				chat.OpenConversation(row.id);
			if (ImGui::IsItemHovered())
				ImGui::SetTooltip("%s", ShortDate(row.updatedAt).c_str());
			ImGui::PopID();
		}
		if (shown == 0)
			ImGui::TextColored(muted, repoId.empty() ? "Open a repository first." : "No chats yet.");
		EndCard(theme);
	}

	void GUI_RedSquirrelSidebar::DrawMemoryCard(const RedSquirrelTheme& theme)
	{
		BeginCard(theme);
		ImGui::TextUnformatted(ICON_FA_BRAIN "  Memory");
		ImGui::SetNextItemWidth(CardInnerWidth());
		if (ImGui::InputTextWithHint("##memoryQuery", "Search what was remembered", memoryQuery.data(), memoryQuery.size(),
			ImGuiInputTextFlags_EnterReturnsTrue) && !repoId.empty())
			bridge.Recall(repoId, memoryQuery.data());

		const ImVec4 muted = ToVec4(theme.Get(Token::TextMuted));
		ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + CardInnerWidth());
		for (const MemoryRow& row : memory)
		{
			ImGui::TextWrapped("%s", row.content.c_str());
			ImGui::TextColored(muted, "%s - %s", row.scope.c_str(), row.kind.c_str());
			if (row.stale)
			{
				ImGui::SameLine();
				ImGui::TextColored(ToVec4(theme.Get(Token::Warning)), ICON_FA_TRIANGLE_EXCLAMATION "  file changed since");
			}
		}
		ImGui::PopTextWrapPos();
		if (memory.empty())
			ImGui::TextColored(muted, "Nothing yet. Say \"remember ...\" in a chat.");
		EndCard(theme);
	}
}

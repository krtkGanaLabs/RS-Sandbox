#include "GUI_RedSquirrelMemoryPanel.h"

#include <algorithm>
#include <fstream>
#include <map>

#include "GUI_RedSquirrelMarkdown.h"
#include "GUI_RedSquirrelThemeRuntime.h"
#include "GUI_RedSquirrelWidgets.h"
#include "IconsFontAwesome7.h"
#include "RSCore.h"
#include "RedSquirrelMemoryStore.h"
#include "RedSquirrelNotes.h"
#include "RedSquirrelPaths.h"
#include "RedSquirrelWorkState.h"
#include "imgui.h"

namespace redsquirrel
{
	namespace
	{
		// Text fields of any length: ImGui writes into a buffer, the string grows when it is full.
		int Grow(ImGuiInputTextCallbackData* data)
		{
			if (data->EventFlag == ImGuiInputTextFlags_CallbackResize)
			{
				auto* text = static_cast<std::string*>(data->UserData);
				text->resize(static_cast<std::size_t>(data->BufTextLen));
				data->Buf = text->data();
			}
			return 0;
		}

		bool EditText(const char* id, std::string& text, ImVec2 size)
		{
			return ImGui::InputTextMultiline(id, text.data(), text.capacity() + 1, size, ImGuiInputTextFlags_CallbackResize, Grow, &text);
		}

		bool EditLine(const char* id, std::string& text)
		{
			return ImGui::InputText(id, text.data(), text.capacity() + 1, ImGuiInputTextFlags_CallbackResize, Grow, &text);
		}

		std::filesystem::path DataFolder()
		{
			return (RSCore::Instance().IsRunning() ? RSCore::Instance().Settings().storage.databaseFile.parent_path() : DefaultDataFolder());
		}
	}

	GUI_RedSquirrelMemoryPanel::GUI_RedSquirrelMemoryPanel(RedSquirrelBridge& bridgeToUse) : bridge(bridgeToUse)
	{
	}

	void GUI_RedSquirrelMemoryPanel::SetRepository(const std::string& repo)
	{
		if (repo == repoId)
			return;
		repoId = repo;
		kind = Kind::None;
		selected.clear();
	}

	PromptContextStore GUI_RedSquirrelMemoryPanel::Contexts() const
	{
		const std::filesystem::path root = bridge.Session().IsOpen() ? bridge.Session().Root() : std::filesystem::path();
		return PromptContextStore(root.empty() ? DataFolder() / "team-prompt-contexts.json" : root / ".redsquirrel" / "prompt-contexts.json",
			DataFolder() / "prompt-contexts.json");
	}

	NoteStore GUI_RedSquirrelMemoryPanel::SharedNotes() const
	{
		const std::filesystem::path root = bridge.Session().IsOpen() ? bridge.Session().Root() : DataFolder() / "shared";
		return NoteStore(root / ".redsquirrel" / "atlas");
	}

	void GUI_RedSquirrelMemoryPanel::Select(Kind what, const std::string& id)
	{
		kind = what;
		selected = id;
		message.clear();
		if (what == Kind::Context)
		{
			editing = {};
			for (const PromptContext& context : Contexts().List())
				if (context.id == id)
					editing = context;
			if (id.empty())
				editing.name = "New context";
		}
		else if (what == Kind::Note || what == Kind::SharedNote)
		{
			noteText = (what == Kind::Note ? bridge.Notes(repoId) : SharedNotes()).Read(id);
			noteBlocks = ParseMarkdown(noteText);
			notePreview = true;
		}
		else if (what == Kind::Chat)
		{
			std::string transcript;
			for (const MessageRecord& entry : RSCore::Instance().Conversations().Messages(id))
				transcript += (entry.role == "user" ? "**You:** " : "**RedSquirrel:** ") + entry.content + "\n\n";
			chatBlocks = ParseMarkdown(transcript.empty() ? std::string("No messages.") : transcript);
		}
	}

	void GUI_RedSquirrelMemoryPanel::Draw(const RedSquirrelTheme& theme, bool* open)
	{
		if (!ImGui::Begin(ICON_FA_BRAIN "  Memory###RedSquirrel/Memory", open))
		{
			ImGui::End();
			return;
		}
		if (repoId.empty() || !RSCore::Instance().IsRunning())
		{
			TextDisabledWrapped("Open a repository to see what RedSquirrel keeps for it.");
			ImGui::End();
			return;
		}
		const float treeWidth = theme.metrics.Scaled(270.0f);
		if (ImGui::BeginChild("##memoryTree", ImVec2(treeWidth, 0.0f), ImGuiChildFlags_None))
			DrawTree(theme);
		ImGui::EndChild();
		ImGui::SameLine();
		if (ImGui::BeginChild("##memoryBody", ImVec2(0.0f, 0.0f), ImGuiChildFlags_None))
		{
			const float width = (std::min)(ImGui::GetContentRegionAvail().x, theme.metrics.Scaled(1000.0f));
			ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + width);
			switch (kind)
			{
			case Kind::Context: DrawContext(theme); break;
			case Kind::Note: DrawNote(theme, false); break;
			case Kind::SharedNote: DrawNote(theme, true); break;
			case Kind::Fact: DrawFact(theme); break;
			case Kind::Chat: DrawChat(theme); break;
			case Kind::Notebook: DrawNotebook(theme); break;
			default: DrawHome(theme); break;
			}
			ImGui::PopTextWrapPos();
		}
		ImGui::EndChild();
		ImGui::End();
	}

	void GUI_RedSquirrelMemoryPanel::DrawTree(const RedSquirrelTheme& theme)
	{
		const auto row = [&](Kind what, const std::string& id, const char* icon, const std::string& label, const std::string& trailing = {}) {
			ImGui::PushID((std::to_string(static_cast<int>(what)) + id).c_str());
			if (NavRow(theme, "##row", icon, label.c_str(), trailing.empty() ? nullptr : trailing.c_str(), kind == what && selected == id))
				Select(what, id);
			ImGui::PopID();
		};
		if (NavRow(theme, "##home", ICON_FA_TABLE_CELLS_LARGE, "Overview", nullptr, kind == Kind::None))
			Select(Kind::None, "");
		const std::vector<PromptContext> contexts = Contexts().List();
		const auto contextRows = [&](bool team) {
			for (const PromptContext& context : contexts)
				if (context.team == team)
					row(Kind::Context, context.id, context.enabled ? ICON_FA_QUOTE_LEFT : ICON_FA_EYE_SLASH, context.name, ContextPlaceName(context.place));
			if (ImGui::SmallButton(team ? "+ Team context##addTeam" : "+ My context##addMine"))
			{
				Select(Kind::Context, "");
				editing.team = team;
			}
		};
		ImGui::Spacing();
		if (ImGui::TreeNodeEx("Global, for the team", ImGuiTreeNodeFlags_DefaultOpen))
		{
			TextDisabledWrapped("In the repository; commit to share.");
			if (ImGui::TreeNodeEx("Prompt contexts##team", ImGuiTreeNodeFlags_DefaultOpen))
			{
				contextRows(true);
				ImGui::TreePop();
			}
			if (ImGui::TreeNodeEx("Shared Atlas pages", ImGuiTreeNodeFlags_DefaultOpen))
			{
				for (const NoteInfo& note : SharedNotes().List())
					row(Kind::SharedNote, note.id, ICON_FA_BOOK, note.title, note.date);
				ImGui::TreePop();
			}
			ImGui::TreePop();
		}
		if (ImGui::TreeNodeEx("Personal", ImGuiTreeNodeFlags_DefaultOpen))
		{
			if (ImGui::TreeNodeEx("Prompt contexts##mine", ImGuiTreeNodeFlags_DefaultOpen))
			{
				contextRows(false);
				ImGui::TreePop();
			}
			if (ImGui::TreeNodeEx("Atlas notes", ImGuiTreeNodeFlags_DefaultOpen))
			{
				for (const NoteInfo& note : bridge.Notes(repoId).List())
					row(Kind::Note, note.id, note.kind == "imported" ? ICON_FA_FILE_IMPORT : ICON_FA_BOOKMARK, note.title, note.date.size() >= 10 ? note.date.substr(5) : note.date);
				ImGui::TreePop();
			}
			if (ImGui::TreeNodeEx("Remembered"))
			{
				MemoryStore memory(RSCore::Instance().GetDatabase());
				for (const MemoryEntry& entry : memory.Recall(repoId, "", 50))
					row(Kind::Fact, entry.id, ICON_FA_LIGHTBULB, entry.content.substr(0, 40), entry.kind);
				ImGui::TreePop();
			}
			if (ImGui::TreeNodeEx("Chats, by day"))
			{
				// Sessions as folders: one per day, each chat a file in it.
				std::map<std::string, std::vector<ConversationRecord>, std::greater<>> byDay;
				for (const ConversationRecord& conversation : RSCore::Instance().Conversations().List(repoId, 200))
					byDay[conversation.updatedAt.substr(0, 10)].push_back(conversation);
				for (const auto& [day, conversations] : byDay)
					if (ImGui::TreeNode(day.c_str()))
					{
						for (const ConversationRecord& conversation : conversations)
							row(Kind::Chat, conversation.id, ICON_FA_COMMENTS, conversation.title.empty() ? "Untitled" : conversation.title);
						ImGui::TreePop();
					}
				if (byDay.empty())
					TextDisabledWrapped("No chats yet.");
				ImGui::TreePop();
			}
			row(Kind::Notebook, "notebook", ICON_FA_TERMINAL, "Notebook results");
			ImGui::TreePop();
		}
		ImGui::Spacing();
		TextDisabledWrapped(ICON_FA_FLOPPY_DISK "  Autosave: %s", WorkState::Instance().LastSaved().c_str());
	}

	void GUI_RedSquirrelMemoryPanel::DrawHome(const RedSquirrelTheme& theme)
	{
		TitleText(theme, "Memory");
		TextDisabledWrapped("What RedSquirrel keeps for this repository. Everything here can be read and edited; work is saved as you go.");
		ImGui::Spacing();
		const std::vector<PromptContext> contexts = Contexts().List();
		int teamContexts = 0;
		for (const PromptContext& context : contexts)
			teamContexts += context.team ? 1 : 0;
		const std::size_t notes = bridge.Notes(repoId).List().size();
		const std::size_t shared = SharedNotes().List().size();
		const std::size_t chats = RSCore::Instance().Conversations().List(repoId, 200).size();
		MemoryStore memory(RSCore::Instance().GetDatabase());
		const std::size_t facts = memory.Recall(repoId, "", 200).size();
		std::vector<GridCard> cards = {
			{ "Prompt contexts", std::to_string(contexts.size()), "Headers and footers added to every Copy for agent, and to model requests when connected. " +
				std::to_string(teamContexts) + " shared with the team.", "", Token::Border, {} },
			{ "Shared Atlas pages", std::to_string(shared), "Pages the team keeps in the repository, exported with the Atlas.", "", Token::Border, {} },
			{ "Atlas notes", std::to_string(notes), "Imported agent pages, saved notebook results and reviews. Yours until you share one.", "", Token::Border, {} },
			{ "Chats", std::to_string(chats), "Every chat, kept by day; nothing is lost when the app closes.", "", Token::Border, {} },
			{ "Remembered", std::to_string(facts), "Facts and decisions the chat was asked to remember.", "", Token::Border, {} },
		};
		const int clicked = CardGrid(theme, "##kinds", cards, 240.0f);
		if (clicked == 0)
			Select(Kind::Context, contexts.empty() ? "" : contexts.front().id);
		else if (clicked == 1 && shared > 0)
			Select(Kind::SharedNote, SharedNotes().List().front().id);
		else if (clicked == 2 && notes > 0)
			Select(Kind::Note, bridge.Notes(repoId).List().front().id);

		// The same recent work as the Atlas home and the Files tab.
		const std::vector<RecentItem> recent = WorkState::Instance().Recent({}, 8);
		if (!recent.empty())
		{
			ImGui::Spacing();
			SectionTitle(theme, "Recent work");
			std::vector<GridCard> recentCards;
			for (const RecentItem& item : recent)
				recentCards.push_back({ item.title, item.kind, item.detail, "", Token::Border, {} });
			const int open = CardGrid(theme, "##recentWork", recentCards, 220.0f);
			if (open >= 0 && openKey)
				openKey(recent[static_cast<std::size_t>(open)].key);
		}
	}

	void GUI_RedSquirrelMemoryPanel::DrawContext(const RedSquirrelTheme& theme)
	{
		TitleText(theme, editing.id.empty() ? "New prompt context" : "Prompt context");
		TextDisabledWrapped("Text RedSquirrel puts before (header) or after (footer) every brief it copies, and every model request when connected.");
		ImGui::Spacing();
		ImGui::TextUnformatted("Name");
		ImGui::SetNextItemWidth(-1.0f);
		EditLine("##name", editing.name);
		ImGui::Spacing();
		ImGui::TextUnformatted("Where it goes");
		// The places come from the enum, so a new place shows up here by itself.
		static const ContextPlace kPlaces[] = { ContextPlace::Header, ContextPlace::Footer };
		static const char* const kPlaceLabels[] = { "Header: before everything", "Footer: after everything" };
		int place = editing.place == ContextPlace::Footer ? 1 : 0;
		if (SegmentedControl(theme, "##place", kPlaceLabels, 2, &place))
			editing.place = kPlaces[place];
		ImGui::Spacing();
		SwitchRow(theme, "##enabled", "Used", "Off keeps the text without adding it anywhere.", &editing.enabled);
		SwitchRow(theme, "##team", "Shared with the team", "In the repository (.redsquirrel/prompt-contexts.json); commit it like code.", &editing.team);
		ImGui::Spacing();
		ImGui::TextUnformatted("Text");
		EditText("##text", editing.text, ImVec2(-1.0f, theme.metrics.Scaled(200.0f)));
		ImGui::Spacing();
		PromptContextStore store = Contexts();
		if (ImGui::Button(ICON_FA_FLOPPY_DISK "  Save"))
		{
			const std::string id = store.Save(editing);
			message = id.empty() ? "Could not save." : "Saved.";
			if (!id.empty())
				selected = editing.id = id;
		}
		if (!editing.id.empty())
		{
			ImGui::SameLine();
			if (ImGui::Button(ICON_FA_TRASH "  Remove"))
			{
				store.Remove(editing.id);
				Select(Kind::None, "");
				return;
			}
		}
		if (!message.empty())
		{
			ImGui::SameLine();
			ImGui::AlignTextToFramePadding();
			TextColoredWrapped(ToVec4(theme.Get(Token::Success)), "%s", message.c_str());
		}
		ImGui::Spacing();
		SectionTitle(theme, "What a brief looks like with all enabled contexts");
		if (BeginFlatCard(theme, "##preview"))
		{
			ImGui::PushStyleColor(ImGuiCol_Text, ToVec4(theme.Get(Token::TextSecondary)));
			ImGui::TextWrapped("%s", store.Apply("( the brief )").c_str());
			ImGui::PopStyleColor();
		}
		EndFlatCard();
	}

	void GUI_RedSquirrelMemoryPanel::DrawNote(const RedSquirrelTheme& theme, bool shared)
	{
		NoteStore store = shared ? SharedNotes() : bridge.Notes(repoId);
		std::string title = selected;
		for (const NoteInfo& note : store.List())
			if (note.id == selected)
				title = note.title;
		TitleText(theme, title.c_str());
		TextDisabledWrapped(shared ? "Shared with the team, in the repository." : "Yours, in RedSquirrel's data folder.");
		ImGui::Spacing();
		static const char* const kViews[] = { "Read", "Edit" };
		int view = notePreview ? 0 : 1;
		if (SegmentedControl(theme, "##noteView", kViews, 2, &view))
		{
			notePreview = view == 0;
			noteBlocks = ParseMarkdown(noteText);
		}
		ImGui::SameLine();
		if (ImGui::Button(ICON_FA_MAP "  Open in Atlas") && openKey && !shared)
			openKey("note:" + selected);
		ImGui::SameLine();
		if (!shared && ImGui::Button(ICON_FA_USERS "  Share with the team"))
		{
			const std::string id = SharedNotes().Save("shared", noteText, title);
			message = id.empty() ? "Could not share." : "Shared: it is in .redsquirrel/atlas; commit it for the team.";
		}
		ImGui::SameLine();
		if (ImGui::Button(ICON_FA_TRASH "  Remove"))
			ImGui::OpenPopup("##removeNote");
		if (ImGui::BeginPopup("##removeNote"))
		{
			ImGui::TextUnformatted("Remove this page for good?");
			if (ImGui::Button("Remove"))
			{
				store.Remove(selected);
				ImGui::CloseCurrentPopup();
				ImGui::EndPopup();
				Select(Kind::None, "");
				return;
			}
			ImGui::SameLine();
			if (ImGui::Button("Keep"))
				ImGui::CloseCurrentPopup();
			ImGui::EndPopup();
		}
		if (!message.empty())
			TextColoredWrapped(ToVec4(theme.Get(Token::Success)), "%s", message.c_str());
		ImGui::Spacing();
		if (notePreview)
			DrawMarkdown(theme, noteBlocks, ImGui::GetContentRegionAvail().x, codeFont);
		else
		{
			// Editing writes the file a moment after typing stops, so nothing typed is lost.
			if (EditText("##noteText", noteText, ImVec2(-1.0f, ImGui::GetContentRegionAvail().y - ImGui::GetFrameHeightWithSpacing())))
			{
				const std::string body = noteText;
				// Saved in place: the store keeps the id and rewrites the header.
				const std::filesystem::path file = store.Folder() / (selected + ".md");
				std::string header = "---\nkind: " + std::string(shared ? "shared" : "saved") + "\ntitle: " + title + "\n---\n\n";
				for (const NoteInfo& note : store.List())
					if (note.id == selected)
						header = "---\nkind: " + note.kind + "\ntitle: " + note.title + "\ndate: " + note.date + "\n---\n\n";
				std::ofstream(file, std::ios::binary | std::ios::trunc) << header << body;
			}
			TextDisabledWrapped("Saved as you type.");
		}
	}

	void GUI_RedSquirrelMemoryPanel::DrawFact(const RedSquirrelTheme& theme)
	{
		MemoryStore memory(RSCore::Instance().GetDatabase());
		const std::optional<MemoryEntry> entry = memory.Get(selected);
		if (!entry)
		{
			TextDisabledWrapped("Not found.");
			return;
		}
		TitleText(theme, ("Remembered " + entry->kind).c_str());
		TextDisabledWrapped("%s%s", entry->createdAt.c_str(), entry->sourcePath.empty() ? "" : (" · " + entry->sourcePath).c_str());
		ImGui::Spacing();
		ImGui::TextWrapped("%s", entry->content.c_str());
		ImGui::Spacing();
		if (ImGui::Button(ICON_FA_TRASH "  Forget"))
		{
			memory.Forget(selected);
			Select(Kind::None, "");
		}
	}

	void GUI_RedSquirrelMemoryPanel::DrawChat(const RedSquirrelTheme& theme)
	{
		const std::optional<ConversationRecord> conversation = RSCore::Instance().Conversations().Get(selected);
		TitleText(theme, conversation && !conversation->title.empty() ? conversation->title.c_str() : "Chat");
		if (conversation)
			TextDisabledWrapped("started %s · last %s", conversation->createdAt.c_str(), conversation->updatedAt.c_str());
		ImGui::Spacing();
		DrawMarkdown(theme, chatBlocks, ImGui::GetContentRegionAvail().x, codeFont);
	}

	void GUI_RedSquirrelMemoryPanel::DrawNotebook(const RedSquirrelTheme& theme)
	{
		TitleText(theme, "Notebook results");
		TextDisabledWrapped("What the line at the bottom of the Atlas home ran; kept across restarts.");
		ImGui::Spacing();
		const nlohmann::json entries = WorkState::Instance().Get("notebook");
		if (!entries.is_array() || entries.empty())
		{
			TextDisabledWrapped("Nothing yet.");
			return;
		}
		for (const nlohmann::json& entry : entries)
		{
			if (codeFont != nullptr)
			{
#if IMGUI_VERSION_NUM >= 19200
				ImGui::PushFont(codeFont, 0.0f);
#else
				ImGui::PushFont(codeFont);
#endif
			}
			TextColoredWrapped(ToVec4(theme.Get(Token::TextMuted)), "› %s", entry.value("line", std::string()).c_str());
			if (codeFont != nullptr)
				ImGui::PopFont();
			if (BeginFlatCard(theme, ("##nb" + entry.value("line", std::string())).c_str()))
				ImGui::TextWrapped("%s", entry.value("text", std::string()).substr(0, 4000).c_str());
			EndFlatCard();
		}
	}
}

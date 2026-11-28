#include "GUI_RedSquirrelMemoryPanel.h"
#include "RedSquirrelUiBackground.h"
#include "GUI_RedSquirrelMarkdownEditor.h"
#include "RedSquirrelHtmlPage.h"
#include "GUI_RedSquirrelScreenshots.h"

#include <algorithm>
#include <cctype>
#include <fstream>
#include <map>

#include "GUI_RedSquirrelMarkdown.h"
#include "GUI_RedSquirrelThemeRuntime.h"
#include "GUI_RedSquirrelBlocks.h"
#include "GUI_RedSquirrelIcons.h"
#include "GUI_RedSquirrelWidgets.h"
#include "IconsFontAwesome7.h"
#include "RSCore.h"
#include "RedSquirrelMeaningSearch.h"
#include "RedSquirrelMemoryStore.h"
#include "RedSquirrelNotes.h"
#include "RedSquirrelPaths.h"
#include "RedSquirrelWorkState.h"
#include "imgui.h"

namespace redsquirrel
{
	namespace
	{
		// A small icon in a tone, on the line the next wrapped text continues.
		void LeadIcon(const RedSquirrelTheme& theme, const char* icon, Token tone)
		{
			ImGui::PushStyleColor(ImGuiCol_Text, ToVec4(theme.Get(tone)));
			ImGui::TextUnformatted(icon);
			ImGui::PopStyleColor();
			ImGui::SameLine(0.0f, theme.metrics.Space(2));
		}
	}

	namespace
	{
		// The id that takes the place of a removed row: the one below it, else the one above, else none.
		std::string RowAfterRemoval(const std::vector<std::string>& ids, const std::string& removed)
		{
			const auto found = std::find(ids.begin(), ids.end(), removed);
			if (found == ids.end())
				return {};
			if (found + 1 != ids.end())
				return *(found + 1);
			if (found != ids.begin())
				return *(found - 1);
			return {};
		}
	}

	namespace
	{
		// Markdown special characters in names and paths ("TEST_P", "a*b") shown as written.
		std::string Plain(const std::string& text)
		{
			std::string out;
			out.reserve(text.size());
			for (const char letter : text)
			{
				if (letter == '*' || letter == '_' || letter == '`' || letter == '[' || letter == ']' || letter == '#' || letter == '<' || letter == '>'
					|| letter == '|' || letter == '~' || letter == '=')
					out += '\\';
				out += letter;
			}
			return out;
		}

		// An answer from the index (stored as its JSON) as Markdown for the saved chat: the summary, then the cards
		// under their headings, each with its kind and where it is. Never the raw JSON.
		std::string MeaningAsMarkdown(const std::string& stored)
		{
			const Json json = Json::parse(stored, nullptr, false);
			if (json.is_discarded() || !json.is_object())
				return ("_(an answer from the index that could not be read)_");
			const MeaningAnswer answer = MeaningAnswerFromJson(json);
			std::string text = answer.summary.empty() ? std::string() : answer.summary + "\n\n";
			constexpr std::size_t kShown = 24;
			std::string group;
			for (std::size_t index = 0; index < answer.cards.size() && index < kShown; ++index)
			{
				const MeaningCard& card = answer.cards[index];
				if (card.group != group && !card.group.empty())
				{
					group = card.group;
					text += "**" + Plain(group) + "**\n\n";
				}
				const std::string where = card.relPath.empty() ? std::string() : card.relPath + (card.line > 0 ? ":" + std::to_string(card.line) : std::string());
				text += "- " + Plain(card.title) + (card.kind.empty() ? std::string() : "  · " + card.kind) + (where.empty() ? std::string() : "  · " + Plain(where)) + "\n";
			}
			if (answer.cards.size() > kShown)
				text += "- and " + std::to_string(answer.cards.size() - kShown) + " more\n";
			if (answer.cards.empty() && answer.summary.empty())
				text += answer.understood ? "_(no cards)_" : "_(not understood)_";
			return text;
		}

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

	// One line of a remembered text: line breaks become spaces and the cut never lands inside a multi-byte character.
	static std::string OneLineOf(const std::string& text, std::size_t limit)
	{
		std::string flat;
		flat.reserve((std::min)(text.size(), limit + 4));
		for (const char letter : text)
			flat += (letter == '\n' || letter == '\r' || letter == '\t') ? ' ' : letter;
		if (flat.size() <= limit)
			return flat;
		std::size_t cut = limit;
		while (cut > 0 && (static_cast<unsigned char>(flat[cut]) & 0xC0) == 0x80)
			--cut;
		return flat.substr(0, cut) + "...";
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
		dbShown = std::make_shared<const MemoryDb>();
		dbAskedAt = -100.0;
		chatRecord.reset();
		transcriptFor.clear();
	}

	void GUI_RedSquirrelMemoryPanel::RefreshDb()
	{
		dbAskedAt = ImGui::GetTime();
		dbLoad.Request([repo = repoId]
		{
			auto data = std::make_shared<MemoryDb>();
			data->repoId = repo;
			data->chats = RSCore::Instance().Conversations().List(repo, 200);
			MemoryStore memory(RSCore::Instance().GetDatabase());
			data->facts = memory.Recall(repo, "", 200);
			return std::shared_ptr<const MemoryDb>(data);
		});
	}

	const GUI_RedSquirrelMemoryPanel::MemoryDb& GUI_RedSquirrelMemoryPanel::Db()
	{
		if (dbLoad.Version() != dbSeen)
		{
			dbSeen = dbLoad.Version();
			if (const std::shared_ptr<const MemoryDb> loaded = dbLoad.Get(); loaded != nullptr && loaded->repoId == repoId)
				dbShown = loaded;
		}
		if (ImGui::GetTime() - dbAskedAt >= 2.0 || ImGui::GetTime() < dbAskedAt)
			RefreshDb();
		return *dbShown;
	}

	PromptContextStore GUI_RedSquirrelMemoryPanel::Contexts() const
	{
		return bridge.Session().Contexts();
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
			// The messages are read on a worker; the page says "Reading..." until they are there.
			chatBlocks = ParseMarkdown("Reading the messages...");
			chatRecord.reset();
			transcriptFor = id;
			transcriptLoad.Request([id]
			{
				auto loaded = std::make_shared<Transcript>();
				loaded->chatId = id;
				std::string transcript;
				for (const MessageRecord& entry : RSCore::Instance().Conversations().Messages(id))
				{
					if (entry.role == "user")
						transcript += "**You:** " + entry.content + "\n\n";
					else if (entry.role == "meaning")   // an answer from the index is stored as its cards' JSON: drawn as a list
						transcript += "**RedSquirrel** (from the index)\n\n" + MeaningAsMarkdown(entry.content) + "\n\n";
					else
						transcript += "**RedSquirrel:** " + entry.content + "\n\n";
				}
				loaded->markdown = transcript.empty() ? std::string("No messages.") : transcript;
				loaded->record = RSCore::Instance().Conversations().Get(id);
				return std::shared_ptr<const Transcript>(loaded);
			});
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
			EmptyState(theme, ICON_FA_BRAIN, "Open a repository to see what RedSquirrel keeps for it.");
			ImGui::End();
			return;
		}
		const float treeWidth = theme.metrics.Scaled(270.0f);
		// The tree, and under it a foot of its own: the autosave line never shares space with the tree's rows.
		ImGui::BeginGroup();
		const float foot = ImGui::GetFrameHeightWithSpacing() + theme.metrics.Space(2);
		if (ImGui::BeginChild("##memoryTree", ImVec2(treeWidth, -foot), ImGuiChildFlags_None))
			DrawTree(theme);
		ImGui::EndChild();
		{
			const ImVec2 lineAt = ImGui::GetCursorScreenPos();
			ImGui::GetWindowDrawList()->AddLine(lineAt, ImVec2(lineAt.x + treeWidth, lineAt.y), ToU32(theme.Get(Token::Border)));
			ImGui::Dummy(ImVec2(treeWidth, theme.metrics.Space(1)));
			ImGui::AlignTextToFramePadding();
			ImGui::PushStyleColor(ImGuiCol_Text, ToVec4(theme.Get(Token::TextMuted)));
			ImGui::TextUnformatted((ICON_FA_FLOPPY_DISK "  Autosave: " + WorkState::Instance().LastSaved()).c_str());
			ImGui::PopStyleColor();
		}
		ImGui::EndGroup();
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
			// The row's id carries its label (PushID keeps it unique), so a click-test script can name it.
			if (NavRow(theme, (label + "##row").c_str(), icon, label.c_str(), trailing.empty() ? nullptr : trailing.c_str(), kind == what && selected == id))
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
			if (ChipButton(theme, team ? "+ Team context##addTeam" : "+ My context##addMine"))
			{
				Select(Kind::Context, "");
				editing.team = team;
			}
		};
		ImGui::Spacing();
		if (ImGui::TreeNodeEx("Global, for the team", ImGuiTreeNodeFlags_DefaultOpen))
		{
			LeadIcon(theme, icons::Team, Token::TextMuted);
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
				// Newest first and strongest, older notes fainter, as everywhere work is listed by time.
				std::vector<NoteInfo> notes = bridge.Notes(repoId).List();
				std::stable_sort(notes.begin(), notes.end(), [](const NoteInfo& left, const NoteInfo& right) { return left.date > right.date; });
				for (std::size_t index = 0; index < notes.size(); ++index)
				{
					const NoteInfo& note = notes[index];
					ImGui::PushStyleVar(ImGuiStyleVar_Alpha, ImGui::GetStyle().Alpha * (note.id == selected ? 1.0f : AgeFade(index, notes.size())));
					row(Kind::Note, note.id, note.kind == "imported" ? ICON_FA_FILE_IMPORT : ICON_FA_BOOKMARK, note.title, note.date.size() >= 10 ? note.date.substr(5) : note.date);
					ImGui::PopStyleVar();
				}
				ImGui::TreePop();
			}
			if (ImGui::TreeNodeEx("Remembered"))
			{
				std::size_t factsShown = 0;
				for (const MemoryEntry& entry : Db().facts)
				{
					if (factsShown++ >= 50)
						break;
					row(Kind::Fact, entry.id, ICON_FA_LIGHTBULB, OneLineOf(entry.content, 40), entry.kind);
				}
				ImGui::TreePop();
			}
			if (ImGui::TreeNodeEx("Chats, by day"))
			{
				// Sessions as folders: one per day, each chat a file in it.
				std::map<std::string, std::vector<ConversationRecord>, std::greater<>> byDay;
				for (const ConversationRecord& conversation : Db().chats)
					byDay[conversation.updatedAt.substr(0, 10)].push_back(conversation);
				std::size_t dayIndex = 0;
				for (const auto& [day, conversations] : byDay)
				{
					ImGui::PushStyleVar(ImGuiStyleVar_Alpha, ImGui::GetStyle().Alpha * AgeFade(dayIndex++, byDay.size()));   // older days fainter
					if (ImGui::TreeNode(day.c_str()))
					{
						for (const ConversationRecord& conversation : conversations)
							row(Kind::Chat, conversation.id, ICON_FA_COMMENTS, conversation.title.empty() ? "Untitled" : conversation.title);
						ImGui::TreePop();
					}
					ImGui::PopStyleVar();
				}
				if (byDay.empty())
					EmptyState(theme, icons::Note, "No chats yet.");
				ImGui::TreePop();
			}
			row(Kind::Notebook, "notebook", ICON_FA_TERMINAL, "Notebook results");
			ImGui::TreePop();
		}
	}

	void GUI_RedSquirrelMemoryPanel::DrawHome(const RedSquirrelTheme& theme)
	{
		PageHeader(theme, ICON_FA_BRAIN, "Memory", "What RedSquirrel keeps for this repository. Everything here can be read and edited; work is saved as you go.");
		const std::vector<PromptContext> contexts = Contexts().List();
		int teamContexts = 0;
		for (const PromptContext& context : contexts)
			teamContexts += context.team ? 1 : 0;
		const std::size_t notes = bridge.Notes(repoId).List().size();
		const std::size_t shared = SharedNotes().List().size();
		const std::size_t chats = Db().chats.size();
		const std::size_t facts = Db().facts.size();
		std::vector<GridCard> cards = {
			{ "Prompt contexts", std::to_string(contexts.size()), "Headers and footers added to every Copy to agent, and to model requests when connected. " +
				std::to_string(teamContexts) + " shared with the team.", "", Token::Border, {} },
			{ "Shared Atlas pages", std::to_string(shared), "Pages the team keeps in the repository, exported with the Atlas.", "", Token::Border, {} },
			{ "Atlas notes", std::to_string(notes), "Imported agent pages, saved notebook results and reviews. Yours until you share one.", "", Token::Border, {} },
			{ "Chats", std::to_string(chats), "Every chat, kept by day; nothing is lost when the app closes.", "", Token::Border, {} },
			{ "Remembered", std::to_string(facts), "Facts and decisions the chat was asked to remember.", "", Token::Border, {} },
		};
		if (BeginSectionCard(theme, "##memoryKinds", "What is kept", { HeaderChip{ std::to_string(chats + notes + shared + facts) + (chats + notes + shared + facts == 1 ? " item" : " items"), ChipState::Info } }, icons::Backup))
		{
			const int clicked = CardGrid(theme, "##kinds", cards, 240.0f);
			if (clicked == 0)
				Select(Kind::Context, contexts.empty() ? "" : contexts.front().id);
			else if (clicked == 1 && shared > 0)
				Select(Kind::SharedNote, SharedNotes().List().front().id);
			else if (clicked == 2 && notes > 0)
				Select(Kind::Note, bridge.Notes(repoId).List().front().id);
		}
		EndSectionCard();

		// Every kept item as a selectable row: a click opens it, the way a tree row does.
		ImGui::Spacing();
		if (BeginSectionCard(theme, "##memoryItems", "Open an item", {}, icons::File))
		{
			// A filter over the rows below: words in the title or the detail, any case. It keeps its text until cleared.
			ImGui::SetNextItemWidth((std::min)(ImGui::GetContentRegionAvail().x, theme.metrics.Scaled(320.0f)));
			ImGui::InputTextWithHint("##memoryFilter", "Filter items", itemFilter.data(), itemFilter.size());
			std::string filterLower(itemFilter.data());
			std::transform(filterLower.begin(), filterLower.end(), filterLower.begin(), [](unsigned char letter) { return static_cast<char>(std::tolower(letter)); });
			const auto itemRow = [&](Kind what, const std::string& id, const char* icon, const std::string& title, const std::string& detail,
				const std::function<void()>& open = {}) {
				const std::string text = std::string(icon) + "  " + (title.empty() ? std::string("Untitled") : title) + (detail.empty() ? "" : "   " + detail);
				if (!filterLower.empty())
				{
					std::string textLower = text;
					std::transform(textLower.begin(), textLower.end(), textLower.begin(), [](unsigned char letter) { return static_cast<char>(std::tolower(letter)); });
					if (textLower.find(filterLower) == std::string::npos)
						return;
				}
				ImGui::PushID((std::string("kept") + std::to_string(static_cast<int>(what)) + id).c_str());
				// Fitted to the row, the whole text in the tooltip when it was cut.
				const std::string shownText = FitToWidth(text, ImGui::GetContentRegionAvail().x - theme.metrics.Scaled(24.0f));
				if (MotionSelectable((shownText + "##item").c_str(), false))
				{
					if (open)
						open();
					else
						Select(what, id);
				}
				if (shownText != text && ImGui::IsItemHovered())
					ImGui::SetTooltip("%s", text.c_str());
				ImGui::PopID();
			};
			const auto groupTitle = [&](const char* title) {
				ImGui::Spacing();
				ImGui::PushStyleColor(ImGuiCol_Text, ToVec4(theme.Get(Token::TextMuted)));
				ImGui::TextUnformatted(title);
				ImGui::PopStyleColor();
			};
			groupTitle("Chats");
			std::size_t shown = 0;
			for (const ConversationRecord& conversation : Db().chats)
			{
				if (shown++ >= (filterLower.empty() ? 25u : 200u))
					break;
				itemRow(Kind::Chat, conversation.id, ICON_FA_COMMENTS, conversation.title, conversation.updatedAt.substr(0, 10));
			}
			if (shown == 0)
				EmptyState(theme, icons::Note, "No chats yet.");
			groupTitle("Notes");
			const std::vector<NoteInfo> teamNotes = SharedNotes().List();
			if (teamNotes.empty() && bridge.Notes(repoId).List().empty())
				TextDisabledWrapped("No notes yet. Use Save as note on an Atlas result, or Import an agent page beside Copy to agent.");
			for (const NoteInfo& note : teamNotes)
				itemRow(Kind::SharedNote, note.id, ICON_FA_BOOK, note.title, "shared");
			std::vector<NoteInfo> personalNotes = bridge.Notes(repoId).List();
			std::stable_sort(personalNotes.begin(), personalNotes.end(), [](const NoteInfo& left, const NoteInfo& right) { return left.date > right.date; });   // newest first, as in the tree
			for (const NoteInfo& note : personalNotes)
				itemRow(Kind::Note, note.id, note.kind == "imported" ? ICON_FA_FILE_IMPORT : ICON_FA_BOOKMARK, note.title, note.date);
			groupTitle("Cards");
			for (const PromptContext& context : contexts)
				itemRow(Kind::Context, context.id, ICON_FA_QUOTE_LEFT, context.name, ContextPlaceName(context.place));
			for (const nlohmann::json& card : WorkState::Instance().ContextCards())
			{
				const std::string key = card.value("key", "");
				itemRow(Kind::Context, "card" + key, ICON_FA_LAYER_GROUP, card.value("title", "Context"), "context",
					[this, key] { if (!key.empty() && openKey) openKey(key); });
			}
			groupTitle("Remembered");
			if (Db().facts.empty())
				TextDisabledWrapped("Nothing remembered yet. Say \"remember ...\" in a chat and it is kept here.");
			std::size_t factsListed = 0;
			for (const MemoryEntry& entry : Db().facts)
			{
				if (factsListed++ >= 50)
					break;
				itemRow(Kind::Fact, entry.id, ICON_FA_LIGHTBULB, OneLineOf(entry.content, 60), entry.kind);
			}
		}
		EndSectionCard();

		// The design's stack: headers on top, context cards, the brief, footers at the bottom, each kind in its colour.
		// Empty kinds show where they would go, so the page explains itself before anything is kept.
		ImGui::Spacing();
		const bool stackShown = BeginSectionCard(theme, "##memoryStack", "How every request is put together", {}, icons::Parts);
		std::vector<PromptStackPart> headers;
		std::vector<PromptStackPart> footers;
		for (const PromptContext& context : contexts)
			if (context.enabled)
				(context.place == ContextPlace::Footer ? footers : headers).push_back({ std::string(context.place == ContextPlace::Footer ? "Footer" : "Header")
					+ " · " + context.name + (context.team ? " · team" : ""), context.text });
		std::vector<PromptStackPart> contextParts;
		for (const nlohmann::json& card : WorkState::Instance().ContextCards())
			contextParts.push_back({ "Context · " + card.value("title", "Context"), card.value("text", "") });
		if (headers.empty())
			headers.push_back({ "Header · none yet", "Goes before every request: house style, rules. Add one with + Team context or + My context, "
				"or keep what you type in the chat as a header." });
		if (contextParts.empty())
			contextParts.push_back({ "Context · none yet", "Pages and texts between the headers and the brief. Pages join from the Atlas." });
		if (footers.empty())
			footers.push_back({ "Footer · none yet", "Goes after every request: what to send back, how to answer." });
		if (stackShown)
			PromptStack(theme, headers, contextParts, { "The brief", "What you asked, and what RedSquirrel found." }, footers);
		EndSectionCard();
		ImGui::Spacing();

		DrawPrompts(theme);
	}

	// Memory is about what goes to a model, so its first view ends with the prompts: the ones sent or copied lately,
	// then cards the person keeps for reuse. A click copies a card; right-click pins a recent one or removes a card.
	void GUI_RedSquirrelMemoryPanel::DrawPrompts(const RedSquirrelTheme& theme)
	{
		const auto firstLine = [](const std::string& text)
		{
			std::string line = text.substr(0, text.find('\n'));
			for (const char mark : { '#', '>', '*' })
				while (!line.empty() && (line.front() == mark || line.front() == ' '))
					line.erase(line.begin());
			return (line.size() > 80 ? line.substr(0, 77) + "..." : line);
		};
		const auto copy = [&](const std::string& text)
		{
			ImGui::SetClipboardText(text.c_str());
			copiedAt = ImGui::GetTime();
		};
		WorkState& work = WorkState::Instance();

		const nlohmann::json prompts = work.Prompts();
		ImGui::Spacing();
		const bool recentShown = BeginSectionCard(theme, "##memoryRecent", "Recent prompts",
			{ HeaderChip{ std::to_string(prompts.size()), prompts.empty() ? ChipState::Neutral : ChipState::Info } }, icons::History);
		if (!recentShown)
		{
		}
		else if (prompts.empty())
			EmptyState(theme, ICON_FA_QUOTE_LEFT, "Questions you send in the chat and briefs you copy for an agent appear here, newest first.");
		else
		{
			std::vector<GridCard> cards;
			for (std::size_t index = 0; index < prompts.size() && index < 8; ++index)
			{
				const nlohmann::json& prompt = prompts[index];
				const std::string text = prompt.value("text", "");
				cards.push_back({ firstLine(text), prompt.value("kind", "") == "chat" ? "chat" : "for an agent",
					std::to_string(text.size() / 4) + " tokens · click to copy", "", Token::Border, {} });
			}
			for (std::size_t index = 0; index < cards.size(); ++index)
				cards[index].fade = AgeFade(index, cards.size());   // newest strongest, oldest faintest
			const int clicked = CardGrid(theme, "##recentPrompts", cards, 240.0f);
			if (clicked >= 0)
				copy(prompts[static_cast<std::size_t>(clicked)].value("text", ""));
		}

		// The person's own cards: prompts they reuse, kept with the repository's work.
		nlohmann::json kept = work.Get("cards");
		if (!kept.is_array())
			kept = nlohmann::json::array();
		// Four kinds in the order a brief is built: headers (rounded on top), context cards (square, the middle), footers
		// (rounded at the bottom), then prompts you copy yourself (rounded all round). A click opens a header or footer,
		// opens a context card's page, or copies a prompt.
		EndSectionCard();
		ImGui::Spacing();
		const bool ownShown = BeginSectionCard(theme, "##memoryOwn", "Your cards", {}, icons::Rules);
		(void)ownShown;
		const std::vector<PromptContext> contexts = Contexts().List();
		const nlohmann::json contextCards = work.ContextCards();
		std::vector<GridCard> cards;
		std::vector<std::function<void()>> clicks;
		const auto addContext = [&](ContextPlace place)
		{
			for (const PromptContext& context : contexts)
				if (context.place == place)
				{
					GridCard card{ context.name, std::string(place == ContextPlace::Footer ? "footer" : "header") + (context.team ? " · team" : "")
						+ (context.enabled ? "" : " · off"), firstLine(context.text), "", Token::Border, {} };
					card.shape = place == ContextPlace::Footer ? CardShape::Footer : CardShape::Header;
					card.fade = context.enabled ? 1.0f : 0.5f;
					cards.push_back(std::move(card));
					const std::string id = context.id;
					clicks.push_back([this, id] { Select(Kind::Context, id); });
				}
		};
		addContext(ContextPlace::Header);
		for (const nlohmann::json& context : contextCards)
		{
			const std::string key = context.value("key", "");
			GridCard card{ context.value("title", "Context"), key.empty() ? "context" : "context · page", firstLine(context.value("text", "")), "",
				Token::Border, {} };
			card.shape = CardShape::Context;
			cards.push_back(std::move(card));
			clicks.push_back([this, key] { if (!key.empty() && openKey) openKey(key); });
		}
		addContext(ContextPlace::Footer);
		for (const nlohmann::json& card : kept)
		{
			cards.push_back({ card.value("title", "Card"), "prompt", firstLine(card.value("text", "")), "", Token::Border, {} });
			const std::string text = card.value("text", "");
			clicks.push_back([&copy, text] { copy(text); });
		}
		cards.push_back({ ICON_FA_PLUS "  Add a card", "", "A header, a context, a footer, or a prompt you reuse. Pages join from the Atlas with "
			ICON_FA_LAYER_GROUP ".", "", Token::Accent, {} });
		clicks.push_back([this] {
			cardTitle[0] = '\0';
			cardText.clear();
			cardKind = 0;
			ImGui::OpenPopup("Add a card");
		});
		const int clicked = CardGrid(theme, "##ownCards", cards, 240.0f);
		if (clicked >= 0)
			clicks[static_cast<std::size_t>(clicked)]();
		if (!kept.empty() || !contextCards.empty())
		{
			// Take one out: a small row under the cards, so a click on a card always does its own thing.
			GroupSeparator(theme);
			ImGui::PushStyleColor(ImGuiCol_Text, ToVec4(theme.Get(Token::TextMuted)));
			ImGui::TextUnformatted("Remove:");
			ImGui::PopStyleColor();
			for (std::size_t index = 0; index < contextCards.size(); ++index)
			{
				ImGui::SameLine();
				ImGui::PushID(static_cast<int>(1000 + index));
				const bool removed = ChipButton(theme, (ICON_FA_LAYER_GROUP " " + contextCards[index].value("title", "Context")).c_str());
				ImGui::PopID();
				if (removed)
				{
					work.RemoveContextCard(index);
					break;
				}
			}
			for (std::size_t index = 0; index < kept.size(); ++index)
			{
				ImGui::SameLine();
				ImGui::PushID(static_cast<int>(index));
				if (ChipButton(theme, (ICON_FA_XMARK " " + kept[index].value("title", "Card")).c_str()))
				{
					kept.erase(kept.begin() + static_cast<long>(index));
					work.Put("cards", kept);
					break;
				}
				ImGui::SameLine();
				if (ChipButton(theme, ICON_FA_CLIPBOARD " Copy"))
				{
					ImGui::SetClipboardText(kept[index].dump(2).c_str());
					copiedAt = ImGui::GetTime();
				}
				ImGui::PopID();
			}
		}
		if (ImGui::GetTime() - copiedAt < 2.0)
			TextColoredWrapped(ToVec4(theme.Get(Token::Success)), ICON_FA_CHECK "  Copied");

		ImGui::SetNextWindowSize(ImVec2(theme.metrics.Scaled(480.0f), 0.0f));
		if (ImGui::BeginPopupModal("Add a card", nullptr, ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoSavedSettings))
		{
			if (ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows) && !ImGui::IsAnyItemActive() && ImGui::IsKeyPressed(ImGuiKey_Escape, false))
				ImGui::CloseCurrentPopup();   // Esc cancels, but never while a text input or drag is active
			// The kind first: it decides where the text goes.
			static const char* const kKinds[] = { ICON_FA_NOTE_STICKY "  Prompt", ICON_FA_ARROW_UP "  Header", ICON_FA_LAYER_GROUP "  Context",
				ICON_FA_ARROW_DOWN "  Footer" };
			SegmentedControl(theme, "##cardKind", kKinds, 4, &cardKind, ImGui::GetContentRegionAvail().x);
			LeadIcon(theme, icons::Tip, Token::TextMuted);
			TextDisabledWrapped("%s", cardKind == 0 ? "Copied with one click, wherever you need it."
				: cardKind == 1 ? "Goes before every brief and model request, like a letterhead."
				: cardKind == 2 ? "Goes into every brief after the headers: background the agent should know."
				: "Goes after every brief and model request, like a signature.");
			ImGui::Spacing();
			ImGui::TextUnformatted("Name");
			ImGui::SetNextItemWidth(-1.0f);
			if (ImGui::IsWindowAppearing())
				ImGui::SetKeyboardFocusHere();   // typing starts in the name
			ImGui::InputTextWithHint("##cardTitle", cardKind == 0 ? "Review checklist" : cardKind == 1 ? "House style" : cardKind == 2 ? "How motion is gated"
				: "Close with tests",
				cardTitle.data(), cardTitle.size());
			ImGui::TextUnformatted("Text");
			MarkdownEditor(theme, "##cardText", cardText, { theme.metrics.Scaled(160.0f), GUI_RedSquirrelScreenshots::NewestShot() });
			if (!prompts.empty() && MotionButton(ICON_FA_CLOCK_ROTATE_LEFT "  Use the last prompt"))
				cardText = prompts[0].value("text", "");
			ImGui::Spacing();
			ImGui::BeginDisabled(cardText.empty());
			if (MotionButton(ICON_FA_PLUS "  Add"))
			{
				const std::string title = cardTitle[0] == '\0' ? firstLine(cardText) : std::string(cardTitle.data());
				if (cardKind == 0)
				{
					kept.push_back({ { "title", title }, { "text", cardText } });
					work.Put("cards", kept);
				}
				else if (cardKind == 2)
					work.AddContextCard(title, cardText, "");
				else
				{
					PromptContext context;
					context.name = title;
					context.place = cardKind == 1 ? ContextPlace::Header : ContextPlace::Footer;   // 3 is the footer
					context.text = cardText;
					Contexts().Save(context);   // yours; Share with the team from its page
				}
				ImGui::CloseCurrentPopup();
			}
			ImGui::EndDisabled();
			ImGui::SameLine();
			if (MotionButton("Cancel"))
				ImGui::CloseCurrentPopup();
			ImGui::EndPopup();
		}
		EndSectionCard();
	}

	void GUI_RedSquirrelMemoryPanel::DrawContext(const RedSquirrelTheme& theme)
	{
		TitleText(theme, editing.id.empty() ? "New prompt context" : "Prompt context");
		LeadIcon(theme, icons::Note, Token::TextMuted);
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
		MarkdownEditor(theme, "##text", editing.text, { theme.metrics.Scaled(200.0f), GUI_RedSquirrelScreenshots::NewestShot() });
		ImGui::Spacing();
		PromptContextStore store = Contexts();
		if (MotionButton(ICON_FA_FLOPPY_DISK "  Save"))
		{
			const std::string id = store.Save(editing);
			message = id.empty() ? "Could not save. Check that the data folder can be written, then try again." : "Saved.";
			if (!id.empty())
				selected = editing.id = id;
		}
		if (!editing.id.empty())
		{
			ImGui::SameLine();
			if (MotionButton(ICON_FA_TRASH "  Remove"))
			{
				std::vector<std::string> contextIds;
				for (const PromptContext& listedContext : store.List())
					if (listedContext.team == editing.team)
						contextIds.push_back(listedContext.id);
				const std::string nextId = RowAfterRemoval(contextIds, editing.id);
				store.Remove(editing.id);
				Select(nextId.empty() ? Kind::None : Kind::Context, nextId);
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
		std::vector<PromptStackPart> headers;
		std::vector<PromptStackPart> footers;
		for (const PromptContext& context : store.List())
			if (context.enabled)
				(context.place == ContextPlace::Footer ? footers : headers).push_back({ std::string(context.place == ContextPlace::Footer ? "Footer" : "Header")
					+ " · " + context.name + (context.team ? " · team" : ""), context.text });
		std::vector<PromptStackPart> contextParts;
		for (const nlohmann::json& card : WorkState::Instance().ContextCards())
			contextParts.push_back({ "Context · " + card.value("title", "Context"), card.value("text", "") });
		PromptStack(theme, headers, contextParts, { "The brief", "What you asked, and what RedSquirrel found." }, footers);
	}

	void GUI_RedSquirrelMemoryPanel::DrawNote(const RedSquirrelTheme& theme, bool shared)
	{
		NoteStore store = shared ? SharedNotes() : bridge.Notes(repoId);
		std::string title = selected;
		for (const NoteInfo& note : store.List())
			if (note.id == selected)
				title = note.title;
		TitleText(theme, title.c_str());
		LeadIcon(theme, shared ? icons::Team : icons::Me, Token::TextMuted);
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
		if (MotionButton(ICON_FA_MAP "  Open in Atlas") && openKey && !shared)
			openKey("note:" + selected);
		ImGui::SameLine();
		if (!shared && MotionButton(ICON_FA_USERS "  Share with the team"))
		{
			const std::string id = SharedNotes().Save("shared", noteText, title);
			message = id.empty() ? "Could not share. Check that the repository folder can be written, then try again." : "Shared: it is in .redsquirrel/atlas; commit it for the team.";
		}
		ImGui::SameLine();
		if (MotionButton(ICON_FA_TRASH "  Remove"))
			ImGui::OpenPopup("##removeNote");
		if (ImGui::BeginPopup("##removeNote"))
		{
			ImGui::TextUnformatted("Remove this page for good?");
			if (MotionButton("Remove"))
			{
				// What the tree shows next to the page goes on: personal notes newest first, shared ones in list order.
				std::vector<NoteInfo> listed = store.List();
				if (!shared)
					std::stable_sort(listed.begin(), listed.end(), [](const NoteInfo& left, const NoteInfo& right) { return left.date > right.date; });
				std::vector<std::string> noteIds;
				for (const NoteInfo& listedNote : listed)
					noteIds.push_back(listedNote.id);
				const std::string nextId = RowAfterRemoval(noteIds, selected);
				store.Remove(selected);
				ImGui::CloseCurrentPopup();
				ImGui::EndPopup();
				Select(nextId.empty() ? Kind::None : (shared ? Kind::SharedNote : Kind::Note), nextId);
				return;
			}
			ImGui::SameLine();
			if (PrimaryButton(theme, "Keep"))   // the safe choice is the default: Enter keeps
				ImGui::CloseCurrentPopup();
			ImGui::SetItemDefaultFocus();
			ImGui::EndPopup();
		}
		if (!message.empty())
			TextColoredWrapped(ToVec4(theme.Get(Token::Success)), "%s", message.c_str());
		ImGui::Spacing();
		if (notePreview)
		{
			// A page written in rs-html reads as its cards, as in the Atlas.
			if (LooksLikeHtml(noteText))
				DrawHtmlCards(theme, HtmlToCards(CleanHtml(noteText).html), ImGui::GetContentRegionAvail().x, codeFont);
			else
				DrawMarkdown(theme, noteBlocks, ImGui::GetContentRegionAvail().x, codeFont);
		}
		else
		{
			// Editing writes the file a moment after typing stops, so nothing typed is lost.
			const float strip = ChipHeight(theme) + theme.metrics.Space(5);   // the editor's formatting row and its card padding
			if (MarkdownEditor(theme, "##noteText", noteText, { ImGui::GetContentRegionAvail().y - ImGui::GetFrameHeightWithSpacing() - strip,
				GUI_RedSquirrelScreenshots::NewestShot() }))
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
		const std::vector<MemoryEntry>& facts = Db().facts;
		const auto found = std::find_if(facts.begin(), facts.end(), [this](const MemoryEntry& fact) { return (fact.id == selected); });
		const std::optional<MemoryEntry> entry = (found != facts.end() ? std::optional<MemoryEntry>(*found) : std::nullopt);
		if (!entry)
		{
			EmptyState(theme, icons::Warning, "Not found.");
			return;
		}
		TitleText(theme, ("Remembered " + entry->kind).c_str());
		TextDisabledWrapped("%s%s", entry->createdAt.c_str(), entry->sourcePath.empty() ? "" : (" · " + entry->sourcePath).c_str());
		ImGui::Spacing();
		ImGui::TextWrapped("%s", entry->content.c_str());
		ImGui::Spacing();
		if (MotionButton(ICON_FA_TRASH "  Forget"))
		{
			// The neighbour takes the selection: the fact below, else the one above (the list shows the first 50).
			std::vector<std::string> factIds;
			for (const MemoryEntry& listedFact : facts)
			{
				if (factIds.size() >= 50)
					break;
				factIds.push_back(listedFact.id);
			}
			const std::string nextId = RowAfterRemoval(factIds, selected);
			// Forgotten on a worker; the fact leaves the list when the next read comes back.
			UiBackground::Instance().Post([id = selected]
			{
				MemoryStore memory(RSCore::Instance().GetDatabase());
				memory.Forget(id);
			});
			dbShown = [&]
			{
				auto trimmed = std::make_shared<MemoryDb>(*dbShown);
				trimmed->facts.erase(std::remove_if(trimmed->facts.begin(), trimmed->facts.end(), [this](const MemoryEntry& fact) { return (fact.id == selected); }), trimmed->facts.end());
				return std::shared_ptr<const MemoryDb>(trimmed);
			}();
			UiBackground::Instance().Post([this] { UiBackground::Instance().ToUi([this] { dbAskedAt = -100.0; }); });   // read again once the delete ran
			Select(nextId.empty() ? Kind::None : Kind::Fact, nextId);
		}
	}

	void GUI_RedSquirrelMemoryPanel::DrawChat(const RedSquirrelTheme& theme)
	{
		if (transcriptLoad.Version() != transcriptSeen)
		{
			transcriptSeen = transcriptLoad.Version();
			if (const std::shared_ptr<const Transcript> loaded = transcriptLoad.Get(); loaded != nullptr && loaded->chatId == selected)
			{
				chatBlocks = ParseMarkdown(loaded->markdown);
				chatRecord = loaded->record;
			}
		}
		const std::optional<ConversationRecord>& conversation = chatRecord;
		TitleText(theme, conversation && !conversation->title.empty() ? conversation->title.c_str() : "Chat");
		if (conversation)
			TextDisabledWrapped("started %s · last %s", conversation->createdAt.c_str(), conversation->updatedAt.c_str());
		ImGui::Spacing();
		if (MotionButton(ICON_FA_COMMENTS "  Ask with this chat") && openKey)
			openKey("chat:" + selected);
		ImGui::Spacing();
		DrawMarkdown(theme, chatBlocks, ImGui::GetContentRegionAvail().x, codeFont);
	}

	void GUI_RedSquirrelMemoryPanel::DrawNotebook(const RedSquirrelTheme& theme)
	{
		TitleText(theme, "Notebook results");
		LeadIcon(theme, icons::Note, Token::TextMuted);
		TextDisabledWrapped("What the line at the bottom of the Atlas home ran; kept across restarts.");
		ImGui::Spacing();
		const nlohmann::json entries = WorkState::Instance().Get("notebook");
		if (!entries.is_array() || entries.empty())
		{
			EmptyState(theme, icons::Note, "Nothing yet.");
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

#include "GUI_RedSquirrelAtlas.h"
#include "GUI_RedSquirrelMarkdownEditor.h"
#include "RedSquirrelHtmlPage.h"
#include "GUI_RedSquirrelScreenshots.h"

#include <algorithm>
#include <cfloat>
#include <cctype>
#include <fstream>
#include <sstream>

#include "GUI_RedSquirrelBlocks.h"
#include "GUI_RedSquirrelIcons.h"
#include "GUI_RedSquirrelMarkdown.h"
#include "GUI_RedSquirrelAgentCopy.h"
#include "RedSquirrelAgentContext.h"
#include "GUI_RedSquirrelAgentSend.h"
#include "GUI_RedSquirrelReviewKit.h"
#include "GUI_RedSquirrelThemeRuntime.h"
#include "GUI_RedSquirrelWidgets.h"
#include "IconsFontAwesome7.h"
#include "RedSquirrelCapabilities.h"
#include "RedSquirrelNotes.h"
#include "RedSquirrelUiBackground.h"
#include "RedSquirrelCommandRegistry.h"
#include "RedSquirrelPaths.h"
#include "RedSquirrelWorkState.h"
#include "RedSquirrelReviewBrief.h"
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
		std::string Trim(const std::string& text)
		{
			const std::size_t first = text.find_first_not_of(" \t");
			const std::size_t last = text.find_last_not_of(" \t");
			return (first == std::string::npos ? std::string() : text.substr(first, last - first + 1));
		}

		std::string FileNamePartForExport(const std::string& title, int scope)
		{
			std::string name;
			for (const char character : title)
				name += std::isalnum(static_cast<unsigned char>(character)) ? character : '-';
			return (name + (scope == 0 ? "-home" : scope == 1 ? "-notes" : "-everything"));
		}

		// Where an export goes: RedSquirrel's Share folder; the path is copied so it can be opened or attached.
		std::string WriteExport(const std::string& name, const std::string& text)
		{
			const std::filesystem::path file = DefaultDataFolder() / "Share" / (name + ".md");
			std::error_code error;
			std::filesystem::create_directories(file.parent_path(), error);
			std::ofstream(file, std::ios::binary) << text;
			return ToUtf8(file);
		}
	}

	void GUI_RedSquirrelAtlas::Remember(const std::string& key)
	{
		++opened;
		if (key.rfind("file:", 0) == 0)
		{
			// The Code view section shows the file opened last, at its line when one was asked for.
			const std::string base = BaseKey(key);
			lastFile = base.substr(5);
			const std::string place = key.size() > base.size() ? key.substr(base.size() + 1) : std::string();
			lastLine = place.rfind("code:", 0) == 0 ? std::atoi(place.c_str() + 5) : 0;
		}
		// Shared with every first view through the work state, which also keeps it across restarts.
		if (key.rfind("overview:", 0) != 0)
		{
			const std::size_t colon = key.find(':');
			const std::string kind = key.substr(0, colon);
			std::string name = key.substr(colon + 1);
			if (const std::size_t at = name.find('@'); kind == "file" && at != std::string::npos)
				name = name.substr(0, at);
			// What the card says: a note or team page by its title, a search by its words, code by its last name.
			const bool note = kind == "note" || kind == "team";
			const std::string title = note ? NoteTitle(name, kind == "team") : kind == "find" ? "Search: " + name
				: name.substr(name.find_last_of("/:") == std::string::npos ? 0 : name.find_last_of("/:") + 1);
			const std::string type = kind == "file" ? "file" : note ? "note" : kind == "find" ? "search" : kind == "module" ? "part" : "page";
			const std::string detail = kind == "file" ? name : kind == "module" ? "part" : kind == "note" ? "Atlas note"
				: kind == "team" ? "Team Atlas page" : kind == "find" ? "Atlas search" : "class or function";
			WorkState::Instance().Touch({ kind == "file" ? "file:" + name : key, type, title, detail, 0 });
		}
		recent.erase(std::remove(recent.begin(), recent.end(), key), recent.end());
		recent.insert(recent.begin(), key);
		if (recent.size() > 12)
			recent.resize(12);
	}

	namespace
	{
		// A group name: letters, digits, _ and -, so it can only ever be one folder inside the atlas folder.
		bool IsGroupName(const std::string& name)
		{
			return (!name.empty() && name.size() <= 40 && std::all_of(name.begin(), name.end(), [](char character)
				{ return std::isalnum(static_cast<unsigned char>(character)) || character == '_' || character == '-'; }));
		}

		// "krka_opus/2026-...-x" -> group krka_opus and the note's own id.
		void SplitTeamId(const std::string& id, std::string& group, std::string& own)
		{
			const std::size_t slash = id.find('/');
			group = slash == std::string::npos ? std::string() : id.substr(0, slash);
			own = slash == std::string::npos ? id : id.substr(slash + 1);
			if (!group.empty() && !IsGroupName(group))
				group.clear();
		}
	}

	NoteStore GUI_RedSquirrelAtlas::TeamNotes(const std::string& group) const
	{
		if (!bridge.Session().IsOpen())
			return NoteStore(std::filesystem::path());
		const std::filesystem::path folder = bridge.Session().Root() / ".redsquirrel" / "atlas";
		return (NoteStore(group.empty() || !IsGroupName(group) ? folder : folder / group));
	}

	std::vector<std::string> GUI_RedSquirrelAtlas::TeamGroups() const
	{
		std::vector<std::string> groups;
		if (!bridge.Session().IsOpen())
			return groups;
		std::error_code error;
		for (const auto& entry : std::filesystem::directory_iterator(bridge.Session().Root() / ".redsquirrel" / "atlas", error))
			if (entry.is_directory(error) && IsGroupName(entry.path().filename().string()))
				groups.push_back(entry.path().filename().string());
		std::sort(groups.begin(), groups.end());
		return groups;
	}

	const GUI_RedSquirrelAtlas::NoteListings& GUI_RedSquirrelAtlas::Listings() const
	{
		if (noteListingsReading || ImGui::GetTime() - noteListingsAt < 1.0)
			return noteListings;
		noteListingsAt = ImGui::GetTime();
		if (!bridge.Session().IsOpen())
			return noteListings;
		noteListingsReading = true;
		const NoteStore mineStore = bridge.Notes(repoId);
		const std::filesystem::path teamFolder = bridge.Session().Root() / ".redsquirrel" / "atlas";
		UiBackground::Instance().Post([this, mineStore, teamFolder]()
		{
			NoteListings fresh;
			fresh.mine = mineStore.List();
			fresh.team.emplace_back(std::string(), NoteStore(teamFolder).List());
			std::vector<std::string> groups;
			std::error_code error;
			for (const auto& entry : std::filesystem::directory_iterator(teamFolder, error))
				if (entry.is_directory(error) && IsGroupName(entry.path().filename().string()))
					groups.push_back(entry.path().filename().string());
			std::sort(groups.begin(), groups.end());
			for (const std::string& group : groups)
				fresh.team.emplace_back(group, NoteStore(teamFolder / group).List());
			UiBackground::Instance().ToUi([this, fresh = std::move(fresh)]() mutable
			{
				noteListings = std::move(fresh);
				noteListingsReading = false;
			});
		});
		return noteListings;
	}

	void GUI_RedSquirrelAtlas::InvalidateListings()
	{
		noteListingsAt = -100.0;
	}

	std::string GUI_RedSquirrelAtlas::NoteTitle(const std::string& id, bool team) const
	{
		std::string group;
		std::string own = id;
		if (team)
			SplitTeamId(id, group, own);
		const NoteListings& listed = Listings();
		const std::vector<NoteInfo>* notes = &listed.mine;
		if (team)
		{
			notes = nullptr;
			for (const auto& [teamGroup, teamNotes] : listed.team)
				if (teamGroup == group)
					notes = &teamNotes;
		}
		if (notes != nullptr)
			for (const NoteInfo& note : *notes)
				if (note.id == own)
					return note.title;
		return id;
	}

	std::string GUI_RedSquirrelAtlas::HomeMarkdown(const AtlasPage& page) const
	{
		std::string text = AtlasPageToMarkdown(page);
		if (!notebook.empty())
		{
			text += "\n## Notebook\n\n";
			for (const NotebookEntry& entry : notebook)
				if (!entry.pending && entry.error.empty())
					text += "### " + entry.line + "\n\n" + entry.text + "\n\n";
		}
		return text;
	}

	void GUI_RedSquirrelAtlas::DrawHomeHeader(const RedSquirrelTheme& theme, const AtlasPage& page)
	{
		// Import, Copy to agent and Export on one row under the title.
		ImGui::Spacing();
		DrawImportButton(theme);
		ImGui::SameLine();
		const std::string home = HomeMarkdown(page);
		const std::string subject = page.title;
		CopyToAgentButton(theme, "##homeCopy", repoId + "/home/" + std::to_string(home.size()), [] { return Json::object(); }, false,
			AgentCopyExtras{ [] { return PageRequest("this repository: what it is, how its parts fit, and what to watch"); }, "home",
				[home, subject](bool large) {
					AgentHandoffInput input;
					input.heading = "About this repository";
					input.task = "read the page RedSquirrel made from the code index of " + subject + ". Answer questions about the repository from it, and say when you need a file itself.";
					input.items.push_back({ "The repository page", large ? home : home.substr(0, (std::min)(home.size(), std::size_t(12000))) });
					if (!large && home.size() > 12000)
						input.notIncluded.push_back("the last " + std::to_string(home.size() - 12000) + " characters of the page [Small]");
					return AgentHandoffMarkdown(input);
				} });
		ImGui::SameLine();
		ContextCardButton(theme, "##homeContext", "overview:", page.title + ": the repository", [home] { return home.substr(0, (std::min)(home.size(), std::size_t(12000))); });
		ImGui::SameLine();

		// Export: the home page alone, with the notes and reviews, or everything (each module's page too).
		const std::vector<NoteInfo> notes = Listings().mine;
		std::size_t notesBytes = 0;
		for (const NoteInfo& note : notes)
			notesBytes += note.bytes;
		std::size_t modulesBytes = 0;
		for (const auto& [title, markdown] : modulePages)
			modulesBytes += markdown.size();
		if (MotionButton(ICON_FA_FILE_EXPORT "  Export"))
			ImGui::OpenPopup("##export");
		// Wide enough for a choice and its size on one line, wherever the button sits (the right edge squeezed it).
		ImGui::SetNextWindowSizeConstraints(ImVec2(theme.metrics.Scaled(440.0f), 0.0f), ImVec2(theme.metrics.Scaled(440.0f), FLT_MAX));
		if (ImGui::BeginPopup("##export"))
		{
			if (!modulePagesAsked)
			{
				modulePagesAsked = true;
				std::vector<std::string> modules;
				for (const AtlasLayer& layer : page.layers)
					modules.insert(modules.end(), layer.modules.begin(), layer.modules.end());
				bridge.ReadModulePages(repoId, modules);
			}
			const auto bundle = [&](int scope) {
				std::vector<BundlePage> pages{ { "Home", home } };
				if (scope >= 1)
				{
					NoteStore store = bridge.Notes(repoId);
					for (const NoteInfo& note : notes)
						pages.push_back({ note.title, store.Read(note.id) });
				}
				if (scope >= 2)
					for (const auto& [title, markdown] : modulePages)
						pages.push_back({ title, markdown });
				return BundleMarkdown(page.title, pages);
			};
			const struct
			{
				const char* label;
				std::size_t bytes;
				int scope;
			} choices[] = {
				{ "Home", home.size(), 0 },
				{ "Home, notes and reviews", home.size() + notesBytes, 1 },
				{ "Everything: every module's page too", home.size() + notesBytes + modulesBytes, 2 },
			};
			for (const auto& choice : choices)
			{
				const bool measuring = choice.scope == 2 && modulePages.empty();
				const std::string size = measuring ? std::string("measuring...") : SizeLabel(choice.bytes);
				ImGui::BeginDisabled(measuring);
				if (MotionSelectable(choice.label, false, ImGuiSelectableFlags_None, ImVec2(theme.metrics.Scaled(300.0f), 0.0f)))
				{
					const std::string path = WriteExport(FileNamePartForExport(page.title, choice.scope), bundle(choice.scope));
					ImGui::SetClipboardText(path.c_str());
					homeMessage = "Saved " + path + " (path copied).";
				}
				ImGui::EndDisabled();
				ImGui::SameLine(theme.metrics.Scaled(320.0f));
				ImGui::TextDisabled("%s", size.c_str());
			}
			ImGui::Separator();
			TextDisabledWrapped("One .md made of the pages, with a contents list. Sizes rounded up.");
			ImGui::EndPopup();
		}
		if (!homeMessage.empty())
			TextColoredWrapped(ToVec4(theme.Get(Token::TextSecondary)), "%s", homeMessage.c_str());
	}

	void GUI_RedSquirrelAtlas::DrawPartCards(const RedSquirrelTheme& theme, const AtlasSection& parts)
	{
		// The main parts as cards: what each is, how big, and the classes the rest of the code calls; the first eight,
		// then Show all. Copy to agent and exports get every part from the section itself.
		SectionTitle(theme, parts.title.c_str());
		if (!parts.note.empty())
			TextDisabledWrapped("%s", parts.note.c_str());
		ImGui::Spacing();
		const std::string sectionKey = Current() + "#parts";
		const bool expanded = expandedSections.count(sectionKey) > 0;
		const std::size_t shown = expanded ? parts.rows.size() : (std::min)(parts.rows.size(), std::size_t(8));
		std::vector<GridCard> cards;
		for (std::size_t index = 0; index < shown; ++index)
		{
			const AtlasRow& row = parts.rows[index];
			GridCard card{ row.label, row.meta, row.detail, row.extra, Token::Border, std::string() };
			if (const std::string* line = PartLine(row.name))
				card.text = ICON_FA_WAND_MAGIC_SPARKLES " " + *line;   // the model's line replaces the index's when there is one
			if (const int changed = ReviewCount(row.name); changed > 0)
			{
				card.accent = Token::Accent;
				card.badge = ICON_FA_CODE_PULL_REQUEST "  " + std::to_string(changed) + (changed == 1 ? " file changed in review" : " files changed in review");
			}
			cards.push_back(std::move(card));
		}
		PushCode();
		ImFont* titleFont = ImGui::GetFont();
		PopCode();
		const int clicked = CardGrid(theme, "##parts", cards, 260.0f, codeFont != nullptr ? titleFont : nullptr);
		if (clicked >= 0)
			Navigate(Key("module", parts.rows[static_cast<std::size_t>(clicked)].name));
		if (shown < parts.rows.size() && Link(theme, "##allParts", ("Show all " + std::to_string(parts.rows.size()) + " parts").c_str()))
			expandedSections.insert(sectionKey);
	}

	void GUI_RedSquirrelAtlas::DrawHomeTail(const RedSquirrelTheme& theme, const AtlasPage& page, const std::vector<const AtlasSection*>& sections)
	{
		(void)page;
		std::vector<const AtlasSection*> start;
		std::vector<const AtlasSection*> health;
		for (const AtlasSection* section : sections)
			(section->id == "good" || section->id == "watch" ? health : start).push_back(section);
		if (!health.empty())
		{
			ImGui::Spacing();
			DrawSections(theme, health);
		}

		if (!start.empty())
		{
			ImGui::Spacing();
			DrawSections(theme, start);
		}

		// The team's pages: kept in the repository, so everyone who clones it has them.
		// The team's pages, and under them each group of pages (a folder in .redsquirrel/atlas, such as krka_opus).
		const std::vector<std::pair<std::string, std::vector<NoteInfo>>> teamGroups = Listings().team;
		const bool anyTeamPage = std::any_of(teamGroups.begin(), teamGroups.end(), [](const auto& group) { return !group.second.empty(); });
		if (anyTeamPage)
		{
			ImGui::Spacing();
			SectionTitle(theme, "Team pages");
			ImGui::SameLine();
			LeadIcon(theme, icons::Team, Token::TextMuted);
			TextDisabledWrapped("in the repository's .redsquirrel/atlas, shared with everyone who has the code");
			if (BeginFlatCard(theme, "##teamPages"))
				for (const auto& [group, groupPages] : teamGroups)
				{
				if (!group.empty() && !groupPages.empty())
				{
					ImGui::Spacing();
					StatusChip(theme, (std::string(ICON_FA_LAYER_GROUP "  ") + group).c_str(), Token::Info);
					ImGui::SameLine();
					TextDisabledWrapped("%zu %s", groupPages.size(), groupPages.size() == 1 ? "page" : "pages");
				}
				for (const NoteInfo& note : groupPages)
				{
					ImGui::PushID((group + "/" + note.id).c_str());
					StatusChip(theme, ICON_FA_USERS "  Team", Token::Success);
					ImGui::SameLine();
					ImGui::AlignTextToFramePadding();
					if (Link(theme, "##open", note.title.c_str()))
						OpenTab("team:" + (group.empty() ? note.id : group + "/" + note.id));
					ImGui::SameLine();
					TextDisabledWrapped("· %s · %s", note.date.c_str(), SizeLabel(note.bytes).c_str());
					if (!note.firstLine.empty())
					{
						ImGui::PushStyleColor(ImGuiCol_Text, ToVec4(theme.Get(Token::TextSecondary)));
						ImGui::TextWrapped("%s", note.firstLine.c_str());
						ImGui::PopStyleColor();
					}
					ImGui::PopID();
				}
				}
			EndFlatCard();
		}

		// Notes: kept until removed.
		const std::vector<NoteInfo> notes = Listings().mine;
		ImGui::Spacing();
		SectionTitle(theme, "Notes");
		ImGui::SameLine();
		LeadIcon(theme, icons::Note, Token::TextMuted);
		TextDisabledWrapped("imported agent pages and saved results, kept until you remove them");
		if (BeginFlatCard(theme, "##notes"))
		{
			if (notes.empty())
				EmptyState(theme, icons::Note, "None yet. Import (beside Copy to agent) brings a page here from the clipboard or a file; Save as note keeps a result from the line below.");
			for (const NoteInfo& note : notes)
			{
				ImGui::PushID(note.id.c_str());
				StatusChip(theme, note.kind == "imported" ? "Imported" : note.kind == "review" ? "Review" : "Saved",
					note.kind == "imported" ? Token::Info : Token::TextSecondary);
				ImGui::SameLine();
				ImGui::AlignTextToFramePadding();
				if (Link(theme, "##open", note.title.c_str()))
					OpenTab("note:" + note.id);
				ImGui::SameLine();
				TextDisabledWrapped("· %s · %s", note.date.c_str(), SizeLabel(note.bytes).c_str());
				if (!note.firstLine.empty())
				{
					ImGui::PushStyleColor(ImGuiCol_Text, ToVec4(theme.Get(Token::TextSecondary)));
					ImGui::TextWrapped("%s", note.firstLine.c_str());
					ImGui::PopStyleColor();
				}
				ImGui::PopID();
			}
		}
		EndFlatCard();

		// The notebook: what the line at the bottom ran, newest last, kept on this page and in its export.
		if (!notebook.empty())
		{
			ImGui::Spacing();
			SectionTitle(theme, "Notebook");
			for (std::size_t index = 0; index < notebook.size(); ++index)
			{
				NotebookEntry& entry = notebook[index];
				ImGui::PushID(static_cast<int>(index));
				PushCode();
				TextColoredWrapped(ToVec4(theme.Get(Token::TextMuted)), "› %s", entry.line.c_str());
				PopCode();
				if (BeginFlatCard(theme, "##result"))
				{
					if (entry.pending)
						TextDisabledWrapped("%s  Running...", icons::Running);
					else if (!entry.error.empty())
					{
						LeadIcon(theme, icons::Warning, Token::Warning);
						TextColoredWrapped(ToVec4(theme.Get(Token::Warning)), "%s", entry.error.c_str());
					}
					else
					{
						const ScopedInlineCodeAction names([this](const std::string& name) { Navigate(KeyForName(name)); });
						DrawMarkdown(theme, entry.blocks, ImGui::GetContentRegionAvail().x, codeFont);
						ImGui::Spacing();
						if (Link(theme, "##save", ICON_FA_BOOKMARK "  Save as note"))
						{
							NoteStore store = bridge.Notes(repoId);
							store.Save("saved", "# " + entry.line + "\n\n" + entry.text);
							InvalidateListings();
						}
						ImGui::SameLine(0.0f, theme.metrics.Space(4));
						if (Link(theme, "##copy", ICON_FA_COPY "  Copy"))
							ImGui::SetClipboardText(entry.text.c_str());
					}
					ImGui::SameLine(0.0f, theme.metrics.Space(4));
					bool removed = false;
					if (!entry.pending && Link(theme, "##remove", ICON_FA_TRASH "  Remove"))
						removed = true;
					EndFlatCard();
					ImGui::PopID();
					if (removed)
					{
						notebook.erase(notebook.begin() + static_cast<std::ptrdiff_t>(index));
						break;
					}
					continue;
				}
				EndFlatCard();
				ImGui::PopID();
			}
		}
		ImGui::Dummy(ImVec2(0.0f, theme.metrics.Space(6)));
	}

	void GUI_RedSquirrelAtlas::RunNotebook(const std::string& line)
	{
		const std::string text = Trim(line);
		if (text.empty())
			return;
		// "callers Axis::Home depth=2": the first word is the command; name=value pairs are its arguments;
		// the other words go to its first parameter.
		std::istringstream words(text);
		std::string name;
		words >> name;
		Json arguments = Json::object();
		std::string rest;
		for (std::string word; words >> word;)
		{
			const std::size_t equals = word.find('=');
			if (equals != std::string::npos && equals > 0)
			{
				const std::string value = word.substr(equals + 1);
				const bool number = !value.empty() && std::all_of(value.begin(), value.end(), [](unsigned char letter) { return std::isdigit(letter); });
				arguments[word.substr(0, equals)] = number ? Json(std::atoi(value.c_str())) : Json(value);
			}
			else
				rest += (rest.empty() ? "" : " ") + word;
		}
		NotebookEntry entry;
		entry.line = text;
		const Command* command = bridge.Session().IsOpen() ? bridge.Session().Commands().Find(name) : nullptr;
		if (command == nullptr)
		{
			entry.pending = false;
			entry.error = "No command \"" + name + "\". Type a few letters to see the commands.";
			notebook.push_back(std::move(entry));
			return;
		}
		if (!rest.empty())
			for (const CommandParameter& parameter : command->parameters)
				if (!arguments.contains(parameter.name))
				{
					arguments[parameter.name] = parameter.kind == ParameterKind::List ? Json::array({ rest }) : Json(rest);
					break;
				}
		notebook.push_back(std::move(entry));
		bridge.RunCommand(name, arguments, "notebook:" + std::to_string(notebook.size() - 1));
		KeepNotebook();
	}

	void GUI_RedSquirrelAtlas::DrawNotebookLine(const RedSquirrelTheme& theme)
	{
		// The line at the bottom of the home page: a command, its suggestions as you type, Run.
		ImGui::Separator();
		const float runWidth = ImGui::CalcTextSize("Run").x + theme.metrics.Scaled(36.0f);
		// The companion sits in the bottom right corner: the line ends before it.
		ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x - runWidth - ImGui::GetStyle().ItemSpacing.x);
		if (focusNotebook)
		{
			ImGui::SetKeyboardFocusHere();
			focusNotebook = false;
		}
		PushCode();
		const bool entered = ImGui::InputTextWithHint("##notebookLine", ICON_FA_TERMINAL "  find, callers, explain, review_changes ... or a name",
			notebookInput.data(), notebookInput.size(), ImGuiInputTextFlags_EnterReturnsTrue);
		PopCode();
		const bool typing = ImGui::IsItemActive();
		const ImVec2 lineMin = ImGui::GetItemRectMin();
		ImGui::SameLine();
		const bool run = MotionButton("Run", ImVec2(runWidth, 0.0f));
		if ((entered || run) && notebookInput[0] != '\0')
		{
			RunNotebook(notebookInput.data());
			notebookInput[0] = '\0';
			focusNotebook = true;
		}
		ImGui::PushTextWrapPos(ImGui::GetContentRegionMax().x);
		TextDisabledWrapped(RedSquirrelCapabilities::Chat() ? "Commands, and questions in the chat. Results land on this page and export with it."
			: "Offline: commands only. Results land on this page and export with it.");
		ImGui::PopTextWrapPos();

		// Suggestions above the line while typing the first word.
		const std::string typed = notebookInput.data();
		if (typing && !typed.empty() && typed.find(' ') == std::string::npos && bridge.Session().IsOpen())
		{
			std::vector<const Command*> matches;
			for (const Command* command : bridge.Session().Commands().List())
				if (command->tier == CommandTier::Navigate && command->name.find(typed) != std::string::npos)
					matches.push_back(command);
			if (!matches.empty())
			{
				const float rowHeight = ImGui::GetTextLineHeightWithSpacing();
				const int shown = (std::min)(static_cast<int>(matches.size()), 7);
				ImGui::SetNextWindowPos(ImVec2(lineMin.x, lineMin.y - rowHeight * static_cast<float>(shown) - theme.metrics.Scaled(24.0f)));
				ImGui::SetNextWindowSize(ImVec2(theme.metrics.Scaled(560.0f), 0.0f));
				ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, theme.metrics.Scaled(10.0f));
				ImGui::Begin("##notebookSuggestions", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoFocusOnAppearing |
					ImGuiWindowFlags_NoNav | ImGuiWindowFlags_Tooltip);
				for (int index = 0; index < shown; ++index)
				{
					PushCode();
					ImGui::TextUnformatted(matches[static_cast<std::size_t>(index)]->name.c_str());
					PopCode();
					ImGui::SameLine(theme.metrics.Scaled(170.0f));
					TextDisabledWrapped("%s", matches[static_cast<std::size_t>(index)]->summary.substr(0, 70).c_str());
				}
				ImGui::End();
				ImGui::PopStyleVar();
			}
		}
	}

	void GUI_RedSquirrelAtlas::EditNote(const std::string& key)
	{
		const bool team = key.rfind("team:", 0) == 0;
		if (!team && key.rfind("note:", 0) != 0)
			return;
		std::string group;
		std::string own = key.substr(5);
		if (team)
			SplitTeamId(key.substr(5), group, own);
		const NoteStore store = team ? TeamNotes(group) : bridge.Notes(repoId);
		OpenPage(key);
		editingNote = key;
		noteDraft = store.Read(own);
	}

	void GUI_RedSquirrelAtlas::DrawNotePage(const RedSquirrelTheme& theme, const std::string& id, bool team)
	{
		std::string group;
		std::string own = id;
		if (team)
			SplitTeamId(id, group, own);
		NoteStore store = team ? TeamNotes(group) : bridge.Notes(repoId);
		auto found = noteBlocks.find((team ? "team:" : "note:") + id);
		if (found == noteBlocks.end())
			found = noteBlocks.emplace((team ? "team:" : "note:") + id, ParseMarkdown(store.Read(own))).first;
		const float width = (std::min)(ImGui::GetContentRegionAvail().x, theme.metrics.Scaled(1100.0f));
		ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + width);
		ImGui::Dummy(ImVec2(0.0f, theme.metrics.Space(2)));
		const std::string pageKey = (team ? "team:" : "note:") + id;
		if (editingNote == pageKey)
		{
			// Editing: the Markdown in the editor, its formatting row on hover; Save writes the file in place.
			if (MotionButton(ICON_FA_FLOPPY_DISK "  Save"))
			{
				store.Update(own, noteDraft);
				InvalidateListings();
				noteBlocks.erase(pageKey);
				htmlCards.erase(pageKey);
				editingNote.clear();
				ImGui::PopTextWrapPos();
				return;
			}
			ImGui::SameLine();
			if (MotionButton(ICON_FA_XMARK "  Cancel"))
				editingNote.clear();
			ImGui::SameLine();
			ImGui::TextDisabled("%s", team ? "A team page: commit the file to share the change." : "Your own note.");
			ImGui::Spacing();
			const float strip = ChipHeight(theme) + theme.metrics.Space(5);
			MarkdownEditor(theme, "##noteEditor", noteDraft, { (std::max)(theme.metrics.Scaled(200.0f), ImGui::GetContentRegionAvail().y - strip),
				GUI_RedSquirrelScreenshots::NewestShot() });
			ImGui::PopTextWrapPos();
			return;
		}
		if (MotionButton(ICON_FA_PEN "  Edit"))
		{
			editingNote = pageKey;
			noteDraft = store.Read(own);
		}
		ImGui::SameLine();
		if (MotionButton(ICON_FA_COPY "  Copy as Markdown"))
			ImGui::SetClipboardText(store.Read(own).c_str());
		ImGui::SameLine();
		if (MotionButton(ICON_FA_FILE_EXPORT "  Export"))
		{
			const std::string path = WriteExport(own, store.Read(own));
			ImGui::SetClipboardText(path.c_str());
			homeMessage = "Saved " + path + " (path copied).";
		}
		ImGui::SameLine();
		if (MotionButton(ICON_FA_TRASH "  Remove note"))
			ImGui::OpenPopup("##removeNote");
		if (ImGui::BeginPopup("##removeNote"))
		{
			ImGui::TextUnformatted("Remove this note for good?");
			if (MotionButton("Remove"))
			{
				store.Remove(own);
				InvalidateListings();
				noteBlocks.erase((team ? "team:" : "note:") + id);
				ImGui::CloseCurrentPopup();
				ImGui::EndPopup();
				ImGui::PopTextWrapPos();
				Navigate(Key("overview", ""));
				return;
			}
			ImGui::SameLine();
			if (MotionButton("Keep"))
				ImGui::CloseCurrentPopup();
			ImGui::EndPopup();
		}
		ImGui::Spacing();
		const ScopedInlineCodeAction names([this](const std::string& name) { Navigate(KeyForName(name)); });
		// A page written in rs-html is drawn as its cards on the grid; anything the schema does not allow was taken out.
		const std::string body = store.Read(own);
		if (LooksLikeHtml(body))
		{
			auto cards = htmlCards.find(pageKey);
			if (cards == htmlCards.end())
			{
				const CleanedHtml cleaned = CleanHtml(body);
				cards = htmlCards.emplace(pageKey, std::make_pair(HtmlToCards(cleaned.html), cleaned.removed)).first;
			}
			ImGui::PushStyleColor(ImGuiCol_Text, ToVec4(theme.Get(Token::TextMuted)));
			ImGui::TextUnformatted(cards->second.second.empty() ? ICON_FA_CODE "  rs-html page, everything in it is allowed"
				: (std::string(ICON_FA_CODE "  rs-html page; taken out: ") + std::to_string(cards->second.second.size()) + (cards->second.second.size() == 1 ? " kind" : " kinds")).c_str());
			ImGui::PopStyleColor();
			if (!cards->second.second.empty() && ImGui::IsItemHovered())
			{
				std::string list;
				for (const std::string& what : cards->second.second)
					list += what + "\n";
				ImGui::SetTooltip("%s", list.c_str());
			}
			ImGui::Spacing();
			DrawHtmlCards(theme, cards->second.first, width, codeFont);
		}
		else
			DrawMarkdown(theme, found->second, width, codeFont);
		ImGui::PopTextWrapPos();
	}

	void GUI_RedSquirrelAtlas::KeepNotebook()
	{
		Json entries = Json::array();
		for (const NotebookEntry& entry : notebook)
			if (!entry.pending)
				entries.push_back({ { "line", entry.line }, { "text", entry.text }, { "error", entry.error } });
		WorkState::Instance().Put("notebook", entries);
		Json open = Json::array();
		for (const Tab& tab : tabs)
			open.push_back(tab.history[tab.at]);
		WorkState::Instance().Put("atlas_tabs", open);
	}

	void GUI_RedSquirrelAtlas::RestoreWork()
	{
		// After a restart or a crash: the notebook and the open tabs as they were.
		notebook.clear();
		const Json entries = WorkState::Instance().Get("notebook");
		if (entries.is_array())
			for (const Json& entry : entries)
			{
				NotebookEntry restored;
				restored.line = entry.value("line", std::string());
				restored.text = entry.value("text", std::string());
				restored.error = entry.value("error", std::string());
				restored.pending = false;
				restored.blocks = ParseMarkdown(restored.text);
				notebook.push_back(std::move(restored));
			}
		const Json open = WorkState::Instance().Get("atlas_tabs");
		if (open.is_array())
			for (const Json& key : open)
				if (key.is_string() && key.get<std::string>().rfind("overview:", 0) != 0)
					OpenTab(key.get<std::string>());
	}

	void GUI_RedSquirrelAtlas::DrawRecentCards(const RedSquirrelTheme& theme)
	{
		// Recent: what you worked on lately, as cards, from the work state every first view shares.
		std::vector<GridCard> recentCards;
		std::vector<std::string> recentKeys;
		for (const RecentItem& item : WorkState::Instance().Recent({}, 4))
		{
			recentCards.push_back({ item.title, item.kind, item.detail, "", item.kind == "review" ? Token::Accent : Token::Border, {} });
			recentKeys.push_back(item.key);
		}
		if (!recentCards.empty())
		{
			ImGui::Spacing();
			SectionTitle(theme, "Continue where you left off");
			for (std::size_t index = 0; index < recentCards.size(); ++index)
				recentCards[index].fade = AgeFade(index, recentCards.size());   // newest strongest, oldest faintest
			const int clicked = CardGrid(theme, "##recent", recentCards, 230.0f);
			if (clicked >= 0 && openKey)
				openKey(recentKeys[static_cast<std::size_t>(clicked)]);
		}

	}

	void GUI_RedSquirrelAtlas::ImportPage(const std::string& file, const std::string& text)
	{
		// The same command agents and the command line use, so all three put pages in the same places.
		const CommandResult result = bridge.Session().Commands().Run("import_page",
			{ { "file", file }, { "text", text }, { "place", importPlace == 1 ? "team" : "personal" } }, { "ui", CommandTier::Change, {}, {} });
		if (!result.error.empty())
		{
			homeMessage = result.error;
			return;
		}
		InvalidateListings();
		homeMessage = result.data.size() > 1 ? std::to_string(result.data.size()) + " pages imported." : std::string();
		for (const Json& note : result.data)
		{
			noteBlocks.erase((importPlace == 1 ? "team:" : "note:") + note.value("id", std::string()));
			OpenTab((importPlace == 1 ? "team:" : "note:") + note.value("id", std::string()));
		}
	}

	void GUI_RedSquirrelAtlas::DrawImportButton(const RedSquirrelTheme& theme)
	{
		// Import, the way in for pages written elsewhere: hover for where it goes and where it comes from.
		if (MotionButton(ICON_FA_FILE_IMPORT "  Import"))
			ImGui::OpenPopup("##import");
		if (!BeginHoverPanel("##import", theme.metrics.Scaled(420.0f), false, false, theme.metrics.Scaled(6.0f)))
			return;
		ImGui::TextUnformatted(ICON_FA_FILE_IMPORT "  Import a page");
		ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
		ImGui::TextWrapped("An agent's answer, a design doc or an exported Atlas becomes a page here.");
		ImGui::PopStyleColor();
		static const char* const kPlaces[] = { ICON_FA_USER "  For me", ICON_FA_USERS "  For the team" };
		SegmentedControl(theme, "##importPlace", kPlaces, 2, &importPlace, ImGui::GetContentRegionAvail().x);
		LeadIcon(theme, icons::Tip, Token::TextMuted);
		TextDisabledWrapped(importPlace == 1 ? "Written to the repository's .redsquirrel/atlas: commit it and everyone has the page."
			: "Kept in your data folder, for this repository.");
		if (MotionButton(ICON_FA_CLIPBOARD "  From the clipboard", ImVec2(ImGui::GetContentRegionAvail().x, 0.0f)))
		{
			const char* clipboard = ImGui::GetClipboardText();
			if (clipboard == nullptr || Trim(clipboard).empty())
				homeMessage = "The clipboard is empty: copy the page first.";
			else
				ImportPage("", clipboard);
			ImGui::CloseCurrentPopup();
		}
		const std::vector<float> row = RowWidths(theme, { "path", ICON_FA_FOLDER_OPEN "  From this file" }, ImGui::GetContentRegionAvail().x);
		ImGui::SetNextItemWidth(row[0]);
		ImGui::InputTextWithHint("##importPath", "docs/design/Decisions.md or a full path", importPath.data(), importPath.size());
		ImGui::SameLine();
		ImGui::BeginDisabled(importPath[0] == '\0');
		if (MotionButton(ICON_FA_FOLDER_OPEN "  From this file", ImVec2(row[1], 0.0f)))
		{
			ImportPage(importPath.data(), "");
			ImGui::CloseCurrentPopup();
		}
		ImGui::EndDisabled();
		TextDisabledWrapped("Agents and the command line do the same: rs import_page file=... place=team");
		EndHoverPanel();
	}
}

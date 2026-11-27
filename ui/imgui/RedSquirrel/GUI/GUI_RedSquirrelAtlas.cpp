#include "GUI_RedSquirrelAtlas.h"
#include "RedSquirrelAtlasRules.h"
#include <tuple>
#include "RedSquirrelSlowScope.h"
#include "GUI_RedSquirrelAgentCopy.h"
#include "RSCore.h"
#include "RedSquirrelSyntaxSpans.h"
#include "GUI_RedSquirrelCodeViewer.h"
#include "RedSquirrelReviewBrief.h"
#include "RedSquirrelNotes.h"
#include "RedSquirrelSessionLinks.h"
#include "GUI_RedSquirrelReviewKit.h"
#include "RedSquirrelWorkState.h"

#include <map>
#include "imgui_internal.h"   // the tab bar's rectangle, for the session colour under it

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <utility>

#include "GUI_RedSquirrelMarkdown.h"
#include "GUI_RedSquirrelThemeRuntime.h"
#include "GUI_RedSquirrelBlocks.h"
#include "GUI_RedSquirrelWidgets.h"
#include "IconsFontAwesome7.h"
#include "RedSquirrelCapabilities.h"
#include "RedSquirrelFunctionFlow.h"
#include "RedSquirrelMarkdown.h"
#include "imgui.h"

namespace redsquirrel
{
	namespace
	{
		constexpr float kReadingWidth = 1100.0f;   // pages read like a document, not a dashboard

		std::string LastPart(const std::string& name)
		{
			const std::size_t split = name.rfind("::");
			return split == std::string::npos ? name : name.substr(split + 2);
		}

		bool IsIdentifier(char character)
		{
			return std::isalnum(static_cast<unsigned char>(character)) || character == '_';
		}

		std::string WithoutTabs(const std::string& line)
		{
			std::string text;
			for (const char character : line)
				if (character == '\t')
					text += "    ";
				else
					text += character;
			return text;
		}
	}

	GUI_RedSquirrelAtlas::GUI_RedSquirrelAtlas(RedSquirrelBridge& bridgeToUse, GUI_RedSquirrelChat& chatToUse)
		: bridge(bridgeToUse), chat(chatToUse)
	{
	}

	GUI_RedSquirrelAtlas::~GUI_RedSquirrelAtlas()
	{
		// Unsubscribe waits for a call in flight; the core may already be gone at the very end, then nothing calls us.
		if (subscription != 0 && RSCore::Instance().IsRunning())
			RSCore::Instance().Indexing().Unsubscribe(subscription);
	}

	void GUI_RedSquirrelAtlas::Subscribe()
	{
		if (subscription != 0 || !RSCore::Instance().IsRunning())
			return;
		std::weak_ptr<ChangeInbox> box = inbox;
		subscription = RSCore::Instance().Indexing().Subscribe([box](const IndexChange& change)
		{
			if (const std::shared_ptr<ChangeInbox> open = box.lock())
			{
				std::lock_guard<std::mutex> lock(open->mutex);
				open->changes.push_back(change);
			}
		});
	}

	// On the UI thread: the pages a finished index run touched are read again (the open ones at once, the others when
	// opened). The overview and module pages follow when files came or went or the calls were linked again.
	void GUI_RedSquirrelAtlas::TakeChanges()
	{
		std::vector<IndexChange> taken;
		{
			std::lock_guard<std::mutex> lock(inbox->mutex);
			taken.swap(inbox->changes);
		}
		for (const IndexChange& change : taken)
		{
			if (change.repositoryId != repoId || change.Empty())
				continue;
			std::set<std::string> paths;
			for (const std::vector<std::string>* list : { &change.filesAdded, &change.filesChanged, &change.filesRemoved })
				paths.insert(list->begin(), list->end());
			std::set<std::string> names;
			for (const IndexSymbolChange& symbol : change.symbols)
			{
				names.insert(symbol.qualifiedName);
				paths.insert(symbol.path);
			}
			const bool structure = !change.filesAdded.empty() || !change.filesRemoved.empty() || change.graphChanged
				|| change.symbolsTotal > static_cast<int>(change.symbols.size());   // more than listed: read everything again
			std::vector<std::string> dropped;
			for (const auto& [key, page] : pages)
			{
				const bool touched = (key.rfind("file:", 0) == 0 && paths.count(key.substr(5)) > 0)
					|| (key.rfind("symbol:", 0) == 0 && (names.count(key.substr(7)) > 0 || paths.count(page.relPath) > 0))
					|| (!page.relPath.empty() && paths.count(page.relPath) > 0)
					|| (structure && (key.rfind("overview:", 0) == 0 || key.rfind("module:", 0) == 0 || key.rfind("find:", 0) == 0));
				if (touched)
					dropped.push_back(key);
			}
			for (const std::string& key : dropped)
			{
				pages.erase(key);
				asked.erase(key);
				for (auto& [session, own] : sessionPages)   // a session page sits on the global one's frame
					own.erase(key);
			}
			refreshes += dropped.size();
			if (!dropped.empty() || structure)
			{
				flowFor.clear();       // the pictures are built again from the fresh pages
				familyFor.clear();
				explainedFor.clear();
			}
			// The code panel reads again the files still there; a removed file's tab keeps what it showed.
			std::set<std::string> reread = paths;
			for (const std::string& removed : change.filesRemoved)
				reread.erase(removed);
			if (filesChanged && !reread.empty())
				filesChanged(std::vector<std::string>(reread.begin(), reread.end()));
		}
	}

	std::string GUI_RedSquirrelAtlas::Key(const std::string& kind, const std::string& name)
	{
		return (kind + ":" + name);
	}

	std::string GUI_RedSquirrelAtlas::BaseKey(const std::string& key)
	{
		if (key.rfind("file:", 0) != 0)
			return key;
		const std::size_t at = key.find('@');
		return (at == std::string::npos ? key : key.substr(0, at));
	}

	void GUI_RedSquirrelAtlas::OpenFile(const std::string& relPath, int line)
	{
		OpenTab(Key("file", relPath) + (line > 0 ? "@code:" + std::to_string(line) : std::string()));
		ImGui::SetWindowFocus("###RedSquirrel/Atlas");
	}

	void GUI_RedSquirrelAtlas::GoTo(const std::string& relPath, const std::string& place)
	{
		visible = true;
		Navigate(Key("file", relPath) + (place.empty() ? std::string() : "@" + place));
	}

	bool GUI_RedSquirrelAtlas::CanStep(int step)
	{
		const Tab* tab = Active();
		return (tab != nullptr && (step < 0 ? tab->at > 0 : tab->at + 1 < tab->history.size()));
	}

	void GUI_RedSquirrelAtlas::Step(int step)
	{
		if (!CanStep(step))
			return;
		Tab* tab = Active();
		tab->at = step < 0 ? tab->at - 1 : tab->at + 1;
		visible = true;
	}

	void GUI_RedSquirrelAtlas::SetRepository(const std::string& newRepoId)
	{
		if (newRepoId == repoId)
			return;
		repoId = newRepoId;
		// The survey, like every page below, belongs to one repository: nothing of the previous one stays, and a read still
		// running for it is dropped when it lands.
		++surveyGeneration;
		survey = SurveySummary();
		surveyNotWhole.clear();
		surveyReading = false;
		surveyReadAt = -100.0;
		surveyFolder.clear();
		LoadWritten();
		pages.clear();
		asked.clear();
		sessionPages.clear();
		for (auto& [id, owned] : sessionOwned)
		{
			owned.files.clear();
			owned.symbols.clear();
			owned.askedAt = -1.0;   // asked again for this repository when the session is used
		}
		tabs.clear();
		OpenTab(Key("overview", ""));
		explainedFor.clear();
		flowFor.clear();
	}

	const AtlasPage* GUI_RedSquirrelAtlas::Page(const std::string& place)
	{
		const std::string key = BaseKey(place);
		if (key.rfind("note:", 0) == 0 || key.rfind("team:", 0) == 0)
			return nullptr;   // a note is Markdown, read from the note store
		// In a session, only what it changed has a page of its own; everything else is the global page, read once.
		if (group != "global" && OwnedBySession(group, key))
		{
			std::map<std::string, AtlasPage>& own = sessionPages[group];
			if (const auto found = own.find(key); found != own.end())
				return &found->second;
			if (!repoId.empty() && asked.insert(group + "|" + key).second)
			{
				const std::size_t colon = key.find(':');
				bridge.ReadAtlasPage(repoId, key.substr(0, colon), key.substr(colon + 1), group);
			}
			return nullptr;
		}
		if (const auto found = pages.find(key); found != pages.end())
			return &found->second;
		if (!repoId.empty() && asked.insert(key).second)
		{
			const std::size_t colon = key.find(':');
			bridge.ReadAtlasPage(repoId, key.substr(0, colon), key.substr(colon + 1));
		}
		return nullptr;
	}

	GUI_RedSquirrelAtlas::Tab* GUI_RedSquirrelAtlas::Active()
	{
		for (Tab& tab : tabs)
			if (tab.id == activeTab)
				return &tab;
		return nullptr;
	}

	std::string GUI_RedSquirrelAtlas::Current()
	{
		const Tab* tab = Active();
		return (tab == nullptr ? std::string() : tab->history[tab->at]);
	}

	std::string GUI_RedSquirrelAtlas::CurrentPath()
	{
		const std::string key = BaseKey(Current());
		if (key.rfind("file:", 0) == 0)
			return key.substr(5);
		const auto page = pages.find(key);
		return (page == pages.end() ? std::string() : page->second.relPath);
	}

	void GUI_RedSquirrelAtlas::FollowKey(const std::string& key)
	{
		if (key.empty() || BaseKey(Current()) == BaseKey(key))
			return;
		const std::uint64_t before = opened;
		Navigate(key);
		opened = before;   // followed, not opened: the window stays where it is
	}

	void GUI_RedSquirrelAtlas::Navigate(const std::string& key)
	{
		Tab* tab = Active();
		if (tab == nullptr)
		{
			OpenTab(key);
			return;
		}
		if (tab->history[tab->at] == key)
			return;
		tab->history.resize(tab->at + 1);
		tab->scrollAt.erase(tab->scrollAt.upper_bound(tab->at), tab->scrollAt.end());
		tab->history.push_back(key);
		tab->at = tab->history.size() - 1;
		tab->view = 0;
		Remember(key);
	}

	void GUI_RedSquirrelAtlas::OpenTab(const std::string& key)
	{
		visible = true;
		section = SectionAtlas;   // a page asked for anywhere shows in the Atlas, whatever section was in front
		selectActive = true;
		// The tab already showing it comes forward; for a file at another place it moves there, keeping the way back.
		for (const Tab& tab : tabs)
			if (BaseKey(tab.history[tab.at]) == BaseKey(key))
			{
				activeTab = tab.id;
				if (tab.history[tab.at] != key)
					Navigate(key);
				return;
			}
		while (tabs.size() >= kTabLimit)
		{
			// The limit: the oldest tab that is not in front closes; Reopen brings it back.
			const auto oldest = std::find_if(tabs.begin(), tabs.end(), [&](const Tab& tab) { return tab.id != activeTab; });
			if (oldest == tabs.end())
				break;
			closedTabs.push_back(oldest->history[oldest->at]);
			tabs.erase(oldest);
		}
		tabs.push_back({ nextTabId, { key }, 0, 0 });
		activeTab = nextTabId++;
		Remember(key);
	}

	void GUI_RedSquirrelAtlas::UseGroup(const std::string& id, unsigned int colour)
	{
		groupColour = colour;
		if (id == group)
			return;
		sectionByGroup[group] = section;
		groups[group] = { std::move(tabs), activeTab, std::move(closedTabs) };
		group = id;
		tabs.clear();
		closedTabs.clear();
		activeTab = 0;
		if (const auto found = groups.find(id); found != groups.end())
		{
			tabs = std::move(found->second.tabs);
			activeTab = found->second.activeTab;
			closedTabs = std::move(found->second.closed);
			groups.erase(found);
		}
		if (tabs.empty())
			OpenTab(Key("overview", ""));
		selectActive = true;
		const auto shown = sectionByGroup.find(id);
		section = shown != sectionByGroup.end() ? shown->second : SectionCode;
	}

	void GUI_RedSquirrelAtlas::SetSessionSource(const std::string& sessionId, const std::string& branch)
	{
		if (sessionId.empty() || sessionId == "global" || branch.empty() || repoId.empty())
			return;
		SessionOwned& owned = sessionOwned[sessionId];
		// Asked again after a while, so new commits on the branch show; the overlay reads only the files that moved.
		if (owned.branch == branch && owned.askedAt >= 0.0 && ImGui::GetTime() - owned.askedAt < 30.0)
			return;
		owned.branch = branch;
		owned.askedAt = ImGui::GetTime();
		bridge.PrepareSessionAtlas(repoId, sessionId, "", branch);
	}

	bool GUI_RedSquirrelAtlas::OwnedBySession(const std::string& sessionId, const std::string& key) const
	{
		const auto found = sessionOwned.find(sessionId);
		if (found == sessionOwned.end())
			return false;
		if (key.rfind("file:", 0) == 0)
			return (found->second.files.count(key.substr(5)) > 0);
		if (key.rfind("symbol:", 0) == 0)
		{
			const std::string name = key.substr(7);
			if (found->second.symbols.count(name) > 0)
				return true;
			if (name.find("::") != std::string::npos)
				return false;   // a qualified name owns only itself: Other::Run is not a changed Foo::Run
			return std::any_of(found->second.symbols.begin(), found->second.symbols.end(), [&name](const std::string& changed)
			{
				const std::size_t colons = changed.rfind("::");
				return ((colons == std::string::npos ? changed : changed.substr(colons + 2)) == name);
			});
		}
		return false;
	}

	std::size_t GUI_RedSquirrelAtlas::SessionOwnedCount() const
	{
		const auto found = sessionOwned.find(group);
		return (found == sessionOwned.end() ? 0 : found->second.files.size() + found->second.symbols.size());
	}

	std::size_t GUI_RedSquirrelAtlas::SessionPageCount() const
	{
		const auto found = sessionPages.find(group);
		return (found == sessionPages.end() ? 0 : found->second.size());
	}

	namespace
	{
		const char* const kSectionNames[] = { "atlas", "walkthrough", "code", "survey", "wiki" };
	}

	Json GUI_RedSquirrelAtlas::SessionsState() const
	{
		Json sections = Json::object();
		Json tabGroups = Json::object();
		std::map<std::string, int> shown = sectionByGroup;
		shown[group] = section;
		for (const auto& [id, which] : shown)
			if (which >= 0 && which < SectionCount)
				sections[id] = kSectionNames[which];
		const auto keys = [](const std::vector<Tab>& list)
		{
			Json pages = Json::array();
			for (const Tab& tab : list)
				if (tab.at < tab.history.size())
					pages.push_back(tab.history[tab.at]);
			return pages;
		};
		for (const auto& [id, kept] : groups)
			tabGroups[id] = keys(kept.tabs);
		tabGroups[group] = keys(tabs);
		return Json{ { "codeSection", sections }, { "tabGroups", tabGroups } };
	}

	void GUI_RedSquirrelAtlas::RestoreSessionsState(const Json& saved)
	{
		if (!saved.is_object())
			return;
		const Json sections = saved.value("codeSection", Json::object());
		for (auto item = sections.begin(); sections.is_object() && item != sections.end(); ++item)
		{
			const std::string name = item.value().is_string() ? item.value().get<std::string>() : std::string();
			for (int which = 0; which < SectionCount; ++which)
				if (name == kSectionNames[which])
				{
					if (item.key() == group)
						section = which;
					else if (!sectionByGroup.count(item.key()))
						sectionByGroup[item.key()] = which;
				}
		}
		const Json tabGroups = saved.value("tabGroups", Json::object());
		for (auto item = tabGroups.begin(); tabGroups.is_object() && item != tabGroups.end(); ++item)
		{
			if (item.key() == group || groups.count(item.key()) || !item.value().is_array())
				continue;   // the group in front has its tabs from the autosave already
			TabGroup restored;
			for (const Json& key : item.value())
				if (key.is_string() && restored.tabs.size() < kTabLimit)
					restored.tabs.push_back({ nextTabId++, { key.get<std::string>() }, 0, 0 });
			if (restored.tabs.empty())
				continue;
			restored.activeTab = restored.tabs.front().id;
			groups[item.key()] = std::move(restored);
		}
	}

	void GUI_RedSquirrelAtlas::ReopenClosedTab()
	{
		if (closedTabs.empty())
			return;
		const std::string key = closedTabs.back();
		closedTabs.pop_back();
		OpenTab(key);
	}

	std::string GUI_RedSquirrelAtlas::KeyForName(const std::string& name)
	{
		std::string trimmed = name;
		if (trimmed.size() > 2 && trimmed.compare(trimmed.size() - 2, 2, "()") == 0)
			trimmed.resize(trimmed.size() - 2);
		const bool path = trimmed.find('/') != std::string::npos || trimmed.find(".c") != std::string::npos || trimmed.find(".h") != std::string::npos;
		return Key(path ? "file" : "symbol", trimmed);
	}

	void GUI_RedSquirrelAtlas::OpenName(const std::string& name)
	{
		OpenTab(KeyForName(name));
		ImGui::SetWindowFocus("###RedSquirrel/Atlas");
	}

	void GUI_RedSquirrelAtlas::Follow(const AtlasRow& row)
	{
		if (row.kind == "overview")
			Navigate(Key("overview", ""));
		else if (!row.kind.empty())
			Navigate(Key(row.kind, row.name));
	}

	void GUI_RedSquirrelAtlas::Open(const std::string& kind, const std::string& name)
	{
		OpenTab(Key(kind, name));
		ImGui::SetWindowFocus("###RedSquirrel/Atlas");
	}

	void GUI_RedSquirrelAtlas::Explain(const std::string& kind, const std::string& target)
	{
		if (kind == "file_impact")
			Open("file", target);
		else if (kind == "call_flow" || kind == "impact" || kind == "class_tree")
		{
			Open("symbol", target);
			if (Tab* tab = Active())
				tab->view = kind == "impact" ? 2 : 0;
		}
		else
			Open("overview", "");
	}

	void GUI_RedSquirrelAtlas::OnEvent(const Event& event)
	{
		if (event.ctxRepo != repoId)
			return;
		if (event.type == EventType::AtlasWrite)
		{
			OnWritten(event);
			return;
		}
		if (event.type == EventType::AtlasPage)
		{
			const std::size_t split = event.ctxStr.find('\n');
			const std::string key = Key(event.ctxStr.substr(0, split), split == std::string::npos ? std::string() : event.ctxStr.substr(split + 1));
			asked.erase(key);
			AtlasPage page = event.ok ? AtlasPageFromJson(event.payload) : AtlasPage{};
			if (!event.ok)
				page.error = event.error;
			// The recent card says what it is once the page is known: "class · src/llama-graph.h:110", not "page".
			if (event.ok && !page.kind.empty() && page.kind != "overview" && page.kind != "file" && page.kind != "find" && key.rfind("note:", 0) != 0 && key.rfind("team:", 0) != 0)
			{
				// Where it is, "src/llama-graph.h:110": the part of the subtitle with the path, not its signature.
				std::string where;
				for (std::size_t from = 0; from <= page.subtitle.size();)
				{
					const std::size_t to = (std::min)(page.subtitle.find(" · ", from), page.subtitle.size());
					const std::string part = page.subtitle.substr(from, to - from);
					if (where.empty() && part.find('/') != std::string::npos && part.find(' ') == std::string::npos)
						where = part;
					from = to + 3;
				}
				WorkState::Instance().Touch({ key, page.kind, page.title, where, 0 });
			}
			if (!event.text.empty())
			{
				asked.erase(event.text + "|" + key);
				// Built from an overlay the session has since moved past (a new commit on its branch): not kept, the
				// page is asked again from the current one when it is shown.
				const auto owned = sessionOwned.find(event.text);
				if (owned != sessionOwned.end() && event.payload.value("session_head", std::string()) == owned->second.headCommit)
					sessionPages[event.text][key] = std::move(page);   // the session's own page
			}
			else
				pages[key] = std::move(page);
		}
		else if (event.type == EventType::SessionAtlas)
		{
			if (event.ctxRepo != repoId || !event.ok)
				return;
			SessionOwned& owned = sessionOwned[event.ctxStr];
			owned.files.clear();
			owned.symbols.clear();
			const std::string headCommit = event.payload.value("head_commit", std::string());
			if (headCommit != owned.headCommit)
				sessionPages[event.ctxStr].clear();   // another head: every own page is built again from it
			owned.headCommit = headCommit;
			for (const Json& file : event.payload.value("files", Json::array()))
				owned.files.insert(file.get<std::string>());
			for (const Json& symbol : event.payload.value("symbols", Json::array()))
				owned.symbols.insert(symbol.get<std::string>());
			// Pages of files read again are built again; the session's other pages, and every global one, stay.
			std::map<std::string, AtlasPage>& own = sessionPages[event.ctxStr];
			std::set<std::string> rebuilt;
			for (const Json& file : event.payload.value("rebuilt", Json::array()))
				rebuilt.insert(file.get<std::string>());
			for (auto it = own.begin(); it != own.end();)
			{
				const bool stale = !OwnedBySession(event.ctxStr, it->first) || rebuilt.count(it->second.relPath) > 0
					|| (it->first.rfind("file:", 0) == 0 && rebuilt.count(it->first.substr(5)) > 0);
				it = stale ? own.erase(it) : std::next(it);
			}
		}
		else if (event.type == EventType::Explain && event.text == "atlas")
		{
			explaining = false;
			if (!event.ok)
			{
				message = event.error;
				return;
			}
			explained = ExplainFromJson(event.payload);
			mermaid = event.payload.value("mermaid", "");
			explainFigure = FigureOf(explained);
			explainCanvas = {};
			message.clear();
		}
		else if (event.type == EventType::CommandRun && event.ctxStr.rfind("notebook:", 0) == 0)
		{
			const std::size_t index = static_cast<std::size_t>(std::atoi(event.ctxStr.c_str() + 9));
			if (index < notebook.size())
			{
				notebook[index].pending = false;
				notebook[index].error = event.ok ? std::string() : event.error;
				notebook[index].text = event.text;
				// Plain lines from a command read as a list; Markdown stays as it is.
				std::string text = event.text.size() > 20000 ? event.text.substr(0, 20000) + "\n\n... (cut)" : event.text;
				if (text.find("\n#") == std::string::npos && text.rfind("#", 0) != 0 && text.find("\n|") == std::string::npos && text.find("\n- ") == std::string::npos)
				{
					std::string listed;
					std::size_t start = 0;
					while (start < text.size())
					{
						const std::size_t end = text.find('\n', start);
						const std::string line = text.substr(start, end == std::string::npos ? std::string::npos : end - start);
						if (!line.empty())
							listed += "- " + line + "\n";
						if (end == std::string::npos)
							break;
						start = end + 1;
					}
					text = listed;
				}
				notebook[index].text = text;   // kept as shown, so a restart draws it the same
				notebook[index].blocks = ParseMarkdown(text);
				KeepNotebook();
			}
		}
		else if (event.type == EventType::ModulePages && event.ok)
		{
			modulePages.clear();
			for (const Json& page : event.payload)
				modulePages.emplace_back(page.value("title", std::string()), page.value("markdown", std::string()));
		}
		else if (event.type == EventType::IndexStatus && event.ok && !event.payload.value("running", false) && subscription == 0)
		{
			// Without the change events (the core was not running when the Atlas first drew): every page is read again.
			pages.clear();   // read again after each index run, one opened page at a time
			asked.clear();
			flowFor.clear();
			explainedFor.clear();
		}
	}

	void GUI_RedSquirrelAtlas::PushCode() const
	{
		if (codeFont == nullptr)
			return;
#if IMGUI_VERSION_NUM >= 19200
		ImGui::PushFont(codeFont, 0.0f);
#else
		ImGui::PushFont(codeFont);
#endif
	}

	void GUI_RedSquirrelAtlas::PopCode() const
	{
		if (codeFont != nullptr)
			ImGui::PopFont();
	}

	void GUI_RedSquirrelAtlas::Draw(const RedSquirrelTheme& theme)
	{
		{ const SlowScope slow("atlas takechanges"); Subscribe(); TakeChanges(); }   // also while hidden, so the pages are fresh when it comes back
		if (!visible)
			return;   // hidden, its tabs kept; the chat's links or the View menu bring it back
		if (!ImGui::Begin(ICON_FA_MAP "  Code & Atlas###RedSquirrel/Atlas", &visible))
		{
			ImGui::End();
			return;
		}
		PageHeader(theme, ICON_FA_CODE, "Code", "Read the repository: its parts, a walkthrough, a file with its code, the survey and the wiki.");
		if (repoId.empty())
		{
			EmptyState(theme, ICON_FA_FOLDER_OPEN, "Open a repository to see its atlas.");
			ImGui::End();
			return;
		}
		{ const SlowScope slow("atlas switch"); DrawSectionSwitch(theme); }
		if (section != SectionAtlas)
		{
			if (section == SectionWalkthrough)
			{ const SlowScope slow("atlas walkthrough"); DrawWalkthrough(theme); }
			else if (section == SectionCode)
			{ const SlowScope slow("atlas code view"); DrawCodeView(theme); }
			else if (section == SectionSurvey)
			{ const SlowScope slow("atlas survey"); DrawSurvey(theme); }
			else
			{ const SlowScope slow("atlas wiki"); DrawWiki(theme); }
			ImGui::End();
			return;
		}
		{ const SlowScope slow("atlas tabs"); DrawTabs(theme); }
		if (Active() == nullptr)
		{
			ImGui::Spacing();
			EmptyState(theme, ICON_FA_MAP, "Nothing open. Click a name in the chat, or right-click a file in the Explorer and choose Show in Atlas.");
			ImGui::Spacing();
			if (PrimaryButton(theme, ICON_FA_MAP "  Project overview"))
				OpenTab(Key("overview", ""));
			ImGui::End();
			return;
		}
		{ const SlowScope slow("atlas bar"); DrawBar(theme); }
		ImGui::Separator();
		{ const SlowScope slow("atlas banner"); DrawChangedBanner(theme); }
		{ const SlowScope slow("atlas writing question"); DrawWritingQuestion(theme); }
		const bool home = Current().rfind("overview:", 0) == 0;
		const float lineHeight = home ? ImGui::GetFrameHeight() * 2.6f : 0.0f;
		if (ImGui::BeginChild("##atlasPage", ImVec2(0, -lineHeight), ImGuiChildFlags_None))
		{
			// Names in this page's sentences move forward in this tab, like links on a web page.
			const ScopedInlineCodeAction inTab([this](const std::string& name) { Navigate(KeyForName(name)); });
			const std::string current = Current();
			if (current.rfind("note:", 0) == 0 || current.rfind("team:", 0) == 0)
				DrawNotePage(theme, current.substr(5), current.rfind("team:", 0) == 0);
			else if (current.rfind("file:", 0) == 0 && fileRenderer)
			{
				// A file: its summary or its code, drawn by the code panel; the place after "@" says which.
				const std::string base = BaseKey(current);
				// The written text is the summary's lead, under the file's title (drawn by the code panel through its hook).
				const SlowScope slowFile("atlas file page");
				fileRenderer(theme, base.substr(5), current.size() > base.size() ? current.substr(base.size() + 1) : std::string());
			}
			else if (const AtlasPage* page = Page(current))
			{ const SlowScope slowPage("atlas page"); DrawPage(theme, *page); }
			else
			{
				// The whole page is on its way: nothing under it to keep in place.
				WaitingSpec waiting;
				waiting.key = "atlasPageWait";
				waiting.needsIndex = true;
				waiting.what = "Reading the index";
				waiting.lines = 6;
				waiting.retry = false;   // the index answers by itself; nothing here to start again
				WaitingBlock(theme, waiting);
			}
			// Where each page of this tab was scrolled to: back and forward land there, a page opened by a link starts at the top.
			if (Tab* shown = Active(); shown != nullptr && current.rfind("file:", 0) != 0)
			{
				if (shown->shownKey != current || shown->shownAt != shown->at)
				{
					shown->shownKey = current;
					shown->shownAt = shown->at;
					const auto saved = shown->scrollAt.find(shown->at);
					shown->restoreScroll = saved == shown->scrollAt.end() ? 0.0f : saved->second;
					shown->restoreWait = 0;
				}
				if (shown->restoreScroll >= 0.0f)
				{
					// The page may still be loading: wait until it is tall enough (a few frames at most) before scrolling.
					if (ImGui::GetScrollMaxY() >= shown->restoreScroll || ++shown->restoreWait > 20)
					{
						ImGui::SetScrollY(shown->restoreScroll);
						shown->restoreScroll = -1.0f;
					}
				}
				else
					shown->scrollAt[shown->at] = ImGui::GetScrollY();
			}
		}
		ImGui::EndChild();
		if (home)
			DrawNotebookLine(theme);
		ImGui::End();
	}

	void GUI_RedSquirrelAtlas::DrawTabs(const RedSquirrelTheme& theme)
	{
		if (ImGui::GetIO().KeyCtrl && ImGui::GetIO().KeyShift && ImGui::IsKeyPressed(ImGuiKey_T, false) && ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows))
			ReopenClosedTab();
		if (!ImGui::BeginTabBar("##sideTabs", ImGuiTabBarFlags_Reorderable | ImGuiTabBarFlags_FittingPolicyScroll))
			return;
		int closed = 0;
		for (const Tab& tab : tabs)
		{
			const std::string key = BaseKey(tab.history[tab.at]);
			const auto loaded = pages.find(key);
			std::string label = loaded != pages.end() && !loaded->second.title.empty() ? loaded->second.title : key.substr(key.find(':') + 1);
			if (key.rfind("overview:", 0) == 0)
				label = ICON_FA_MAP "  Overview";   // the house is the app's Home, in the header
			else if (key.rfind("note:", 0) == 0)
				label = ICON_FA_BOOKMARK "  " + NoteTitle(key.substr(5));
			else if (key.rfind("team:", 0) == 0)
				label = ICON_FA_USERS "  " + NoteTitle(key.substr(5), true);
			const bool titled = key.rfind("note:", 0) == 0 || key.rfind("team:", 0) == 0;
			if (label.size() > 32)   // a path keeps its file name, a title keeps its start and its icon
			{
				size_t cut = titled ? 29 : label.size() - 29;
				while (cut > 0 && (static_cast<unsigned char>(label[cut]) & 0xC0) == 0x80)
					--cut;   // never inside a UTF-8 letter
				label = titled ? label.substr(0, cut) + "..." : "..." + label.substr(cut);
			}
			// A page this session's change did not touch is the global one: room after the name for a grey chip.
			const bool globalHere = IsGlobalHere(key);
			const std::string shownLabel = label;
			const char* const chipText = "Global";
			const float chipPad = ImGui::GetFontSize() * 0.4f;
			const float chipWidth = ImGui::CalcTextSize(chipText).x + chipPad * 2.0f;
			if (globalHere)
				while (ImGui::CalcTextSize(label.c_str()).x < ImGui::CalcTextSize(shownLabel.c_str()).x + chipWidth + chipPad)
					label += " ";
			label += "###tab" + std::to_string(tab.id);
			bool open = true;
			const ImGuiTabItemFlags flags = selectActive && tab.id == activeTab ? ImGuiTabItemFlags_SetSelected : ImGuiTabItemFlags_None;
			const bool selected = ImGui::BeginTabItem(label.c_str(), &open, flags);
			if (globalHere)
			{
				const ImVec2 tabMin = ImGui::GetItemRectMin();
				const ImVec2 tabMax = ImGui::GetItemRectMax();
				const float chipX = tabMin.x + ImGui::GetStyle().FramePadding.x + ImGui::CalcTextSize(shownLabel.c_str()).x + chipPad;
				const float chipHeight = ImGui::GetFontSize() + 2.0f;
				const float chipY = (tabMin.y + tabMax.y - chipHeight) * 0.5f;
				ImDrawList* drawList = ImGui::GetWindowDrawList();
				drawList->AddRectFilled(ImVec2(chipX, chipY), ImVec2(chipX + chipWidth, chipY + chipHeight), ToU32(theme.Get(Token::Surface2)), chipHeight * 0.5f);
				DrawLoggedText(drawList, ImVec2(chipX + chipPad, chipY + 1.0f), ToU32(theme.Get(Token::TextMuted)), chipText);
				if (ImGui::IsItemHovered())
					ImGui::SetTooltip("Not changed in this session: the page of the whole repository, kept in this group.");
			}
			if (selected)
			{
				if (!selectActive)
					activeTab = tab.id;
				ImGui::EndTabItem();
			}
			if (!open)
				closed = tab.id;
		}
		selectActive = false;
		if (groupColour != 0)
		{
			// The session's colour under the strip, so the group is never mistaken for another.
			if (const ImGuiTabBar* bar = ImGui::GetCurrentTabBar(); bar != nullptr)
				ImGui::GetWindowDrawList()->AddLine(ImVec2(bar->BarRect.Min.x, bar->BarRect.Max.y), ImVec2(bar->BarRect.Max.x, bar->BarRect.Max.y), groupColour, 2.0f);
		}
		if (!closedTabs.empty() && ImGui::TabItemButton(ICON_FA_ROTATE_LEFT "##reopen", ImGuiTabItemFlags_Trailing | ImGuiTabItemFlags_NoTooltip))
			ReopenClosedTab();
		if (!closedTabs.empty() && ImGui::IsItemHovered())
			ImGui::SetTooltip("Reopen the closed tab (Ctrl+Shift+T)");
		ImGui::EndTabBar();
		if (closed != 0)
		{
			// The closed tab goes; the one before it (or after, at the start) takes its place.
			const auto found = std::find_if(tabs.begin(), tabs.end(), [&](const Tab& tab) { return tab.id == closed; });
			const std::size_t index = static_cast<std::size_t>(found - tabs.begin());
			closedTabs.push_back(found->history[found->at]);
			tabs.erase(found);
			if (activeTab == closed && !tabs.empty())
			{
				activeTab = tabs[index > 0 ? index - 1 : 0].id;
				selectActive = true;
			}
		}
	}

	void GUI_RedSquirrelAtlas::DrawBar(const RedSquirrelTheme& theme)
	{
		Tab* tab = Active();
		(void)tab;   // back and forward sit in the side bar, for the whole app
		// Home: the repository's page in this tab; with Ctrl, in a new tab.
		if (MotionButton(ICON_FA_MAP "##home"))
		{
			if (ImGui::GetIO().KeyCtrl)
			{
				tabs.push_back({ nextTabId, { Key("overview", "") }, 0, 0 });
				activeTab = nextTabId++;
				selectActive = true;
			}
			else
				Navigate(Key("overview", ""));
		}
		if (ImGui::IsItemHovered())
			ImGui::SetTooltip("Overview: the repository's page. Ctrl+click opens it in a new tab.");
		ImGui::SameLine();
		// Where you are: overview › module › file › class › function. Each step opens its page in this tab.
		const AtlasPage* page = Page(Current());
		if (page != nullptr && !page->location.empty())
		{
			for (std::size_t index = 0; index < page->location.size(); ++index)
			{
				const AtlasRow& step = page->location[index];
				if (index > 0)
				{
					ImGui::SameLine();
					TextDisabledWrapped(ICON_FA_CHEVRON_RIGHT);
					ImGui::SameLine();
				}
				ImGui::AlignTextToFramePadding();
				// The trail reads repository > part > file > function: the first step wears the repository's own name.
				const AtlasPage* home = index == 0 ? Page(Key("overview", "")) : nullptr;
				const std::string stepLabel = home != nullptr && !home->title.empty() ? home->title : step.label;
				if (index + 1 == page->location.size())
					ImGui::TextUnformatted(stepLabel.c_str());
				else
				{
					ImGui::PushID(static_cast<int>(index));
					if (Link(theme, "##step", stepLabel.c_str()))
						Follow(step);
					ImGui::PopID();
				}
			}
		}
		const float findWidth = (std::min)(theme.metrics.Scaled(260.0f), ImGui::GetContentRegionAvail().x * 0.4f);
		const float right = ImGui::GetContentRegionMax().x - findWidth;
		if (ImGui::GetItemRectMax().x - ImGui::GetWindowPos().x + theme.metrics.Space(4) < right)
			ImGui::SameLine(right);   // room beside the location; otherwise on its own line
		ImGui::SetNextItemWidth(findWidth);
		if (ImGui::InputTextWithHint("##atlasFind", ICON_FA_MAGNIFYING_GLASS "  Find a class, function or file", find.data(), find.size(),
				ImGuiInputTextFlags_EnterReturnsTrue) && find[0] != '\0')
		{
			OpenTab(Key("find", find.data()));   // a search lists every match in a new tab; one click opens it
		}
		// The same row on every page: one step up, and the pages before and after in reading order (the tour's order).
		if (page != nullptr && (!page->up.kind.empty() || !page->previous.kind.empty() || !page->next.kind.empty()))
		{
			const auto link = [&](const char* id, const char* lead, const AtlasRow& target, bool first)
			{
				if (target.kind.empty())
					return;
				if (!first)
					ImGui::SameLine(0.0f, theme.metrics.Space(5));
				ImGui::PushID(id);
				ImGui::AlignTextToFramePadding();
				ImGui::TextDisabled("%s", lead);
				ImGui::SameLine();
				if (Link(theme, "##to", (target.kind == "overview" || target.label.empty() ? std::string("Overview") : target.label).c_str()))
					Follow(target);
				if (ImGui::IsItemHovered() && target.label != target.name && !target.name.empty())
					ImGui::SetTooltip("%s", target.name.c_str());
				ImGui::PopID();
			};
			bool first = true;
			const std::tuple<const char*, const char*, const AtlasRow*> trail[] = { { "up", "Up", &page->up },
				{ "previous", "Previous", &page->previous }, { "next", "Next", &page->next } };
			for (const auto& [id, lead, target] : trail)
			{
				link(id, lead, *target, first);
				first = first && target->kind.empty();
			}
		}
	}

	void GUI_RedSquirrelAtlas::DrawSentences(const RedSquirrelTheme& theme, const std::vector<std::string>& sentences, float width)
	{
		if (sentences.empty())
			return;
		std::string text;
		for (const std::string& sentence : sentences)
			text += (text.empty() ? "" : " ") + sentence;
		DrawMarkdown(theme, ParseMarkdown(text), width, codeFont);
	}

	void GUI_RedSquirrelAtlas::DrawRows(const RedSquirrelTheme& theme, const AtlasSection& section)
	{
		ImGui::TextUnformatted(section.title.c_str());
		if (!section.note.empty())
			TextDisabledWrapped("%s", section.note.c_str());
		ImGui::Spacing();
		// The first rows, then "Show all": only the view is short; the section keeps every row.
		const std::string sectionKey = Current() + "#" + section.id + section.title;
		const bool expanded = expandedSections.count(sectionKey) > 0;
		const std::size_t limit = expanded || section.shown < 0 ? section.rows.size() : (std::min)(section.rows.size(), static_cast<std::size_t>(section.shown));
		for (std::size_t index = 0; index < limit; ++index)
		{
			const AtlasRow& row = section.rows[index];
			ImGui::PushID(static_cast<int>(index));
			if (row.kind.empty() || row.kind == "note")
				ImGui::TextUnformatted(row.label.c_str());
			else
			{
				PushCode();
				const bool open = Link(theme, "##row", row.label.c_str());
				PopCode();
				if (ImGui::IsItemHovered() && row.label != row.name)
					ImGui::SetTooltip("%s", row.name.c_str());
				if (open)
					Follow(row);
			}
			ReviewBadge(theme, row);
			if (!row.detail.empty())
			{
				// Beside the name when there is room for it; under it, indented, when the name took the line (a long
				// path), so the detail never wraps one word per line at the card's edge.
				const float rowWidth = ImGui::GetContentRegionAvail().x;
				ImGui::SameLine(0.0f, theme.metrics.Space(3));
				const bool under = ImGui::GetContentRegionAvail().x < (std::min)(rowWidth * 0.35f, ImGui::CalcTextSize(row.detail.c_str()).x);
				if (under)
				{
					ImGui::NewLine();
					ImGui::Indent(theme.metrics.Space(4));
				}
				const ImVec4 tone = ToVec4(theme.Get(row.tone == "thread" ? Token::Info : Token::TextMuted));
				ImGui::PushStyleColor(ImGuiCol_Text, tone);
				ImGui::PushTextWrapPos(0.0f);
				ImGui::TextUnformatted(row.detail.c_str());
				ImGui::PopTextWrapPos();
				ImGui::PopStyleColor();
				if (under)
					ImGui::Unindent(theme.metrics.Space(4));
			}
			ImGui::PopID();
		}
		if (limit < section.rows.size())
		{
			const std::string label = "Show all " + std::to_string(section.rows.size()) + "##showAll" + section.id;
			if (Link(theme, ("##showAll" + section.id).c_str(), label.substr(0, label.find("##")).c_str()))
				expandedSections.insert(sectionKey);
		}
		if (section.hidden > 0)
			TextDisabledWrapped("and %d %s", section.hidden, section.hiddenNote.empty() ? "more" : section.hiddenNote.c_str());
	}

	void GUI_RedSquirrelAtlas::DrawSections(const RedSquirrelTheme& theme, const std::vector<const AtlasSection*>& candidates)
	{
		// A card with nothing in it is not drawn (the core takes them out; this also keeps a page read by an older run honest).
		std::vector<const AtlasSection*> sections;
		for (const AtlasSection* candidate : candidates)
			if (SectionHasContent(*candidate))
				sections.push_back(candidate);
		// Two cards side by side on a wide window, one below the other on a narrow one.
		const float width = ImGui::GetContentRegionAvail().x;
		const bool twoColumns = width > theme.metrics.Scaled(760.0f);
		const float gap = theme.metrics.Space(4);
		const float cardWidth = twoColumns ? (width - gap) * 0.5f : width;
		for (std::size_t index = 0; index < sections.size(); ++index)
		{
			// The id is the section's own: two cards with one id would be one card, the second appended to the first.
			ImGui::PushID(sections[index]->id.empty() ? sections[index]->title.c_str() : sections[index]->id.c_str());
			if (twoColumns && index % 2 == 1)
				ImGui::SameLine(0.0f, gap);
			const bool last = index + 1 == sections.size();
			if (BeginFlatCard(theme, "##section", twoColumns && !(last && index % 2 == 0) ? cardWidth : width))
				DrawRows(theme, *sections[index]);
			EndFlatCard();
			ImGui::PopID();
		}
	}

	bool GUI_RedSquirrelAtlas::DrawLayersFor(const RedSquirrelTheme& theme, const AtlasPage& page)
	{
		const std::string before = Current();
		DrawLayers(theme, page);
		return (Current() != before);
	}

	void GUI_RedSquirrelAtlas::DrawLayers(const RedSquirrelTheme& theme, const AtlasPage& page)
	{
		if (page.layers.empty())
			return;
		SectionTitle(theme, "How the parts depend on each other");
		if (BeginFlatCard(theme, "##layers"))
		{
			const float labelWidth = theme.metrics.Scaled(90.0f);
			for (std::size_t row = 0; row < page.layers.size(); ++row)
			{
				const AtlasLayer& layer = page.layers[row];
				ImGui::PushID(static_cast<int>(row));
				ImGui::AlignTextToFramePadding();
				TextDisabledWrapped("%s", layer.label.c_str());
				ImGui::SameLine(labelWidth);
				// Modules wrap onto the next line at the card's edge, indented under the first one.
				const float indentX = ImGui::GetCursorScreenPos().x;
				const float rightEdge = indentX + ImGui::GetContentRegionAvail().x;
				for (std::size_t index = 0; index < layer.modules.size(); ++index)
				{
					const float buttonWidth = ImGui::CalcTextSize(layer.modules[index].c_str()).x + ImGui::GetStyle().FramePadding.x * 2.0f;
					if (index > 0)
					{
						ImGui::SameLine();
						if (ImGui::GetCursorScreenPos().x + buttonWidth > rightEdge)
						{
							ImGui::NewLine();
							ImGui::SetCursorScreenPos(ImVec2(indentX, ImGui::GetCursorScreenPos().y));
						}
					}
					ImGui::PushID(static_cast<int>(index));
					const int changed = ReviewCount(layer.modules[index]);
					if (changed > 0)
					{
						ImGui::PushStyleColor(ImGuiCol_Border, ToVec4(theme.Get(Token::Accent)));
						ImGui::PushStyleVar(ImGuiStyleVar_FrameBorderSize, 1.5f);
					}
					const std::string label = changed > 0 ? layer.modules[index] + "  " + std::to_string(changed) : layer.modules[index];
					if (MotionButton(label.c_str()))
						Navigate(Key("module", layer.modules[index]));
					if (changed > 0)
					{
						ImGui::PopStyleVar();
						ImGui::PopStyleColor();
						if (ImGui::IsItemHovered())
							ImGui::SetTooltip("%d %s changed in the review of %s", changed, changed == 1 ? "file" : "files", reviewBranch.c_str());
					}
					ImGui::PopID();
				}
				if (row + 1 < page.layers.size())
				{
					ImGui::SetCursorPosX(ImGui::GetCursorPosX() + labelWidth);
					TextDisabledWrapped(ICON_FA_ARROW_DOWN);
				}
				ImGui::PopID();
			}
			if (!page.layersNote.empty())
			{
				ImGui::Spacing();
				ImGui::PushStyleColor(ImGuiCol_Text, ToVec4(theme.Get(Token::TextMuted)));
				DrawSentences(theme, { page.layersNote }, ImGui::GetContentRegionAvail().x);
				ImGui::PopStyleColor();
			}
		}
		EndFlatCard();
	}

	// The class among its bases (above) and the classes built on it (below), as a diagram; a click opens a class.
	void GUI_RedSquirrelAtlas::DrawFamily(const RedSquirrelTheme& theme, const AtlasPage& page)
	{
		// The family as a tree, like an outline: bases on top, this class, then what builds on it, each a level in.
		// Many derived classes stay readable this way; past the first ones the rest is a count.
		if (page.family.empty())
			return;
		ImGui::TextUnformatted("Family");
		// The legend: what each colour means, in the colours themselves.
		{
			struct Key { Token tone; const char* words; };
			static const Key kKeys[] = { { Token::Info, "its bases" }, { Token::Accent, "this class" }, { Token::Success, "builds on it directly" },
				{ Token::TextMuted, "builds on those" } };
			for (const Key& key : kKeys)
			{
				ImGui::SameLine(0.0f, theme.metrics.Scaled(16.0f));
				const ImVec2 dotAt = ImGui::GetCursorScreenPos();
				ImGui::GetWindowDrawList()->AddCircleFilled(ImVec2(dotAt.x + theme.metrics.Scaled(5.0f), dotAt.y + ImGui::GetTextLineHeight() * 0.5f), theme.metrics.Scaled(4.5f), ToU32(theme.Get(key.tone)));
				ImGui::Dummy(ImVec2(theme.metrics.Scaled(12.0f), ImGui::GetTextLineHeight()));
				ImGui::SameLine(0.0f, theme.metrics.Scaled(4.0f));
				TextDisabledWrapped("%s", key.words);
			}
		}
		TextDisabledWrapped("Bases above, the classes built on it below, each level further in. Click a class to open it.");
		ImGui::Spacing();
		int shallowest = 0;
		std::vector<std::string> everyone;
		for (const AtlasFamilyEntry& entry : page.family)
		{
			shallowest = (std::min)(shallowest, entry.depth);
			everyone.push_back(entry.name);
		}
		// One line per level; classes on the same level sit side by side and wrap, so forty derived classes take a few
		// lines, not forty.
		constexpr std::size_t kShown = 30;
		std::size_t shown = 0;
		std::size_t left = 0;
		const float step = theme.metrics.Scaled(26.0f);
		int previousDepth = INT32_MIN;
		float lineStart = 0.0f;
		const float rightEdge = ImGui::GetCursorScreenPos().x + ImGui::GetContentRegionAvail().x;
		for (std::size_t index = 0; index < page.family.size(); ++index)
		{
			const AtlasFamilyEntry& entry = page.family[index];
			if (shown >= kShown && entry.depth > 0)
			{
				++left;
				continue;
			}
			++shown;
			ImGui::PushID(static_cast<int>(index));
			const std::string label = DistinctShortName(entry.name, everyone);
			PushCode();
			const float width = ImGui::CalcTextSize(label.c_str()).x + ImGui::GetStyle().FramePadding.x * 2.0f;
			PopCode();
			if (entry.depth == previousDepth && ImGui::GetItemRectMax().x + ImGui::GetStyle().ItemSpacing.x + width < rightEdge)
				ImGui::SameLine();
			else if (entry.depth == previousDepth)
				ImGui::SetCursorScreenPos(ImVec2(lineStart, ImGui::GetCursorScreenPos().y));
			else
			{
				const float indent = step * static_cast<float>(entry.depth - shallowest);
				const ImVec2 at = ImGui::GetCursorScreenPos();
				if (entry.depth != shallowest)
				{
					// The tree's corner: down from the level above, then across to this level.
					ImDrawList* drawList = ImGui::GetWindowDrawList();
					const float x = at.x + indent - step * 0.6f;
					const float y = at.y + ImGui::GetFrameHeight() * 0.5f;
					drawList->AddLine(ImVec2(x, at.y - ImGui::GetStyle().ItemSpacing.y), ImVec2(x, y), ToU32(theme.Get(Token::TextMuted)));
					drawList->AddLine(ImVec2(x, y), ImVec2(at.x + indent - 4.0f, y), ToU32(theme.Get(Token::TextMuted)));
				}
				ImGui::SetCursorScreenPos(ImVec2(at.x + indent, at.y));
				lineStart = at.x + indent;
			}
			previousDepth = entry.depth;
			// Coloured by place in the family, as the legend says: bases blue, this class in the accent, what builds on it
			// directly green, what builds on those plain. A disambiguated name shows its owner muted: "clef::" input_decision.
			const bool self = entry.depth == 0;
			const Token tone = entry.depth < 0 ? Token::Info : self ? Token::Accent : entry.depth == 1 ? Token::Success : Token::TextMuted;
			const std::size_t split = label.rfind("::");
			const std::string owner = split == std::string::npos ? std::string() : label.substr(0, split + 2);
			const std::string own = split == std::string::npos ? label : label.substr(split + 2);
			PushCode();
			const ImVec2 padding = ImGui::GetStyle().FramePadding;
			const ImVec2 chip(ImGui::CalcTextSize(label.c_str()).x + padding.x * 2.0f, ImGui::GetFrameHeight());
			const ImVec2 chipAt = ImGui::GetCursorScreenPos();
			const bool open = ImGui::InvisibleButton("##chip", chip);
			const bool hot = ImGui::IsItemHovered();
			ImDrawList* chips = ImGui::GetWindowDrawList();
			const Rgba colour = theme.Get(tone);
			chips->AddRectFilled(chipAt, ImVec2(chipAt.x + chip.x, chipAt.y + chip.y),
				ToU32(Mix(theme.Get(Token::Surface1), colour, tone == Token::TextMuted ? (hot ? 0.16f : 0.08f) : (hot ? 0.30f : self ? 0.24f : 0.16f))), chip.y * 0.3f);
			if (self || entry.depth < 0)
				chips->AddRect(chipAt, ImVec2(chipAt.x + chip.x, chipAt.y + chip.y), ToU32(colour), chip.y * 0.3f, 1.0f);
			float textX = chipAt.x + padding.x;
			if (!owner.empty())
			{
				DrawLoggedText(chips, ImVec2(textX, chipAt.y + padding.y), ToU32(theme.Get(Token::TextMuted)), owner.c_str());
				textX += ImGui::CalcTextSize(owner.c_str()).x;
			}
			DrawLoggedText(chips, ImVec2(textX, chipAt.y + padding.y), ToU32(tone == Token::TextMuted ? theme.Get(Token::Text) : Mix(theme.Get(Token::Text), colour, 0.35f)), own.c_str());
			PopCode();
			if (ImGui::IsItemHovered())
				ImGui::SetTooltip("%s\n%s", entry.name.c_str(), entry.depth < 0 ? "a base" : self ? "this class" : "builds on it");
			if (open && !self)
				Navigate(Key("symbol", entry.name));
			ImGui::PopID();
		}
		if (left > 0)
			TextDisabledWrapped("and %zu more %s build on it: see Who uses it, or open one above.", left, left == 1 ? "class" : "classes");
	}

	void GUI_RedSquirrelAtlas::DrawGrid(const RedSquirrelTheme& theme, const AtlasPage& page)
	{
		if (page.grid.rows.empty())
			return;
		SectionTitle(theme, "What each derived class changes");
		if (BeginFlatCard(theme, "##grid"))
		{
			const int columns = static_cast<int>(page.grid.columns.size());
			if (ImGui::BeginTable("##overrides", columns, ImGuiTableFlags_RowBg | ImGuiTableFlags_SizingStretchProp | ImGuiTableFlags_BordersInnerH))
			{
				// The method names never cut: the first column is as wide as its longest name; the classes share the rest.
				float methodWidth = ImGui::CalcTextSize(page.grid.columns.front().c_str()).x;
				for (const std::vector<std::string>& row : page.grid.rows)
					if (!row.empty())
						methodWidth = (std::max)(methodWidth, ImGui::CalcTextSize(row.front().c_str()).x);
				for (std::size_t column = 0; column < page.grid.columns.size(); ++column)
					ImGui::TableSetupColumn(page.grid.columns[column].c_str(), column == 0 ? ImGuiTableColumnFlags_WidthFixed : ImGuiTableColumnFlags_WidthStretch,
						column == 0 ? methodWidth + theme.metrics.Scaled(8.0f) : 0.0f);
				ImGui::TableHeadersRow();
				for (const std::vector<std::string>& row : page.grid.rows)
				{
					ImGui::TableNextRow();
					for (std::size_t cell = 0; cell < row.size(); ++cell)
					{
						ImGui::TableNextColumn();
						const std::string& value = row[cell];
						if (cell == 0)
						{
							PushCode();
							ImGui::TextUnformatted(value.c_str());
							PopCode();
						}
						else if (value == "own")
							TextColoredWrapped(ToVec4(theme.Get(Token::Accent)), "own");
						else
							TextDisabledWrapped("%s", value.c_str());
					}
				}
				ImGui::EndTable();
			}
			TextDisabledWrapped("%s", page.grid.note.c_str());
		}
		EndFlatCard();
	}

	void GUI_RedSquirrelAtlas::DrawCode(const RedSquirrelTheme& theme, const AtlasPage& page)
	{
		// The names this code calls or uses are links to their pages.
		std::map<std::string, std::string> links;   // short name -> qualified name
		for (const AtlasSection& section : page.sections)
			for (const AtlasRow& row : section.rows)
				if (row.kind == "symbol")
					links.emplace(LastPart(row.name), row.name);
		ImGui::TextUnformatted("Code");
		ImGui::SameLine();
		ImGui::TextDisabled("underlined names open their page");
		// Coloured like the code view: keywords, types, strings, comments, numbers; the names with a page are links.
		std::vector<std::string> lines;
		for (const std::string& raw : page.code)
			lines.push_back(WithoutTabs(raw));
		const std::string syntaxKey = page.name + "@" + std::to_string(page.codeFirstLine) + "/" + std::to_string(lines.size());
		if (syntaxKey != codeSyntaxFor)
		{
			std::string source;
			for (const std::string& line : lines)
				source += line + "\n";
			codeSyntax = CppSyntaxSpans(source);
			codeSyntaxFor = syntaxKey;
		}
		const auto syntaxTone = [](const std::string& kind)
		{
			return (kind == "keyword" ? Token::SynKeyword : kind == "type" ? Token::SynType : kind == "string" ? Token::SynString
				: kind == "comment" ? Token::SynComment : kind == "number" ? Token::SynNumber : kind == "function" ? Token::SynFunction : Token::Text);
		};
		PushCode();
		const ImVec4 linkColor = ToVec4(theme.Get(Token::Accent));
		std::string openName;
		for (std::size_t row = 0; row < lines.size(); ++row)
		{
			const std::string& line = lines[row];
			ImGui::TextDisabled("%4d  ", page.codeFirstLine + static_cast<int>(row));
			// A colour for each byte, then runs of one colour; a link is its own run so it can be hovered and clicked.
			std::vector<Token> tones(line.size(), Token::Text);
			if (row < codeSyntax.size())
				for (const SyntaxSpan& span : codeSyntax[row])
					for (int at = (std::max)(0, span.begin); at < span.end && at < static_cast<int>(line.size()); ++at)
						tones[static_cast<std::size_t>(at)] = syntaxTone(span.kind);
			std::vector<std::pair<std::size_t, std::size_t>> linkRuns;   // [begin, end) of names with a page
			for (std::size_t at = 0; at < line.size();)
			{
				if (!IsIdentifier(line[at]) || (at > 0 && IsIdentifier(line[at - 1])))
				{
					++at;
					continue;
				}
				std::size_t end = at;
				while (end < line.size() && IsIdentifier(line[end]))
					++end;
				if (links.count(line.substr(at, end - at)) != 0)
					linkRuns.emplace_back(at, end);
				at = end;
			}
			std::size_t at = 0;
			std::size_t nextLink = 0;
			while (at < line.size())
			{
				ImGui::SameLine(0.0f, 0.0f);
				if (nextLink < linkRuns.size() && linkRuns[nextLink].first == at)
				{
					const std::string name = line.substr(at, linkRuns[nextLink].second - at);
					ImGui::TextColored(linkColor, "%s", name.c_str());
					const auto link = links.find(name);
					if (ImGui::IsItemHovered())
					{
						ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
						const ImVec2 min = ImGui::GetItemRectMin();
						const ImVec2 max = ImGui::GetItemRectMax();
						ImGui::GetWindowDrawList()->AddLine(ImVec2(min.x, max.y), max, ImGui::GetColorU32(linkColor));
						ImGui::SetTooltip("%s", link->second.c_str());
					}
					if (ImGui::IsItemClicked())
						openName = link->second;
					at = linkRuns[nextLink].second;
					++nextLink;
					continue;
				}
				const std::size_t stop = nextLink < linkRuns.size() ? linkRuns[nextLink].first : line.size();
				std::size_t end = at + 1;
				while (end < stop && tones[end] == tones[at])
					++end;
				ImGui::PushStyleColor(ImGuiCol_Text, ToVec4(theme.Get(tones[at])));
				ImGui::TextUnformatted(line.data() + at, line.data() + end);
				ImGui::PopStyleColor();
				at = end;
			}
			if (line.empty())
			{
				ImGui::SameLine(0.0f, 0.0f);
				ImGui::TextUnformatted("");
			}
		}
		PopCode();
		if (page.codeCut)
			ImGui::TextDisabled("The rest is in the file.");
		if (!openName.empty())
			Navigate(Key("symbol", openName));
	}

	void GUI_RedSquirrelAtlas::DrawUses(const RedSquirrelTheme& theme, const AtlasPage& page)
	{
		if (page.uses.empty())
		{
			TextDisabledWrapped(page.kind == "field" ? "No reads or writes found." : "Nothing in the index calls it.");
			return;
		}
		std::string openName;
		for (std::size_t index = 0; index < page.uses.size(); ++index)
		{
			const AtlasUse& use = page.uses[index];
			ImGui::PushID(static_cast<int>(index));
			PushCode();
			if (Link(theme, "##user", LastPart(use.user).c_str()))
				openName = use.user;
			PopCode();
			ImGui::SameLine();
			TextDisabledWrapped("%s:%d%s", use.relPath.c_str(), use.line, use.how.empty() ? "" : ("  " + use.how).c_str());
			ImGui::SameLine();
			if (ChipButton(theme, ICON_FA_FILE_CODE) && openFile)
				openFile(use.relPath, use.line);
			if (ImGui::IsItemHovered())
				ImGui::SetTooltip("Open the file at this line");
			PushCode();
			for (std::size_t offset = 0; offset < use.lines.size(); ++offset)
			{
				const int number = use.firstLine + static_cast<int>(offset);
				const std::string text = WithoutTabs(use.lines[offset]);
				if (number == use.line)
					TextColoredWrapped(ToVec4(theme.Get(Token::Text)), "%4d  %s", number, text.c_str());
				else
					TextDisabledWrapped("%4d  %s", number, text.c_str());
			}
			PopCode();
			ImGui::Spacing();
			ImGui::PopID();
		}
		if (!openName.empty())
			Navigate(Key("symbol", openName));
	}

	void GUI_RedSquirrelAtlas::DrawFlowchart(const RedSquirrelTheme& theme, const AtlasPage& page)
	{
		const std::string key = Key("symbol", page.name);
		if (flowFor != key)
		{
			std::string code;
			for (const std::string& line : page.code)
				code += line + "\n";
			FunctionFlow flow = BuildFunctionFlow(code, page.codeFirstLine);
			JoinRepeatedReturns(flow);
			flowFigure = FigureOfFlow(flow);
			TidyFlowchart(flowFigure);
			flowCanvas = {};
			flowBranches = static_cast<int>(std::count_if(flow.steps.begin(), flow.steps.end(),
				[](const FlowStep& step) { return step.kind == "decision" || step.kind == "loop" || step.kind == "jump"; }));
			flowSteps = static_cast<int>(flow.steps.size()) - 2;   // without start and end
			flowFor = key;
		}
		if (flowBranches == 0)
		{
			TextDisabledWrapped("No branches or loops: it runs straight through, so the code above says it all.");
			return;
		}
		TextDisabledWrapped("Top to bottom; branches step right, dashed lines go back to a loop. Click a box to open its line.");
		flowCanvas.elbows = true;
		DrawGraphCanvas(theme, flowFigure, flowCanvas, ImVec2(ImGui::GetContentRegionAvail().x, theme.metrics.Scaled(460.0f)), true);
		if (flowCanvas.clicked >= 0 && flowCanvas.clicked < static_cast<int>(flowFigure.nodes.size()) && openFile)
			openFile(page.relPath, std::atoi(flowFigure.nodes[static_cast<std::size_t>(flowCanvas.clicked)].detail.c_str() + 5));   // "line N"
	}

	void GUI_RedSquirrelAtlas::DrawImpact(const RedSquirrelTheme& theme, const AtlasPage& page)
	{
		const std::string wanted = "impact\n" + page.name;
		if (explainedFor != wanted && !explaining)
		{
			explainedFor = wanted;
			explaining = true;
			bridge.Explain(repoId, "impact", page.name, 3);
		}
		if (!message.empty())
			TextColoredWrapped(ToVec4(theme.Get(Token::Warning)), "%s", message.c_str());
		if (explaining)
		{
			{
				WaitingSpec waiting;
				waiting.key = "atlasImpactWait";
				waiting.needsIndex = true;
				waiting.what = "Reading the callers";
				waiting.lines = 3;
				waiting.retry = false;   // the index answers by itself; nothing here to start again
				WaitingBlock(theme, waiting);
			}
			return;
		}
		ImGui::TextWrapped("%s", explained.summary.c_str());
		if (ChipButton(theme, ICON_FA_COPY "  Copy as Mermaid"))
			ImGui::SetClipboardText(mermaid.c_str());
		ImGui::SameLine();
		TextDisabledWrapped("Click a box to open its page.");
		DrawGraphCanvas(theme, explainFigure, explainCanvas, ImVec2(ImGui::GetContentRegionAvail().x, theme.metrics.Scaled(420.0f)), true);
		if (explainCanvas.clicked >= 0 && explainCanvas.clicked < static_cast<int>(explained.nodes.size()))
			Navigate(Key("symbol", explained.nodes[static_cast<std::size_t>(explainCanvas.clicked)].id));
	}

	void GUI_RedSquirrelAtlas::DrawPage(const RedSquirrelTheme& theme, const AtlasPage& page)
	{
		if (!page.error.empty())
		{
			TextColoredWrapped(ToVec4(theme.Get(Token::Warning)), "%s", page.error.c_str());
			return;
		}
		// What the Atlas shows is what the Code view shows: a class, function or field page moves it to the file and line.
		if (!page.relPath.empty() && (page.kind == "function" || page.kind == "class" || page.kind == "field"))
		{
			lastFile = page.relPath;
			lastLine = page.line;
		}
		const float width = (std::min)(ImGui::GetContentRegionAvail().x, theme.metrics.Scaled(kReadingWidth));
		ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + width);
		ImGui::Dummy(ImVec2(0.0f, theme.metrics.Space(2)));

		// Title, where and how big, then the answer in sentences.
		const bool codeTitle = page.kind != "overview" && page.kind != "module";
		if (codeTitle)
			PushCode();
		TitleText(theme, page.title.c_str());
		if (codeTitle)
			PopCode();
		if (page.kind == "overview")
		{
			// The home's hero: the numbers as tiles, the actions, then the written overview as the lead with the
			// README's own words folded under it; with no written overview, the README's words lead.
			// The numbers, the module map and the ways in first, as a dashboard; the actions and the written words under it.
			if (page.subtitle.rfind("From the README", 0) == 0)
				TextDisabledWrapped("From the README");
			DrawOverviewDashboard(theme, page, width);
			DrawHomeHeader(theme, page);
			ImGui::Spacing();
			if (DrawLead(theme))
			{
				if (!page.sentences.empty() && ImGui::TreeNodeEx("##readme", ImGuiTreeNodeFlags_SpanAvailWidth, ICON_FA_BOOK_OPEN "  From the README"))
				{
					DrawSentences(theme, page.sentences, width - theme.metrics.Space(4));
					ImGui::TreePop();
				}
			}
			else
				DrawSentences(theme, page.sentences, width);
		}
		else if (page.kind == "module")
		{
			// The module's numbers, how it connects and its main classes; its sentences go into the "In one line" card.
			TextDisabledWrapped("module \xC2\xB7 %s", page.subtitle.c_str());
			DrawModuleDashboard(theme, page, width);
		}
		else
		{
			if (!page.subtitle.empty())
				TextDisabledWrapped("%s", page.subtitle.c_str());
			ImGui::Spacing();
			DrawSentences(theme, page.sentences, width);
		}
		if (page.kind == "overview")
			DrawOverviewWriting(theme);
		else if (page.kind == "module")
			DrawWritten(theme, { { "part:" + page.name, 12 } });
		if (page.kind == "overview")
			DrawRecentCards(theme);   // the same recent work as every first view, at the top
		for (const AtlasBanner& banner : page.banners)
		{
			ImGui::Spacing();
			Banner(theme, banner.tone == "thread" ? Token::Info : Token::Warning, banner.label.c_str(), banner.text.c_str());
		}
		if (page.kind != "overview" && page.kind != "module" && page.kind != "find")   // a search page is a list to pick from: no page actions
		{
			ImGui::Spacing();
			// The same bar as a file's: where to look (this page or the code in its file) on the left, the agent copy with
			// its size on the right.
			if (!page.relPath.empty())
			{
				static const char* const kViews[] = { ICON_FA_BOOK_OPEN "  Page", ICON_FA_FILE_CODE "  In its file" };
				int view = 0;
				if (SegmentedControl(theme, "##symbolView", kViews, 2, &view) && view == 1)
					GoTo(page.relPath, page.kind == "function" ? "fn:" + page.name : "code:" + std::to_string(page.line));
			}
			// Offline the chat answers from the index, so the question takes a shape it knows; a model takes the longer ask.
			const std::string question = RedSquirrelCapabilities::Chat()
				? "Explain `" + page.name + "`: what it does, who relies on it and what to watch out for."
				: "What does " + page.name + " do, and who relies on it?";
			if (RedSquirrelCapabilities::ChatPanel())
			{
				ImGui::SameLine();
				if (MotionButton(ICON_FA_COMMENTS "  Ask about this"))
					chat.Prefill(question);
			}
			if (RedSquirrelCapabilities::Handoff())
			{
				// The whole page as Markdown for the brief cards; the copy to an agent is built by RSCore (Small | Large).
				const std::string pageText = AtlasPageToMarkdown(page);
				const float copyWidth = ImGui::CalcTextSize("Copy to agent  = 99K tokens").x + theme.metrics.Scaled(44.0f)
					+ ImGui::GetFrameHeight() + ImGui::GetStyle().ItemSpacing.x;   // and the context toggle after it
				ImGui::SameLine(ImGui::GetWindowContentRegionMax().x - copyWidth);
				CopyToAgentButton(theme, "##symbolCopy", "symbol|" + page.name,
					[key = std::string(page.kind == "function" || page.kind == "field" || page.kind == "class" ? "symbol:" + page.name : "file:" + page.relPath)] { return Json{ { "kind", "symbol" }, { "key", key } }; });
				ImGui::SameLine();
				ContextCardButton(theme, "##symbolContext", Key("symbol", page.name), page.title, [pageText] { return pageText; });
			}
		}
		ImGui::Dummy(ImVec2(0.0f, theme.metrics.Space(3)));

		std::vector<const AtlasSection*> sections;
		for (const AtlasSection& section : page.sections)
			sections.push_back(&section);

		if (page.kind == "overview")
		{
			// Main parts first, the dependency picture, then the home page's own parts.
			if (!sections.empty())
				DrawPartCards(theme, *sections.front());
			DrawLayers(theme, page);
			DrawHomeTail(theme, page, std::vector<const AtlasSection*>(sections.begin() + (sections.empty() ? 0 : 1), sections.end()));
		}
		else if (page.kind == "class")
		{
			// Its shape and its members side by side when there is room, as on the design; who uses it under them.
			const AtlasSection* methods = nullptr;
			for (const AtlasSection* section : sections)
				if (section->id == "methods")
					methods = section;
			const float gap = theme.metrics.Space(3);
			const bool sideBySide = methods != nullptr && !page.family.empty() && width > theme.metrics.Scaled(760.0f);
			const float shapeWidth = sideBySide ? std::floor((width - gap) * 0.5f) : width;
			if (!page.family.empty())   // no family: the sentence under the title already says so
			{
				ImGui::BeginGroup();
				if (BeginFlatCard(theme, "##family", shapeWidth))
				{
					ImGui::TextUnformatted("Shape");
					DrawFamily(theme, page);
				}
				EndFlatCard();
				ImGui::EndGroup();
			}
			if (sideBySide)
			{
				ImGui::SameLine(0.0f, gap);
				ImGui::BeginGroup();
				if (BeginFlatCard(theme, "##members", width - shapeWidth - gap))
				{
					ImGui::TextUnformatted("Members");
					TextDisabledWrapped("click a member to open it here");
					ImGui::Spacing();
					PushCode();
					const std::size_t shown = expandedSections.count(Current() + "#methods") > 0 ? methods->rows.size() : (std::min)(methods->rows.size(), std::size_t(24));
					for (std::size_t index = 0; index < shown; ++index)
					{
						const AtlasRow& row = methods->rows[index];
						const std::string label = row.label + "()";
						if (index > 0)
							ImGui::SameLine();
						if (ImGui::GetContentRegionAvail().x < ImGui::CalcTextSize(label.c_str()).x + theme.metrics.Scaled(28.0f))
							ImGui::NewLine();
						ImGui::PushID(static_cast<int>(index));
						PillStyle style = TintedPill(theme, Token::Info, 0.14f);
						style.tag = true;
						if (DrawPill(theme, (label + "##member").c_str(), style))
							Follow(row);
						if (ImGui::IsItemHovered() && !row.detail.empty())
							ImGui::SetTooltip("%s", row.detail.c_str());
						ImGui::PopID();
					}
					PopCode();
					if (shown < methods->rows.size() && Link(theme, "##allMembers", ("Show all " + std::to_string(methods->rows.size())).c_str()))
						expandedSections.insert(Current() + "#methods");
				}
				EndFlatCard();
				ImGui::EndGroup();
				sections.erase(std::remove(sections.begin(), sections.end(), methods), sections.end());
			}
			DrawGrid(theme, page);
			ImGui::Spacing();
			DrawSections(theme, sections);
		}
		else if (page.kind == "function" || page.kind == "field")
		{
			// As on the board: the code and what it can run side by side when there is room, one under the other when not.
			const bool sideBySide = !page.code.empty() && !sections.empty() && ImGui::GetContentRegionAvail().x > theme.metrics.Scaled(980.0f);
			if (sideBySide && ImGui::BeginTable("##codeAndRuns", 2, ImGuiTableFlags_SizingStretchProp))
			{
				ImGui::TableSetupColumn("code", ImGuiTableColumnFlags_WidthStretch, 3.0f);
				ImGui::TableSetupColumn("runs", ImGuiTableColumnFlags_WidthStretch, 2.0f);
				ImGui::TableNextColumn();
				ImGui::PushTextWrapPos(0.0f);
				if (BeginFlatCard(theme, "##code"))
					DrawCode(theme, page);
				EndFlatCard();
				ImGui::TableNextColumn();
				DrawSections(theme, sections);
				ImGui::PopTextWrapPos();
				ImGui::EndTable();
			}
			else
			{
				if (!page.code.empty())
				{
					if (BeginFlatCard(theme, "##code"))
						DrawCode(theme, page);
					EndFlatCard();
					ImGui::Spacing();
				}
				DrawSections(theme, sections);
			}
			ImGui::Spacing();
			if (BeginFlatCard(theme, "##views"))
			{
				const std::string callers = std::string(page.kind == "field" ? "Uses (" : "Callers (") + std::to_string(page.uses.size()) + ")";
				const char* labels[] = { callers.c_str(), "Flowchart", "Who depends on it" };
				const int count = page.kind == "field" ? 1 : 3;
				int& view = Active()->view;
				view = (std::min)(view, count - 1);
				SegmentedControl(theme, "##view", labels, count, &view);
				ImGui::Spacing();
				if (view == 0)
					DrawUses(theme, page);
				else if (view == 1)
					DrawFlowchart(theme, page);
				else
					DrawImpact(theme, page);
			}
			EndFlatCard();
		}
		else
			DrawSections(theme, sections);
		// What the left-out cards would have said, as quiet lines: "Nothing outside it calls into it."
		if (!page.quiet.empty())
		{
			ImGui::Spacing();
			for (const std::string& note : page.quiet)
				TextDisabledWrapped("%s", note.c_str());
		}
		ImGui::PopTextWrapPos();
	}

	void GUI_RedSquirrelAtlas::SetReviewMarks(const std::string& branch, std::set<std::string> files, std::set<std::string> functions,
		std::function<void(const std::string&)> open)
	{
		reviewBranch = branch;
		reviewFiles = std::move(files);
		reviewFunctions = std::move(functions);
		openReview = std::move(open);
	}

	int GUI_RedSquirrelAtlas::ReviewCount(const std::string& module) const
	{
		int count = 0;
		for (const std::string& file : reviewFiles)
			if (file.rfind(module + "/", 0) == 0 && file.find('/', module.size() + 1) == std::string::npos)
				++count;
		return count;
	}

	bool GUI_RedSquirrelAtlas::ReviewBadge(const RedSquirrelTheme& theme, const AtlasRow& row)
	{
		if (reviewBranch.empty())
			return false;
		bool marked = false;
		if (row.kind == "file")
			marked = reviewFiles.count(row.name) > 0;
		else if (row.kind == "symbol")
			marked = reviewFunctions.count(row.name) > 0;
		else if (row.kind == "module")
			marked = ReviewCount(row.name) > 0;
		if (!marked)
			return false;
		ImGui::SameLine(0.0f, theme.metrics.Space(2));
		ImGui::PushID("##reviewBadge");
		ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(theme.metrics.Space(2), 0.0f));
		const bool clicked = StatusChip(theme, ICON_FA_CODE_PULL_REQUEST "  changed in review", Token::Accent);
		ImGui::PopStyleVar();
		ImGui::PopID();
		if (ImGui::IsItemHovered())
			ImGui::SetTooltip("Changed on %s. Click to open the review.", reviewBranch.c_str());
		if (clicked && openReview)
			openReview(reviewBranch);
		return clicked;
	}
	const GUI_RedSquirrelAtlas::SessionChanges* GUI_RedSquirrelAtlas::ChangesOf(const std::string& id) const
	{
		for (const SessionChanges& changes : sessionChanges)
			if (changes.id == id)
				return &changes;
		return nullptr;
	}

	bool GUI_RedSquirrelAtlas::ChangedIn(const SessionChanges& changes, const std::string& key) const
	{
		const std::string base = BaseKey(key);
		if (base.rfind("file:", 0) == 0)
			return (changes.files.count(base.substr(5)) > 0);
		if (base.rfind("symbol:", 0) != 0)
			return false;
		// A qualified name matches exactly (a class also when one of its methods changed); only a page keyed by a short name
		// matches a changed method's last part, so a common name (Run, Update) is not "changed" for every class.
		const std::string name = base.substr(7);
		const bool qualified = name.find("::") != std::string::npos;
		for (const std::string& function : changes.functions)
		{
			if (function == name || function.rfind(name + "::", 0) == 0)
				return true;
			if (!qualified && function.size() > name.size() + 2 && function.compare(function.size() - name.size() - 2, std::string::npos, "::" + name) == 0)
				return true;
		}
		return false;
	}

	const GUI_RedSquirrelAtlas::SessionChanges* GUI_RedSquirrelAtlas::ChangedBy(const std::string& key) const
	{
		for (const SessionChanges& changes : sessionChanges)
			if (changes.id != "global" && ChangedIn(changes, key))
				return &changes;
		return nullptr;
	}

	bool GUI_RedSquirrelAtlas::IsGlobalHere(const std::string& key) const
	{
		const std::string base = BaseKey(key);
		SessionLinkQuery query;
		query.currentSession = group;
		query.subjectKind = (base.rfind("file:", 0) == 0 ? "file" : (base.rfind("symbol:", 0) == 0 ? "symbol" : ""));
		if (group != "global" && IsSessionSubject(query.subjectKind))
		{
			const SessionChanges* changes = ChangesOf(group);
			// The session's overlay owns a page of it, or its change touched it; a session with no built change has touched nothing yet.
			query.touchedByCurrent = (OwnedBySession(group, base) || (changes != nullptr && ChangedIn(*changes, base)));
		}
		return ResolveSessionLink(query).globalChip;
	}

	std::string GUI_RedSquirrelAtlas::PageScope()
	{
		const std::string key = BaseKey(Current());
		if (group == "global" || (key.rfind("file:", 0) != 0 && key.rfind("symbol:", 0) != 0))
			return {};
		return (IsGlobalHere(key) ? "global" : "session");
	}

	std::string GUI_RedSquirrelAtlas::ChangedElsewhere()
	{
		if (group != "global")
			return {};
		const SessionChanges* changes = ChangedBy(Current());
		return (changes == nullptr ? std::string() : changes->id);
	}

	bool GUI_RedSquirrelAtlas::TakeSessionOpen(std::string& sessionId, std::string& key)
	{
		if (pendingSession.empty())
			return false;
		sessionId = std::exchange(pendingSession, std::string());
		key = std::exchange(pendingKey, std::string());
		return true;
	}

	// On a Global page: "Changed in !1174 · 2 findings · Open in !1174". Opening switches the session on purpose, so the
	// header chip and the tab strip change with it.
	void GUI_RedSquirrelAtlas::DrawChangedBanner(const RedSquirrelTheme& theme)
	{
		if (group != "global")
			return;
		const SessionChanges* changes = ChangedBy(Current());
		if (changes == nullptr)
			return;
		const float dot = ImGui::GetFontSize() * 0.32f;
		ImGui::Dummy(ImVec2(0.0f, theme.metrics.Space(1)));
		const ImVec2 at = ImGui::GetCursorScreenPos();
		const float lineHeight = ImGui::GetFrameHeight();
		ImGui::GetWindowDrawList()->AddCircleFilled(ImVec2(at.x + dot + theme.metrics.Scaled(2.0f), at.y + lineHeight * 0.5f), dot, changes->colour != 0 ? changes->colour : ToU32(theme.Get(Token::Accent)));
		ImGui::Dummy(ImVec2(dot * 2.0f + theme.metrics.Scaled(6.0f), lineHeight));
		ImGui::SameLine();
		ImGui::AlignTextToFramePadding();
		ImGui::TextUnformatted(("Changed in " + changes->label).c_str());
		ImGui::SameLine();
		const std::string findings = changes->checked ? "· " + std::to_string(changes->findings) + (changes->findings == 1 ? " finding" : " findings") : "· not checked yet";
		TextColoredWrapped(ToVec4(theme.Get(Token::TextMuted)), "%s", findings.c_str());
		ImGui::SameLine();
		if (ChipButton(theme, (ICON_FA_ARROW_RIGHT "  Open in " + changes->label + "##sessionOpen").c_str()))
			AskSessionOpen(changes->id, Current());
		if (ImGui::IsItemHovered())
			ImGui::SetTooltip("Switch to the session %s and show this page in its tabs.", changes->label.c_str());
		ImGui::Dummy(ImVec2(0.0f, theme.metrics.Space(1)));
	}
}

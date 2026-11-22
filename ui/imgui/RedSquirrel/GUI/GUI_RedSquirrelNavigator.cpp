#include "GUI_RedSquirrelNavigator.h"
#include "GUI_RedSquirrelSessions.h"
#include "RedSquirrelFileKinds.h"
#include "RedSquirrelFocusHub.h"
#include "GUI_RedSquirrelReviewKit.h"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <map>
#include <set>
#include <cctype>
#include <chrono>
#include <cmath>
#include <ctime>

#include "GUI_RedSquirrelThemeRuntime.h"
#include "GUI_RedSquirrelBlocks.h"
#include "GUI_RedSquirrelWidgets.h"
#include "GUI_RedSquirrelMascot.h"
#include "IconsFontAwesome7.h"
#include "RedSquirrelCapabilities.h"
#include "GUI_RedSquirrelGreyed.h"
#include "RedSquirrelFolderPicker.h"
#include "RedSquirrelPaths.h"
#include "RedSquirrelUiBackground.h"
#include "RedSquirrelUtf8.h"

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

		// "YYYY-MM-DD" for today minus `daysBack`, in local time: by the calendar, so a daylight-saving day is no trap.
		std::string LocalDate(int daysBack)
		{
			const std::time_t now = std::time(nullptr);
			std::tm local{};
#ifdef _WIN32
			localtime_s(&local, &now);
#else
			localtime_r(&now, &local);
#endif
			local.tm_mday -= daysBack;
			local.tm_hour = 12;
			local.tm_isdst = -1;
			std::mktime(&local);   // normalises the day, month and year
			char text[16];
			std::strftime(text, sizeof(text), "%Y-%m-%d", &local);
			return text;
		}

		// A stored UTC time ("2026-11-11T00:30:12.000000+00:00") as local "YYYY-MM-DD HH:MM"; empty when it is not one.
		std::string LocalTime(const std::string& isoUtc)
		{
			std::tm utc{};
			if (std::sscanf(isoUtc.c_str(), "%4d-%2d-%2d%*c%2d:%2d", &utc.tm_year, &utc.tm_mon, &utc.tm_mday, &utc.tm_hour, &utc.tm_min) != 5)
				return {};
			if (isoUtc.size() >= 19 && isoUtc[16] == ':')
				utc.tm_sec = std::atoi(isoUtc.c_str() + 17);
			utc.tm_year -= 1900;
			utc.tm_mon -= 1;
#ifdef _WIN32
			const std::time_t when = _mkgmtime(&utc);
#else
			const std::time_t when = timegm(&utc);
#endif
			if (when == static_cast<std::time_t>(-1))
				return {};
			std::tm local{};
#ifdef _WIN32
			localtime_s(&local, &when);
#else
			localtime_r(&when, &local);
#endif
			char text[24];
			std::strftime(text, sizeof(text), "%Y-%m-%d %H:%M", &local);
			return text;
		}

		// "Mon 9 Nov" for "2026-11-09": a chat group's day, short and in English like the rest of the app.
		std::string DayLabel(const std::string& day)
		{
			std::tm when{};
			if (day.size() < 10 || std::sscanf(day.c_str(), "%4d-%2d-%2d", &when.tm_year, &when.tm_mon, &when.tm_mday) != 3)
				return day;
			when.tm_year -= 1900;
			when.tm_mon -= 1;
			when.tm_hour = 12;
			std::mktime(&when);   // fills in the weekday
			static const char* const weekdays[] = { "Sun", "Mon", "Tue", "Wed", "Thu", "Fri", "Sat" };
			static const char* const months[] = { "Jan", "Feb", "Mar", "Apr", "May", "Jun", "Jul", "Aug", "Sep", "Oct", "Nov", "Dec" };
			return (std::string(weekdays[(std::clamp)(when.tm_wday, 0, 6)]) + " " + std::to_string(when.tm_mday) + " " + months[(std::clamp)(when.tm_mon, 0, 11)]);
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
		chat.SetSessionOpened([this] { RefreshConversations(); });   // the session opens on its own thread; the list is read when it is in
	}

	void GUI_RedSquirrelNavigator::RefreshConversations()
	{
		if (!session.IsOpen())
		{
			conversations.clear();
			return;
		}
		// The list comes from the database on a worker; the old list shows until the new one arrives.
		conversationsLoad.Request([kept = GUI_RedSquirrelSessions::ChatSessions(), repoId = session.RepositoryId(), &store = session.Conversations()]
		{
			auto list = std::make_shared<ConversationList>();
			list->repoId = repoId;
			for (const ConversationRecord& conversation : store.List(repoId))
			{
				const auto found = kept.find(conversation.id);
				list->rows.push_back({ conversation.id, conversation.title, conversation.updatedAt, false, found == kept.end() ? "global" : found->second,
					LocalTime(conversation.updatedAt) });
			}
			return std::shared_ptr<const ConversationList>(list);
		});
	}

	void GUI_RedSquirrelNavigator::AdoptConversations() const
	{
		if (conversationsLoad.Version() == conversationsSeen)
			return;
		conversationsSeen = conversationsLoad.Version();
		if (const std::shared_ptr<const ConversationList> list = conversationsLoad.Get(); list != nullptr && list->repoId == repoId)
			conversations = list->rows;
	}

	std::string GUI_RedSquirrelNavigator::ChatIdFor(const std::string& idOrTitle) const
	{
		AdoptConversations();
		for (const ConversationRow& row : conversations)
			if (row.id == idOrTitle || row.title == idOrTitle)
				return row.id;
		for (const ConversationRow& row : conversations)   // then a part of the title, newest first as listed
			if (!idOrTitle.empty() && Contains(row.title, idOrTitle.c_str()))
				return row.id;
		return {};
	}

	std::vector<std::pair<std::string, std::size_t>> GUI_RedSquirrelNavigator::ChatsBySession() const
	{
		AdoptConversations();
		std::vector<std::pair<std::string, std::size_t>> counts;
		for (const ConversationRow& row : conversations)
		{
			if (row.archived)
				continue;
			const std::string session = sessionList != nullptr && !sessionList->Known(row.session) ? "global" : row.session;
			const auto found = std::find_if(counts.begin(), counts.end(), [&](const auto& count) { return (count.first == session); });
			if (found == counts.end())
				counts.push_back({ session, 1 });
			else
				++found->second;
		}
		return counts;
	}

	void GUI_RedSquirrelNavigator::Start()
	{
		bridge.ListRepositories();
	}

	void GUI_RedSquirrelNavigator::SelectRepository(const std::string& id)
	{
		if (id == repoId || (chat.AnyRunWorking() && !id.empty()))
			return;   // switching repositories would stop the runs that work right now; forgetting the open one never waits
		repoId = id;
		conversations.clear();
		memory.clear();
		solutions = std::make_shared<const std::vector<ExplorerSolutionInput>>();
		looseFiles = std::make_shared<const std::vector<std::string>>();
		allFiles = std::make_shared<const std::vector<std::string>>();
		RebuildExplorer();
		index = {};
		if (id.empty())
		{
			// No repository open (the last or the open one was removed): nothing of the old one stays on show.
			solutionPending = false;
			listingFiles = false;
			return;
		}
		const RepositoryRow* row = CurrentRepository();
		chat.SetRepository(id, row != nullptr ? row->rootPath : std::string());
		code.SetRepository(id);
		RefreshConversations();
		bridge.GetIndexStatus(id);
		bridge.Recall(id, "");
		bridge.GetSolution(id);
		solutionPending = true;
		bridge.ListFiles(id, "", 200000);
		listingFiles = true;
	}

	const RepositoryRow* GUI_RedSquirrelNavigator::CurrentRepository() const
	{
		const auto found = std::find_if(repositories.begin(), repositories.end(),
			[&](const RepositoryRow& row) { return row.id == repoId; });
		return (found == repositories.end() ? nullptr : &*found);
	}

	void GUI_RedSquirrelNavigator::RebuildExplorer()
	{
		StartExplorerBuild(true);
	}

	void GUI_RedSquirrelNavigator::FilterExplorer()
	{
		StartExplorerBuild(explorerTreeStale);   // the tree of new inputs is not here yet: it has to be built before it can be filtered
	}

	// A big repository has hundreds of thousands of files: the tree and its filter are built on the UiBackground worker and
	// adopted at the start of a frame. The tree on show stays until then; only the latest build is adopted.
	void GUI_RedSquirrelNavigator::StartExplorerBuild(bool rebuildTree)
	{
		const std::uint64_t generation = ++explorerGeneration;
		explorerLatest->store(generation);
		const std::shared_ptr<std::atomic<std::uint64_t>> latest = explorerLatest;
		explorerBuilding = true;
		explorerTreeStale = explorerTreeStale || rebuildTree;
		const bool folders = folderView;
		const std::string query = explorerQuery.data();
		const auto solutionInputs = solutions;
		const auto looseList = looseFiles;
		const auto fileList = allFiles;
		const std::shared_ptr<const ExplorerNode> currentTree = explorerTree;
		const std::weak_ptr<int> alive = lifetime;
		UiBackground::Instance().Post([=]
		{
			if (latest->load() != generation)
				return;   // a newer build was asked for while this one waited: only the latest is adopted anyway
			std::shared_ptr<const ExplorerNode> tree = currentTree;
			if (rebuildTree)
				tree = std::make_shared<const ExplorerNode>(folders ? BuildFolderTree(*fileList) : BuildSolutionTree(*solutionInputs, *looseList));
			const std::shared_ptr<const ExplorerNode> shown = query.empty() ? tree : std::make_shared<const ExplorerNode>(FilterTree(*tree, query));
			UiBackground::Instance().ToUi([this, alive, generation, rebuildTree, tree, shown]
			{
				if (alive.expired() || generation != explorerGeneration)
					return;
				explorerBuilding = false;
				explorerTree = tree;
				explorerShown = shown;
				visibleRowsValid = false;
				if (rebuildTree)
				{
					explorerTreeStale = false;
					if (tree->children.size() == 1)
						expanded.insert(tree->children[0].id);   // open the only solution
				}
			});
		});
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
			{
				repositoriesLoaded = true;   // either of the two answers of a start (provisional, counted) makes the list loaded
				// The whole list: a removed repository must go. Rows that stay are updated in place by id: the open repository,
				// the pages and the models never see a repeated answer as a reopen.
				std::vector<RepositoryRow> kept;
				kept.swap(repositories);
				for (const Json& item : list)
					for (const RepositoryRow& known : kept)
						if (known.id == Text(item, "id"))
							repositories.push_back(known);
			}
			const bool provisional = event.type == EventType::ListRepositories && event.ctxStr == "provisional";
			for (const Json& item : list)
			{
				RepositoryRow row{ Text(item, "id"), Text(item, "name"), Text(item, "root_path"), Text(item, "last_indexed_at"),
					item.value("files", 0), item.value("symbols", 0) };
				const auto existing = std::find_if(repositories.begin(), repositories.end(),
					[&](const RepositoryRow& known) { return known.id == row.id; });
				if (existing != repositories.end())
				{
					if (provisional && (row.files == 0 && row.symbols == 0))
					{
						// Zeros mean "not counted yet", and this answer may arrive after the counted one: keep the counts known.
						row.files = existing->files;
						row.symbols = existing->symbols;
					}
					*existing = row;
				}
				else
					repositories.push_back(row);
			}
			if (event.type == EventType::ListRepositories && !startQueued)
			{
				startQueued = true;
				if (RedSquirrelCapabilities::Setting("index_at_start") == "on")
				{
					// One request: RSCore's index service runs them one after another on the TaskHub.
					std::vector<std::string> ids;
					for (const RepositoryRow& row : repositories)
						ids.push_back(row.id);
					updating.insert(ids.begin(), ids.end());
					bridge.StartIndexAll(ids);
				}
			}
			if (event.type == EventType::OpenRepository && !list.empty())
			{
				SelectRepository(Text(list[0], "id"));
				RedSquirrelFocusHub::Instance().OpenRepository(std::filesystem::path(Text(list[0], "root_path")));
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
				const std::string stage = Text(run, "stage");
				if (stage != index.stage)
					index.stageSince = ImGui::GetTime();
				index.stage = stage;
				index.error = Text(run, "error");
			}
			if (!index.running)
			{
				bridge.ListRepositories();   // fresh counts
				bridge.GetSolution(repoId);   // "indexed" marks may have changed
				solutionPending = true;
				bridge.ListFiles(repoId, "", 200000);
				listingFiles = true;
			}
			break;
		case EventType::Solution:
		{
			if (event.ctxRepo != repoId)
				break;
			solutionPending = false;
			if (!event.ok)
				break;
			auto solutionInputs = std::make_shared<std::vector<ExplorerSolutionInput>>();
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
				solutionInputs->push_back(std::move(input));
			}
			auto looseList = std::make_shared<std::vector<std::string>>();
			for (const Json& path : event.payload.value("loose", Json::array()))
				if (path.is_string())
					looseList->push_back(path.get<std::string>());
			solutions = std::move(solutionInputs);
			looseFiles = std::move(looseList);
			RebuildExplorer();
			break;
		}
		case EventType::FileList:
		{
			if (event.ctxRepo != repoId)
				break;
			listingFiles = false;
			if (!event.ok || !event.payload.is_array())
				break;
			auto fileList = std::make_shared<std::vector<std::string>>();
			fileList->reserve(event.payload.size());
			for (const Json& file : event.payload)
				fileList->push_back(Text(file, "rel_path"));
			allFiles = std::move(fileList);
			if (folderView)
				RebuildExplorer();
			break;
		}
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
		AdoptConversations();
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
			// The time on its own today, else the local date and time; a time that is not one shows as stored.
			if (row.localTime.empty())
				return ShortDate(row.updatedAt);
			return (row.localTime.substr(0, 10) == today ? row.localTime.substr(11, 5) : row.localTime);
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
		// Under their session (Global first, then each with its colour dot), and within one by day: Today, Yesterday,
		// then the date. A session a chat names that is gone lists it under Global.
		const ImVec4 muted = ToVec4(theme.Get(Token::TextMuted));
		std::vector<std::pair<std::string, std::string>> groups;   // session id, name
		std::vector<unsigned int> dots;
		if (sessionList != nullptr)
			for (const WorkSession& work : sessionList->All())
			{
				groups.push_back({ work.id, work.kind == WorkSession::Kind::Global ? std::string("Global") : work.name });
				dots.push_back(ToU32(GUI_RedSquirrelSessions::Colour(work.colour)));
			}
		else
		{
			groups.push_back({ "global", "Global" });
			dots.push_back(ToU32(GUI_RedSquirrelSessions::Colour(0)));
		}
		const auto groupOf = [&](const ConversationRow& row)
		{
			for (const auto& group : groups)
				if (group.first == row.session)
					return row.session;
			return std::string("global");
		};
		for (std::size_t group = 0; group < groups.size(); ++group)
		{
			bool sessionShown = false;
			std::string dayShown;
			const bool folded = foldedChatSessions.count(groups[group].first) > 0;
			std::size_t inGroup = 0;
			for (const ConversationRow* row : byAge)
				if (!row->archived && row->id != openId && groupOf(*row) == groups[group].first && Contains(row->title, chatQuery.data()))
					++inGroup;
			for (const ConversationRow* row : byAge)
			{
				if (row->archived || row->id == openId || groupOf(*row) != groups[group].first || !Contains(row->title, chatQuery.data()))
					continue;
				if (!sessionShown)
				{
					// The session: a dot in its colour, its name and how many chats; a click folds it.
					ImGui::Dummy(ImVec2(0.0f, theme.metrics.Space(1)));
					const float radius = ImGui::GetFontSize() * 0.25f;
					const std::string count = std::to_string(inGroup) + (folded ? "  " ICON_FA_CHEVRON_RIGHT : "  " ICON_FA_CHEVRON_DOWN);
					const float countWidth = ImGui::CalcTextSize(count.c_str()).x;
					// The name cut to the room left of the count, so a long branch never runs under it.
					std::string name = "     " + groups[group].second;
					const float room = ImGui::GetContentRegionAvail().x - countWidth - ImGui::GetFontSize();
					if (ImGui::CalcTextSize(name.c_str()).x > room)
					{
						while (name.size() > 6 && ImGui::CalcTextSize((name + "...").c_str()).x > room)
						{
							name.pop_back();
							while (name.size() > 6 && (static_cast<unsigned char>(name.back()) & 0xC0) == 0x80)
								name.pop_back();   // never inside a UTF-8 letter
						}
						name += "...";
					}
					if (MotionSelectable((name + "##chatSession" + groups[group].first).c_str(), false))
					{
						if (folded)
							foldedChatSessions.erase(groups[group].first);
						else
							foldedChatSessions.insert(groups[group].first);
					}
					if (ImGui::IsItemHovered())
						ImGui::SetTooltip(folded ? "Show this session's chats" : "Fold this session's chats");
					const ImVec2 itemMin = ImGui::GetItemRectMin();
					const ImVec2 itemMax = ImGui::GetItemRectMax();
					const float middle = (itemMin.y + itemMax.y) * 0.5f;
					ImDrawList* drawList = ImGui::GetWindowDrawList();
					drawList->AddCircleFilled(ImVec2(itemMin.x + radius + 4.0f, middle), radius, dots[group]);
					DrawLoggedText(drawList, ImVec2(itemMax.x - countWidth - 4.0f, middle - ImGui::GetTextLineHeight() * 0.5f), ToU32(theme.Get(Token::TextMuted)), count.c_str());
					sessionShown = true;
				}
				if (folded)
					break;
				const std::string day = row->localTime.substr(0, 10);
				if (!day.empty() && day != dayShown)   // no header for a chat without a readable time
				{
					const std::string label = day == today ? "Today" : day == yesterday ? "Yesterday" : DayLabel(day);
					PushTextRole(theme, TextRole::Caption);
					TextColoredWrapped(muted, "%s", label.c_str());
					PopTextRole();
					dayShown = day;
				}
				tablet(*row);
			}
		}
		if (showArchived)
		{
			bool headerShown = false;
			for (const ConversationRow* row : byAge)
			{
				if (!row->archived || row->id == openId || !Contains(row->title, chatQuery.data()))
					continue;
				if (!headerShown)
				{
					ImGui::Dummy(ImVec2(0.0f, theme.metrics.Space(1)));
					TextColoredWrapped(muted, "Archived");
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

	namespace
	{
		bool FolderStillThere(const std::string& rootPath);   // below: the cached look at a repository's folder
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
				const std::string trailing = std::to_string(row.files) + (row.files == 1 ? " file" : " files") + (row.lastIndexed.empty() ? "" : " · " + ShortDate(row.lastIndexed).substr(0, 10));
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
				SelectRepository(std::string());
			bridge.RemoveRepository(removeId);
		}
		TextDisabledWrapped("Right-click a project to remove it from the list.");
	}

	void GUI_RedSquirrelNavigator::AskForRepository()
	{
		if (HasFolderPicker())
		{
			// The folder opens and indexes at once; its name is the folder's, changeable later.
			if (const std::optional<std::string> picked = PickFolder("Open a repository"))
				bridge.OpenRepository(*picked, "");
			return;
		}
		active = NavigatorSection::Projects;
		wantOpenRepository = true;
	}

	void GUI_RedSquirrelNavigator::DrawOpenRepositoryPopup(const RedSquirrelTheme& theme)
	{
		if (ImGui::BeginPopup("OpenRepository"))
		{
			ImGui::SetNextItemWidth(theme.metrics.Scaled(360.0f));
			ImGui::InputTextWithHint("##path", "Folder, e.g. D:\\Code\\my-project", openPath.data(), openPath.size());
			if (HasFolderPicker())
			{
				ImGui::SameLine();
				if (MotionButton(ICON_FA_FOLDER_OPEN "##browse"))
					if (const std::optional<std::string> picked = PickFolder("Open a repository"))
						std::snprintf(openPath.data(), openPath.size(), "%s", picked->c_str());
				if (ImGui::IsItemHovered())
					ImGui::SetTooltip("Browse for the repository folder");
			}
			ImGui::SetNextItemWidth(theme.metrics.Scaled(360.0f));
			ImGui::InputTextWithHint("##name", "Name (optional)", openName.data(), openName.size());
			ImGui::BeginDisabled(openPath[0] == '\0');
			if (MotionButton(ICON_FA_FOLDER_OPEN "  Open and index"))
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
		if (!row.rootPath.empty() && !FolderStillThere(row.rootPath))
		{
			DrawMissingRepository(theme, row);   // Update would only fail on a folder that is gone: Locate or Remove instead
			return;
		}
		const std::string title = Utf8Fit(row.name, ImGui::GetContentRegionAvail().x * 0.5f, [](const std::string& part) { return (ImGui::CalcTextSize(part.c_str()).x); });
		if (BeginSectionCard(theme, "##current", title.c_str(),
			{ HeaderChip{ std::to_string(row.files) + (row.files == 1 ? " file" : " files"), index.running ? ChipState::Info : ChipState::Ok } }))
		{
			if (index.running)
			{
				ThinProgress(theme, index.Fraction(), index.Describe().c_str());
				ImGui::Spacing();
				ImGui::BeginDisabled(index.stopping);   // asked once: the run ends at its next safe point
				if (SecondaryButton(theme, "Stop"))
					bridge.CancelIndex(repoId);
				ImGui::EndDisabled();
			}
			else
			{
				KeyValue(theme, "Symbols", std::to_string(row.symbols));
				KeyValue(theme, "Indexed", row.lastIndexed.empty() ? "never" : ShortDate(row.lastIndexed));
				GroupSeparator(theme);
				if (SecondaryButton(theme, ICON_FA_ARROWS_ROTATE "  Update"))
					bridge.StartIndex(repoId, false);
				ImGui::SameLine();
				if (SecondaryButton(theme, "Full re-index"))
					bridge.StartIndex(repoId, true);
			}
			if (!index.error.empty())
				TextColoredWrapped(ToVec4(theme.Get(Token::Error)), "%s", index.error.c_str());
		}
		EndSectionCard();
	}

	std::string GUI_RedSquirrelNavigator::WorkspaceFolder() const
	{
		const std::string chosen = RedSquirrelCapabilities::Setting("workspace_folder");
		if (!chosen.empty())
			return chosen;
		// Not chosen: the folder all the repositories' folders share (one repository: two levels above it, so
		// InternalDevTools\RedSquirrel sits beside APACE).
		std::filesystem::path common;
		for (const RepositoryRow& row : repositories)
		{
			const std::filesystem::path parent = std::filesystem::path(row.rootPath).lexically_normal().parent_path();
			if (common.empty())
			{
				common = repositories.size() == 1 ? parent.parent_path() : parent;
				continue;
			}
			std::filesystem::path shared;
			for (auto left = common.begin(), right = parent.begin(); left != common.end() && right != parent.end() && *left == *right; ++left, ++right)
				shared /= *left;
			common = shared;
		}
		return (common.generic_string());
	}

	// Looks at the workspace folder's folders for repositories: that is disk IO on a folder that may hold anything (a run folder
	// with a folder of 100k entries took the window for 20 s), so it runs on UiBackground and the pill fills when it is done.
	// A folder is looked at for at most 300 entries, and one level down for at most 300 as well.
	void GUI_RedSquirrelNavigator::ScanWorkspace()
	{
		const std::string folder = WorkspaceFolder();
		const std::string key = folder + "|" + std::to_string(repositories.size());
		if (key == scannedFor)
			return;
		scannedFor = key;
		const std::uint64_t generation = ++workspaceGeneration;
		const std::vector<RepositoryRow> known = repositories;
		const std::weak_ptr<int> alive = lifetime;
		UiBackground::Instance().Post([this, alive, generation, folder, known]
		{
			std::vector<WorkspaceGroup> found;
			const auto same = [](const std::filesystem::path& left, const std::string& right)
			{
				std::string a = left.lexically_normal().generic_string();
				std::string b = std::filesystem::path(right).lexically_normal().generic_string();
				while (!a.empty() && a.back() == '/') a.pop_back();
				while (!b.empty() && b.back() == '/') b.pop_back();
				return (a.size() == b.size() && std::equal(a.begin(), a.end(), b.begin(),
					[](char x, char y) { return std::tolower(static_cast<unsigned char>(x)) == std::tolower(static_cast<unsigned char>(y)); }));
			};
			std::set<std::string> placed;
			const auto entry = [&](const std::filesystem::path& path)
			{
				WorkspaceRepository repository{ path.filename().string(), path.generic_string(), "" };
				for (const RepositoryRow& row : known)
					if (same(path, row.rootPath))
					{
						repository.id = row.id;
						repository.name = row.name;
						placed.insert(row.id);
					}
				return repository;
			};
			constexpr int kLookedAtMost = 300;
			std::error_code error;
			WorkspaceGroup top;
			std::map<std::string, WorkspaceGroup> groups;
			int looked = 0;
			if (!folder.empty())
				for (const auto& child : std::filesystem::directory_iterator(folder, std::filesystem::directory_options::skip_permission_denied, error))
				{
					if (++looked > kLookedAtMost)
						break;
					if (!child.is_directory(error) || child.path().filename().string().rfind('.', 0) == 0)
						continue;
					if (std::filesystem::exists(child.path() / ".git", error))
					{
						top.repositories.push_back(entry(child.path()));
						continue;
					}
					// One level down: a folder of repositories (InternalDevTools holding RedSquirrel).
					int lookedInside = 0;
					for (const auto& inner : std::filesystem::directory_iterator(child.path(), std::filesystem::directory_options::skip_permission_denied, error))
					{
						if (++lookedInside > kLookedAtMost)
							break;
						if (inner.is_directory(error) && std::filesystem::exists(inner.path() / ".git", error))
						{
							WorkspaceGroup& group = groups[child.path().filename().string()];
							group.name = child.path().filename().string();
							group.repositories.push_back(entry(inner.path()));
						}
					}
				}
			if (!top.repositories.empty())
				found.push_back(std::move(top));
			for (auto& [name, group] : groups)
				found.push_back(std::move(group));
			// Added from somewhere else: still listed, under Elsewhere.
			WorkspaceGroup elsewhere{ "Elsewhere", {} };
			for (const RepositoryRow& row : known)
				if (placed.count(row.id) == 0)
					elsewhere.repositories.push_back({ row.name, row.rootPath, row.id });
			if (!elsewhere.repositories.empty())
				found.push_back(std::move(elsewhere));
			UiBackground::Instance().ToUi([this, alive, generation, found = std::move(found)]() mutable
			{
				if (alive.expired() || generation != workspaceGeneration)
					return;
				workspace = std::move(found);
			});
		});
	}

	Token GUI_RedSquirrelNavigator::RepositoryAccent(const std::string& id) const
	{
		// In the order they were added: the first keeps the app's accent, the next ones a colour each.
		static const Token kAccents[] = { Token::Accent, Token::Info, Token::Success, Token::SynKeyword, Token::Warning, Token::SynString };
		for (std::size_t at = 0; at < repositories.size(); ++at)
			if (repositories[at].id == id)
				return kAccents[at % 6];
		return Token::TextMuted;
	}

	bool GUI_RedSquirrelNavigator::IndexReady() const
	{
		const RepositoryRow* row = CurrentRepository();
		if (row == nullptr || index.running || bridge.IndexSnapshot(repoId).running)
			return false;
		return (row->files > 0 || !row->lastIndexed.empty());
	}


	void GUI_RedSquirrelNavigator::QueueIndexing(const std::string& id)
	{
		updating.insert(id);
		bridge.StartIndex(id, false);   // behind a run of another repository when one runs: RSCore keeps the order
	}

	void GUI_RedSquirrelNavigator::ReadIndexState()
	{
		// The open repository: its phase and count straight from memory, so the bar moves while a run writes for minutes.
		if (!repoId.empty())
		{
			const IndexState state = bridge.IndexSnapshot(repoId);
			const bool wasRunning = index.running;
			if (state.running)
			{
				const std::string& stage = state.progress.stage;
				if (stage != index.stage || !wasRunning)
					index.stageSince = ImGui::GetTime();
				index.running = true;
				index.stopping = state.stopping;
				index.queued = state.queued;
				index.ahead = state.queuePosition;
				index.stage = stage;
				index.done = state.progress.done;
				index.total = state.progress.total;
				if (stage == "parsing")
				{
					index.filesParsed = state.progress.done;
					index.filesTotal = state.progress.total;
				}
				index.error.clear();
			}
			else if (wasRunning)
			{
				index.running = false;
				index.stopping = false;
				index.stage = state.progress.stage;
				index.error = state.lastRun ? state.lastRun->error : std::string();
				if (state.lastRun)
				{
					index.filesParsed = state.lastRun->filesParsed;
					index.filesTotal = state.lastRun->filesTotal;
				}
				bridge.ListRepositories();   // fresh counts
				bridge.GetSolution(repoId);   // "indexed" marks may have changed
				solutionPending = true;
				bridge.ListFiles(repoId, "", 200000);
				listingFiles = true;
				updating.erase(repoId);
			}
		}
		// The others sent to update: once one is done the list gets its fresh counts. A few times a second is plenty.
		if (updating.empty() || ImGui::GetTime() < nextUpdatingCheck)
			return;
		nextUpdatingCheck = ImGui::GetTime() + 0.5;
		bool finished = false;
		for (auto it = updating.begin(); it != updating.end();)
		{
			if (*it != repoId && !bridge.IndexSnapshot(*it).running)
			{
				it = updating.erase(it);
				finished = true;
			}
			else
				++it;
		}
		if (finished)
			bridge.ListRepositories();
	}

	// The workspace pill: the folder, how many repositories; on hover it opens downwards into its folders and their
	// repositories, each with its accent and what can be done with it.
	void GUI_RedSquirrelNavigator::DrawWorkspace(const RedSquirrelTheme& theme)
	{
		ScanWorkspace();
		ImGui::PushID("##workspace");
		const std::string folder = WorkspaceFolder();
		const std::filesystem::path folderPath(folder);
		const std::string folderName = folder.empty() ? std::string("Workspace") : folderPath.filename().empty() ? folder : folderPath.filename().string();
		int found = 0;
		int added = 0;
		for (const WorkspaceGroup& group : workspace)
			for (const WorkspaceRepository& repository : group.repositories)
			{
				++found;
				added += repository.id.empty() ? 0 : 1;
			}
		const float width = ImGui::GetContentRegionAvail().x;
		const float height = ImGui::GetFrameHeight();
		const ImVec2 min = ImGui::GetCursorScreenPos();
		// While a control inside is held (the switch, a button) ImGui calls no window hovered; the panel must stay
		// open through the click, or it starts closing on the press and the release lands outside the shrunk panel.
		const bool overLast = ImGui::IsMouseHoveringRect(workspaceMin, workspaceMax) &&
			ImGui::IsWindowHovered(ImGuiHoveredFlags_ChildWindows | ImGuiHoveredFlags_AllowWhenBlockedByActiveItem);
		// The popups open inside the panel's child window, so their ids are the child's: it records them below.
		const bool keepOpen = overLast || workspacePopupOpen;
		workspaceOpen += (keepOpen ? 1.0f : -1.0f) * ImGui::GetIO().DeltaTime * 7.0f;
		workspaceOpen = std::clamp(workspaceOpen, 0.0f, 1.0f);
		ImDrawList* drawList = ImGui::GetWindowDrawList();
		ImGui::InvisibleButton("##pill", ImVec2(width, height));
		PillStyle pill = TintedPill(theme, Token::Accent, 0.06f + 0.06f * workspaceOpen);
		pill.surface = Token::Surface1;
		pill.outline = !theme.Crisp();   // crisp: the tint alone marks it
		DrawPillShape(drawList, theme, min, ImVec2(min.x + width, min.y + height), pill, false);
		const float textY = min.y + (height - ImGui::GetTextLineHeight()) * 0.5f;
		const float padding = theme.metrics.Scaled(12.0f);
		const std::string label = std::string(workspaceOpen > 0.5f ? ICON_FA_FOLDER_OPEN : ICON_FA_FOLDER) + "  " + folderName;
		const std::string count = std::to_string(added) + " of " + std::to_string(found) + " added  " + (workspaceOpen > 0.5f ? ICON_FA_CHEVRON_UP : ICON_FA_CHEVRON_DOWN);
		const float countWidth = ImGui::CalcTextSize(count.c_str()).x;
		DrawLoggedText(drawList, ImVec2(min.x + width - padding - countWidth, textY), ToU32(theme.Get(Token::TextMuted)), count.c_str());
		FittedStyle quiet;
		quiet.tooltip = false;   // the pill has its own tooltip: the folder's path
		DrawFittedText(drawList, ImVec2(min.x + padding, textY), ImVec2(min.x + width - padding - countWidth - theme.metrics.Scaled(8.0f), min.y + height), label,
			ToU32(theme.Get(Token::Text)), quiet);
		if (ImGui::IsItemHovered() && workspaceOpen < 0.1f)
			ImGui::SetTooltip("%s", folder.empty() ? "Open a repository to set the workspace" : folder.c_str());

		ImVec2 max(min.x + width, min.y + height);
		if (workspaceOpen > 0.01f)
		{
			// The panel, as tall as its rows times how open it is: it slides out of the pill.
			const float rowHeight = ImGui::GetFrameHeight() + theme.metrics.Scaled(4.0f);
			int rows = 3;
			for (const WorkspaceGroup& group : workspace)
				rows += static_cast<int>(group.repositories.size()) + (group.name.empty() ? 0 : 1);
			const float full = (std::min)(rowHeight * static_cast<float>(rows) + theme.metrics.Scaled(16.0f), theme.metrics.Scaled(420.0f));
			ImGui::PushStyleVar(ImGuiStyleVar_ChildRounding, theme.metrics.Scaled(theme.metrics.radiusMedium));
			ImGui::PushStyleColor(ImGuiCol_ChildBg, ToVec4(Mix(theme.Get(Token::Surface1), theme.Get(Token::Accent), 0.04f)));
			if (ImGui::BeginChild("##panel", ImVec2(width, full * workspaceOpen), ImGuiChildFlags_None, ImGuiWindowFlags_NoScrollbar))
			{
				ImGui::Dummy(ImVec2(0.0f, theme.metrics.Scaled(2.0f)));
				ImGui::Indent(theme.metrics.Scaled(8.0f));
				// The repositories scroll on their own, so the foot (Open a folder, Workspace) stays in view however many there are.
				const float footHeight = ImGui::GetFrameHeightWithSpacing() * 2.0f + theme.metrics.Scaled(6.0f);
				// From the panel's full height, not the sliding one, so the foot does not move while the panel opens.
				const float listHeight = full - footHeight - theme.metrics.Scaled(8.0f) - ImGui::GetStyle().ItemSpacing.y * 2.0f;
				if (ImGui::BeginChild("##repositoryList", ImVec2(0.0f, (std::max)(ImGui::GetFrameHeight(), listHeight)),
						ImGuiChildFlags_None, ImGuiWindowFlags_NoBackground))
				{
					for (const WorkspaceGroup& group : workspace)
					{
						ImGui::PushID(group.name.c_str());
						if (!group.name.empty())
						{
							ImGui::AlignTextToFramePadding();
							ImGui::TextDisabled("%s  %s", ICON_FA_FOLDER, group.name.c_str());
						}
						for (const WorkspaceRepository& repository : group.repositories)
						{
							ImGui::PushID(repository.path.c_str());
							const float indent = group.name.empty() ? 0.0f : theme.metrics.Scaled(14.0f);
							ImGui::SetCursorPosX(ImGui::GetCursorPosX() + indent);
							const ImVec2 rowMin = ImGui::GetCursorScreenPos();
							const float rowWidth = ImGui::GetContentRegionAvail().x - theme.metrics.Scaled(8.0f);
							const bool loaded = !repository.id.empty() && repository.id == repoId;
							const Token accent = repository.id.empty() ? Token::TextMuted : RepositoryAccent(repository.id);
							if (ImGui::InvisibleButton("##row", ImVec2(rowWidth, rowHeight - theme.metrics.Scaled(4.0f))) && !repository.id.empty() && !loaded)
								SelectRepository(repository.id);
							const bool rowHovered = ImGui::IsItemHovered();
							const ImVec2 rowMax = ImGui::GetItemRectMax();
							const float rowPill = (rowMax.y - rowMin.y);
							ImDrawList* rowList = ImGui::GetWindowDrawList();
							if (loaded || rowHovered)
								rowList->AddRectFilled(rowMin, rowMax, ToU32(Mix(theme.Get(Token::Surface2), theme.Get(accent), loaded ? 0.22f : 0.10f)), rowPill * 0.5f);
							rowList->AddCircleFilled(ImVec2(rowMin.x + rowPill * 0.5f, rowMin.y + rowPill * 0.5f), rowPill * 0.18f,
								ToU32(theme.Get(repository.id.empty() ? Token::Border : accent)));
							const float labelY = rowMin.y + (rowPill - ImGui::GetTextLineHeight()) * 0.5f;
							{
								FittedStyle quiet;
								quiet.tooltip = false;   // the row's tooltip is the path
								DrawFittedText(rowList, ImVec2(rowMin.x + rowPill, labelY), ImVec2(rowMax.x - rowPill * 0.5f, rowMax.y), repository.name,
									ToU32(theme.Get(repository.id.empty() ? Token::TextMuted : Token::Text)), quiet);
							}
							if (ImGui::IsItemHovered())
								ImGui::SetTooltip("%s", repository.path.c_str());
							// At the right: what can be done, shown on the row under the mouse (and on the loaded one).
							const RepositoryRow* row = nullptr;
							for (const RepositoryRow& known : repositories)
								if (known.id == repository.id)
									row = &known;
							// The row's actions sit inside its right end: chips one chip high, centred on the row, a grid step in.
							const float chip = ChipHeight(theme);
							const float chipGap = GridUnit(theme);
							ImGui::SetCursorScreenPos(ImVec2(rowMax.x - chip * 2.0f - chipGap * 2.0f, rowMin.y + (rowPill - chip) * 0.5f));
							if (repository.id.empty())
							{
								if (rowHovered || ImGui::IsMouseHoveringRect(rowMin, rowMax))
								{
									ImGui::SetCursorScreenPos(ImVec2(rowMax.x - ImGui::CalcTextSize(ICON_FA_PLUS "  Add").x - theme.metrics.Scaled(20.0f), ImGui::GetCursorScreenPos().y));
									if (ChipButton(theme, ICON_FA_PLUS "  Add"))
										bridge.OpenRepository(repository.path, repository.name);
								}
							}
							else if (ImGui::IsMouseHoveringRect(rowMin, rowMax) || loaded)
							{
								const bool folderGone = row != nullptr && !row->rootPath.empty() && !FolderStillThere(row->rootPath);
								ImGui::BeginDisabled(folderGone);   // an update of a folder that is gone could only fail
								if (ChipButton(theme, ICON_FA_ARROWS_ROTATE, chip))
									QueueIndexing(repository.id);
								ImGui::EndDisabled();
								if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
									ImGui::SetTooltip("%s", folderGone ? "Its folder is not there: open it, then Locate or Remove it"
										: ("Update its index" + (row != nullptr && !row->lastIndexed.empty() ? " (last " + ShortDate(row->lastIndexed) + ")" : std::string())).c_str());
								ImGui::SameLine(0.0f, chipGap);
								if (ChipButton(theme, ICON_FA_XMARK, chip))
								{
									if (repository.id == repoId)
										SelectRepository(std::string());
									bridge.RemoveRepository(repository.id);
								}
								if (ImGui::IsItemHovered())
									ImGui::SetTooltip("Remove from the list: forgets it and its index here, the folder is not touched");
							}
							else if (row != nullptr)
							{
								const std::string files = !row->rootPath.empty() && !FolderStillThere(row->rootPath) ? std::string("folder not found")
									: std::to_string(row->files) + (row->files == 1 ? " file" : " files");
								ImGui::SetCursorScreenPos(ImVec2(rowMax.x - ImGui::CalcTextSize(files.c_str()).x - theme.metrics.Scaled(10.0f), labelY));
								ImGui::TextDisabled("%s", files.c_str());
							}
							ImGui::SetCursorScreenPos(ImVec2(rowMin.x - indent, rowMax.y + theme.metrics.Scaled(4.0f)));
							ImGui::Dummy(ImVec2(0.0f, 0.0f));
							ImGui::PopID();
						}
						ImGui::PopID();
					}
				}
				ImGui::EndChild();
				// The foot: another folder, the workspace folder itself, and updating them all at start.
				// Side by side when both labels fit, else one under the other at full width: the words are never cut.
				const float footWidth = ImGui::GetContentRegionAvail().x - theme.metrics.Scaled(8.0f);
				const float framePadding = ImGui::GetStyle().FramePadding.x * 2.0f;
				const float naturalWidth = ImGui::CalcTextSize(ICON_FA_PLUS "  Open a folder...").x + ImGui::CalcTextSize(ICON_FA_PEN "  Workspace").x
					+ framePadding * 2.0f + ImGui::GetStyle().ItemSpacing.x;
				const bool stacked = naturalWidth > footWidth;
				const std::vector<float> foot = stacked ? std::vector<float>{ footWidth, footWidth }
					: RowWidths(theme, { ICON_FA_PLUS "  Open a folder...", ICON_FA_PEN "  Workspace" }, footWidth);
				const float footX = ImGui::GetCursorScreenPos().x;
				if (MotionButton((FitToWidth(ICON_FA_PLUS "  Open a folder...", foot[0] - framePadding) + "##openFolder").c_str(), ImVec2(foot[0], 0.0f)))
				{
					if (HasFolderPicker())
						AskForRepository();
					else
						wantOpenRepository = true;   // opened below, outside the panel: the panel may close and the folder field must not go with it
				}
				if (!stacked)
					ImGui::SameLine();
				if (MotionButton((FitToWidth(ICON_FA_PEN "  Workspace", foot[1] - framePadding) + "##workspaceFolderButton").c_str(), ImVec2(foot[1], 0.0f)))
				{
					std::snprintf(workspaceInput.data(), workspaceInput.size(), "%s", folder.c_str());
					ImGui::OpenPopup("##workspaceFolder");
				}
				bool atStart = RedSquirrelCapabilities::Setting("index_at_start") == "on";
				// In line with the buttons above it, inside the panel's padding.
				ImGui::SetCursorScreenPos(ImVec2(footX, ImGui::GetCursorScreenPos().y));
				if (Switch(theme, "##atStart", &atStart))
					RedSquirrelCapabilities::SetSetting("index_at_start", atStart ? "on" : "off");
				ImGui::SameLine();
				ImGui::AlignTextToFramePadding();
				ImGui::TextUnformatted("Update all at start");
				if (ImGui::IsItemHovered())
					ImGui::SetTooltip("At every start the added repositories update their index, one after another, in the background.");
				if (ImGui::BeginPopup("##workspaceFolder"))
				{
					ImGui::SetNextItemWidth(theme.metrics.Scaled(340.0f));
					ImGui::InputTextWithHint("##folder", "The folder that holds your repositories, e.g. D:\\0_Code", workspaceInput.data(), workspaceInput.size());
					if (MotionButton("Use this folder"))
					{
						RedSquirrelCapabilities::SetSetting("workspace_folder", workspaceInput.data());
						scannedFor.clear();
						ImGui::CloseCurrentPopup();
					}
					ImGui::EndPopup();
				}
				workspacePopupOpen = ImGui::IsPopupOpen("##workspaceFolder");
				ImGui::Unindent(theme.metrics.Scaled(8.0f));
			}
			else
				workspacePopupOpen = false;
			ImGui::EndChild();
			ImGui::PopStyleColor();
			ImGui::PopStyleVar();
			max = ImGui::GetItemRectMax();
		}
		workspaceMin = min;
		workspaceMax = max;
		ImGui::PopID();
		// The folder field belongs to the window, not to the sliding panel; the panel stays out while it is open.
		if (std::exchange(wantOpenRepository, false))
			ImGui::OpenPopup("OpenRepository");
		DrawOpenRepositoryPopup(theme);
		workspacePopupOpen = workspacePopupOpen || ImGui::IsPopupOpen("OpenRepository");
	}

	// The loaded repository: a smaller pill in its accent. While its index runs the squirrel works in it with the
	// progress; otherwise hovering it opens what its index holds and Update / Full re-index.
	namespace
	{
		// What was last seen of a repository's folder (UI thread only). A folder not looked at yet counts as there.
		struct FolderLook
		{
			double askedAt = -100.0;   // ImGui time of the last question
			bool there = true;
			bool asking = false;       // a question is on the background worker
		};

		std::map<std::string, FolderLook>& FolderLooks()
		{
			static std::map<std::string, FolderLook> looks;
			return looks;
		}

		// Whether a repository's folder is still there (a renamed or moved copy, a disconnected drive). The answer shown is the
		// last one that came back; it is asked again every two seconds on the background worker, because a disconnected network
		// drive can make is_directory wait for a long time and the UI thread must not.
		bool FolderStillThere(const std::string& rootPath)
		{
			FolderLook& look = FolderLooks()[rootPath];
			const double now = ImGui::GetTime();
			if (!look.asking && now - look.askedAt > 2.0)
			{
				look.asking = true;
				look.askedAt = now;
				UiBackground::Instance().Post([rootPath]
				{
					std::error_code error;
					const bool there = std::filesystem::is_directory(FromUtf8(rootPath), error);
					UiBackground::Instance().ToUi([rootPath, there]
					{
						FolderLook& answered = FolderLooks()[rootPath];
						answered.there = there;
						answered.asking = false;
					});
				});
			}
			return look.there;
		}
	}

	void GUI_RedSquirrelNavigator::DrawMissingRepository(const RedSquirrelTheme& theme, const RepositoryRow& row)
	{
		// One clear card instead of errors in every panel: where it was, and the two ways on.
		if (BeginSectionCard(theme, "##missing", "Folder not found", { HeaderChip{ "Missing", ChipState::Bad } }))
		{
			KeyValue(theme, "Project", row.name);
			ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + ImGui::GetContentRegionAvail().x - theme.metrics.Scaled(12.0f));
			ImGui::TextDisabled("%s was renamed, moved or is on a drive that is not connected.", row.rootPath.c_str());
			ImGui::PopTextWrapPos();
			GroupSeparator(theme);
			if (SecondaryButton(theme, ICON_FA_FOLDER_OPEN "  Locate..."))
			{
				if (HasFolderPicker())
				{
					if (const std::optional<std::string> picked = PickFolder("Where is " + row.name + " now?"))
					{
						const std::string oldId = row.id;
						bridge.OpenRepository(*picked, row.name);
						if (*picked != row.rootPath)   // the same folder again (it came back): opening it is all there is to do
						{
							if (repoId == oldId)
								SelectRepository(std::string());
							bridge.RemoveRepository(oldId);
						}
					}
				}
				else
					AskForRepository();
			}
			if (ImGui::IsItemHovered())
				ImGui::SetTooltip("Pick its new folder: it opens and indexes there, and this entry goes.");
			ImGui::SameLine();
			if (SecondaryButton(theme, ICON_FA_TRASH_CAN "  Remove from the list"))
			{
				const std::string oldId = row.id;
				if (repoId == oldId)
					SelectRepository(std::string());
				bridge.RemoveRepository(oldId);
			}
		}
		EndSectionCard();
	}

	void GUI_RedSquirrelNavigator::DrawLoadedRepository(const RedSquirrelTheme& theme, const RepositoryRow& row)
	{
		if (!row.rootPath.empty() && !FolderStillThere(row.rootPath))
		{
			DrawMissingRepository(theme, row);
			return;
		}
		ImGui::PushID("##loaded");
		const Token accent = RepositoryAccent(row.id);
		const bool overLast = ImGui::IsMouseHoveringRect(loadedMin, loadedMax) && ImGui::IsWindowHovered(ImGuiHoveredFlags_ChildWindows);
		loadedOpen = std::clamp(loadedOpen + ((overLast || index.running) ? 1.0f : -1.0f) * ImGui::GetIO().DeltaTime * 7.0f, 0.0f, 1.0f);
		const float inset = theme.metrics.Scaled(12.0f);
		const float width = ImGui::GetContentRegionAvail().x - inset;
		ImGui::SetCursorPosX(ImGui::GetCursorPosX() + inset);
		const ImVec2 min = ImGui::GetCursorScreenPos();
		const float line = ImGui::GetTextLineHeight();
		const float closed = ImGui::GetFrameHeight();
		// Open: a line of words (the progress or what the index holds) with its bar or buttons under it, and padding.
		const float open = closed + line + ImGui::GetStyle().ItemSpacing.y + ImGui::GetFrameHeight() + theme.metrics.Scaled(12.0f);
		const float height = closed + (open - closed) * loadedOpen;
		const ImVec2 max(min.x + width, min.y + height);
		ImDrawList* drawList = ImGui::GetWindowDrawList();
		PillStyle pill = TintedPill(theme, accent, 0.14f);
		pill.surface = Token::Surface1;
		pill.outline = !theme.Crisp();   // crisp: the tint alone marks it
		DrawPillShape(drawList, theme, min, max, pill, false, closed * 0.5f);   // keeps its closed roundness while it opens
		// A thread from the workspace pill down to this one: the loaded repository hangs from it.
		drawList->AddLine(ImVec2(min.x - inset * 0.5f, min.y - theme.metrics.Space(1) - theme.metrics.Scaled(2.0f)), ImVec2(min.x - inset * 0.5f, min.y + closed * 0.5f),
			ToU32(theme.Get(Token::Border)), 1.5f);
		drawList->AddLine(ImVec2(min.x - inset * 0.5f, min.y + closed * 0.5f), ImVec2(min.x, min.y + closed * 0.5f), ToU32(theme.Get(Token::Border)), 1.5f);
		const float padding = theme.metrics.Scaled(10.0f);
		float x = min.x + padding;
		if (index.running)
		{
			// The squirrel at work instead of a loading screen.
			GUI_RedSquirrelMascot::DrawHead(drawList, ImVec2(x - theme.metrics.Scaled(2.0f), min.y + (closed - line * 1.3f) * 0.5f), line * 1.3f, MascotHead::Working,
				theme, ImGui::GetTime());
			x += line * 1.5f;
		}
		else
		{
			drawList->AddCircleFilled(ImVec2(x + line * 0.3f, min.y + closed * 0.5f), line * 0.28f, ToU32(theme.Get(accent)));
			x += line * 0.9f;
		}
		// The name on the left, the state on the right: the state takes at most half the row, the name what is left,
		// each cut with an ellipsis, so the two never run into each other.
		{
			const std::string state = index.running ? index.Describe() : std::to_string(row.files) + (row.files == 1 ? " file" : " files");
			const float textY = min.y + (closed - line) * 0.5f;
			const float right = max.x - padding;
			const float stateWidth = (std::min)(ImGui::CalcTextSize(state.c_str()).x, (right - x) * 0.5f);
			FittedStyle quiet;
			quiet.tooltip = false;   // the row's tooltip is the root path
			quiet.align = TextAlign::Right;
			DrawFittedText(drawList, ImVec2(right - stateWidth, textY), ImVec2(right, min.y + closed), state, ToU32(theme.Get(Token::TextMuted)), quiet);
			quiet.align = TextAlign::Left;
			DrawFittedText(drawList, ImVec2(x, textY), ImVec2((std::max)(x, right - stateWidth - theme.metrics.Scaled(8.0f)), min.y + closed), row.name,
				ToU32(theme.Get(Token::Text)), quiet);
		}
		ImGui::Dummy(ImVec2(width, height));
		if (ImGui::IsItemHovered() && loadedOpen < 0.1f)
			ImGui::SetTooltip("%s", row.rootPath.c_str());
		if (loadedOpen > 0.6f)
		{
			// Inside, once open: the progress or what the index holds, then the buttons.
			const ImVec2 after = ImGui::GetCursorScreenPos();
			ImGui::SetCursorScreenPos(ImVec2(min.x + padding, min.y + closed));
			ImGui::PushClipRect(min, max, true);
			ImGui::BeginGroup();
			ImGui::PushItemWidth(width - padding * 2.0f);
			if (index.running)
			{
				// What it is doing (cut to the room left of Stop), Stop at the right edge, the progress line under both.
				const float inner = width - padding * 2.0f;
				const float stopWidth = ImGui::CalcTextSize(ICON_FA_STOP "  Stop").x + ImGui::GetStyle().FramePadding.x * 2.0f + theme.metrics.Scaled(8.0f);
				const std::string doing = index.stage == "parsing" ? std::to_string(index.filesParsed) + " of " + std::to_string(index.filesTotal) + " files"
					: index.Describe();
				const ImVec4 muted = ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled);
				ImGui::AlignTextToFramePadding();
				FittedText(doing, inner - stopWidth - theme.metrics.Space(2), &muted);
				ImGui::SetCursorScreenPos(ImVec2(min.x + padding + inner - stopWidth, ImGui::GetItemRectMin().y - ImGui::GetStyle().FramePadding.y));
				ImGui::BeginDisabled(index.stopping);   // asked once: the run ends at its next safe point
				if (ChipButton(theme, ICON_FA_STOP "  Stop", stopWidth))
					bridge.CancelIndex(repoId);
				ImGui::EndDisabled();
				const float barY = ImGui::GetItemRectMax().y + ImGui::GetStyle().ItemSpacing.y;
				const float barHeight = theme.metrics.Scaled(3.0f);
				const float fraction = std::clamp(index.Fraction(), 0.0f, 1.0f);
				drawList->AddRectFilled(ImVec2(min.x + padding, barY), ImVec2(min.x + padding + inner, barY + barHeight), ToU32(theme.Get(Token::Surface2)), barHeight);
				if (fraction > 0.0f)
					drawList->AddRectFilled(ImVec2(min.x + padding, barY), ImVec2(min.x + padding + inner * fraction, barY + barHeight), ToU32(theme.Get(accent)), barHeight);
				ImGui::Dummy(ImVec2(inner, barHeight));
			}
			else
			{
				{
					const ImVec4 muted = ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled);
					FittedText(std::to_string(row.symbols) + " symbols \xC2\xB7 indexed " + (row.lastIndexed.empty() ? std::string("never") : ShortDate(row.lastIndexed)),
						width - padding * 2.0f, &muted);
				}
				// The two buttons fill the pill's inside, edge to edge.
				const std::vector<float> buttons = RowWidths(theme, { ICON_FA_ARROWS_ROTATE "  Update", "Full re-index" }, width - padding * 2.0f);
				if (ChipButton(theme, ICON_FA_ARROWS_ROTATE "  Update", buttons[0]))
					bridge.StartIndex(repoId, false);
				ImGui::SameLine();
				if (ChipButton(theme, "Full re-index", buttons[1]))
					bridge.StartIndex(repoId, true);
			}
			ImGui::PopItemWidth();
			ImGui::EndGroup();
			ImGui::PopClipRect();
			ImGui::SetCursorScreenPos(after);
			ImGui::Dummy(ImVec2(0.0f, 0.0f));
		}
		if (!index.error.empty())
			TextColoredWrapped(ToVec4(theme.Get(Token::Error)), "%s", index.error.c_str());
		loadedMin = min;
		loadedMax = max;
		ImGui::PopID();
	}

	// Files: which project (a picker, so the list of projects never pushes the tree down), its card, then its files.
	void GUI_RedSquirrelNavigator::DrawFiles(const RedSquirrelTheme& theme)
	{
		const RepositoryRow* current = CurrentRepository();
		if (placeMode == 2 && current != nullptr && RedSquirrelCapabilities::ChatPanel())
		{
			// Ask: the chats alone; the repository and branch are in the header, and picked in Code or Home.
			DrawChats(theme);
			return;
		}
		DrawWorkspace(theme);
		if (current != nullptr)
		{
			ImGui::Dummy(ImVec2(0.0f, theme.metrics.Space(1)));
			DrawLoadedRepository(theme, *current);
			// A folder that is gone shows its card (Locate or Remove) and no branch or tree of what was there.
			const bool folderMissing = !current->rootPath.empty() && !FolderStillThere(current->rootPath);
			// The branch, its counts and fetch; a click lists the branches, and picking one reviews it in the PR panel.
			const std::string picked = folderMissing ? std::string() : DrawBranchChip(theme, bridge.Git());
			if (!picked.empty() && reviewBranch)
				reviewBranch(picked);
			ImGui::Dummy(ImVec2(0.0f, theme.metrics.Space(1)));
			// Below the repository: its solution, or the chats about it. The chats and how they are kept change what
			// the other panels show, so they sit here beside the code rather than in a tab of their own.
			if (placeMode != 0)
				chatsBelow = placeMode == 2 && RedSquirrelCapabilities::ChatPanel();   // the place decides: Code the tree, Ask the chats
			else if (RedSquirrelCapabilities::ChatPanel())
			{
				static const char* const kBelow[] = { ICON_FA_CUBES "  Solution", ICON_FA_COMMENTS "  Chats" };
				int below = chatsBelow ? 1 : 0;
				if (SegmentedControl(theme, "##below", kBelow, 2, &below, ImGui::GetContentRegionAvail().x))
					chatsBelow = below == 1;
			}
			else
				chatsBelow = false;
			if (chatsBelow)
				DrawChats(theme);
			else if (!folderMissing)
				DrawExplorer(theme);
		}
		else
			EmptyState(theme, ICON_FA_FOLDER_OPEN, "Pick a project above, or open a folder.");
	}

	// The foot of the side bar: the Atlas, the flows and the settings, always one click away.
	void GUI_RedSquirrelNavigator::DrawFoot(const RedSquirrelTheme& theme)
	{
		ImGui::Separator();
		if (NavRow(theme, "##footAtlas", ICON_FA_MAP, "Atlas") && openAtlas)
			openAtlas();
		if (RedSquirrelCapabilities::Flows() && NavRow(theme, "##footFlows", ICON_FA_DIAGRAM_PROJECT, "Playbooks") && openFlows)
			openFlows();
		if (NavRow(theme, "##footSettings", ICON_FA_GEAR, "Settings") && openSettings)
			openSettings();
	}

	void GUI_RedSquirrelNavigator::DrawExplorerRow(const RedSquirrelTheme& theme, const ExplorerNode& node, int depth, bool forceOpen)
	{
		const float step = theme.metrics.Scaled(10.0f);
		const float indent = step * static_cast<float>(depth);
		// A faint guide per level under each open folder, so deep rows show where they hang instead of a blank margin.
		const auto drawGuides = [&theme, step, depth]()
		{
			const ImVec2 rowMin = ImGui::GetItemRectMin();
			const ImVec2 rowMax = ImGui::GetItemRectMax();
			ImDrawList* drawList = ImGui::GetWindowDrawList();
			const ImU32 colour = ToU32(Mix(theme.Get(Token::Surface1), theme.Get(Token::Border), 0.7f));
			for (int level = 0; level < depth; ++level)
			{
				const float x = std::floor(rowMin.x + theme.metrics.Space(2) + step * static_cast<float>(level) + ImGui::GetFontSize() * 0.35f);
				drawList->AddLine(ImVec2(x, rowMin.y), ImVec2(x, rowMax.y), colour);
			}
		};
		ImGui::PushID(node.id.c_str());
		if (node.kind == ExplorerNodeKind::File)
		{
			const bool selected = node.relPath == selectedPath;
			const FileKind kind = DetectFileKind(node.label);   // by name, as VS Code does: the icon and its colour
			if (NavRow(theme, "##file", FileKindIcon(kind.id), node.label.c_str(), node.indexed ? nullptr : "not indexed", selected, indent + ImGui::GetFontSize(),
				!node.indexed, FileKindTone(kind.id)))
			{
				selectedPath = node.relPath;
				code.Open(node.relPath);
			}
			drawGuides();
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
				{
					const FeatureState pinToChat = RedSquirrelCapabilities::Check(Feature::Chat);
					if (ImGui::MenuItem(ICON_FA_THUMBTACK "  Pin to chat", nullptr, false, pinToChat.allowed) && pinToChat.allowed)
						chat.PinFile(node.relPath);
					if (!pinToChat.allowed && ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
						ImGui::SetTooltip("%s", pinToChat.reason);
				}
				if (ImGui::MenuItem(ICON_FA_COPY "  Copy path"))
					ImGui::SetClipboardText(node.relPath.c_str());
				ImGui::EndPopup();
			}
			ImGui::PopID();
			return;
		}
		const bool open = forceOpen || expanded.count(node.id) > 0;
		const std::string icon = std::string(open ? ICON_FA_CHEVRON_DOWN : ICON_FA_CHEVRON_RIGHT) + "  " + IconFor(node.kind, open);
		const std::string count = node.kind == ExplorerNodeKind::Project ? std::to_string(node.fileCount) : std::string();
		if (NavRow(theme, "##group", icon.c_str(), node.label.c_str(), count.c_str(), false, indent))
		{
			if (open)
				expanded.erase(node.id);
			else
				expanded.insert(node.id);
			visibleRowsValid = false;
		}
		drawGuides();
		ImGui::PopID();
	}

	// The rows on show in order: every node, then the children of the open ones. Pointers only, so even a folder with
	// 100k files costs one pass; the draw below paints just the rows in view.
	void GUI_RedSquirrelNavigator::CollectVisibleRows(const ExplorerNode& node, int depth, bool forceOpen, std::vector<VisibleRow>& rows) const
	{
		rows.push_back({ &node, depth });
		if (node.kind == ExplorerNodeKind::File || !(forceOpen || expanded.count(node.id) > 0))
			return;
		for (const ExplorerNode& child : node.children)
			CollectVisibleRows(child, depth + 1, forceOpen, rows);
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
		if (revealPending && !explorerTree->children.empty())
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
			if (find(*explorerTree))
			{
				expanded.insert(above.begin(), above.end());
				visibleRowsValid = false;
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
			FilterExplorer();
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
			if (explorerShown->children.empty())
				TextColoredWrapped(ToVec4(theme.Get(Token::TextMuted)), "%s", ExplorerLoading() ? "Listing files..." : searching ? "No file matches." :
					folderView ? "No files indexed yet." : "No Visual Studio solution found. Try Folders.");
			if (!visibleRowsValid || visibleRowsSearching != searching)
			{
				visibleRows.clear();
				for (const ExplorerNode& child : explorerShown->children)
					CollectVisibleRows(child, 0, searching, visibleRows);
				visibleRowsValid = true;
				visibleRowsSearching = searching;
			}
			ImGuiListClipper clipper;
			clipper.Begin(static_cast<int>(visibleRows.size()));
			if (scrollToSelected)
			{
				// The row to scroll to must be drawn even when it is out of view.
				for (size_t rowIndex = 0; rowIndex < visibleRows.size(); ++rowIndex)
					if (visibleRows[rowIndex].node->kind == ExplorerNodeKind::File && visibleRows[rowIndex].node->relPath == selectedPath)
						clipper.IncludeItemByIndex(static_cast<int>(rowIndex));
			}
			while (clipper.Step())
				for (int rowIndex = clipper.DisplayStart; rowIndex < clipper.DisplayEnd; ++rowIndex)
					DrawExplorerRow(theme, *visibleRows[static_cast<size_t>(rowIndex)].node, visibleRows[static_cast<size_t>(rowIndex)].depth, searching);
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

	float IndexStatusView::Fraction() const
	{
		if (stage == "parsing" || stage.empty())
			return (filesTotal > 0 ? static_cast<float>(filesParsed) / static_cast<float>(filesTotal) : 0.0f);
		if ((stage == "resolving" || stage == "graph") && total > 0)
			return (static_cast<float>(done) / static_cast<float>(total));
		return -1.0f;
	}

	std::string IndexStatusView::Describe() const
	{
		const int seconds = static_cast<int>(ImGui::GetTime() - stageSince);
		const std::string since = stageSince >= 0.0 && seconds >= 2
			? "  ·  " + (seconds >= 60 ? std::to_string(seconds / 60) + " min " : std::string()) + std::to_string(seconds % 60) + " s" : std::string();
		if (stopping)
			return "Stopping...";   // asked; the run ends at its next safe point
		if (stage == "documents")
			return ("Reading documents" + since);
		const std::string count = total > 0 ? " " + std::to_string(done) + " of " + std::to_string(total) + " files" : std::string();
		if (stage == "resolving")
			return ("Linking calls" + count + since);
		if (stage == "graph")
			return ("Saving the links" + count + since);
		if (stage == "completed")
			return ("Saving" + since);
		if (stage == "queued")
			return (queued ? "Queued (" + std::to_string(ahead) + " ahead)" : std::string("Waiting for a free worker"));
		if (stage == "scanning")
			return "Looking for files";
		if (stage == "parsing")
			return "Parsing " + std::to_string(filesParsed) + " of " + std::to_string(filesTotal) + " files";
		return "Indexing";
	}

	void GUI_RedSquirrelNavigator::Draw(const RedSquirrelTheme& theme)
	{
		ReadIndexState();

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

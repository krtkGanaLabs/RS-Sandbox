#include "GUI_RedSquirrelFlowLibrary.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <cstdlib>
#include <ctime>
#include <set>
#include <utility>

#include "GUI_RedSquirrelBlocks.h"
#include "GUI_RedSquirrelThemeRuntime.h"
#include "GUI_RedSquirrelWidgets.h"
#include "IconsFontAwesome7.h"
#include "RedSquirrelCapabilities.h"
#include "GUI_RedSquirrelGreyed.h"
#include "RedSquirrelColor.h"
#include "RedSquirrelUserData.h"
#include "RedSquirrelUtf8.h"
#include "imgui.h"

namespace redsquirrel
{
	namespace
	{
		// The sections in the order a tester meets them; the flow pack's own sections fold into one. The session's flows
		// come after them: the built-in ones, then the person's and the team's own.
		const std::array<const char*, 8> kShownSections = { "PR", "Ask & Atlas", "Tests", "Code analysis", "Process", "Flow pack", "Built in", "Mine & Team" };

		std::string Lower(std::string text)
		{
			std::transform(text.begin(), text.end(), text.begin(), [](unsigned char letter) { return static_cast<char>(std::tolower(letter)); });
			return text;
		}

		int ResizeString(ImGuiInputTextCallbackData* data)
		{
			if (data->EventFlag == ImGuiInputTextFlags_CallbackResize)
			{
				auto* text = static_cast<std::string*>(data->UserData);
				text->resize(static_cast<std::size_t>(data->BufTextLen));
				data->Buf = text->data();
			}
			return 0;
		}

		bool InputHint(const char* id, const char* hint, std::string& text)
		{
			return ImGui::InputTextWithHint(id, hint, text.data(), text.capacity() + 1, ImGuiInputTextFlags_CallbackResize, ResizeString, &text);
		}

		std::string Fit(const std::string& text, float room)
		{
			return Utf8Fit(text, room, [](const std::string& part) { return (ImGui::CalcTextSize(part.c_str()).x); });
		}

		std::string LocalNow()
		{
			const std::time_t now = std::time(nullptr);
			std::tm local{};
#ifdef _WIN32
			localtime_s(&local, &now);
#else
			localtime_r(&now, &local);
#endif
			char text[32] = {};
			std::strftime(text, sizeof(text), "%Y-%m-%d %H:%M", &local);
			return text;
		}

		// "14:02" for today, else "2026-11-03".
		std::string ShortTime(const std::string& at)
		{
			const std::string today = LocalNow().substr(0, 10);
			return (at.size() >= 16 && at.compare(0, 10, today) == 0 ? at.substr(11, 5) : at.substr(0, 10));
		}

		Token StatusTone(const FlowCardInfo& card)
		{
			return (card.future || !card.unavailable.empty() ? Token::Warning : card.status == "ready" ? Token::Success : card.status == "beta" ? Token::Info : Token::TextSecondary);
		}

		ChipState CardChipState(const FlowCardInfo& card)
		{
			return (card.future || !card.unavailable.empty() ? ChipState::Warn : card.status == "ready" ? ChipState::Ok : card.status == "beta" ? ChipState::Info : ChipState::Neutral);
		}

		bool IsPresetKey(const std::string& key) { return (key.rfind("preset:", 0) == 0); }

		bool HasTag(const FlowCardInfo& card, const char* name)
		{
			return (std::find(card.tags.begin(), card.tags.end(), name) != card.tags.end());
		}

		// "2026-11-26 14:02" (local) is not older than `seconds`.
		bool RanWithin(const std::string& at, double seconds)
		{
			if (at.size() < 16)
				return false;
			std::tm parsed{};
			parsed.tm_year = std::atoi(at.substr(0, 4).c_str()) - 1900;
			parsed.tm_mon = std::atoi(at.substr(5, 2).c_str()) - 1;
			parsed.tm_mday = std::atoi(at.substr(8, 2).c_str());
			parsed.tm_hour = std::atoi(at.substr(11, 2).c_str());
			parsed.tm_min = std::atoi(at.substr(14, 2).c_str());
			parsed.tm_isdst = -1;
			const std::time_t then = std::mktime(&parsed);
			return (then != static_cast<std::time_t>(-1) && std::difftime(std::time(nullptr), then) <= seconds);
		}
	}

	const std::vector<std::string>& PlaybookGroupNames()
	{
		static const std::vector<std::string> names = { "Pinned", "Mine", "Verified", "PR", "Tests", "Git", "Code", "Agent jobs", "Hidden" };
		return names;
	}

	bool PlaybookIsVerified(const FlowCardInfo& card)
	{
		return (HasTag(card, "verified") || (card.status == "ready" && card.lastRun == "passed"));
	}

	std::string PlaybookGroupOf(const FlowCardInfo& card, bool pinned, bool hidden)
	{
		if (hidden)
			return "Hidden";
		if (pinned)
			return "Pinned";
		if (card.section == "Mine & Team")
			return "Mine";
		if (PlaybookIsVerified(card))
			return "Verified";
		const std::string& raw = card.rawSection.empty() ? card.section : card.rawSection;
		if (raw == "Agent" || HasTag(card, "agent") || HasTag(card, "phase2"))
			return "Agent jobs";
		const bool processPr = (raw == "Process" && (card.key.find("pr-") != std::string::npos || card.key.find("story") != std::string::npos));
		if (HasTag(card, "git") || (raw == "Process" && !processPr))
			return "Git";
		if (raw == "PR" || raw == "Flow pack: PR" || processPr)
			return "PR";
		if (raw == "Tests" || raw == "Flow pack: Tests" || raw == "Flow pack: Integration")
			return "Tests";
		return "Code";
	}

	namespace
	{
		bool QuickMatches(const std::string& quick, const FlowCardInfo& card)
		{
			if (quick == "verified")
				return PlaybookIsVerified(card);
			if (quick == "nomodel")
				return !card.needsModel;
			if (quick == "week")
				return RanWithin(card.lastRunAt, 7.0 * 24.0 * 3600.0);
			return true;
		}
	}

	bool DrawFlowCard(const RedSquirrelTheme& theme, const FlowCardInfo& card, float width, bool selected, bool* runClicked)
	{
		const float pad = theme.metrics.Scaled(14.0f);
		const float line = ImGui::GetTextLineHeight();
		const float gapY = theme.metrics.Scaled(6.0f);
		const float height = pad * 2.0f + line * 3.0f + gapY * 2.0f + theme.metrics.Scaled(4.0f);
		const ImVec2 min = ImGui::GetCursorScreenPos();
		const ImVec2 max(min.x + width, min.y + height);
		// The Run button sits on the card, so the card lets a later item take the mouse where they overlap.
		const bool withRun = runClicked != nullptr && !card.future && card.unavailable.empty();
		const float runSide = ImGui::GetFrameHeight() * 0.86f;
		const ImVec2 runMin(max.x - pad - runSide, max.y - pad * 0.7f - runSide);
		if (runClicked != nullptr)
			*runClicked = false;
		ImGui::PushID(card.key.c_str());
		if (withRun)
			ImGui::SetNextItemAllowOverlap();
		bool clicked = ImGui::InvisibleButton((card.name + "##card").c_str(), ImVec2(width, height));
		bool hovered = ImGui::IsItemHovered();
		bool runHovered = false;
		if (withRun)
		{
			ImGui::SetCursorScreenPos(runMin);
			if (ImGui::InvisibleButton("Run##cardRun", ImVec2(runSide, runSide)))
			{
				*runClicked = true;
				clicked = false;
			}
			runHovered = ImGui::IsItemHovered();
			if (runHovered)
				ImGui::SetTooltip("Run it (the same as Run in the preview)");
			// The card is the item the grid lays out by, not the button on it.
			ImGui::SetCursorScreenPos(min);
			ImGui::Dummy(ImVec2(width, height));
			hovered = hovered || runHovered;
		}
		ImGui::PopID();
		if (hovered && !runHovered && !card.purpose.empty())
			ImGui::SetTooltip("%s", card.purpose.c_str());

		ImDrawList* draw = ImGui::GetWindowDrawList();
		const float fade = (card.future || !card.unavailable.empty() ? 0.55f : 1.0f);   // a future preset reads as a placeholder
		const auto colour = [&](Token token) { Rgba tone = theme.Get(token); tone.alpha *= fade; return ToU32(tone); };
		const float rounding = theme.metrics.Scaled(10.0f);
		draw->AddRectFilled(min, max, ToU32(Mix(theme.Get(Token::Surface1), theme.Get(Token::Surface2), hovered ? 0.5f : 0.0f)), rounding);
		draw->AddRect(min, max, ToU32(theme.Get(selected ? Token::Accent : Token::Border)), rounding, 0, selected ? 2.0f : 1.0f);

		// The status chip, top right; the name gets the rest of the first line.
		const Token tone = StatusTone(card);
		const std::string chip = Fit(card.future ? std::string("future") : !card.unavailable.empty() ? std::string("unavailable") : card.status, width * 0.4f);
		const ImVec2 chipText = ImGui::CalcTextSize(chip.c_str());
		const float chipPad = theme.metrics.Scaled(8.0f);
		const ImVec2 chipMax(max.x - pad, min.y + pad + line + theme.metrics.Scaled(2.0f));
		const ImVec2 chipMin(chipMax.x - chipText.x - chipPad * 2.0f, min.y + pad - theme.metrics.Scaled(2.0f));
		draw->AddRectFilled(chipMin, chipMax, ToU32(Mix(theme.Get(Token::Surface1), theme.Get(tone), 0.22f * fade)), (chipMax.y - chipMin.y) * 0.5f);
		DrawLoggedText(draw, ImVec2(chipMin.x + chipPad, min.y + pad), colour(tone), chip.c_str());
		const std::string name = Fit(card.name, chipMin.x - min.x - pad * 2.0f);
		DrawLoggedText(draw, ImVec2(min.x + pad, min.y + pad), colour(Token::Text), name.c_str());

		// What it is for, one line.
		float y = min.y + pad + line + gapY;
		const std::string purpose = Fit(card.purpose.empty() ? std::string("No description") : card.purpose, width - pad * 2.0f);
		DrawLoggedText(draw, ImVec2(min.x + pad, y), colour(Token::TextSecondary), purpose.c_str());

		// The foot: what it needs (a future preset), else the model marker and the last run; the rating at the right.
		y += line + gapY + theme.metrics.Scaled(4.0f);
		float x = min.x + pad;
		std::string stars;
		for (int star = 0; star < card.rating; ++star)
			stars += ICON_FA_STAR;
		const float starsWidth = stars.empty() ? 0.0f : ImGui::CalcTextSize(stars.c_str()).x;
		const float footRight = max.x - pad - (withRun ? runSide + pad * 0.5f : 0.0f);   // the stars and the last run end before the Run button
		if (!stars.empty())
			DrawLoggedText(draw, ImVec2(footRight - starsWidth, y), colour(Token::Warning), stars.c_str());
		const float footRoom = footRight - (stars.empty() ? 0.0f : starsWidth + pad) - x;
		if (card.future || !card.unavailable.empty())
		{
			const std::string needs = Fit(card.future ? "Needs: " + card.needs : card.unavailable, footRoom);
			DrawLoggedText(draw, ImVec2(x, y), colour(Token::Warning), needs.c_str());
		}
		else
		{
			if (card.needsModel)
			{
				const char* marker = ICON_FA_ROBOT "  model";
				DrawLoggedText(draw, ImVec2(x, y), colour(Token::Info), marker);
				x += ImGui::CalcTextSize(marker).x + pad;
			}
			const std::string run = card.lastRun.empty() ? std::string("not run yet") : card.lastRun + " \xC2\xB7 " + ShortTime(card.lastRunAt);
			const Token runTone = card.lastRun.empty() ? Token::TextMuted : card.lastRunFailed ? Token::Error : Token::Success;
			const std::string fitted = Fit(run, footRight - (stars.empty() ? 0.0f : starsWidth + pad) - x);
			DrawLoggedText(draw, ImVec2(x, y), colour(runTone), fitted.c_str());
		}
		if (withRun)
		{
			const ImVec2 runMax(runMin.x + runSide, runMin.y + runSide);
			draw->AddRectFilled(runMin, runMax, ToU32(Mix(theme.Get(Token::Surface2), theme.Get(Token::Accent), runHovered ? 0.55f : 0.0f)), theme.metrics.Scaled(6.0f));
			const ImVec2 iconSize = ImGui::CalcTextSize(ICON_FA_PLAY);
			draw->AddText(ImVec2(runMin.x + (runSide - iconSize.x) * 0.5f, runMin.y + (runSide - iconSize.y) * 0.5f),
				ToU32(theme.Get(runHovered ? Token::Text : Token::Accent)), ICON_FA_PLAY);
		}
		return clicked;
	}

	int FlowCardGrid(const RedSquirrelTheme& theme, const char* id, const std::vector<FlowCardInfo>& cards, float minWidth, const std::string& selectedKey,
		int* runClicked, std::string* scrollTo)
	{
		const float gap = theme.metrics.Space(3);
		const float room = ImGui::GetContentRegionAvail().x;
		const float least = theme.metrics.Scaled(minWidth);
		const int columns = (std::max)(1, static_cast<int>(std::floor((room + gap) / (least + gap))));
		const float width = (room - gap * static_cast<float>(columns - 1)) / static_cast<float>(columns);
		int clicked = -1;
		if (runClicked != nullptr)
			*runClicked = -1;
		ImGui::PushID(id);
		for (std::size_t index = 0; index < cards.size(); ++index)
		{
			if (index % static_cast<std::size_t>(columns) != 0)
				ImGui::SameLine(0.0f, gap);
			else if (index > 0)
				ImGui::Dummy(ImVec2(0.0f, gap - ImGui::GetStyle().ItemSpacing.y));
			bool runPressed = false;
			if (DrawFlowCard(theme, cards[index], width, cards[index].key == selectedKey, runClicked != nullptr ? &runPressed : nullptr))
				clicked = static_cast<int>(index);
			if (runPressed)
				*runClicked = static_cast<int>(index);
			if (scrollTo != nullptr && !scrollTo->empty() && cards[index].key == *scrollTo)
			{
				ImGui::SetScrollHereY(0.5f);
				scrollTo->clear();
			}
		}
		ImGui::PopID();
		return clicked;
	}

	namespace
	{
		using RunEntries = std::map<std::string, FlowRunLog::Entry>;

		RunEntries ReadRunEntries()
		{
			RunEntries found;
			const std::optional<nlohmann::json> saved = ReadJsonWithBackup(UserDataFolder() / "flow-runs.json");
			if (!saved || !saved->is_object())
				return found;
			const nlohmann::json runs = saved->value("runs", nlohmann::json::object());   // keep it alive: items() only refers to it
			for (const auto& [key, value] : runs.items())
				if (value.is_object())
					found[key] = { value.value("result", ""), value.value("at", ""), value.value("failed", false) };
			return found;
		}
	}

	void FlowRunLog::Load()
	{
		if (!loaded)
		{
			loaded = true;
			read.Request([] { return std::make_shared<const RunEntries>(ReadRunEntries()); });   // the file is read on a worker
		}
		if (read.Version() != readSeen)
		{
			readSeen = read.Version();
			if (const std::shared_ptr<const RunEntries> fromFile = read.Get())
				for (const auto& [key, entry] : *fromFile)
					if (noted.count(key) == 0)
						entries[key] = entry;   // a run noted meanwhile is newer than the file
		}
	}

	void FlowRunLog::Note(const std::string& key, const std::string& result, bool failed)
	{
		Load();
		entries[key] = { result, LocalNow(), failed };
		noted.insert(key);
		// The whole log is saved on a worker; a note made before the file was read is merged into what the file holds.
		write.Request([ours = entries, mine = noted]
		{
			RunEntries all = ReadRunEntries();
			for (const std::string& name : mine)
				if (const auto found = ours.find(name); found != ours.end())
					all[name] = found->second;
			nlohmann::json runs = nlohmann::json::object();
			for (const auto& [name, entry] : all)
				runs[name] = { { "result", entry.result }, { "at", entry.at }, { "failed", entry.failed } };
			std::string error;
			WriteFileAtomic(UserDataFolder() / "flow-runs.json", nlohmann::json{ { "version", 1 }, { "runs", runs } }.dump(1), error);
			return std::make_shared<const int>(1);
		});
	}

	std::optional<FlowRunLog::Entry> FlowRunLog::Find(const std::string& key)
	{
		Load();
		const auto found = entries.find(key);
		return (found == entries.end() ? std::nullopt : std::optional<Entry>(found->second));
	}

	std::vector<std::string> FlowRunLog::Recent(std::size_t most)
	{
		Load();
		std::vector<std::pair<std::string, std::string>> byTime;
		for (const auto& [key, entry] : entries)
			byTime.emplace_back(entry.at, key);
		std::sort(byTime.rbegin(), byTime.rend());
		std::vector<std::string> keys;
		for (std::size_t index = 0; index < byTime.size() && index < most; ++index)
			keys.push_back(byTime[index].second);
		return keys;
	}

	FlowPresetLibrary* GUI_RedSquirrelFlowLibrary::Library()
	{
		bool switched = false;
		FlowPresetLibrary* library = presetLoader.Library(session, &switched);
		if (switched)
		{
			// Shipped presets (next to the program, else the source tree), then the team's in the repository: read on a worker.
			libraryFor = session.Root();
			feedbackShown.clear();
			feedbackLocal.clear();
			sheetKey.clear();
			markKey.clear();
			scrollKey.clear();
			sheetFor.clear();
			StartFeedbackLoad();
		}
		if (!session.IsOpen())
			return nullptr;
		PumpLoads();
		return library;
	}

	FlowPresetLibrary* GUI_RedSquirrelFlowLibrary::LibraryNow()
	{
		Library();
		FlowPresetLibrary* library = presetLoader.LibraryNow(session);
		if (session.IsOpen())
		{
			feedbackLoad.Wait();   // what a script asks for next must find the ratings
			PumpLoads();
		}
		return library;
	}

	void GUI_RedSquirrelFlowLibrary::StartFeedbackLoad()
	{
		feedbackLoad.Request([]
		{
			auto found = std::make_shared<FeedbackMap>();
			const std::optional<nlohmann::json> document = ReadJsonWithBackup(FeedbackFile(UserDataFolder()));
			if (document && document->is_object() && document->contains("presets") && (*document)["presets"].is_object())
				for (const auto& [id, item] : (*document)["presets"].items())
					if (item.is_object())
						(*found)[id] = PresetFeedback{ (std::clamp)(item.value("rating", 0), 0, 5), item.value("note", std::string()), item.value("updated", std::string()) };
			return std::shared_ptr<const FeedbackMap>(found);
		});
	}

	void GUI_RedSquirrelFlowLibrary::PumpLoads()
	{
		if (feedbackLoad.Version() != feedbackSeen)
		{
			feedbackSeen = feedbackLoad.Version();
			if (const std::shared_ptr<const FeedbackMap> fromFile = feedbackLoad.Get())
			{
				for (const auto& [id, item] : *fromFile)
					if (feedbackLocal.count(id) == 0)
						feedbackShown[id] = item;
			}
		}
		{
			std::lock_guard<std::mutex> lock(feedbackQueueMutex);
			if (!feedbackErrors.empty())
			{
				notice = feedbackErrors.back();
				noticeWarns = true;
				feedbackErrors.clear();
			}
		}
	}

	std::optional<PresetFeedback> GUI_RedSquirrelFlowLibrary::FeedbackOf(const std::string& id) const
	{
		const auto found = feedbackShown.find(id);
		return (found == feedbackShown.end() ? std::nullopt : std::optional<PresetFeedback>(found->second));
	}

	void GUI_RedSquirrelFlowLibrary::SaveFeedbackLater(const std::string& id, int rating, const std::string& note)
	{
		{
			std::lock_guard<std::mutex> lock(feedbackQueueMutex);
			feedbackQueue.push_back({ id, rating, note });
		}
		std::shared_ptr<FlowPresetLibrary> library = presetLoader.Shared();
		feedbackSave.Request([this, library]
		{
			std::vector<QueuedFeedback> queued;
			{
				std::lock_guard<std::mutex> lock(feedbackQueueMutex);
				queued.swap(feedbackQueue);
			}
			for (const QueuedFeedback& item : queued)
			{
				std::string error;
				if (!library->SetFeedback(item.id, item.rating, item.note, error))
				{
					std::lock_guard<std::mutex> lock(feedbackQueueMutex);
					feedbackErrors.push_back(error);
				}
			}
			return std::make_shared<const int>(static_cast<int>(queued.size()));
		});
	}

	std::string GUI_RedSquirrelFlowLibrary::ShownSection(const std::string& section)
	{
		if (section.rfind("Flow pack", 0) == 0)
			return "Flow pack";
		if (section == "Ask and Atlas")
			return "Ask & Atlas";
		return section;
	}

	std::string GUI_RedSquirrelFlowLibrary::NeedsOf(const PresetEntry& entry)
	{
		std::string needs;
		for (const std::string& name : entry.tags)
			if (name.rfind("future:", 0) == 0)
				needs += (needs.empty() ? "" : ", ") + name.substr(7);
		return needs;
	}

	std::string GUI_RedSquirrelFlowLibrary::StatusOf(const PresetEntry& entry)
	{
		if (IsFuture(entry))
		{
			const std::string needs = NeedsOf(entry);
			return (needs.empty() ? std::string("future") : "future: " + needs);
		}
		if (std::find(entry.tags.begin(), entry.tags.end(), "ready") != entry.tags.end())
			return "ready";
		return (entry.stage.empty() ? std::string("beta") : entry.stage);
	}

	bool GUI_RedSquirrelFlowLibrary::Runnable(const PresetEntry& entry, bool connected)
	{
		return (!IsFuture(entry) && entry.unavailable.empty() && (connected || !entry.needsModel));
	}

	std::vector<FlowCardInfo> GUI_RedSquirrelFlowLibrary::Cards()
	{
		std::vector<FlowCardInfo> cards;
		const auto withRun = [this](FlowCardInfo& card)
		{
			if (const std::optional<FlowRunLog::Entry> run = runs.Find(card.key))
			{
				card.lastRun = run->result;
				card.lastRunAt = run->at;
				card.lastRunFailed = run->failed;
			}
		};
		if (FlowPresetLibrary* presets = Library())
			for (const PresetEntry& entry : presets->List())
			{
				FlowCardInfo card;
				card.key = "preset:" + entry.id;
				card.name = entry.name;
				card.purpose = entry.purpose;
				card.section = ShownSection(entry.section);
				card.rawSection = entry.section;
				card.status = StatusOf(entry);
				card.future = IsFuture(entry);
				card.unavailable = entry.unavailable;
				card.needs = NeedsOf(entry);
				card.needsModel = entry.needsModel;
				card.tags = entry.tags;
				if (const std::optional<PresetFeedback> feedback = FeedbackOf(entry.id))
					card.rating = feedback->rating;
				withRun(card);
				cards.push_back(std::move(card));
			}
		if (session.IsOpen())
			for (const FlowEntry& entry : session.Flows())
			{
				FlowCardInfo card;
				card.key = "flow:" + entry.name;
				card.name = entry.name;
				card.purpose = entry.description;
				const bool own = entry.origin != FlowOrigin::BuiltIn;
				card.section = own ? "Mine & Team" : "Built in";
				card.rawSection = card.section;
				card.status = entry.origin == FlowOrigin::Team ? "team" : entry.origin == FlowOrigin::Personal ? "mine" : "built in";
				card.needsModel = entry.needsModel;
				if (!entry.section.empty())
					card.tags.push_back(entry.section);
				withRun(card);
				cards.push_back(std::move(card));
			}
		return cards;
	}

	std::vector<FlowCardInfo> GUI_RedSquirrelFlowLibrary::RecentCards(std::size_t most)
	{
		const std::vector<FlowCardInfo> all = Cards();
		std::vector<FlowCardInfo> recent;
		for (const std::string& key : runs.Recent(most))
			for (const FlowCardInfo& card : all)
				if (card.key == key)
					recent.push_back(card);
		return recent;
	}

	std::vector<FlowCardInfo> GUI_RedSquirrelFlowLibrary::SuggestedCards(std::size_t most)
	{
		// Beta presets not run yet, ready ones first (model flows are shown too; they say so when run offline).
		const bool connected = RedSquirrelCapabilities::ModelFlows();
		std::vector<FlowCardInfo> suggested;
		for (int pass = 0; pass < 2; ++pass)
			for (const FlowCardInfo& card : Cards())
				if (suggested.size() < most && IsPresetKey(card.key) && !card.future && card.unavailable.empty() && card.lastRun.empty() && (connected || !card.needsModel)
					&& (card.status == "ready") == (pass == 0))
					suggested.push_back(card);
		return suggested;
	}

	bool GUI_RedSquirrelFlowLibrary::Matches(const FlowCardInfo& card) const
	{
		if (!section.empty() && card.section != section)
			return false;
		if (!tag.empty() && std::find(card.tags.begin(), card.tags.end(), tag) == card.tags.end())
			return false;
		if (!quick.empty() && !QuickMatches(quick, card))
			return false;
		if (search.empty())
			return true;
		const std::string wanted = Lower(search);
		std::string haystack = Lower(card.key + " " + card.name + " " + card.purpose + " " + card.section + " " + card.status);   // what a card says: name, description, section, status and tags
		for (const std::string& name : card.tags)
			haystack += " " + Lower(name);
		return (haystack.find(wanted) != std::string::npos);
	}

	std::vector<PresetEntry> GUI_RedSquirrelFlowLibrary::Shown()
	{
		std::vector<PresetEntry> shown;
		if (FlowPresetLibrary* presets = Library())
			for (const FlowCardInfo& card : Cards())
				if (IsPresetKey(card.key) && Matches(card))
					if (const std::optional<PresetEntry> entry = presets->Find(card.key.substr(7)))
						shown.push_back(*entry);
		return shown;
	}

	std::size_t GUI_RedSquirrelFlowLibrary::ShownCards()
	{
		const std::vector<FlowCardInfo> all = Cards();
		return static_cast<std::size_t>(std::count_if(all.begin(), all.end(), [this](const FlowCardInfo& card) { return Matches(card); }));
	}

	bool GUI_RedSquirrelFlowLibrary::TakeRequest(Request& what, std::string& key, std::string& input)
	{
		if (pending == Request::None)
			return false;
		what = std::exchange(pending, Request::None);
		key = std::exchange(pendingKey, std::string());
		input = std::exchange(pendingInput, std::string());
		return true;
	}

	std::string GUI_RedSquirrelFlowLibrary::Ask(Request what, const std::string& id)
	{
		return AskKey(what, "preset:" + id);
	}

	std::string GUI_RedSquirrelFlowLibrary::AskKey(Request what, const std::string& key)
	{
		if (what == Request::New)
		{
			pending = what;
			pendingKey.clear();
			return {};
		}
		const FeatureState chains = RedSquirrelCapabilities::Check(Feature::ModelChains);
		const bool connected = chains.allowed;
		if (IsPresetKey(key))
		{
			FlowPresetLibrary* presets = LibraryNow();
			const std::optional<PresetEntry> entry = presets != nullptr ? presets->Find(key.substr(7)) : std::nullopt;
			if (!entry)
				return ("No playbook " + key.substr(7));
			if (IsFuture(*entry))
				return ("This playbook is for later: it needs " + NeedsOf(*entry));
			if (!entry->unavailable.empty())
				return entry->unavailable;
			if (what == Request::Run && !Runnable(*entry, connected))
				return (std::string(chains.reason) + ". A dry run works now.");
		}
		else
		{
			const std::vector<FlowEntry> flows = session.IsOpen() ? session.Flows() : std::vector<FlowEntry>();
			const auto entry = std::find_if(flows.begin(), flows.end(), [&](const FlowEntry& flow) { return ("flow:" + flow.name == key); });
			if (entry == flows.end())
				return ("No playbook " + key);
			if (what == Request::Run && entry->needsModel && !connected)
				return (std::string(chains.reason) + ". A dry run works now.");
		}
		pending = what;
		pendingKey = key;
		pendingInput = key == sheetKey ? sheetInput : std::string();
		return {};
	}

	std::string GUI_RedSquirrelFlowLibrary::Rate(const std::string& id, int rating, const std::string& note)
	{
		FlowPresetLibrary* presets = LibraryNow();
		if (presets == nullptr)
			return "Open a repository first";
		if (!presets->Find(id))
			return ("No playbook " + id);
		// The same checks as the library's, so the answer is the same; the file is written on a worker.
		if (rating < 0 || rating > 5)
			return "A rating is 1 to 5 (0 for none)";
		if (note.size() > 4000)
			return "The note is longer than 4000 characters";
		feedbackShown[id] = PresetFeedback{ rating, note, feedbackShown.count(id) != 0 ? feedbackShown[id].updated : std::string() };
		feedbackLocal.insert(id);
		SaveFeedbackLater(id, rating, note);
		editingNote = false;
		return {};
	}

	std::string GUI_RedSquirrelFlowLibrary::Preview(const std::string& key)
	{
		if (key.empty())
		{
			sheetKey.clear();
			markKey.clear();
			return {};
		}
		LibraryNow();   // asked for by a click or a script: the cards must be there
		const std::vector<FlowCardInfo> all = Cards();
		if (std::none_of(all.begin(), all.end(), [&](const FlowCardInfo& card) { return (card.key == key); }))
			return ("No playbook " + key);
		if (sheetKey != key)
		{
			sheetInput.clear();
			editingNote = false;
		}
		sheetKey = key;
		markKey = key;
		return {};
	}

	std::unique_ptr<FlowGraph> GUI_RedSquirrelFlowLibrary::LoadCard(const std::string& key)
	{
		if (IsPresetKey(key))
		{
			FlowPresetLibrary* presets = Library();
			return (presets != nullptr ? presets->Load(key.substr(7)) : nullptr);
		}
		if (key.rfind("flow:", 0) == 0 && session.IsOpen())
			return session.FlowFiles().Load(key.substr(5));
		return nullptr;
	}

	void GUI_RedSquirrelFlowLibrary::DrawSheet(const RedSquirrelTheme& theme, const FlowCardInfo& card)
	{
		const ImVec4 muted = ToVec4(theme.Get(Token::TextMuted));
		if (sheetFor != card.key)
		{
			// The steps in the order a run meets them: from Start along the links, each once; notes left out.
			sheetFor = card.key;
			sheetSteps.clear();
			sheetAsks = "question";
			if (const std::unique_ptr<FlowGraph> graph = LoadCard(card.key))
			{
				if (const FlowNode* start = graph->Find(kStartNodeId))
					if (!start->Text("asks").empty())
						sheetAsks = start->Text("asks");
				std::vector<NodeId> order = { kStartNodeId };
				std::set<NodeId> seen = { kStartNodeId };
				for (std::size_t at = 0; at < order.size(); ++at)
					if (const FlowNode* node = graph->Find(order[at]))
						for (const NodeLink& link : node->connections)
							if (seen.insert(link.target).second)
								order.push_back(link.target);
				for (const auto& node : graph->Nodes())
					if (seen.insert(node->id).second)
						order.push_back(node->id);   // steps no link reaches, last
				for (const NodeId id : order)
					if (const FlowNode* node = graph->Find(id))
					{
						const std::string type = node->Type();
						if (type == "NodeStart" || type == "NodeEnd" || type == "NodeNote")
							continue;
						const std::string kind = type.rfind("Node", 0) == 0 ? type.substr(4) : type;
						sheetSteps.push_back((node->name.empty() ? kind : node->name) + "\x1f" + kind);
					}
			}
		}

		// The title and the chips, then what it is for and how the last run went; the steps, the run and the rating are cards.
		const float closeWidth = ImGui::GetFrameHeight();
		ImGui::PushTextWrapPos(ImGui::GetContentRegionMax().x - closeWidth - theme.metrics.Scaled(8.0f));
		TitleText(theme, card.name.c_str());
		ImGui::PopTextWrapPos();
		ImGui::SameLine(ImGui::GetContentRegionMax().x - closeWidth);
		const bool escapeCloses = ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows) && !ImGui::GetIO().WantTextInput && ImGui::IsKeyPressed(ImGuiKey_Escape, false);
		if (ChipButton(theme, ICON_FA_XMARK "##sheetClose", closeWidth) || escapeCloses)
			sheetKey.clear();
		else if (ImGui::IsItemHovered())
			ImGui::SetTooltip("Close (Esc)");
		StateChip(theme, card.status.size() > 40 ? (card.status.substr(0, 37) + "...").c_str() : card.status.c_str(), CardChipState(card));
		if (card.needsModel)
		{
			ImGui::SameLine();
			StateChip(theme, "needs a model", ChipState::Info);
		}
		// Pin keeps it in the Pinned group at the top of the list; Hide takes it out of the list (Show hidden brings it back).
		ImGui::SameLine();
		if (ChipButton(theme, IsPinned(card.key) ? ICON_FA_THUMBTACK "  Unpin##sheetPin" : ICON_FA_THUMBTACK "  Pin##sheetPin"))
			SetPinned(card.key, !IsPinned(card.key));
		ImGui::SameLine();
		if (ChipButton(theme, IsHidden(card.key) ? ICON_FA_EYE "  Show##sheetHide" : ICON_FA_EYE_SLASH "  Hide##sheetHide"))
			SetHidden(card.key, !IsHidden(card.key));
		ImGui::PushTextWrapPos(0.0f);
		if (!card.purpose.empty())
			TextColoredWrapped(ToVec4(theme.Get(Token::TextSecondary)), "%s", card.purpose.c_str());
		if (card.future)
			TextColoredWrapped(ToVec4(theme.Get(Token::Warning)), "Needs: %s", card.needs.c_str());
		else if (!card.unavailable.empty())
			TextColoredWrapped(ToVec4(theme.Get(Token::Warning)), "%s", card.unavailable.c_str());
		if (!card.future)
			TextColoredWrapped(ToVec4(theme.Get(Token::TextSecondary)), "Asks for: %s", sheetAsks == "branch" ? "a branch (empty: this one)"
				: sheetAsks == "file" ? "a file, from the repository's root" : "a question, or a branch for the review playbooks");
		if (!card.lastRun.empty())
		{
			TextColoredWrapped(ToVec4(theme.Get(card.lastRunFailed ? Token::Error : Token::Success)), "Last run: %s \xC2\xB7 %s", card.lastRun.c_str(), card.lastRunAt.c_str());
			if (card.lastRun == "failed")
				TextColoredWrapped(muted, "Open it in the editor and run it again to see which step failed.");
		}
		else
			TextColoredWrapped(muted, card.future ? "Not run here yet." : "Not run here yet. A dry run is a safe first try: nothing is sent or written.");
		ImGui::PopTextWrapPos();
		ImGui::Dummy(ImVec2(0.0f, theme.metrics.Space(1)));

		if (BeginSectionCard(theme, "##sheetSteps", "Steps", { { std::to_string(sheetSteps.size()) + (sheetSteps.size() == 1 ? " step" : " steps"), ChipState::Neutral } }))
		{
			if (sheetSteps.empty())
				TextColoredWrapped(muted, "No steps could be read.");
			for (std::size_t index = 0; index < sheetSteps.size(); ++index)
			{
				const std::string& step = sheetSteps[index];
				const std::size_t cut = step.find('\x1f');
				ImGui::TextColored(muted, "%2zu", index + 1);
				ImGui::SameLine();
				ImGui::TextUnformatted(step.substr(0, cut).c_str());
				if (cut != std::string::npos && step.substr(cut + 1) != step.substr(0, cut))
				{
					ImGui::SameLine();
					ImGui::TextColored(muted, "\xC2\xB7 %s", step.substr(cut + 1).c_str());
				}
			}
		}
		EndSectionCard();
		ImGui::Dummy(ImVec2(0.0f, theme.metrics.Space(1)));

		if (!card.future && BeginSectionCard(theme, "##sheetRun", "Run"))
		{
			const FeatureState available{ card.unavailable.empty(), card.unavailable.c_str() };   // greyed with the reason when a node is not in this build
			BeginGreyed(available);
			SectionLabel(theme, "Input");
			ImGui::SetNextItemWidth(-1.0f);
			InputHint("##sheetInput", sheetAsks == "branch" ? "A branch (empty: this one)" : sheetAsks == "file" ? "A file, from the repository's root"
				: "The question, or a branch for the review playbooks", sheetInput);
			ImGui::Spacing();
			const FeatureState chains = RedSquirrelCapabilities::Check(Feature::ModelChains);
			const bool connected = chains.allowed;
			if (SecondaryButton(theme, ICON_FA_FLASK "  Dry run##sheetDry"))
			{
				const std::string problem = AskKey(Request::DryRun, card.key);
				notice = problem;
				noticeWarns = !problem.empty();
			}
			if (ImGui::IsItemHovered())
				ImGui::SetTooltip("Only the logic runs: model and changing steps are stubbed, nothing is sent or written");
			ImGui::SameLine();
			const bool runnable = connected || !card.needsModel;
			if (PrimaryButton(theme, ICON_FA_PLAY "  Run##sheetRun", runnable))
			{
				const std::string problem = AskKey(Request::Run, card.key);
				notice = problem;
				noticeWarns = !problem.empty();
			}
			if (!runnable && ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
				ImGui::SetTooltip("%s. Dry run works now.", chains.reason);
			ImGui::SameLine();
			if (SecondaryButton(theme, ICON_FA_DIAGRAM_PROJECT "  Open in editor##sheetOpen"))
				AskKey(Request::Open, card.key);
			ImGui::SameLine();
			if (SecondaryButton(theme, ICON_FA_COPY "  Duplicate##sheetDuplicate"))
				AskNew(card.key, card.name + " copy");
			if (ImGui::IsItemHovered())
				ImGui::SetTooltip("Opens a copy under its own name; Save keeps it as yours");
			EndGreyed(available);
			if (!notice.empty())
				TextColoredWrapped(ToVec4(theme.Get(noticeWarns ? Token::Warning : Token::Success)), "%s", notice.c_str());
		}
		if (!card.future)
			EndSectionCard();
		else if (!notice.empty())
			TextColoredWrapped(ToVec4(theme.Get(noticeWarns ? Token::Warning : Token::Success)), "%s", notice.c_str());

		// Feedback on a preset: a rating of 1 to 5 and a note, for the team (Settings > Your data > Export).
		if (IsPresetKey(card.key) && !LibraryLoading())
		{
			ImGui::Dummy(ImVec2(0.0f, theme.metrics.Space(1)));
			const std::string id = card.key.substr(7);
			const std::optional<PresetFeedback> feedback = FeedbackOf(id);
			const int rating = feedback ? feedback->rating : 0;
			if (BeginSectionCard(theme, "##sheetRate", "Rate"))
			{
				ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.0f, 0.0f, 0.0f, 0.0f));
				for (int star = 1; star <= 5; ++star)
				{
					ImGui::PushID(star);
					ImGui::PushStyleColor(ImGuiCol_Text, ToVec4(theme.Get(star <= rating ? Token::Warning : Token::Border)));
					if (ImGui::SmallButton(ICON_FA_STAR))
					{
						const std::string problem = Rate(id, star == rating ? 0 : star, feedback ? feedback->note : std::string());
						notice = problem.empty() ? "Rated " + card.name + ": " + std::to_string(star == rating ? 0 : star) + " of 5" : problem;
						noticeWarns = !problem.empty();
					}
					ImGui::PopStyleColor();
					if (ImGui::IsItemHovered())
						ImGui::SetTooltip("%d of 5", star);
					ImGui::PopID();
					ImGui::SameLine(0.0f, theme.metrics.Scaled(2.0f));
				}
				ImGui::PopStyleColor();
				ImGui::NewLine();
				ImGui::PushTextWrapPos(0.0f);
				if (!editingNote)
				{
					if (feedback && !feedback->note.empty())
						TextColoredWrapped(muted, ICON_FA_PEN "  %s", feedback->note.c_str());
					if (Link(theme, "##editNote", feedback && !feedback->note.empty() ? "Edit the note" : "Add a note"))
					{
						noteDraft = feedback ? feedback->note : std::string();
						editingNote = true;
					}
				}
				else
				{
					ImGui::SetNextItemWidth(-1.0f);
					InputHint("##note", "What worked, what did not", noteDraft);
					if (SecondaryButton(theme, "Save note##saveNote"))
					{
						const std::string problem = Rate(id, rating, noteDraft);
						notice = problem.empty() ? "Saved the note on " + card.name : problem;
						noticeWarns = !problem.empty();
						if (problem.empty())
							editingNote = false;   // saved: back to the note and its Edit link, not an input that stays open
					}
				}
				ImGui::PopTextWrapPos();
			}
			EndSectionCard();
		}
		ImGui::Dummy(ImVec2(0.0f, theme.metrics.Space(4)));
	}

	std::size_t GUI_RedSquirrelFlowLibrary::PresetCount()
	{
		FlowPresetLibrary* presets = Library();
		return (presets != nullptr ? presets->List().size() : 0);
	}

	bool GUI_RedSquirrelFlowLibrary::DrawPreview(const RedSquirrelTheme& theme)
	{
		if (sheetKey.empty())
			return false;
		const std::vector<FlowCardInfo> all = Cards();
		const auto selected = std::find_if(all.begin(), all.end(), [this](const FlowCardInfo& card) { return (card.key == sheetKey); });
		if (selected == all.end())
		{
			sheetKey.clear();
			return false;
		}
		DrawSheet(theme, *selected);
		return true;
	}

	// The library as one column: the search and New flow on top, a section and a tag to narrow the cards, then the cards
	// by section (a label, the cards stacked, a separator).
	void GUI_RedSquirrelFlowLibrary::AskNew(const std::string& templateKey, const std::string& name)
	{
		pending = Request::NewFrom;
		pendingKey = templateKey;
		pendingInput = name;
	}

	void GUI_RedSquirrelFlowLibrary::OpenNewPicker(bool fromTemplate)
	{
		newPickerAsked = true;
		newName = "New playbook";
		// From a template: the first one is chosen, so Create makes a copy at once. Else blank.
		newTemplate = fromTemplate ? std::string("?") : std::string();
	}

	// The new-playbook popup: a name, and what to start from (blank, or one ready playbook of each section as a
	// template). Create hands the editor the choice; the editor opens it as a copy that is not saved yet.
	void GUI_RedSquirrelFlowLibrary::DrawNewPicker(const RedSquirrelTheme& theme, const std::vector<FlowCardInfo>& all)
	{
		if (newPickerAsked)
		{
			newPickerAsked = false;
			ImGui::OpenPopup("##newPlaybook");
		}
		ImGui::SetNextWindowSize(ImVec2(theme.metrics.Scaled(380.0f), 0.0f));
		if (!ImGui::BeginPopup("##newPlaybook"))
			return;
		// One template per section: its first playbook that can be opened here.
		std::vector<const FlowCardInfo*> templates;
		for (const char* shownSection : kShownSections)
		{
			const auto found = std::find_if(all.begin(), all.end(), [&](const FlowCardInfo& card)
				{ return (card.section == shownSection && !card.future && card.unavailable.empty()); });
			if (found != all.end() && templates.size() < 6)
				templates.push_back(&*found);
		}
		if (newTemplate == "?")
			newTemplate = templates.empty() ? std::string() : templates.front()->key;
		SectionLabel(theme, "New playbook");
		ImGui::SetNextItemWidth(-1.0f);
		if (ImGui::IsWindowAppearing())
			ImGui::SetKeyboardFocusHere();   // type the name at once
		InputHint("##newPlaybookName", "Name", newName);
		const bool enterPressed = ImGui::IsItemFocused() && (ImGui::IsKeyPressed(ImGuiKey_Enter, false) || ImGui::IsKeyPressed(ImGuiKey_KeypadEnter, false));
		ImGui::Dummy(ImVec2(0.0f, theme.metrics.Space(1)));
		SectionLabel(theme, "Start from");
		if (MotionSelectable("Blank: Start and End only##tplBlank", newTemplate.empty(), ImGuiSelectableFlags_NoAutoClosePopups))
			newTemplate.clear();
		for (std::size_t index = 0; index < templates.size(); ++index)
		{
			const FlowCardInfo& card = *templates[index];
			const std::string label = card.section + ": " + card.name + "##tpl" + std::to_string(index);
			if (MotionSelectable(label.c_str(), newTemplate == card.key, ImGuiSelectableFlags_NoAutoClosePopups))
				newTemplate = card.key;
			if (ImGui::IsItemHovered() && !card.purpose.empty())
				ImGui::SetTooltip("%s", card.purpose.c_str());
		}
		ImGui::Dummy(ImVec2(0.0f, theme.metrics.Space(1)));
		if (PrimaryButton(theme, "Create##newPlaybookCreate", !newName.empty()) || (enterPressed && !newName.empty()))
		{
			AskNew(newTemplate, newName);
			ImGui::CloseCurrentPopup();
		}
		ImGui::SameLine();
		if (SecondaryButton(theme, "Cancel##newPlaybookCancel"))
			ImGui::CloseCurrentPopup();
		ImGui::EndPopup();
	}

	namespace
	{
		struct GroupRows
		{
			std::string name;
			std::vector<const FlowCardInfo*> cards;
		};

		struct RowResult
		{
			bool open = false;
			bool run = false;
			bool hide = false;
		};

		struct HeaderResult
		{
			bool toggled = false;
			bool bulk = false;
		};

		constexpr std::size_t kRowsBeforeMore = 12;   // a long group lists this many rows, then "Show all"

		const char* GroupHint(const std::string& name)
		{
			if (name == "Pinned")
				return "the ones you use";
			if (name == "Mine")
				return "made or saved by you";
			if (name == "Verified")
				return "green and ready";
			if (name == "PR")
				return "review, breaking changes, blast radius";
			if (name == "Tests")
				return "build, flaky, impacted tests";
			if (name == "Git")
				return "update, bisect, cherry-pick";
			if (name == "Code")
				return "explain, walkthrough, hotspots";
			if (name == "Agent jobs")
				return "need a model, Phase 2";
			return "you hid these";
		}

		// "2 failed last run", "12 not run" or "all green", with the tone it is drawn in; empty for a group without runs to tell of.
		std::string GroupStatus(const std::string& name, const std::vector<const FlowCardInfo*>& cards, bool modelsConnected, Token& tone)
		{
			tone = Token::TextMuted;
			if (cards.empty() || name == "Hidden")
				return {};
			std::size_t failed = 0;
			std::size_t notRun = 0;
			std::size_t needModel = 0;
			for (const FlowCardInfo* card : cards)
			{
				failed += card->lastRunFailed ? 1 : 0;
				notRun += (card->lastRun.empty() && !card->future) ? 1 : 0;
				needModel += card->needsModel ? 1 : 0;
			}
			if (failed > 0)
			{
				tone = Token::Error;
				return (std::to_string(failed) + " failed last run");
			}
			if (name == "Agent jobs" && !modelsConnected && needModel == cards.size())
			{
				tone = Token::Warning;
				return "greyed";
			}
			if (notRun > 0)
				return (std::to_string(notRun) + " not run");
			tone = Token::Success;
			return "all green";
		}

		// The word on a row's chip: what matters most about the playbook.
		std::string RowTag(const FlowCardInfo& card, Token& tone)
		{
			tone = Token::TextSecondary;
			if (card.future)
			{
				tone = Token::Warning;
				return "future";
			}
			if (!card.unavailable.empty())
			{
				tone = Token::Warning;
				return "unavailable";
			}
			if (PlaybookIsVerified(card))
			{
				tone = Token::Success;
				return "verified";
			}
			if (card.needsModel)
			{
				tone = Token::Info;
				return "model";
			}
			return (card.status.size() > 14 ? card.status.substr(0, 14) : card.status);
		}

		// One line: name, a tag, the last run, then Hide (on hover) and Run. The row opens the preview; Hide and Run are
		// buttons on it, so the row lets a later item take the mouse where they overlap.
		RowResult DrawPlaybookRow(const RedSquirrelTheme& theme, const FlowCardInfo& card, float width, bool selected, bool hiddenNow)
		{
			RowResult result;
			const float pad = theme.metrics.Scaled(8.0f);
			const float gap = theme.metrics.Scaled(6.0f);
			const float height = ImGui::GetFrameHeight();
			const float line = ImGui::GetTextLineHeight();
			const ImVec2 min = ImGui::GetCursorScreenPos();
			const ImVec2 max(min.x + width, min.y + height);
			const bool canRun = (!card.future && card.unavailable.empty());
			const float runWidth = canRun ? theme.metrics.Scaled(30.0f) : 0.0f;
			const float runHeight = height - theme.metrics.Scaled(4.0f);
			const char* hideText = hiddenNow ? "Show" : "Hide";
			const float hideWidth = ImGui::CalcTextSize(hideText).x + pad * 2.0f;
			const float runLeft = max.x - pad * 0.5f - runWidth;
			const float hideLeft = runLeft - (canRun ? gap * 0.5f : 0.0f) - hideWidth;
			ImGui::PushID(card.key.c_str());
			ImGui::SetNextItemAllowOverlap();
			result.open = ImGui::InvisibleButton((card.name + "##row").c_str(), ImVec2(width, height));
			const bool rowHovered = ImGui::IsItemHovered();
			bool hideHovered = false;
			bool runHovered = false;
			if (rowHovered)
			{
				ImGui::SetCursorScreenPos(ImVec2(hideLeft, min.y + (height - runHeight) * 0.5f));
				ImGui::SetNextItemAllowOverlap();
				if (ImGui::InvisibleButton("##rowHide", ImVec2(hideWidth, runHeight)))
				{
					result.hide = true;
					result.open = false;
				}
				hideHovered = ImGui::IsItemHovered();
			}
			if (canRun)
			{
				ImGui::SetCursorScreenPos(ImVec2(runLeft, min.y + (height - runHeight) * 0.5f));
				if (ImGui::InvisibleButton("##rowRun", ImVec2(runWidth, runHeight)))
				{
					result.run = true;
					result.open = false;
				}
				runHovered = ImGui::IsItemHovered();
			}
			ImGui::SetCursorScreenPos(min);
			ImGui::Dummy(ImVec2(width, height));
			ImGui::PopID();
			const bool hot = (rowHovered || hideHovered || runHovered);
			if (rowHovered && !hideHovered && !runHovered && !card.purpose.empty())
				ImGui::SetTooltip("%s", card.purpose.c_str());
			else if (runHovered)
				ImGui::SetTooltip("Run it (the same as Run in the preview)");

			ImDrawList* draw = ImGui::GetWindowDrawList();
			const float rounding = theme.metrics.Scaled(6.0f);
			if (selected)
				draw->AddRectFilled(min, max, ToU32(Mix(theme.Get(Token::Surface1), theme.Get(Token::Accent), 0.2f)), rounding);
			else if (hot)
				draw->AddRectFilled(min, max, ToU32(theme.Get(Token::Surface2)), rounding);
			const float fade = (card.future || !card.unavailable.empty()) ? 0.55f : 1.0f;
			const auto colour = [&](Token token) { Rgba tone = theme.Get(token); tone.alpha *= fade; return ToU32(tone); };
			const float textY = min.y + (height - line) * 0.5f;

			// Right to left: the last run, then the tag; the name gets the rest, and on a narrow row the last run and the tag give way.
			const float rightEdge = hideLeft - gap;
			float left = min.x + pad;
			float room = rightEdge - left;
			Token tagTone = Token::TextSecondary;
			const std::string tag = RowTag(card, tagTone);
			const float chipPad = theme.metrics.Scaled(7.0f);
			const float tagWidth = ImGui::CalcTextSize(tag.c_str()).x + chipPad * 2.0f;
			const float lastWidth = theme.metrics.Scaled(124.0f);
			const bool showLast = (room - tagWidth - lastWidth - gap * 2.0f >= theme.metrics.Scaled(150.0f));
			if (showLast)
			{
				const std::string last = card.lastRun.empty() ? std::string("not run yet") : card.lastRun + " \xC2\xB7 " + ShortTime(card.lastRunAt);
				const std::string fitted = Fit(last, lastWidth);
				const Token lastTone = card.lastRun.empty() ? Token::TextMuted : card.lastRunFailed ? Token::Error : Token::Success;
				DrawLoggedText(draw, ImVec2(rightEdge - ImGui::CalcTextSize(fitted.c_str()).x, textY), colour(card.lastRun.empty() ? Token::TextMuted : lastTone), fitted.c_str());
				room -= lastWidth + gap;
			}
			const bool showTag = (room - tagWidth - gap >= theme.metrics.Scaled(110.0f));
			if (showTag)
			{
				const float chipRight = left + room;
				const ImVec2 chipMin(chipRight - tagWidth, min.y + (height - line) * 0.5f - theme.metrics.Scaled(1.0f));
				const ImVec2 chipMax(chipRight, chipMin.y + line + theme.metrics.Scaled(2.0f));
				draw->AddRectFilled(chipMin, chipMax, ToU32(Mix(theme.Get(Token::Surface1), theme.Get(tagTone), 0.22f * fade)), (chipMax.y - chipMin.y) * 0.5f);
				DrawLoggedText(draw, ImVec2(chipMin.x + chipPad, textY), colour(tagTone), tag.c_str());
				room -= tagWidth + gap;
			}
			const std::string name = Fit(card.name, (std::max)(room, 10.0f));
			DrawLoggedText(draw, ImVec2(left, textY), colour(Token::Text), name.c_str());

			if (hot)
			{
				const ImVec2 hideMin(hideLeft, min.y + (height - runHeight) * 0.5f);
				const ImVec2 hideMax(hideLeft + hideWidth, hideMin.y + runHeight);
				if (hideHovered)
					draw->AddRectFilled(hideMin, hideMax, ToU32(Mix(theme.Get(Token::Surface2), theme.Get(Token::Accent), 0.25f)), rounding);
				draw->AddRect(hideMin, hideMax, ToU32(theme.Get(Token::Border)), rounding);
				DrawLoggedText(draw, ImVec2(hideMin.x + pad, textY), ToU32(theme.Get(Token::TextSecondary)), hideText);
			}
			if (canRun)
			{
				const ImVec2 runMin(runLeft, min.y + (height - runHeight) * 0.5f);
				const ImVec2 runMax(runLeft + runWidth, runMin.y + runHeight);
				draw->AddRectFilled(runMin, runMax, ToU32(Mix(theme.Get(Token::Surface2), theme.Get(Token::Accent), runHovered ? 0.55f : 0.0f)), rounding);
				const ImVec2 iconSize = ImGui::CalcTextSize(ICON_FA_PLAY);
				draw->AddText(ImVec2(runMin.x + (runWidth - iconSize.x) * 0.5f, runMin.y + (runHeight - iconSize.y) * 0.5f),
					ToU32(theme.Get(runHovered ? Token::Text : Token::Accent)), ICON_FA_PLAY);
			}
			return result;
		}

		// A group's header across the page: a chevron, its name and count, what it holds, how its runs went, and Hide (Show in
		// the Hidden group) for the whole group. The header toggles the group; the button at its end is a button of its own.
		HeaderResult DrawGroupHeader(const RedSquirrelTheme& theme, const std::string& name, bool open, std::size_t count, const char* hint,
			const std::string& status, Token statusTone, const char* bulkLabel, bool bulkEnabled)
		{
			HeaderResult result;
			const float pad = theme.metrics.Scaled(10.0f);
			const float gap = theme.metrics.Scaled(8.0f);
			const float height = ImGui::GetFrameHeight() + theme.metrics.Scaled(6.0f);
			const float width = ImGui::GetContentRegionAvail().x;
			const ImVec2 min = ImGui::GetCursorScreenPos();
			const ImVec2 max(min.x + width, min.y + height);
			const float bulkHeight = ImGui::GetFrameHeight() - theme.metrics.Scaled(2.0f);
			const float bulkWidth = ImGui::CalcTextSize(bulkLabel).x + pad * 2.0f;
			const ImVec2 bulkMin(max.x - pad * 0.5f - bulkWidth, min.y + (height - bulkHeight) * 0.5f);
			const std::string toggleId = "##grp" + name;
			const std::string bulkId = "##bulk" + name;
			result.toggled = ImGui::InvisibleButton(toggleId.c_str(), ImVec2((std::max)(bulkMin.x - gap - min.x, 20.0f), height));
			const bool hovered = ImGui::IsItemHovered();
			ImGui::SetCursorScreenPos(bulkMin);
			ImGui::BeginDisabled(!bulkEnabled);
			result.bulk = ImGui::InvisibleButton(bulkId.c_str(), ImVec2(bulkWidth, bulkHeight));
			const bool bulkHovered = ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled);
			ImGui::EndDisabled();
			ImGui::SetCursorScreenPos(min);
			ImGui::Dummy(ImVec2(width, height));
			if (hovered)
				ImGui::SetTooltip(open ? "Close this group" : "Open this group");
			else if (bulkHovered && bulkEnabled)
				ImGui::SetTooltip("%s", std::string(bulkLabel) == "Show" ? "Put every playbook of this group back in the list" : "Hide every playbook of this group; Show hidden brings them back");

			ImDrawList* draw = ImGui::GetWindowDrawList();
			const float rounding = theme.metrics.Scaled(8.0f);
			draw->AddRectFilled(min, max, ToU32(Mix(theme.Get(Token::Surface1), theme.Get(Token::Surface2), hovered ? 0.5f : 0.0f)), rounding);
			draw->AddRect(min, max, ToU32(theme.Get(Token::Border)), rounding);
			const float line = ImGui::GetTextLineHeight();
			const float textY = min.y + (height - line) * 0.5f;
			float x = min.x + pad;
			const char* chevron = open ? ICON_FA_CHEVRON_DOWN : ICON_FA_CHEVRON_RIGHT;
			DrawLoggedText(draw, ImVec2(x, textY), ToU32(theme.Get(Token::TextMuted)), chevron);
			x += theme.metrics.Scaled(20.0f);
			DrawLoggedText(draw, ImVec2(x, textY), ToU32(theme.Get(Token::Text)), name.c_str());
			x += ImGui::CalcTextSize(name.c_str()).x + gap;
			const std::string countText = std::to_string(count);
			DrawLoggedText(draw, ImVec2(x, textY), ToU32(theme.Get(Token::TextMuted)), countText.c_str());
			x += ImGui::CalcTextSize(countText.c_str()).x + gap;
			const float statusWidth = status.empty() ? 0.0f : ImGui::CalcTextSize(status.c_str()).x;
			const float hintRoom = bulkMin.x - gap - (status.empty() ? 0.0f : statusWidth + gap) - x;
			if (hintRoom > theme.metrics.Scaled(60.0f))
			{
				const std::string fitted = Fit(std::string("\xC2\xB7 ") + hint, hintRoom);
				DrawLoggedText(draw, ImVec2(x, textY), ToU32(theme.Get(Token::TextMuted)), fitted.c_str());
			}
			if (!status.empty() && bulkMin.x - gap - statusWidth > x)
				DrawLoggedText(draw, ImVec2(bulkMin.x - gap - statusWidth, textY), ToU32(theme.Get(statusTone)), status.c_str());
			const ImVec2 bulkMax(bulkMin.x + bulkWidth, bulkMin.y + bulkHeight);
			if (bulkHovered && bulkEnabled)
				draw->AddRectFilled(bulkMin, bulkMax, ToU32(Mix(theme.Get(Token::Surface2), theme.Get(Token::Accent), 0.25f)), theme.metrics.Scaled(6.0f));
			draw->AddRect(bulkMin, bulkMax, ToU32(theme.Get(Token::Border)), theme.metrics.Scaled(6.0f));
			DrawLoggedText(draw, ImVec2(bulkMin.x + pad, bulkMin.y + (bulkHeight - line) * 0.5f), ToU32(theme.Get(bulkEnabled ? Token::TextSecondary : Token::TextMuted)), bulkLabel);
			return result;
		}
	}

	bool GUI_RedSquirrelFlowLibrary::GroupOpen(const std::string& group) const
	{
		const auto found = viewState.open.find(group);
		return (found != viewState.open.end() ? found->second : group == "Pinned");
	}

	void GUI_RedSquirrelFlowLibrary::SetGroupOpen(const std::string& group, bool open)
	{
		viewState.open[group] = open;
		SaveView();
	}

	void GUI_RedSquirrelFlowLibrary::CollapseAll()
	{
		for (const std::string& name : PlaybookGroupNames())
			viewState.open[name] = false;
		allRows.clear();
		SaveView();
	}

	void GUI_RedSquirrelFlowLibrary::SetPinned(const std::string& key, bool on)
	{
		if (on)
			viewState.pinned.insert(key);
		else
			viewState.pinned.erase(key);
		SaveView();
	}

	void GUI_RedSquirrelFlowLibrary::SetHidden(const std::string& key, bool on)
	{
		if (on)
			viewState.hidden.insert(key);
		else
			viewState.hidden.erase(key);
		if (viewState.hidden.empty())
			showHidden = false;   // nothing left to show
		SaveView();
	}

	namespace
	{
		PlaybookViewData ReadPlaybookView()
		{
			PlaybookViewData data;
			const std::optional<nlohmann::json> saved = ReadJsonWithBackup(UserDataFolder() / "playbook-view.json");
			if (!saved || !saved->is_object())
				return data;
			const nlohmann::json pinned = saved->value("pinned", nlohmann::json::array());   // copies: items() and ranges only refer to them
			const nlohmann::json hidden = saved->value("hidden", nlohmann::json::array());
			const nlohmann::json open = saved->value("open", nlohmann::json::object());
			if (pinned.is_array())
				for (const nlohmann::json& item : pinned)
					if (item.is_string())
						data.pinned.insert(item.get<std::string>());
			if (hidden.is_array())
				for (const nlohmann::json& item : hidden)
					if (item.is_string())
						data.hidden.insert(item.get<std::string>());
			if (open.is_object())
				for (const auto& [name, value] : open.items())
					if (value.is_boolean())
						data.open[name] = value.get<bool>();
			return data;
		}
	}

	void GUI_RedSquirrelFlowLibrary::LoadView()
	{
		if (!viewLoaded)
		{
			viewLoaded = true;
			viewRead.Request([] { return std::make_shared<const PlaybookViewData>(ReadPlaybookView()); });   // the file is read on a worker
		}
		if (viewRead.Version() != viewSeen)
		{
			viewSeen = viewRead.Version();
			if (!viewTouched)
				if (const std::shared_ptr<const PlaybookViewData> fromFile = viewRead.Get())
					viewState = *fromFile;   // a change made before the file arrived is newer than the file
		}
	}

	void GUI_RedSquirrelFlowLibrary::SaveView()
	{
		viewTouched = true;
		viewWrite.Request([copy = viewState]
		{
			nlohmann::json open = nlohmann::json::object();
			for (const auto& [name, value] : copy.open)
				open[name] = value;
			const nlohmann::json document = { { "version", 1 }, { "pinned", copy.pinned }, { "hidden", copy.hidden }, { "open", open } };
			std::string error;
			WriteFileAtomic(UserDataFolder() / "playbook-view.json", document.dump(1), error);
			return std::make_shared<const int>(1);
		});
	}

	void GUI_RedSquirrelFlowLibrary::DrawList(const RedSquirrelTheme& theme)
	{
		FlowPresetLibrary* presets = Library();
		if (presets == nullptr)
		{
			EmptyState(theme, ICON_FA_FOLDER_OPEN, LibraryLoading() ? "Reading the playbooks..." : "Open a repository first: the playbooks come with it.");
			return;
		}
		LoadView();
		const std::vector<FlowCardInfo> all = Cards();
		std::size_t shown = 0;
		std::size_t hiddenTotal = 0;
		for (const FlowCardInfo& card : all)
		{
			const bool hidden = IsHidden(card.key);
			hiddenTotal += hidden ? 1 : 0;
			shown += (Matches(card) && (showHidden || !hidden)) ? 1 : 0;
		}

		const float gap = ImGui::GetStyle().ItemSpacing.x;
		const char* newLabel = ICON_FA_PLUS "  New playbook";
		const float newWidth = ImGui::CalcTextSize(newLabel).x + theme.metrics.Scaled(32.0f);
		ImGui::SetNextItemWidth((std::max)(theme.metrics.Scaled(120.0f), ImGui::GetContentRegionAvail().x - newWidth - gap));
		InputHint("##flowSearch", ICON_FA_MAGNIFYING_GLASS "  Search playbooks and tags", search);
		if (ImGui::IsItemHovered())
			ImGui::SetTooltip("Matches the name, description, section, status and tags");
		ImGui::SameLine();
		if (PrimaryButton(theme, newLabel))
			AskKey(Request::New, "");
		if (ImGui::IsItemHovered())
			ImGui::SetTooltip("A blank playbook with Start and End; New from template below starts from a copy of a ready one");
		DrawNewPicker(theme, all);

		// The quick filters, wrapping when the list is narrow: one is on at a time; Show hidden is its own switch.
		const float rowRight = ImGui::GetCursorScreenPos().x + ImGui::GetContentRegionAvail().x;
		bool firstChip = true;
		const auto filterChip = [&](const std::string& text, bool active, const char* id)
		{
			const std::string label = (active ? std::string(ICON_FA_CHECK "  ") : std::string()) + text + "##" + id;
			const float width = ImGui::CalcTextSize(label.c_str(), nullptr, true).x + ImGui::GetStyle().FramePadding.x * 2.0f;
			if (!firstChip && ImGui::GetItemRectMax().x + ImGui::GetStyle().ItemSpacing.x + width <= rowRight)
				ImGui::SameLine();
			firstChip = false;
			return ChipButton(theme, label.c_str());
		};
		if (filterChip("All", quick.empty(), "quickAll"))
			quick.clear();
		if (filterChip("Verified", quick == "verified", "quickVerified"))
			quick = (quick == "verified" ? std::string() : std::string("verified"));
		if (filterChip("No model", quick == "nomodel", "quickNoModel"))
			quick = (quick == "nomodel" ? std::string() : std::string("nomodel"));
		if (filterChip("Ran this week", quick == "week", "quickWeek"))
			quick = (quick == "week" ? std::string() : std::string("week"));
		if (hiddenTotal > 0 && filterChip("Show hidden " + std::to_string(hiddenTotal), showHidden, "showHidden"))
			showHidden = !showHidden;
		if (ImGui::IsItemHovered() && hiddenTotal > 0)
			ImGui::SetTooltip("List the playbooks you hid, in a group of their own");

		const float reloadWidth = ImGui::GetFrameHeight() + theme.metrics.Scaled(12.0f);
		const char* collapseLabel = "Collapse all##collapseAll";
		const float collapseWidth = ImGui::CalcTextSize(collapseLabel, nullptr, true).x + ImGui::GetStyle().FramePadding.x * 2.0f;
		ImGui::SetNextItemWidth((std::max)(theme.metrics.Scaled(100.0f), ImGui::GetContentRegionAvail().x - reloadWidth - collapseWidth - gap * 3.0f));
		if (ImGui::BeginCombo("##flowTag", tag.empty() ? "Any tag" : tag.c_str()))
		{
			if (MotionSelectable("Any tag", tag.empty()))
				tag.clear();
			for (const std::string& name : presets->Tags())
				if (name.rfind("future:", 0) != 0 && MotionSelectable(name.c_str(), name == tag))
					tag = name;
			ImGui::EndCombo();
		}
		ImGui::SameLine();
		if (ChipButton(theme, collapseLabel))
			CollapseAll();
		if (ImGui::IsItemHovered())
			ImGui::SetTooltip("Close every group");
		ImGui::SameLine();
		if (ChipButton(theme, ICON_FA_ROTATE "##libraryReload"))
		{
			presetLoader.Reload(session);
			StartFeedbackLoad();
		}
		if (ImGui::IsItemHovered())
			ImGui::SetTooltip("Read the playbooks again");

		// Where the groups are drawn from the cards: one group per card, the empty ones left out.
		std::vector<GroupRows> groups;
		for (const std::string& name : PlaybookGroupNames())
			groups.push_back({ name, {} });
		for (const FlowCardInfo& card : all)
		{
			const bool hidden = IsHidden(card.key);
			if (!Matches(card) || (hidden && !showHidden))
				continue;
			const std::string group = PlaybookGroupOf(card, IsPinned(card.key), hidden);
			const auto found = std::find_if(groups.begin(), groups.end(), [&](const GroupRows& rows) { return (rows.name == group); });
			if (found != groups.end())
				found->cards.push_back(&card);
		}
		const std::size_t groupCount = static_cast<std::size_t>(std::count_if(groups.begin(), groups.end(), [](const GroupRows& rows) { return !rows.cards.empty(); }));

		ImGui::AlignTextToFramePadding();
		std::string summary = Filtered() ? std::to_string(shown) + " of " + std::to_string(all.size()) + " playbooks" : std::to_string(all.size()) + " playbooks";
		summary += " \xC2\xB7 " + std::to_string(groupCount) + (groupCount == 1 ? " group" : " groups");
		if (hiddenTotal > 0)
			summary += " \xC2\xB7 " + std::to_string(hiddenTotal) + " hidden";
		TextColoredWrapped(ToVec4(theme.Get(Token::TextMuted)), "%s", summary.c_str());
		if (Filtered())
		{
			ImGui::SameLine();
			if (ChipButton(theme, ICON_FA_XMARK "##clearFilters"))
				ClearFilters();
			if (ImGui::IsItemHovered())
				ImGui::SetTooltip("Clear the search and the filters");
		}
		ImGui::SameLine();
		if (ChipButton(theme, ICON_FA_COPY "  New from template##newFromTemplate"))
			OpenNewPicker(true);
		if (ImGui::IsItemHovered())
			ImGui::SetTooltip("A new playbook that starts as a copy of one of these");

		if (ImGui::BeginChild("##libraryList", ImVec2(0.0f, 0.0f), ImGuiChildFlags_None))
		{
			if (shown == 0)
			{
				EmptyState(theme, ICON_FA_MAGNIFYING_GLASS, all.empty() ? "No playbooks found: they come with RedSquirrel (a presets folder next to the program). You can start your own." : "No playbook matches this search or these filters.");
				if (all.empty())
				{
					if (PrimaryButton(theme, ICON_FA_PLUS "  New playbook##emptyNew"))
						AskKey(Request::New, "");
				}
				else if (SecondaryButton(theme, "Clear search and filters##clearFiltersEmpty"))
					ClearFilters();
			}
			// The playbooks run lately, newest first, to open again in one click; hidden while a search or a filter narrows the list.
			if (!Filtered())
			{
				std::vector<const FlowCardInfo*> recent;
				for (const std::string& recentKey : runs.Recent(4))
				{
					const auto found = std::find_if(all.begin(), all.end(), [&](const FlowCardInfo& card) { return (card.key == recentKey); });
					if (found != all.end())
						recent.push_back(&*found);
				}
				if (!recent.empty())
				{
					SectionLabel(theme, "Recent");
					for (std::size_t index = 0; index < recent.size(); ++index)
					{
						const FlowCardInfo& card = *recent[index];
						const std::string label = Fit(card.name, theme.metrics.Scaled(160.0f)) + "##recentChip" + std::to_string(index);
						const float chipWidth = ImGui::CalcTextSize(label.c_str(), nullptr, true).x + ImGui::GetStyle().FramePadding.x * 2.0f;
						const float recentRight = ImGui::GetCursorScreenPos().x + ImGui::GetContentRegionAvail().x;   // the cursor is at the row's start
						if (index > 0 && ImGui::GetItemRectMax().x + ImGui::GetStyle().ItemSpacing.x + chipWidth <= recentRight)
							ImGui::SameLine();
						if (ChipButton(theme, label.c_str()))
							Preview(card.key == sheetKey ? std::string() : card.key);
						if (ImGui::IsItemHovered())
							ImGui::SetTooltip("%s: %s \xC2\xB7 %s", card.name.c_str(), card.lastRun.c_str(), ShortTime(card.lastRunAt).c_str());
					}
					GroupSeparator(theme);
				}
			}

			// A search or a filter opens every group that has a match, so nothing it found hides behind a closed header.
			const bool narrowing = Filtered();
			const bool modelsConnected = RedSquirrelCapabilities::Check(Feature::ModelChains).allowed;
			const std::string selectedKey = markKey.empty() ? sheetKey : markKey;
			for (GroupRows& group : groups)
			{
				const bool pinnedHint = (group.name == "Pinned" && group.cards.empty() && !narrowing);
				if (group.cards.empty() && !pinnedHint)
					continue;
				ImGui::PushID(group.name.c_str());
				const bool wanted = !scrollKey.empty() && std::any_of(group.cards.begin(), group.cards.end(), [&](const FlowCardInfo* card) { return (card->key == scrollKey); });
				const bool open = (narrowing || wanted || GroupOpen(group.name));
				Token statusTone = Token::TextMuted;
				const std::string status = GroupStatus(group.name, group.cards, modelsConnected, statusTone);
				const bool isHiddenGroup = (group.name == "Hidden");
				const HeaderResult header = DrawGroupHeader(theme, group.name, open, group.cards.size(), GroupHint(group.name), status, statusTone,
					isHiddenGroup ? "Show" : "Hide", !group.cards.empty());
				if (header.toggled && !narrowing)
					SetGroupOpen(group.name, !GroupOpen(group.name));
				if (header.bulk)
					for (const FlowCardInfo* card : group.cards)
						SetHidden(card->key, !isHiddenGroup);
				if (open)
				{
					if (pinnedHint)
						TextDisabledWrapped("Nothing pinned yet: open a playbook and press Pin to keep it here.");
					const bool everything = (narrowing || wanted || allRows.count(group.name) != 0);
					const std::size_t limit = everything ? group.cards.size() : (std::min)(group.cards.size(), kRowsBeforeMore);
					const float rowWidth = ImGui::GetContentRegionAvail().x;
					for (std::size_t index = 0; index < limit; ++index)
					{
						const FlowCardInfo& card = *group.cards[index];
						const RowResult row = DrawPlaybookRow(theme, card, rowWidth, card.key == selectedKey, IsHidden(card.key));
						if (!scrollKey.empty() && card.key == scrollKey)
						{
							ImGui::SetScrollHereY(0.5f);
							scrollKey.clear();
						}
						if (row.run)
						{
							// The same request as Run in the preview. When it cannot run, the preview opens and says why.
							const std::string problem = AskKey(Request::Run, card.key);
							notice = problem;
							noticeWarns = !problem.empty();
							if (!problem.empty() && card.key != sheetKey)
								Preview(card.key);
						}
						else if (row.hide)
							SetHidden(card.key, !IsHidden(card.key));
						else if (row.open)
							Preview(card.key == sheetKey ? std::string() : card.key);
					}
					if (!narrowing && group.cards.size() > kRowsBeforeMore)
					{
						if (limit < group.cards.size())
						{
							if (ChipButton(theme, ("Show all " + std::to_string(group.cards.size()) + "##more").c_str()))
								allRows.insert(group.name);
						}
						else if (ChipButton(theme, "Show fewer##less"))
							allRows.erase(group.name);
					}
				}
				ImGui::PopID();
				ImGui::Dummy(ImVec2(0.0f, theme.metrics.Space(1) * 0.5f));
			}
			ImGui::Dummy(ImVec2(0.0f, theme.metrics.Space(4)));
			scrollKey.clear();   // not in the list (filtered out): no scrolling later, for a card that turns up
		}
		ImGui::EndChild();
	}
}

#include "GUI_RedSquirrelActionLogTab.h"

#include <algorithm>
#include <cstdio>
#include <ctime>
#include <fstream>
#include <sstream>
#include <thread>

#include "GUI_RedSquirrelBlocks.h"
#include "GUI_RedSquirrelWidgets.h"
#include "IconsFontAwesome7.h"
#include "RedSquirrelPaths.h"
#include "RedSquirrelThreads.h"
#include "RedSquirrelUiBackground.h"
#include "RedSquirrelUserData.h"
#include "imgui.h"

namespace redsquirrel
{
	namespace
	{
		constexpr std::size_t kMostRowsKept = 500;      // the timeline keeps this many newest matches; the export takes up to kMostRowsExported
		constexpr std::size_t kMostRowsExported = 5000;
		constexpr std::size_t kMemoryRows = 2000;

		const ActionKind kAllKinds[] = { ActionKind::Outbound, ActionKind::Process, ActionKind::File, ActionKind::Clipboard, ActionKind::Job, ActionKind::Ado,
			ActionKind::Git, ActionKind::Apace };
		const ActionSource kAllSources[] = { ActionSource::Person, ActionSource::Chain, ActionSource::Background };

		int BitCount(std::uint32_t value)
		{
			int count = 0;
			for (; value != 0; value &= (value - 1))
				++count;
			return count;
		}

		std::uint32_t AllKindBits()
		{
			std::uint32_t bits = 0;
			for (const ActionKind kind : kAllKinds)
				bits |= ActionKindBit(kind);
			return bits;
		}

		std::uint32_t AllSourceBits()
		{
			std::uint32_t bits = 0;
			for (const ActionSource source : kAllSources)
				bits |= ActionSourceBit(source);
			return bits;
		}

		ChipState ChipOfResult(const std::string& result)
		{
			if (result.rfind("refused", 0) == 0 || result.rfind("failed", 0) == 0 || result.rfind("not started", 0) == 0)
				return ChipState::Bad;
			return ChipState::Ok;
		}

		// 20261118-145920, the local time, for file names.
		std::string FileStamp()
		{
			const std::time_t now = std::time(nullptr);
			std::tm local{};
#ifdef _WIN32
			localtime_s(&local, &now);
#else
			localtime_r(&now, &local);
#endif
			char text[32];
			std::strftime(text, sizeof(text), "%Y%m%d-%H%M%S", &local);
			return text;
		}

		std::string KindLabelOf(std::uint32_t kindBits)
		{
			if (kindBits == AllKindBits())
				return "All kinds";
			for (const ActionKind kind : kAllKinds)
				if (kindBits == ActionKindBit(kind))
					return ActionKindName(kind);
			return "Several kinds";
		}
	}

	GUI_RedSquirrelActionLogTab::GUI_RedSquirrelActionLogTab() = default;
	GUI_RedSquirrelActionLogTab::~GUI_RedSquirrelActionLogTab() = default;

	void GUI_RedSquirrelActionLogTab::Start()
	{
		if (started)
			return;
		started = true;
		const std::filesystem::path folder = hooks.userDataFolder ? hooks.userDataFolder() : UserDataFolder();
		UiBackground::Instance().Post([shared = shared, folder]
		{
			shared->loadedCards.Publish(std::make_shared<const std::vector<MyRunCard>>(LoadMyRuns(folder)));
		});
	}

	void GUI_RedSquirrelActionLogTab::ReadScriptNames()
	{
		const std::string root = hooks.repositoryRoot ? hooks.repositoryRoot() : std::string();
		if (root == scriptsFor)
			return;
		scriptsFor = root;
		UiBackground::Instance().Post([shared = shared, root]
		{
			std::vector<std::string> names;
			if (!root.empty())
			{
				std::ifstream stream(FromUtf8(root) / "tests" / "ui" / "suite.json", std::ios::binary);
				std::ostringstream text;
				text << stream.rdbuf();
				const nlohmann::json suite = nlohmann::json::parse(text.str(), nullptr, false);
				if (suite.is_object() && suite.contains("scripts") && suite["scripts"].is_array())
					for (const nlohmann::json& script : suite["scripts"])
						if (script.is_object() && script.contains("name") && script["name"].is_string())
							names.push_back(script["name"].get<std::string>());
			}
			shared->scriptNames.Publish(std::make_shared<const std::vector<std::string>>(std::move(names)));
		});
	}

	void GUI_RedSquirrelActionLogTab::Frame()
	{
		Start();
		ReadScriptNames();
		if (shared->loadedCards.Version() != cardsSeen)
		{
			cardsSeen = shared->loadedCards.Version();
			if (const std::shared_ptr<const std::vector<MyRunCard>> loaded = shared->loadedCards.Get())
				if (cards.empty())
					cards = *loaded;   // what was saved; a card added before the file was read stays
		}
		const std::uint64_t revision = ActionLogRevision();
		if (revision != seenRevision || dirty)
			Refresh();
		seenRevision = revision;
	}

	void GUI_RedSquirrelActionLogTab::Refresh()
	{
		dirty = false;
		everything = ActionLogRecent(kMemoryRows);
		timeline = ActionTimeline(everything, filter, kMostRowsKept);
		counts = CountActions(timeline);
		lastOfKind.clear();
		detailHidden = 0;
		for (const ActionEntry& entry : everything)   // oldest first, so the last one written wins
		{
			lastOfKind[ActionKindName(entry.kind)] = entry.target + " | " + entry.result;
			if (entry.level == ActionLevel::Detail)
				++detailHidden;
		}
	}

	std::string GUI_RedSquirrelActionLogTab::FilterText() const
	{
		std::string text;
		if ((filter.kinds & AllKindBits()) != AllKindBits())
		{
			text += "kinds:";
			for (const ActionKind kind : kAllKinds)
				if ((filter.kinds & ActionKindBit(kind)) != 0)
					text += std::string(" ") + ActionKindName(kind);
		}
		if ((filter.sources & AllSourceBits()) != AllSourceBits())
		{
			text += (text.empty() ? "" : "; ") + std::string("sources:");
			for (const ActionSource source : kAllSources)
				if ((filter.sources & ActionSourceBit(source)) != 0)
					text += std::string(" ") + ActionSourceName(source);
		}
		if (!filter.text.empty())
			text += (text.empty() ? "" : "; ") + ("search: " + filter.text);
		if (filter.showDetail)
			text += (text.empty() ? "" : "; ") + std::string("with detail");
		if (filter.notOkOnly)
			text += (text.empty() ? "" : "; ") + std::string("not ok only");
		return text;
	}

	MyRunContext GUI_RedSquirrelActionLogTab::Context() const
	{
		MyRunContext context = hooks.runContext ? hooks.runContext() : MyRunContext();
		if (const std::shared_ptr<const std::vector<std::string>> names = shared->scriptNames.Get())
			context.scriptNames = *names;
		return context;
	}

	const MyRunCard* GUI_RedSquirrelActionLogTab::FindCard(const std::string& idOrName) const
	{
		for (const MyRunCard& card : cards)
			if (card.id == idOrName || card.name == idOrName)
				return &card;
		return nullptr;
	}

	std::string GUI_RedSquirrelActionLogTab::SetFilter(const std::string& kinds, const std::string& sources, const std::string& text, const std::string& detail)
	{
		ActionFilter next = filter;
		if (!ActionFilterKindsFromText(next, kinds))
			return "Unknown kind in \"" + kinds + "\": use outbound, process, file, clipboard, job, ado, git, apace or all.";
		if (!ActionFilterSourcesFromText(next, sources))
			return "Unknown source in \"" + sources + "\": use person, chain, background or all.";
		next.text = text;
		next.showDetail = (detail == "yes" || detail == "on" || detail == "true");
		filter = next;
		std::snprintf(searchText, sizeof(searchText), "%s", text.c_str());
		dirty = true;
		return {};
	}

	std::string GUI_RedSquirrelActionLogTab::Export()
	{
		const std::filesystem::path folder = hooks.exportFolder ? hooks.exportFolder() : std::filesystem::path();
		if (folder.empty())
			return "There is no Reports folder to export to.";
		const std::string stamp = hooks.stamp ? hooks.stamp() : FileStamp();
		const std::vector<ActionEntry> rows = ActionTimeline(everything, filter, kMostRowsExported);
		const std::string filterText = FilterText();
		const std::filesystem::path csvFile = folder / ("actions-" + stamp + ".csv");
		const std::filesystem::path markdownFile = folder / ("actions-" + stamp + ".md");
		{
			std::scoped_lock lock(shared->mutex);
			shared->notice = "Saving " + ToUtf8(csvFile.filename()) + " and " + ToUtf8(markdownFile.filename()) + " ...";
			shared->exportDone = false;
		}
		notice = "Saving the action log ...";
		// The texts are built and the files written on a worker; the page picks the answer up in Frame.
		UiBackground::Instance().Post([shared = shared, rows, filterText, csvFile, markdownFile]
		{
			std::error_code ignored;
			std::filesystem::create_directories(csvFile.parent_path(), ignored);
			std::string problem;
			const bool csvWritten = WriteFileAtomic(csvFile, ActionLogCsv(rows), problem, false);
			const bool markdownWritten = csvWritten && WriteFileAtomic(markdownFile, ActionLogMarkdown(rows, "RedSquirrel action log", filterText), problem, false);
			std::scoped_lock lock(shared->mutex);
			shared->exportDone = true;
			shared->exportCsv = csvWritten ? ToUtf8(csvFile) : std::string();
			shared->exportMarkdown = markdownWritten ? ToUtf8(markdownFile) : std::string();
			shared->notice = markdownWritten ? "Saved " + ToUtf8(csvFile.filename()) + " and " + ToUtf8(markdownFile.filename()) + " in the Reports folder." : problem;
		});
		return {};
	}

	std::string GUI_RedSquirrelActionLogTab::AddRun(const std::string& name, const std::string& kind, const std::string& target)
	{
		MyRunCard card;
		card.name = name;
		card.target = target;
		if (!MyRunKindFromName(kind, card.kind))
			return "Unknown kind \"" + kind + "\": use test_filter, click_script, chain or run_apace.";
		if (const std::string problem = ValidateMyRun(card); !problem.empty())
			return problem;
		card.id = NewMyRunId(cards);
		cards.push_back(card);
		SaveCards();
		notice = "Added " + card.name + ".";
		return {};
	}

	std::string GUI_RedSquirrelActionLogTab::RemoveRun(const std::string& idOrName)
	{
		const MyRunCard* found = FindCard(idOrName);
		if (found == nullptr)
			return "There is no card " + idOrName + ".";
		const std::string id = found->id;
		cards.erase(std::remove_if(cards.begin(), cards.end(), [&id](const MyRunCard& card) { return card.id == id; }), cards.end());
		SaveCards();
		return {};
	}

	std::string GUI_RedSquirrelActionLogTab::RunCardNamed(const std::string& idOrName)
	{
		const MyRunCard* found = FindCard(idOrName);
		if (found == nullptr)
			return (notice = "There is no card " + idOrName + ".");
		const MyRunCard card = *found;
		if (const std::string reason = MyRunBlockedReason(card, Context()); !reason.empty())
			return (notice = reason);
		const std::string problem = hooks.runCard ? hooks.runCard(card) : std::string("My runs is not available here.");
		notice = problem.empty() ? "Started " + card.name + "." : problem;
		return problem;
	}

	void GUI_RedSquirrelActionLogTab::SaveCards()
	{
		const std::filesystem::path folder = hooks.userDataFolder ? hooks.userDataFolder() : UserDataFolder();
		UiBackground::Instance().Post([shared = shared, folder, copy = cards]
		{
			std::string error;
			if (!SaveMyRuns(folder, copy, error))
			{
				std::scoped_lock lock(shared->mutex);
				shared->notice = error;
			}
		});
	}

	nlohmann::json GUI_RedSquirrelActionLogTab::StateJson() const
	{
		nlohmann::json json = { { "actionlog_total", everything.size() }, { "actionlog_shown", timeline.size() }, { "actionlog_detail_hidden", filter.showDetail ? 0 : detailHidden },
			{ "actionlog_failed", counts.refused }, { "actionlog_myruns", cards.size() }, { "actionlog_writer_on_ui", ActionLogWriterThread() == std::this_thread::get_id() ? "yes" : "no" },
			{ "actionlog_filter", FilterText() }, { "actionlog_local_only", "yes" } };
		std::string names;
		for (const MyRunCard& card : cards)
			names += (names.empty() ? "" : ",") + card.name;
		json["actionlog_myrun_names"] = names;
		for (const ActionKind kind : kAllKinds)
		{
			const std::string name = ActionKindName(kind);
			const auto last = lastOfKind.find(name);
			json["actionlog_has_" + name] = (last != lastOfKind.end() ? "yes" : "no");
			json["actionlog_last_" + name] = (last != lastOfKind.end() ? last->second : std::string());
		}
		std::scoped_lock lock(shared->mutex);
		json["actionlog_notice"] = shared->notice;
		json["actionlog_export_csv"] = shared->exportCsv;
		json["actionlog_export_md"] = shared->exportMarkdown;
		json["actionlog_export_done"] = shared->exportDone ? "yes" : "no";
		return json;
	}

	void GUI_RedSquirrelActionLogTab::DrawSection(const RedSquirrelTheme& theme)
	{
		PageHeader(theme, ICON_FA_TIMELINE, "Action log",
			"Everything RedSquirrel does outward and every action it takes, with the time, who asked and how it ended. Secrets are hidden. It stays on this PC.");
		{
			// Picked up from a worker: the answer of a save or an export.
			std::scoped_lock lock(shared->mutex);
			if (shared->notice != sharedNoticeSeen)
			{
				sharedNoticeSeen = shared->notice;
				notice = sharedNoticeSeen;
			}
		}
		DrawTimeline(theme);
		DrawNightly(theme);
		DrawMyRuns(theme);
	}

	void GUI_RedSquirrelActionLogTab::DrawTimeline(const RedSquirrelTheme& theme)
	{
		const std::vector<HeaderChip> chips = { HeaderChip{ std::to_string(timeline.size()) + " shown", ChipState::Info },
			HeaderChip{ std::to_string(counts.refused) + " refused or failed", counts.refused > 0 ? ChipState::Warn : ChipState::Neutral } };
		if (BeginSectionCard(theme, "##logTimeline", "Timeline", chips, ICON_FA_TIMELINE))
		{
			// Filters: kind, source, a search, the housekeeping entries.
			const std::uint32_t kindBits = filter.kinds & AllKindBits();
			const std::string kindLabel = KindLabelOf(kindBits);
			ImGui::SetNextItemWidth(theme.metrics.Scaled(150.0f));
			if (ImGui::BeginCombo("##logKind", kindLabel.c_str()))
			{
				if (MotionSelectable("All kinds", kindBits == AllKindBits()))
				{
					filter.kinds = 0xFFFFFFFFu;
					dirty = true;
				}
				for (const ActionKind kind : kAllKinds)
					if (MotionSelectable(ActionKindName(kind), kindBits == ActionKindBit(kind)))
					{
						filter.kinds = ActionKindBit(kind);
						dirty = true;
					}
				ImGui::EndCombo();
			}
			ImGui::SameLine();
			const std::uint32_t sourceBits = filter.sources & AllSourceBits();
			std::string sourceLabel = "All sources";
			if (sourceBits != AllSourceBits())
			{
				sourceLabel = "Several sources";
				for (const ActionSource source : kAllSources)
					if (sourceBits == ActionSourceBit(source))
						sourceLabel = ActionSourceName(source);
			}
			ImGui::SetNextItemWidth(theme.metrics.Scaled(150.0f));
			if (ImGui::BeginCombo("##logSource", sourceLabel.c_str()))
			{
				if (MotionSelectable("All sources", sourceBits == AllSourceBits()))
				{
					filter.sources = 0xFFFFFFFFu;
					dirty = true;
				}
				for (const ActionSource source : kAllSources)
					if (MotionSelectable(ActionSourceName(source), sourceBits == ActionSourceBit(source)))
					{
						filter.sources = ActionSourceBit(source);
						dirty = true;
					}
				ImGui::EndCombo();
			}
			ImGui::SameLine();
			const bool notOkOnly = filter.notOkOnly;
			if (notOkOnly)
				ImGui::PushStyleColor(ImGuiCol_Text, ToVec4(theme.Get(Token::Error)));
			ImGui::SetNextItemWidth(theme.metrics.Scaled(130.0f));
			if (ImGui::BeginCombo("##logSource", notOkOnly ? "Not ok only" : "Every result"))
			{
				if (MotionSelectable("Every result", !notOkOnly))
				{
					filter.notOkOnly = false;
					dirty = true;
				}
				if (MotionSelectable("Not ok only", notOkOnly))
				{
					filter.notOkOnly = true;
					dirty = true;
				}
				ImGui::EndCombo();
				if (notOkOnly)
					ImGui::PopStyleColor();
			}
			ImGui::SameLine();
			ImGui::SetNextItemWidth(theme.metrics.Scaled(260.0f));
			if (ImGui::InputTextWithHint("##logSearch", "Search target, result, note", searchText, sizeof(searchText)))
			{
				filter.text = searchText;
				dirty = true;
			}
			ImGui::SameLine();
			bool withDetail = filter.showDetail;
			if (ImGui::Checkbox("Show detail##logDetail", &withDetail))
			{
				filter.showDetail = withDetail;
				dirty = true;
			}
			if (ImGui::IsItemHovered())
				ImGui::SetTooltip("Housekeeping entries: settings, autosave and cache writes. Hidden unless you ask.");
			ImGui::SameLine();
			if (SecondaryButton(theme, ICON_FA_FILE_EXPORT "  Export##logExport"))
				Export();
			if (ImGui::IsItemHovered())
				ImGui::SetTooltip("Writes what the timeline shows as CSV and Markdown into the Reports folder, to hand to IT.");
			if (!notice.empty())
				TextDisabledWrapped("%s", notice.c_str());
			ImGui::Spacing();
			if (timeline.empty())
				EmptyState(theme, ICON_FA_TIMELINE, everything.empty() ? "Nothing yet. Fetch, copy or run something and it shows here." : "Nothing matches the filter.");
			else if (ImGui::BeginTable("##logTable", 6, ImGuiTableFlags_RowBg | ImGuiTableFlags_SizingStretchProp | ImGuiTableFlags_ScrollY | ImGuiTableFlags_BordersInnerV,
				ImVec2(0.0f, theme.metrics.Scaled(340.0f))))
			{
				ImGui::TableSetupScrollFreeze(0, 1);
				ImGui::TableSetupColumn("Time", ImGuiTableColumnFlags_WidthFixed, ImGui::CalcTextSize("2026-11-18 14:59:20").x + 2.0f * ImGui::GetStyle().CellPadding.x);
				ImGui::TableSetupColumn("Source", ImGuiTableColumnFlags_WidthFixed, ImGui::CalcTextSize("background").x + 2.0f * ImGui::GetStyle().CellPadding.x);
				ImGui::TableSetupColumn("Kind", ImGuiTableColumnFlags_WidthFixed, ImGui::CalcTextSize("clipboard").x + 2.0f * ImGui::GetStyle().CellPadding.x);
				ImGui::TableSetupColumn("Target", ImGuiTableColumnFlags_WidthStretch, 5.0f);
				ImGui::TableSetupColumn("Result", ImGuiTableColumnFlags_WidthStretch, 3.0f);
				ImGui::TableSetupColumn("Took", ImGuiTableColumnFlags_WidthFixed, ImGui::CalcTextSize("2 min 59 s").x + 2.0f * ImGui::GetStyle().CellPadding.x);
				ImGui::TableHeadersRow();
				ImGuiListClipper clipper;
				clipper.Begin(static_cast<int>(timeline.size()));
				while (clipper.Step())
					for (int row = clipper.DisplayStart; row < clipper.DisplayEnd; ++row)
					{
						const ActionEntry& entry = timeline[static_cast<std::size_t>(row)];
						ImGui::TableNextRow();
						ImGui::TableNextColumn();
						ImGui::TextUnformatted(ActionLocalTimeText(entry).c_str());
						if (ImGui::IsItemHovered())
							ImGui::SetTooltip("UTC %s", ActionUtcTimeText(entry).c_str());
						ImGui::TableNextColumn();
						ImGui::TextUnformatted(ActionSourceName(entry.source));
						ImGui::TableNextColumn();
						ImGui::TextUnformatted(ActionKindName(entry.kind));
						ImGui::TableNextColumn();
						ImGui::TextUnformatted(entry.target.c_str());
						if (ImGui::IsItemHovered() && (!entry.note.empty() || entry.target.size() > 60))
							ImGui::SetTooltip("%s%s%s", entry.target.c_str(), entry.note.empty() ? "" : "\n", entry.note.c_str());
						ImGui::TableNextColumn();
						const ImVec4 tone = ToVec4(theme.Get(ChipOfResult(entry.result) == ChipState::Bad ? Token::Error : Token::TextSecondary));
						ImGui::TextColored(tone, "%s", entry.result.c_str());
						ImGui::TableNextColumn();
						ImGui::TextUnformatted(ActionDurationText(entry.durationMillis).c_str());
					}
				ImGui::EndTable();
			}
		}
		EndSectionCard();
	}

	void GUI_RedSquirrelActionLogTab::DrawNightly(const RedSquirrelTheme& theme)
	{
		if (BeginSectionCard(theme, "##logNightly", "Nightly", {}, ICON_FA_MOON))
		{
			const std::string line = hooks.nightlyLine ? hooks.nightlyLine() : std::string("The Nightly check is not available here.");
			TextDisabledWrapped("%s", line.c_str());
			if (SecondaryButton(theme, "Open Nightly##logOpenNightly") && hooks.openNightly)
				hooks.openNightly();
		}
		EndSectionCard();
	}

	void GUI_RedSquirrelActionLogTab::DrawMyRuns(const RedSquirrelTheme& theme)
	{
		if (BeginSectionCard(theme, "##logMyRuns", "My runs", { HeaderChip{ std::to_string(cards.size()), cards.empty() ? ChipState::Neutral : ChipState::Info } }, ICON_FA_PLAY))
		{
			TextDisabledWrapped("Cards to run again with one click: a test filter, a click script, a playbook or Run APACE. Only what this build and your settings allow can run. Saved on this PC.");
			ImGui::Spacing();
			const MyRunContext context = Context();
			if (cards.empty())
				EmptyState(theme, ICON_FA_PLAY, "No cards yet. Add one below.");
			std::string removeId;
			for (const MyRunCard& card : cards)
			{
				ImGui::PushID(card.id.c_str());
				ImGui::AlignTextToFramePadding();
				ImGui::TextUnformatted(card.name.c_str());
				ImGui::SameLine();
				TextDisabledWrapped("%s%s%s", MyRunKindLabel(card.kind), card.target.empty() ? "" : ": ", card.target.c_str());
				const std::string reason = MyRunBlockedReason(card, context);
				if (PrimaryButton(theme, ("Run " + card.name + "##runCard").c_str(), reason.empty()))
					RunCardNamed(card.id);
				if (!reason.empty() && ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
					ImGui::SetTooltip("%s", reason.c_str());
				ImGui::SameLine();
				if (IconOnlyButton(ICON_FA_TRASH_CAN "##removeCard", ImVec2(ImGui::GetFrameHeight(), ImGui::GetFrameHeight())))
					removeId = card.id;
				if (ImGui::IsItemHovered())
					ImGui::SetTooltip("Remove this card");
				if (!reason.empty())
					TextDisabledWrapped("Not now: %s", reason.c_str());
				ImGui::PopID();
				GroupSeparator(theme, true);
			}
			if (!removeId.empty())
				RemoveRun(removeId);
			SectionLabel(theme, "New card");
			ImGui::SetNextItemWidth(theme.metrics.Scaled(220.0f));
			ImGui::InputTextWithHint("##newCardName", "Name, e.g. Axis tests", nameText, sizeof(nameText));
			ImGui::SameLine();
			static const char* const kinds[] = { "Test filter", "Click script", "Playbook", "Run APACE" };
			ImGui::SetNextItemWidth(theme.metrics.Scaled(150.0f));
			ImGui::Combo("##newCardKind", &newKind, kinds, 4);
			const MyRunKind kindPicked = newKind == 1 ? MyRunKind::ClickScript : newKind == 2 ? MyRunKind::Chain : newKind == 3 ? MyRunKind::RunApace : MyRunKind::TestFilter;
			if (kindPicked != MyRunKind::RunApace)
			{
				ImGui::SameLine();
				ImGui::SetNextItemWidth(theme.metrics.Scaled(260.0f));
				const char* hint = kindPicked == MyRunKind::TestFilter ? "Axis.*:Watcher.Full*" : kindPicked == MyRunKind::ClickScript ? "script name, e.g. smoke" : "preset id";
				ImGui::InputTextWithHint("##newCardTarget", hint, targetText, sizeof(targetText));
			}
			ImGui::SameLine();
			if (SecondaryButton(theme, "Add card##addCard"))
			{
				const std::string problem = AddRun(nameText, MyRunKindName(kindPicked), kindPicked == MyRunKind::RunApace ? std::string() : std::string(targetText));
				if (!problem.empty())
					notice = problem;
				else
				{
					nameText[0] = '\0';
					targetText[0] = '\0';
				}
			}
			if (!notice.empty())
				TextDisabledWrapped("%s", notice.c_str());
		}
		EndSectionCard();
	}
}

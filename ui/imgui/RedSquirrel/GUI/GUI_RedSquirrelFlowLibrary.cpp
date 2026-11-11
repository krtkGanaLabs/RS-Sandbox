#include "GUI_RedSquirrelFlowLibrary.h"

#include <algorithm>
#include <array>
#include <cctype>

#include "GUI_RedSquirrelThemeRuntime.h"
#include "GUI_RedSquirrelWidgets.h"
#include "IconsFontAwesome7.h"
#include "RedSquirrelCapabilities.h"
#include "RedSquirrelUserData.h"
#include "imgui.h"

namespace redsquirrel
{
	namespace
	{
		// The sections in the order a tester meets them; the flow pack's own sections fold into one.
		const std::array<const char*, 6> kShownSections = { "PR", "Ask & Atlas", "Tests", "Code analysis", "Process", "Flow pack" };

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
	}

	FlowPresetLibrary* GUI_RedSquirrelFlowLibrary::Library()
	{
		if (!session.IsOpen())
			return nullptr;
		if (!library || libraryFor != session.Root())
		{
			// Shipped presets (next to the program, else the source tree), then the team's in the repository.
			libraryFor = session.Root();
			library = std::make_unique<FlowPresetLibrary>(session.FlowFiles().Registry(), PresetFolders(session.Root()), FeedbackFile(UserDataFolder()));
			noteDrafts.clear();
		}
		return library.get();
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
		return (!IsFuture(entry) && (connected || !entry.needsModel));
	}

	bool GUI_RedSquirrelFlowLibrary::Matches(const PresetEntry& entry) const
	{
		if (!section.empty() && ShownSection(entry.section) != section)
			return false;
		if (!tag.empty() && std::find(entry.tags.begin(), entry.tags.end(), tag) == entry.tags.end())
			return false;
		if (search.empty())
			return true;
		const std::string wanted = Lower(search);
		std::string haystack = Lower(entry.id + " " + entry.name + " " + entry.purpose);
		for (const std::string& name : entry.tags)
			haystack += " " + Lower(name);
		return (haystack.find(wanted) != std::string::npos);
	}

	std::vector<PresetEntry> GUI_RedSquirrelFlowLibrary::Shown()
	{
		std::vector<PresetEntry> shown;
		if (FlowPresetLibrary* presets = Library())
			for (const PresetEntry& entry : presets->List())
				if (Matches(entry))
					shown.push_back(entry);
		return shown;
	}

	bool GUI_RedSquirrelFlowLibrary::TakeRequest(Request& what, std::string& id)
	{
		if (pending == Request::None)
			return false;
		what = std::exchange(pending, Request::None);
		id = std::exchange(pendingId, std::string());
		return true;
	}

	std::string GUI_RedSquirrelFlowLibrary::Ask(Request what, const std::string& id)
	{
		FlowPresetLibrary* presets = Library();
		const std::optional<PresetEntry> entry = presets != nullptr ? presets->Find(id) : std::nullopt;
		if (!entry)
			return ("No preset " + id);
		if (IsFuture(*entry))
			return ("This preset is for later: it needs " + NeedsOf(*entry));
		if (what == Request::Run && !Runnable(*entry, RedSquirrelCapabilities::Mode() == ModelMode::Connected))
			return "This preset has a model step; it runs when connected. A dry run works now.";
		pending = what;
		pendingId = id;
		return {};
	}

	std::string GUI_RedSquirrelFlowLibrary::Rate(const std::string& id, int rating, const std::string& note)
	{
		FlowPresetLibrary* presets = Library();
		if (presets == nullptr)
			return "Open a repository first";
		if (!presets->Find(id))
			return ("No preset " + id);
		std::string error;
		if (!presets->SetFeedback(id, (std::clamp)(rating, 0, 5), note, error))
			return error;
		noteDrafts.erase(id);
		return {};
	}

	void GUI_RedSquirrelFlowLibrary::DrawCard(const RedSquirrelTheme& theme, const PresetEntry& entry, bool connected)
	{
		const bool future = IsFuture(entry);
		const ImVec4 muted = ToVec4(theme.Get(Token::TextMuted));
		ImGui::PushID(entry.id.c_str());
		if (BeginFlatCard(theme, "##preset"))
		{
			// A future preset reads as a placeholder: greyed, with what it still needs, and nothing to run.
			if (future)
				ImGui::PushStyleVar(ImGuiStyleVar_Alpha, ImGui::GetStyle().Alpha * 0.55f);
			ImGui::TextUnformatted(entry.name.c_str());
			ImGui::SameLine();
			const std::string status = StatusOf(entry);
			const Token tone = future ? Token::Warning : status == "ready" ? Token::Success : Token::Info;
			StatusChip(theme, status.size() > 48 ? (status.substr(0, 45) + "...").c_str() : status.c_str(), tone);
			if (entry.needsModel)
			{
				ImGui::SameLine();
				StatusChip(theme, ICON_FA_ROBOT "  needs a model", Token::TextMuted);
			}
			if (entry.team)
			{
				ImGui::SameLine();
				StatusChip(theme, "team", Token::TextSecondary);
			}
			if (!entry.purpose.empty())
				TextColoredWrapped(ToVec4(theme.Get(Token::TextSecondary)), "%s", entry.purpose.c_str());
			std::string tags;
			for (const std::string& name : entry.tags)
				if (name.rfind("future", 0) != 0 && name != "beta" && name != "ready")
					tags += (tags.empty() ? "" : "  ·  ") + name;
			if (!tags.empty())
				TextColoredWrapped(muted, "%s", tags.c_str());
			if (future)
				TextColoredWrapped(ToVec4(theme.Get(Token::Warning)), "Needs: %s", NeedsOf(entry).c_str());

			// What can be done with it: open the steps, a dry run (stubs for model and changing steps), a real run. A future
			// preset has none of them until the steps it needs exist.
			if (!future)
			{
				if (ChipButton(theme, ICON_FA_DIAGRAM_PROJECT "  Open##open"))
					Ask(Request::Open, entry.id);
				ImGui::SameLine();
				if (ChipButton(theme, ICON_FA_FLASK "  Dry run##dry"))
					Ask(Request::DryRun, entry.id);
				ImGui::SameLine();
				const bool runnable = Runnable(entry, connected);
				ImGui::BeginDisabled(!runnable);
				if (ChipButton(theme, ICON_FA_PLAY "  Run##run"))
					Ask(Request::Run, entry.id);
				ImGui::EndDisabled();
				if (!runnable && ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
					ImGui::SetTooltip("It has a model step: it runs when connected. Dry run works now.");
				ImGui::SameLine(0.0f, theme.metrics.Space(4));
			}

			// Feedback: a rating of 1 to 5 and a note, saved for the team to read (Settings › Your data › Export).
			const std::optional<PresetFeedback> feedback = library->Feedback(entry.id);
			const int rating = feedback ? feedback->rating : 0;
			ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.0f, 0.0f, 0.0f, 0.0f));
			for (int star = 1; star <= 5; ++star)
			{
				ImGui::PushID(star);
				ImGui::PushStyleColor(ImGuiCol_Text, ToVec4(theme.Get(star <= rating ? Token::Warning : Token::Border)));
				if (ImGui::SmallButton(ICON_FA_STAR))
				{
					const std::string problem = Rate(entry.id, star == rating ? 0 : star, feedback ? feedback->note : std::string());
					notice = problem.empty() ? "Rated " + entry.name + ": " + std::to_string(star == rating ? 0 : star) + " of 5" : problem;
					noticeWarns = !problem.empty();
				}
				ImGui::PopStyleColor();
				if (ImGui::IsItemHovered())
					ImGui::SetTooltip("%d of 5", star);
				ImGui::PopID();
				ImGui::SameLine(0.0f, 2.0f);
			}
			ImGui::PopStyleColor();
			ImGui::NewLine();
			const auto draft = noteDrafts.find(entry.id);
			if (draft == noteDrafts.end())
			{
				if (feedback && !feedback->note.empty())
					TextColoredWrapped(muted, ICON_FA_PEN "  %s", feedback->note.c_str());
				if (Link(theme, "##editNote", feedback && !feedback->note.empty() ? "Edit the note" : "Add a note"))
					noteDrafts[entry.id] = feedback ? feedback->note : std::string();
			}
			else
			{
				ImGui::SetNextItemWidth(-theme.metrics.Scaled(110.0f));
				InputHint("##note", "What worked, what did not", draft->second);
				ImGui::SameLine();
				if (ChipButton(theme, "Save note##saveNote"))
				{
					const std::string problem = Rate(entry.id, rating, draft->second);
					notice = problem.empty() ? "Saved the note on " + entry.name : problem;
					noticeWarns = !problem.empty();
				}
			}
			if (future)
				ImGui::PopStyleVar();
		}
		EndFlatCard();
		ImGui::PopID();
	}

	void GUI_RedSquirrelFlowLibrary::Draw(const RedSquirrelTheme& theme)
	{
		FlowPresetLibrary* presets = Library();
		if (presets == nullptr)
		{
			TextDisabledWrapped("Open a repository first.");
			return;
		}
		const std::vector<PresetEntry> all = presets->List();
		const bool connected = RedSquirrelCapabilities::Mode() == ModelMode::Connected;
		const float sideWidth = theme.metrics.Scaled(230.0f);
		if (ImGui::BeginChild("##librarySide", ImVec2(sideWidth, 0.0f), ImGuiChildFlags_Borders))
		{
			ImGui::TextUnformatted("Sections");
			const auto count = [&](const std::string& shown)
			{
				return std::count_if(all.begin(), all.end(), [&](const PresetEntry& entry) { return (shown.empty() || ShownSection(entry.section) == shown); });
			};
			if (NavRow(theme, "##sectionAll", ICON_FA_LAYER_GROUP, "All", std::to_string(count("")).c_str(), section.empty()))
				section.clear();
			for (const char* shown : kShownSections)
			{
				const auto many = count(shown);
				if (many == 0)
					continue;
				if (NavRow(theme, (std::string("##section") + shown).c_str(), ICON_FA_FOLDER, shown, std::to_string(many).c_str(), section == shown))
					section = shown;
			}
			// A team may bring sections of its own.
			std::vector<std::string> others;
			for (const PresetEntry& entry : all)
			{
				const std::string shown = ShownSection(entry.section);
				if (std::find(kShownSections.begin(), kShownSections.end(), shown) == kShownSections.end()
					&& std::find(others.begin(), others.end(), shown) == others.end())
					others.push_back(shown);
			}
			for (const std::string& shown : others)
				if (NavRow(theme, ("##section" + shown).c_str(), ICON_FA_USERS, shown.c_str(), std::to_string(count(shown)).c_str(), section == shown))
					section = shown;
			ImGui::Spacing();
			ImGui::TextUnformatted("Tag");
			ImGui::SetNextItemWidth(-1.0f);
			if (ImGui::BeginCombo("##flowTag", tag.empty() ? "Any tag" : tag.c_str()))
			{
				if (ImGui::Selectable("Any tag", tag.empty()))
					tag.clear();
				for (const std::string& name : presets->Tags())
					if (name.rfind("future:", 0) != 0 && ImGui::Selectable(name.c_str(), name == tag))
						tag = name;
				ImGui::EndCombo();
			}
			ImGui::Spacing();
			ImGui::SetNextItemWidth(-1.0f);
			InputHint("##flowSearch", ICON_FA_MAGNIFYING_GLASS "  Search presets", search);
			ImGui::Spacing();
			TextDisabledWrapped(ICON_FA_FLASK " Dry run: model and changing steps are stubbed, nothing is sent or written. "
				"Run: offline only presets without a model step. Future presets wait for the steps they name.");
			if (ChipButton(theme, ICON_FA_ROTATE "  Reload##libraryReload"))
				presets->Reload();
		}
		ImGui::EndChild();
		ImGui::SameLine();
		if (ImGui::BeginChild("##libraryList", ImVec2(0.0f, 0.0f), ImGuiChildFlags_None))
		{
			std::size_t shown = 0;
			for (const PresetEntry& entry : all)
				shown += Matches(entry) ? 1 : 0;
			TitleText(theme, section.empty() ? "Flow library" : section.c_str());
			TextColoredWrapped(ToVec4(theme.Get(Token::TextMuted)), "%zu of %zu presets%s%s", shown, all.size(), tag.empty() ? "" : (" · tag " + tag).c_str(),
				search.empty() ? "" : (" · \"" + search + "\"").c_str());
			if (!notice.empty())
				TextColoredWrapped(ToVec4(theme.Get(noticeWarns ? Token::Warning : Token::Success)), "%s", notice.c_str());
			ImGui::Spacing();
			if (shown == 0)
				TextDisabledWrapped(all.empty() ? "No presets found: they come with RedSquirrel (a presets folder next to the program)." : "No preset matches.");
			std::string lastSection;
			for (const PresetEntry& entry : all)
			{
				if (!Matches(entry))
					continue;
				if (entry.section != lastSection)
				{
					lastSection = entry.section;
					ImGui::Spacing();
					SectionTitle(theme, entry.section.c_str());
				}
				DrawCard(theme, entry, connected);
			}
		}
		ImGui::EndChild();
	}
}

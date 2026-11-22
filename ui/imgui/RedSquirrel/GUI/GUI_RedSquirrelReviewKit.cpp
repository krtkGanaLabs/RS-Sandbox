#include "GUI_RedSquirrelReviewKit.h"

#include "RedSquirrelStoryCheck.h"

#include <algorithm>
#include <cfloat>
#include <array>
#include <fstream>
#include <map>

#include "GUI_RedSquirrelThemeRuntime.h"
#include "GUI_RedSquirrelWidgets.h"
#include "GUI_RedSquirrelIcons.h"
#include "IconsFontAwesome7.h"
#include "RedSquirrelCapabilities.h"
#include "GUI_RedSquirrelGreyed.h"
#include "RedSquirrelNotes.h"
#include "RedSquirrelPaths.h"
#include "RedSquirrelWorkState.h"
#include "imgui.h"

namespace redsquirrel
{
	// A small icon in a tone drawn as its own text; the paragraph that follows stays on its line.
	static void LeadIcon(const RedSquirrelTheme& theme, const char* icon, Token tone)
	{
		ImGui::PushStyleColor(ImGuiCol_Text, ToVec4(theme.Get(tone)));
		ImGui::TextUnformatted(icon);
		ImGui::PopStyleColor();
		ImGui::SameLine(0.0f, theme.metrics.Space(2));
	}

	namespace
	{
		std::string Counts(int ahead, int behind)
		{
			std::string text;
			if (ahead > 0)
				text += ICON_FA_ARROW_UP " " + std::to_string(ahead);
			if (behind > 0)
				text += std::string(text.empty() ? "" : "  ") + ICON_FA_ARROW_DOWN " " + std::to_string(behind);
			return text;
		}

		bool IconButton(const RedSquirrelTheme& theme, const char* id, const char* icon, const char* tooltip, bool enabled)
		{
			ImGui::BeginDisabled(!enabled);
			ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, theme.metrics.Scaled(8.0f));
			const bool pressed = IconOnlyButton((std::string(icon) + "##" + id).c_str(), ImVec2(ImGui::GetFrameHeight() * 1.15f, ImGui::GetFrameHeight()));
			ImGui::PopStyleVar();
			ImGui::EndDisabled();
			if (tooltip != nullptr && ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
				ImGui::SetTooltip("%s", tooltip);
			return pressed;
		}

		// "≈ 700 tokens", "≈ 2.7K tokens": one measure everywhere (tokens are what an agent counts), not bytes beside tokens.
		std::string TokenLabel(std::size_t bytes)
		{
			const std::size_t tokens = TokensFor(bytes);
			if (tokens < 1000)
				return ("≈ " + std::to_string(tokens < 100 ? tokens : (tokens + 5) / 10 * 10) + " tokens");
			char text[32];
			std::snprintf(text, sizeof(text), "≈ %.1fK tokens", static_cast<double>(tokens) / 1000.0);
			return text;
		}

		std::string Lower(std::string text)
		{
			std::transform(text.begin(), text.end(), text.begin(), [](unsigned char letter) { return static_cast<char>(std::tolower(letter)); });
			return text;
		}
	}

	namespace
	{
		std::function<std::string(const std::string&)>& StoryNamer()
		{
			static std::function<std::string(const std::string&)> namer;
			return namer;
		}
	}

	void SetBranchStoryNamer(std::function<std::string(const std::string& branch)> namer)
	{
		StoryNamer() = std::move(namer);
	}

	std::string BranchStory(const std::string& branch)
	{
		return (StoryNamer() ? StoryNamer()(branch) : std::string());
	}

	std::string DrawBranchCard(const RedSquirrelTheme& theme, GitWatcher& git, bool withList)
	{
		const GitSnapshot snapshot = git.Snapshot();
		const ImVec4 muted = ToVec4(theme.Get(Token::TextMuted));
		std::string picked;
		if (!snapshot.repository)
		{
			TextColoredWrapped(muted, "%s", snapshot.error.empty() ? "Reading git..." : snapshot.error.c_str());
			return picked;
		}
		ImGui::PushID("##branchCard");
		ImGui::AlignTextToFramePadding();
		TextColoredWrapped(muted, ICON_FA_CODE_BRANCH);
		ImGui::SameLine();
		ImGui::TextUnformatted(snapshot.branch.c_str());
		if (snapshot.aheadOfBase > 0 || snapshot.behindBase > 0)
		{
			ImGui::SameLine();
			TextColoredWrapped(muted, "%s", Counts(snapshot.aheadOfBase, snapshot.behindBase).c_str());
			if (ImGui::IsItemHovered())
				ImGui::SetTooltip("Against %s: %d ahead, %d behind", snapshot.base.c_str(), snapshot.aheadOfBase, snapshot.behindBase);
		}
		if (const std::string story = BranchStory(snapshot.branch); !story.empty())
			TextColoredWrapped(ToVec4(theme.Get(Token::Info)), ICON_FA_BOOKMARK "  %s", story.c_str());
		if (snapshot.uncommitted > 0)
			TextColoredWrapped(muted, "%d changed %s, not committed", snapshot.uncommitted, snapshot.uncommitted == 1 ? "file" : "files");

		// Fetching has one control and one status, in the Git place (top row); here the disabled pull and push stay, and a failure shows.
		IconButton(theme, "pull", ICON_FA_ARROW_DOWN, "Pull in your own tool: you may be in the middle of something here.", false);
		ImGui::SameLine();
		IconButton(theme, "push", ICON_FA_LOCK, "Push is off in this phase; review branches stay on this PC.", false);
		if (const std::string error = git.LastError(); !error.empty())
			TextColoredWrapped(ToVec4(theme.Get(Token::Warning)), "%s", error.c_str());

		if (withList)
		{
			static std::array<char, 96> find{};
			ImGui::SetNextItemWidth(-1.0f);
			ImGui::InputTextWithHint("##findBranch", ICON_FA_MAGNIFYING_GLASS "  Find a branch", find.data(), find.size());
			const std::string wanted = Lower(find.data());
			const auto list = [&](const char* title, const std::vector<GitBranch>& branches)
			{
				int shown = 0;
				for (const GitBranch& branch : branches)
				{
					if (!wanted.empty() && Lower(branch.name).find(wanted) == std::string::npos)
						continue;
					if (shown++ == 0)
						TextColoredWrapped(muted, "%s", title);
					ImGui::PushID(branch.name.c_str());
					const std::string counts = Counts(branch.ahead, branch.behind);
					if (branch.current)
						ImGui::PushStyleColor(ImGuiCol_Text, ToVec4(theme.Get(Token::Accent)));
					if (MotionSelectable(branch.name.c_str(), branch.current))
						picked = branch.name;
					if (branch.current)
						ImGui::PopStyleColor();
					if (ImGui::IsItemHovered())
						ImGui::SetTooltip("%s\nnewest commit %s\nClick to review it against %s", branch.name.c_str(), branch.when.c_str(), snapshot.base.c_str());
					if (!counts.empty())
					{
						ImGui::SameLine(ImGui::GetContentRegionMax().x - ImGui::CalcTextSize(counts.c_str()).x);
						TextColoredWrapped(muted, "%s", counts.c_str());
					}
					ImGui::PopID();
					if (shown >= 40)
						break;
				}
			};
			list("Local", snapshot.local);
			ImGui::Spacing();
			list("Remote", snapshot.remote);
		}
		ImGui::PopID();
		return picked;
	}

	std::string DrawBranchChip(const RedSquirrelTheme& theme, GitWatcher& git)
	{
		const GitSnapshot snapshot = git.Snapshot();
		if (!snapshot.repository)
			return {};
		std::string label = std::string(ICON_FA_CODE_BRANCH "  ") + snapshot.branch;
		if (const int story = StoryFromBranch(snapshot.branch); story > 0)
			label = std::string(ICON_FA_CODE_BRANCH "  #") + std::to_string(story) + "  " + snapshot.branch;   // the title is in the tooltip
		std::string counts = Counts(snapshot.aheadOfBase, snapshot.behindBase);
		if (!counts.empty())
			counts = "   " + counts;
		// The branch's name cut to the chip with an ellipsis, its counts always whole (the full name is in the tooltip).
		const float buttonWidth = (std::max)(1.0f, ImGui::GetContentRegionAvail().x);
		const float room = buttonWidth - ImGui::GetStyle().FramePadding.x * 2.0f - ImGui::CalcTextSize(counts.c_str()).x;
		label = FitToWidth(label, room) + counts;
		ImGui::PushStyleColor(ImGuiCol_Button, ToVec4(theme.Get(Token::Surface1)));
		ImGui::PushStyleVar(ImGuiStyleVar_ButtonTextAlign, ImVec2(0.0f, 0.5f));
		const bool open = MotionButton((label + "##branchChip").c_str(), ImVec2(buttonWidth, 0.0f));
		ImGui::PopStyleVar();
		ImGui::PopStyleColor();
		if (ImGui::IsItemHovered())
		{
			const std::string story = BranchStory(snapshot.branch);
			const std::string error = git.LastError();
			const std::string fetchState = git.Fetching() ? "Fetching..." : !error.empty() ? "Fetch failed: " + error
				: snapshot.lastFetch.empty() ? std::string("Never fetched") : "Fetched " + snapshot.lastFetch;
			ImGui::SetTooltip("Branches: %s against %s%s.\n%s (fetch in the Git place). Click for the list.", snapshot.branch.c_str(), snapshot.base.c_str(),
				story.empty() ? "" : ("\nStory " + story).c_str(), fetchState.c_str());
		}
		if (open)
			ImGui::OpenPopup("##branchPicker");
		std::string picked;
		ImGui::SetNextWindowSize(ImVec2(theme.metrics.Scaled(360.0f), 0.0f));
		if (ImGui::BeginPopup("##branchPicker"))
		{
			picked = DrawBranchCard(theme, git, true);
			if (!picked.empty())
				ImGui::CloseCurrentPopup();
			ImGui::EndPopup();
		}
		return picked;
	}

	namespace
	{
		std::function<std::string(const std::string&)>& BriefWrapper()
		{
			static std::function<std::string(const std::string&)> wrap;
			return wrap;
		}
	}

	void SetBriefWrapper(std::function<std::string(const std::string&)> wrap)
	{
		BriefWrapper() = std::move(wrap);
	}

	std::string WrapBrief(const std::string& brief)
	{
		return (BriefWrapper() ? BriefWrapper()(brief) : brief);
	}

	bool ContextCardButton(const RedSquirrelTheme& theme, const char* id, const std::string& key, const std::string& title,
		const std::function<std::string()>& text)
	{
		WorkState& work = WorkState::Instance();
		const bool inContext = work.HasContextCard(key);
		ImGui::PushStyleColor(ImGuiCol_Button, ToVec4(inContext ? Mix(theme.Get(Token::Surface2), theme.Get(ContextTone()), 0.45f) : theme.Get(Token::Surface2)));
		ImGui::PushStyleColor(ImGuiCol_Text, ToVec4(theme.Get(inContext ? Token::Text : ContextTone())));
		const bool clicked = IconOnlyButton((std::string(ICON_FA_LAYER_GROUP) + std::string(id)).c_str(), ImVec2(ImGui::GetFrameHeight(), 0.0f));
		ImGui::PopStyleColor(2);
		if (ImGui::IsItemHovered())
			ImGui::SetTooltip(inContext ? "In every brief as context. Click to take it out." : "Add this page to every brief as context (Memory, Your cards)");
		if (!clicked)
			return false;
		if (inContext)
			work.RemoveContextCardFor(key);
		else
			work.AddContextCard(title, text(), key);
		return true;
	}

	bool AgentCopyButton(const RedSquirrelTheme& theme, const char* id, const std::string& cacheKey, const BriefMaker& rawMake, const char* saveName)
	{
		// Every brief goes through the prompt contexts, so the size shown is the size copied.
		const BriefMaker make = [&rawMake](bool full, bool askPage) {
			const std::string brief = rawMake(full, askPage);
			return (BriefWrapper() ? BriefWrapper()(brief) : brief);
		};
		static std::map<std::string, std::pair<std::size_t, std::size_t>> sizes;   // key -> small, full
		static double copiedAt = -10.0;
		auto known = sizes.find(cacheKey);
		if (known == sizes.end())
			known = sizes.emplace(cacheKey, std::make_pair(make(false, true).size(), make(true, true).size())).first;
		ImGui::PushID(id);
		const std::string label = ICON_FA_CLIPBOARD "  Copy to agent  " + TokenLabel(known->second.first);
		const bool openPopover = StatusChip(theme, label.c_str(), Token::Accent);
		if (ImGui::IsItemHovered())
			ImGui::SetTooltip("Copies a brief any agent or colleague can read (%s). Nothing is sent from here.", SizeLabel(known->second.first).c_str());
		if (openPopover)
			ImGui::OpenPopup("##agentCopy");
		bool copied = false;
		const float popoverWidth = theme.metrics.Scaled(420.0f);
		ImGui::SetNextWindowSizeConstraints(ImVec2(popoverWidth, 0.0f), ImVec2(popoverWidth, FLT_MAX));
		if (ImGui::BeginPopup("##agentCopy"))
		{
			static int size = 0;
			bool askPage = RedSquirrelCapabilities::Setting("brief_asks_page") != "off";
			static const char* const sizeLabels[] = { "Small", "Full" };
			SegmentedControl(theme, "##briefSize", sizeLabels, 2, &size);
			ImGui::SameLine();
			ImGui::AlignTextToFramePadding();
			const std::size_t bytes = size == 1 ? known->second.second : known->second.first;
			TextDisabledWrapped("%s  (%s)", TokenLabel(bytes).c_str(), SizeLabel(bytes).c_str());
			TextDisabledWrapped(size == 1 ? "Full: everything RedSquirrel found, every caller and file."
				: "Small: the task and the most important findings.");
			ImGui::Spacing();
			if (SwitchRow(theme, "##askPage", "Ask the agent for an Atlas page",
					askPage ? "The brief asks for the answer as one Markdown page. Import page then opens that answer in the Atlas."
							: "A plain brief: the task and what RedSquirrel found.", &askPage))
				RedSquirrelCapabilities::SetSetting("brief_asks_page", askPage ? "on" : "off");
			ImGui::Spacing();
			if (MotionButton(ICON_FA_COPY "  Copy"))
			{
				const std::string brief = make(size == 1, askPage);
				ImGui::SetClipboardText(brief.c_str());
				WorkState::Instance().RememberPrompt("brief", brief);   // Memory lists it under Recent prompts
				copiedAt = ImGui::GetTime();
				copied = true;
				ImGui::CloseCurrentPopup();
			}
			ImGui::SameLine();
			if (MotionButton(ICON_FA_FLOPPY_DISK "  Save .md"))
			{
				const std::filesystem::path file = DefaultDataFolder() / "Share" / (std::string(saveName) + ".md");
				std::error_code error;
				std::filesystem::create_directories(file.parent_path(), error);
				std::ofstream(file, std::ios::binary) << make(size == 1, askPage);
				ImGui::SetClipboardText(ToUtf8(file).c_str());
				copiedAt = ImGui::GetTime();
			}
			if (ImGui::IsItemHovered())
				ImGui::SetTooltip("Saves it under RedSquirrel's Share folder and copies the file's path");
			ImGui::EndPopup();
		}
		if (ImGui::GetTime() - copiedAt < 2.5)
		{
			ImGui::SameLine();
			ImGui::AlignTextToFramePadding();
			TextColoredWrapped(ToVec4(theme.Get(Token::Success)), ICON_FA_CHECK "  Copied");
		}
		ImGui::PopID();
		return copied;
	}

	void ApplyGitSettings(GitWatcher& git)
	{
		const std::string every = RedSquirrelCapabilities::Setting("git_auto_fetch");
		git.SetAutoFetch(std::chrono::seconds(every == "off" || every.empty() ? 0 : std::atoi(every.c_str()) * 60));
	}

	void DrawGitSettings(const RedSquirrelTheme& theme, GitWatcher& git)
	{
		const std::string every = RedSquirrelCapabilities::Setting("git_auto_fetch");
		bool autoFetch = every != "off";
		if (SwitchRow(theme, "##autoFetch", "Fetch automatically",
				"Updates the remote branches while the repository is quiet. Never changes your files or your branch.", &autoFetch))
		{
			RedSquirrelCapabilities::SetSetting("git_auto_fetch", autoFetch ? "2" : "off");
			ApplyGitSettings(git);
		}
		if (autoFetch)
		{
			static const char* const choices[] = { "2 min", "5 min", "15 min" };
			static const char* const values[] = { "2", "5", "15" };
			int chosen = every == "5" ? 1 : every == "15" ? 2 : 0;
			TextDisabledWrapped("Every");
			ImGui::SameLine();
			if (SegmentedControl(theme, "##fetchEvery", choices, 3, &chosen))
			{
				RedSquirrelCapabilities::SetSetting("git_auto_fetch", values[chosen]);
				ApplyGitSettings(git);
			}
		}
		ImGui::Separator();
		bool pull = false;
		SwitchRow(theme, "##pull", "Pull, fast-forward only", "Greyed: pull in your own tool, you may be in the middle of something.", &pull, false);
		ImGui::Separator();
		bool push = false;
		SwitchRow(theme, "##push", ICON_FA_LOCK "  Push", "Off in this phase. Review branches stay on this PC.", &push, false);
		ImGui::Separator();
		bool review = RedSquirrelCapabilities::Setting("review_on_switch") != "off";
		if (SwitchRow(theme, "##reviewOnSwitch", "Review a branch when I switch to it",
				"Builds the review against master in the PR panel. Your checkout is not touched.", &review))
			RedSquirrelCapabilities::SetSetting("review_on_switch", review ? "on" : "off");
	}

	void GUI_RedSquirrelStartSetup::OpenIfAsked()
	{
		if (RedSquirrelCapabilities::Setting("ask_at_start") != "no")
			wantOpen = true;
	}

	void GUI_RedSquirrelStartSetup::Draw(const RedSquirrelTheme& theme, GitWatcher& git, const std::function<void()>& modeChanged)
	{
		if (wantOpen)
		{
			ImGui::OpenPopup("Set up RedSquirrel###startSetup");
			wantOpen = false;
			advanced = false;
			askAgain = RedSquirrelCapabilities::Setting("ask_at_start") != "no";
		}
		const ImGuiViewport* viewport = ImGui::GetMainViewport();
		ImGui::SetNextWindowPos(viewport->GetCenter(), ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
		ImGui::SetNextWindowSize(ImVec2(theme.metrics.Scaled(520.0f), 0.0f));
		ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(theme.metrics.Scaled(26.0f), theme.metrics.Scaled(22.0f)));
		ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, theme.metrics.Scaled(18.0f));
		ImGui::PushStyleColor(ImGuiCol_ModalWindowDimBg, ImVec4(0.04f, 0.04f, 0.05f, 0.62f));
		const bool open = ImGui::BeginPopupModal("Set up RedSquirrel###startSetup", nullptr,
			ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings);
		ImGui::PopStyleColor();
		ImGui::PopStyleVar(2);
		if (!open)
			return;
		const float width = ImGui::GetContentRegionAvail().x;
		ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + width);
		if (ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows) && !ImGui::IsAnyItemActive() && ImGui::IsKeyPressed(ImGuiKey_Escape, false))
		{
			if (advanced)
				advanced = false;   // Esc steps back first
			else
				ImGui::CloseCurrentPopup();
		}
		if (advanced)
		{
			if (Link(theme, "##back", ICON_FA_ARROW_LEFT "  Back"))
				advanced = false;
			ImGui::Spacing();
			TitleText(theme, "Advanced");
			LeadIcon(theme, icons::Note, Token::TextMuted);
			TextDisabledWrapped("Git, for the PR panel. Also in Settings › Mode & Git.");
			ImGui::Spacing();
			DrawGitSettings(theme, git);
		}
		else
		{
			TitleText(theme, "Set up RedSquirrel");
			LeadIcon(theme, icons::Tip, Token::Info);
			TextDisabledWrapped("Only what this PC needs to start.");
			ImGui::Dummy(ImVec2(0.0f, theme.metrics.Space(2)));

			// The mode: a tinted card with the switch in the middle, the mode's name and what it means.
			const bool connected = RedSquirrelCapabilities::Mode() == ModelMode::Connected;
			const Token tone = connected ? Token::Accent : Token::Success;
			const ImVec2 cardMin = ImGui::GetCursorScreenPos();
			const float cardHeight = theme.metrics.Scaled(176.0f);
			ImDrawList* drawList = ImGui::GetWindowDrawList();
			drawList->AddRectFilled(cardMin, ImVec2(cardMin.x + width, cardMin.y + cardHeight), ToU32(Mix(theme.Get(Token::Surface1), theme.Get(tone), 0.10f)),
				theme.metrics.Scaled(14.0f));
			drawList->AddRect(cardMin, ImVec2(cardMin.x + width, cardMin.y + cardHeight), ToU32(Mix(theme.Get(Token::Surface1), theme.Get(tone), 0.35f)),
				theme.metrics.Scaled(14.0f));
			const float switchSize = 1.9f;
			const float switchWidth = ImGui::GetFrameHeight() * switchSize * 1.65f;
			ImGui::SetCursorScreenPos(ImVec2(cardMin.x + (width - switchWidth) * 0.5f, cardMin.y + theme.metrics.Scaled(20.0f)));
			bool useModels = connected;
			const FeatureState withModel = RedSquirrelCapabilities::Check(Feature::ReviewWithModel);
			ImGui::BeginDisabled(true);   // the Offline/Connected switch stays disabled
			const bool switched = Switch(theme, "##useModels", &useModels, true, switchSize, Token::Accent, useModels ? ICON_FA_PLUG : ICON_FA_PLUG_CIRCLE_XMARK, true);
			ImGui::EndDisabled();
			if (!withModel.allowed && ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
				ImGui::SetTooltip("%s", withModel.reason);
			if (switched)
			{
				RedSquirrelCapabilities::SetMode(useModels ? ModelMode::Connected : ModelMode::Offline);
				if (modeChanged)
					modeChanged();
			}
			const char* name = useModels ? "Connected" : "Offline";
			const char* meaning = useModels ? "Models answer in the chat, run playbooks and review. Only what you send leaves this PC."
				: "Nothing leaves this PC. The chat is a command line; reviews are built here and copied out.";
			PushTextRole(theme, TextRole::Title);
			const ImVec2 nameSize = ImGui::CalcTextSize(name);
			ImGui::SetCursorScreenPos(ImVec2(cardMin.x + (width - nameSize.x) * 0.5f, ImGui::GetItemRectMax().y + theme.metrics.Scaled(10.0f)));
			TextColoredWrapped(ToVec4(theme.Get(useModels ? Token::Accent : Token::Success)), "%s", name);
			PopTextRole();
			const float textWidth = width - theme.metrics.Scaled(60.0f);
			ImGui::SetCursorScreenPos(ImVec2(cardMin.x + theme.metrics.Scaled(30.0f), ImGui::GetCursorScreenPos().y + theme.metrics.Space(1)));
			ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + textWidth);
			ImGui::PushStyleColor(ImGuiCol_Text, ToVec4(theme.Get(Token::TextSecondary)));
			ImGui::TextWrapped("%s", meaning);
			ImGui::PopStyleColor();
			ImGui::PopTextWrapPos();
			ImGui::SetCursorScreenPos(ImVec2(cardMin.x, cardMin.y + cardHeight + theme.metrics.Space(3)));

			// Where the last session stopped: the same recent work as every first view.
			const std::vector<RecentItem> recentWork = WorkState::Instance().Recent({}, 3);
			if (!recentWork.empty())
			{
				TextDisabledWrapped("Continue where you left off");
				std::vector<GridCard> cards;
				for (const RecentItem& item : recentWork)
					cards.push_back({ item.title, item.kind, "", "", Token::Border, {} });
				const int picked = CardGrid(theme, "##continue", cards, 140.0f);
				if (picked >= 0)
				{
					continueKey = recentWork[static_cast<std::size_t>(picked)].key;
					ImGui::CloseCurrentPopup();
				}
				ImGui::Spacing();
			}

			// Advanced: what it holds on one line; a click opens it in this card.
			const GitSnapshot snapshot = git.Snapshot();
			const std::string every = RedSquirrelCapabilities::Setting("git_auto_fetch");
			const std::string summary = std::string("Fetch ") + (every == "off" ? "off" : "every " + every + " min") + " · Pull in your tool · Push off · Review on branch switch " +
				(RedSquirrelCapabilities::Setting("review_on_switch") != "off" ? "on" : "off");
			if (BeginFlatCard(theme, "##advancedRow"))
			{
				const ImVec2 rowMin = ImGui::GetCursorScreenPos();
				ImGui::TextUnformatted("Advanced");
				ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + ImGui::GetContentRegionAvail().x - ImGui::CalcTextSize(ICON_FA_CHEVRON_RIGHT).x * 3.0f);
				ImGui::PushStyleColor(ImGuiCol_Text, ToVec4(theme.Get(Token::TextMuted)));
				ImGui::TextWrapped("%s", summary.c_str());
				ImGui::PopStyleColor();
				ImGui::PopTextWrapPos();
				const ImVec2 rowMax(rowMin.x + ImGui::GetContentRegionAvail().x, ImGui::GetCursorScreenPos().y);
				ImGui::SetCursorScreenPos(rowMin);
				if (ImGui::InvisibleButton("##openAdvanced", ImVec2(rowMax.x - rowMin.x, rowMax.y - rowMin.y)))
					advanced = true;
				const ImVec2 arrowSize = ImGui::CalcTextSize(ICON_FA_CHEVRON_RIGHT);
				DrawLoggedText(drawList, ImVec2(rowMax.x - arrowSize.x, (rowMin.y + rowMax.y - arrowSize.y) * 0.5f), ToU32(theme.Get(Token::TextMuted)), ICON_FA_CHEVRON_RIGHT);
			}
			EndFlatCard();
			(void)snapshot;
		}
		ImGui::Dummy(ImVec2(0.0f, theme.metrics.Space(2)));
		if (Switch(theme, "##askAgain", &askAgain, true, 0.8f))
			RedSquirrelCapabilities::SetSetting("ask_at_start", askAgain ? "yes" : "no");
		ImGui::SameLine();
		ImGui::AlignTextToFramePadding();
		ImGui::TextUnformatted("Ask again at the next start");
		const char* done = "Done";
		const float doneWidth = ImGui::CalcTextSize(done).x + theme.metrics.Scaled(44.0f);
		ImGui::SameLine(ImGui::GetContentRegionMax().x - doneWidth);
		ImGui::PushStyleColor(ImGuiCol_Button, ToVec4(theme.Get(Token::Accent)));
		ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ToVec4(Mix(theme.Get(Token::Accent), theme.Get(Token::Text), 0.15f)));
		ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(1.0f, 1.0f, 1.0f, 1.0f));
		if (MotionButton(done, ImVec2(doneWidth, 0.0f)))
			ImGui::CloseCurrentPopup();
		ImGui::SetItemDefaultFocus();   // Enter is Done
		ImGui::PopStyleColor(3);
		ImGui::PopTextWrapPos();
		ImGui::EndPopup();
	}
}

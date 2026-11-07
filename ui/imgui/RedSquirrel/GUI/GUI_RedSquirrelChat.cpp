#include "GUI_RedSquirrelChat.h"

#include <algorithm>
#include <cstring>

#include "IconsFontAwesome7.h"

namespace redsquirrel
{
	namespace
	{
		// Draws the content of `drawContent` with a gradient card behind it, sized to fit.
		template <typename Content>
		void Card(const RedSquirrelTheme& theme, Token startToken, Token endToken, float width, Content&& drawContent)
		{
			ImDrawList* drawList = ImGui::GetWindowDrawList();
			const float padding = theme.metrics.Space(3);
			const ImVec2 origin = ImGui::GetCursorScreenPos();
			drawList->ChannelsSplit(2);
			drawList->ChannelsSetCurrent(1);
			ImGui::SetCursorScreenPos(ImVec2(origin.x + padding, origin.y + padding));
			ImGui::BeginGroup();
			ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + width - padding * 2.0f);
			drawContent();
			ImGui::PopTextWrapPos();
			ImGui::EndGroup();
			const ImVec2 contentMax = ImGui::GetItemRectMax();
			const ImVec2 cardMax(origin.x + width, contentMax.y + padding);
			drawList->ChannelsSetCurrent(0);
			GradientRoundRect(drawList, origin, cardMax, theme.metrics.Scaled(theme.metrics.radiusMedium),
				ToU32(theme.Get(startToken)), ToU32(theme.Get(endToken)));
			drawList->ChannelsMerge();
			ImGui::SetCursorScreenPos(ImVec2(origin.x, cardMax.y));
			ImGui::Dummy(ImVec2(width, theme.metrics.Space(2)));
		}

		const char* PhaseLabel(Phase phase)
		{
			switch (phase)
			{
			case Phase::Thinking: return "Thinking";
			case Phase::Planning: return "Planning";
			case Phase::Building: return "Building";
			case Phase::Review:   return "Review";
			case Phase::Done:     return "Done";
			case Phase::Failed:   return "Failed";
			default:              return "";
			}
		}
	}

	GUI_RedSquirrelChat::GUI_RedSquirrelChat(RedSquirrelBridge& bridgeToUse, const GUI_RedSquirrelSettings& settingsToUse)
		: bridge(bridgeToUse), settings(settingsToUse)
	{
	}

	void GUI_RedSquirrelChat::ResetView()
	{
		timeline.Clear();
		plans.clear();
		diffs.clear();
		markdown.clear();
		openContext.clear();
		pinnedFiles.clear();
		workingFiles.clear();
		pendingQuestion.clear();
		scrollToBottom = true;
	}

	void GUI_RedSquirrelChat::StartNewConversation()
	{
		if (timeline.IsBusy())
			return;
		conversationId.clear();
		ResetView();
	}

	void GUI_RedSquirrelChat::OpenConversation(const std::string& id)
	{
		if (timeline.IsBusy() || id == conversationId)
			return;
		conversationId = id;
		ResetView();
		bridge.GetMessages(id);
		RefreshContext();
	}

	void GUI_RedSquirrelChat::RefreshContext()
	{
		if (conversationId.empty())
			return;
		bridge.ListPins(conversationId);
		bridge.GetWorkingSet(conversationId);
	}

	void GUI_RedSquirrelChat::SetRepository(const std::string& newRepoId)
	{
		if (newRepoId == repoId)
			return;
		repoId = newRepoId;
		conversationId.clear();   // a conversation belongs to one repository
		ResetView();
	}

	void GUI_RedSquirrelChat::Send()
	{
		const std::string question(input.data());
		if (question.empty() || timeline.IsBusy() || repoId.empty())
			return;
		std::fill(input.begin(), input.end(), '\0');
		timeline.AddUserMessage(question);
		timeline.BeginReply(selectedModel.empty() ? "default model" : selectedModel);
		scrollToBottom = true;
		if (conversationId.empty())
		{
			pendingQuestion = question;
			bridge.NewConversation(repoId, question.substr(0, 60));
			return;
		}
		bridge.Ask(conversationId, question, mode == ChatMode::Build ? "build" : "ask", selectedModel);
	}

	bool GUI_RedSquirrelChat::CanUndo() const
	{
		return !repoId.empty() && !timeline.IsBusy() && !historyBusy;
	}

	void GUI_RedSquirrelChat::Prefill(const std::string& text)
	{
		const size_t length = (std::min)(text.size(), input.size() - 1);
		std::fill(input.begin(), input.end(), '\0');
		std::copy_n(text.begin(), length, input.begin());
		focusInput = true;
	}

	void GUI_RedSquirrelChat::PinFile(const std::string& relPath)
	{
		if (conversationId.empty())
		{
			timeline.AddNotice("Start or open a chat first, then pin " + relPath + ".");
			return;
		}
		bridge.AddPin(conversationId, relPath);
		timeline.AddNotice("Pinned " + relPath + " for this chat.");
		scrollToBottom = true;
	}

	void GUI_RedSquirrelChat::Undo()
	{
		if (!CanUndo())
			return;
		historyBusy = true;
		bridge.Undo(repoId);
	}

	void GUI_RedSquirrelChat::Redo()
	{
		if (!CanUndo())
			return;
		historyBusy = true;
		bridge.Redo(repoId);
	}

	void GUI_RedSquirrelChat::HandleShortcuts()
	{
		// The input box keeps its own Ctrl+Z for text; these act on applied steps.
		if (!ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows) || ImGui::IsAnyItemActive())
			return;
		const ImGuiIO& io = ImGui::GetIO();
		if (!io.KeyCtrl)
			return;
		if (ImGui::IsKeyPressed(ImGuiKey_Y, false) || (io.KeyShift && ImGui::IsKeyPressed(ImGuiKey_Z, false)))
			Redo();
		else if (ImGui::IsKeyPressed(ImGuiKey_Z, false))
			Undo();
	}

	void GUI_RedSquirrelChat::Decide(const char* decision)
	{
		const std::string note(revisionNote.data());
		std::fill(revisionNote.begin(), revisionNote.end(), '\0');
		timeline.ResolveDecision();
		timeline.BeginReply(selectedModel.empty() ? "default model" : selectedModel);
		scrollToBottom = true;
		bridge.Resume(conversationId, decision, note);
	}

	void GUI_RedSquirrelChat::ShowDecision(const Json& interrupt)
	{
		PendingDecision decision;
		if (interrupt.value("kind", "") == "plan_approval")
		{
			decision.kind = DecisionKind::Plan;
			decision.summary = interrupt.contains("plan") ? interrupt["plan"].value("title", "Plan") : "Plan";
			decision.details = interrupt.dump();   // plan and figure
		}
		else
		{
			decision.kind = DecisionKind::Change;
			decision.proposalId = interrupt.value("proposal_id", "");
			decision.summary = interrupt.value("rel_path", "");
			decision.details = interrupt.contains("diff") ? interrupt["diff"].dump() : "{}";
			// Show the plain diff now; the coloured one replaces it when it arrives.
			diffs[decision.proposalId] = { DiffFileFromInterrupt(decision.summary,
				interrupt.contains("diff") ? interrupt["diff"] : Json::object()) };
			bridge.GetProposal(decision.proposalId);
		}
		timeline.OnDecision(std::move(decision));
	}

	void GUI_RedSquirrelChat::OnRunFinished(const Event& event)
	{
		if (!event.ok)
		{
			timeline.OnError(event.error.empty() ? "The run failed." : event.error);
			return;
		}
		RefreshContext();   // the run may have read or edited more files
		const Json& payload = event.payload;
		timeline.SetTraceId(payload.value("trace_id", ""));
		if (payload.value("status", "") == "cancelled")
			timeline.OnCancelled();
		else if (payload.value("status", "") == "awaiting_approval" && payload.contains("interrupt"))
		{
			ShowDecision(payload["interrupt"]);
		}
		else
		{
			std::vector<Citation> citations;
			for (const Json& citation : payload.value("citations", Json::array()))
				if (citation.is_object())
					citations.push_back({ citation.value("rel_path", ""),
						citation.contains("start_line") && citation["start_line"].is_number() ? citation["start_line"].get<int>() : 0 });
			timeline.OnAnswer(payload.value("answer", ""), std::move(citations));
		}
		scrollToBottom = true;
	}

	void GUI_RedSquirrelChat::OnEvent(const Event& event)
	{
		switch (event.type)
		{
		case EventType::NewConversation:
			if (!pendingQuestion.empty() && event.ok)
			{
				conversationId = event.payload.value("id", "");
				bridge.Ask(conversationId, pendingQuestion, mode == ChatMode::Build ? "build" : "ask", selectedModel);
				pendingQuestion.clear();
			}
			else if (!pendingQuestion.empty())
			{
				pendingQuestion.clear();
				timeline.OnError(event.error);
			}
			break;
		case EventType::AskStage:
			if (event.ctxStr == conversationId)
				timeline.OnStage(event.payload.value("node", ""), event.text);
			break;
		case EventType::PinList:
			if (event.ctxStr == conversationId && event.ok)
			{
				pinnedFiles.clear();
				for (const Json& pin : event.payload)
					pinnedFiles.push_back({ pin.value("rel_path", ""), true, false });
			}
			break;
		case EventType::WorkingSet:
			if (event.ctxStr == conversationId && event.ok)
			{
				workingFiles.clear();
				for (const Json& file : event.payload)
					workingFiles.push_back({ file.value("rel_path", ""), false, file.value("source", "") == "edited" });
			}
			break;
		case EventType::PinAdd:
		case EventType::PinRemove:
		case EventType::WorkingSetExclude:
			if (event.ctxStr == conversationId)
				RefreshContext();
			break;
		case EventType::AskContext:
			if (event.ctxStr == conversationId)
			{
				std::vector<Citation> files;
				for (const Json& file : event.payload.value("files", Json::array()))
					files.push_back({ file.value("rel_path", ""), file.value("start_line", 0) });
				timeline.OnContext(std::move(files), event.payload.value("tokens", 0));
			}
			break;
		case EventType::AskToken:
			if (event.ctxStr == conversationId)
			{
				timeline.OnToken(event.text);
				scrollToBottom = true;
			}
			break;
		case EventType::Messages:
			if (event.ctxStr != conversationId || !event.ok || timeline.IsBusy())
				break;
			timeline.Clear();
			for (const Json& message : event.payload)
			{
				if (message.value("role", "") == "user")
					timeline.AddUserMessage(message.value("content", ""));
				else
					timeline.AddFinishedReply(message.value("content", ""), "");
			}
			bridge.GetPending(conversationId);   // a plan or change may still wait for a decision
			scrollToBottom = true;
			break;
		case EventType::Pending:
			if (event.ctxStr == conversationId && event.ok && event.payload.contains("interrupt") && !timeline.IsBusy())
			{
				timeline.BeginReply("");
				ShowDecision(event.payload["interrupt"]);
			}
			break;
		case EventType::Proposal:
			if (event.ok)
			{
				const auto found = diffs.find(event.payload.value("id", ""));
				auto files = DiffFilesFromProposal(event.payload);
				if (found != diffs.end() && !files.empty())
					found->second = std::move(files);
			}
			break;
		case EventType::Undo:
		case EventType::Redo:
			if (event.ctxRepo != repoId)
				break;
			historyBusy = false;
			if (event.ok)
				timeline.AddNotice(std::string(event.type == EventType::Undo ? "Undid: " : "Redid: ") +
					event.payload.value("summary", "") + "  (" + event.payload.value("branch", "") + ")");
			else
				timeline.AddNotice((event.type == EventType::Undo ? "Could not undo: " : "Could not redo: ") + event.error);
			scrollToBottom = true;
			break;
		case EventType::Ask:
		case EventType::Resume:
			if (event.ctxStr == conversationId)
				OnRunFinished(event);
			break;
		default:
			break;
		}
	}

	void GUI_RedSquirrelChat::UpdateMascot(double now)
	{
		const auto& entries = timeline.Entries();
		const ChatEntry* last = entries.empty() ? nullptr : &entries.back();
		const bool busy = timeline.IsBusy();
		if (busy)
		{
			const auto phase = timeline.CurrentPhase();
			mascot.SetMood(phase ? GUI_RedSquirrelMascot::MoodForPhase(*phase) : MascotMood::Thinking, now);
		}
		else if (last && last->decision)
			mascot.SetMood(MascotMood::Review, now);
		else if (last && last->failed)
			mascot.SetMood(MascotMood::Failed, now);
		else if (last && last->cancelled)
			mascot.SetMood(MascotMood::Idle, now);
		else if (wasBusy)
		{
			mascot.SetMood(MascotMood::Done, now);
			idleAfter = now + 1.5;
		}
		else if (mascot.Mood() == MascotMood::Done && now > idleAfter)
			mascot.SetMood(MascotMood::Idle, now);
		wasBusy = busy;
	}

	void GUI_RedSquirrelChat::Draw(const RedSquirrelTheme& theme)
	{
		UpdateMascot(ImGui::GetTime());
		if (!ImGui::Begin(ICON_FA_COMMENTS "  Chat###RedSquirrel/Chat"))
		{
			ImGui::End();
			return;
		}
		HandleShortcuts();
		const bool hasContext = !pinnedFiles.empty() || !workingFiles.empty();
		const float footerHeight = ImGui::GetFrameHeightWithSpacing() * (hasContext ? 6.0f : 5.0f) + theme.metrics.Space(4);
		if (ImGui::BeginChild("##RedSquirrelMessages", ImVec2(0.0f, -footerHeight)))
			DrawMessages(theme);
		ImGui::EndChild();
		DrawContextChips(theme);
		DrawPills(theme);
		DrawInput(theme);
		ImGui::End();
	}

	void GUI_RedSquirrelChat::DrawMessages(const RedSquirrelTheme& theme)
	{
		const auto& entries = timeline.Entries();
		if (entries.empty() && settings.Appearance().showMascot)
		{
			const ImVec2 available = ImGui::GetContentRegionAvail();
			const float size = (std::min)({ available.x * 0.6f, available.y * 0.6f, theme.metrics.Scaled(220.0f) });
			const ImVec2 origin = ImGui::GetCursorScreenPos();
			mascot.Draw(ImGui::GetWindowDrawList(), ImVec2(origin.x + (available.x - size) * 0.5f, origin.y + (available.y - size) * 0.35f),
				size, theme, ImGui::GetTime());
			ImGui::Dummy(ImVec2(available.x, (available.y - size) * 0.35f + size));
		}
		if (repoId.empty())
			ImGui::TextColored(ToVec4(theme.Get(Token::TextMuted)), "Open a repository to start.");
		else if (entries.empty())
			ImGui::TextColored(ToVec4(theme.Get(Token::TextMuted)), "Ask me about your code.");
		for (size_t index = 0; index < entries.size(); ++index)
		{
			if (entries[index].notice)
				ImGui::TextColored(ToVec4(theme.Get(Token::TextMuted)), ICON_FA_CLOCK_ROTATE_LEFT "  %s", entries[index].text.c_str());
			else if (entries[index].fromUser)
				DrawUserBubble(theme, entries[index]);
			else
				DrawReply(theme, entries[index], index);
		}
		if (scrollToBottom)
		{
			ImGui::SetScrollHereY(1.0f);
			scrollToBottom = false;
		}
	}

	void GUI_RedSquirrelChat::DrawUserBubble(const RedSquirrelTheme& theme, const ChatEntry& entry)
	{
		const float available = ImGui::GetContentRegionAvail().x;
		const float padding = theme.metrics.Space(3);
		const float maxWidth = available * 0.75f;
		const ImVec2 textSize = ImGui::CalcTextSize(entry.text.c_str(), nullptr, false, maxWidth - padding * 2.0f);
		const float width = (std::min)(maxWidth, textSize.x + padding * 2.0f);
		ImGui::SetCursorPosX(ImGui::GetCursorPosX() + available - width);
		Card(theme, Token::UserTintStart, Token::UserTintEnd, width, [&] { ImGui::TextWrapped("%s", entry.text.c_str()); });
	}

	// Parsed again only when the text grew (streaming), never per frame.
	const std::vector<MarkdownBlock>& GUI_RedSquirrelChat::MarkdownFor(size_t index, const std::string& text)
	{
		ParsedText& parsed = markdown[index];
		if (parsed.length != text.size() || parsed.blocks.empty())
		{
			parsed.blocks = ParseMarkdown(text);
			parsed.length = text.size();
		}
		return parsed.blocks;
	}

	void GUI_RedSquirrelChat::DrawContextRow(const RedSquirrelTheme& theme, const ChatEntry& entry, size_t index, float width)
	{
		if (entry.contextFiles.empty())
			return;
		const bool open = openContext.count(index) > 0;
		const std::string label = std::string(open ? ICON_FA_CHEVRON_DOWN : ICON_FA_CHEVRON_RIGHT) + "  Looked at " +
			std::to_string(entry.contextFiles.size()) + (entry.contextFiles.size() == 1 ? " file" : " files") +
			"  \xC2\xB7  " + std::to_string(entry.contextTokens) + " tokens";
		ImGui::PushID(static_cast<int>(index));
		ImGui::PushStyleColor(ImGuiCol_Text, ToVec4(theme.Get(Token::TextMuted)));
		if (ImGui::Selectable(label.c_str(), false, ImGuiSelectableFlags_None, ImVec2(ImGui::CalcTextSize(label.c_str()).x, 0.0f)))
		{
			if (open)
				openContext.erase(index);
			else
				openContext.insert(index);
		}
		ImGui::PopStyleColor();
		if (ImGui::IsItemHovered())
			ImGui::SetTooltip("Found by a local search before the model was asked");
		if (open)
			DrawFileChips(theme, entry.contextFiles, width);
		ImGui::PopID();
	}

	void GUI_RedSquirrelChat::DrawContextChips(const RedSquirrelTheme& theme)
	{
		std::vector<const ContextFile*> shown;
		for (const ContextFile& file : pinnedFiles)
			shown.push_back(&file);
		for (const ContextFile& file : workingFiles)
		{
			const bool alsoPinned = std::any_of(pinnedFiles.begin(), pinnedFiles.end(),
				[&](const ContextFile& pin) { return pin.relPath == file.relPath; });
			if (!alsoPinned)
				shown.push_back(&file);
		}
		if (shown.empty())
			return;
		const size_t maxChips = 8;
		const float right = ImGui::GetCursorScreenPos().x + ImGui::GetContentRegionAvail().x;
		const ImVec4 muted = ToVec4(theme.Get(Token::TextMuted));
		ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, theme.metrics.Scaled(theme.metrics.radiusLarge));
		ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(theme.metrics.Space(1), ImGui::GetStyle().ItemSpacing.y));
		ImGui::PushStyleColor(ImGuiCol_Button, ToVec4(theme.Get(Token::Surface1)));
		ImGui::PushID("##context");
		for (size_t chip = 0; chip < shown.size() && chip < maxChips; ++chip)
		{
			const ContextFile& file = *shown[chip];
			const size_t slash = file.relPath.rfind('/');
			const char* icon = file.pinned ? ICON_FA_THUMBTACK : file.edited ? ICON_FA_PEN : ICON_FA_EYE;
			const std::string label = std::string(icon) + " " + (slash == std::string::npos ? file.relPath : file.relPath.substr(slash + 1));
			const float padding = ImGui::GetStyle().FramePadding.x * 2.0f;
			const float chipWidth = ImGui::CalcTextSize(label.c_str()).x + ImGui::CalcTextSize(ICON_FA_XMARK).x + padding * 2.0f;
			if (chip > 0)
			{
				ImGui::SameLine();
				if (ImGui::GetCursorScreenPos().x + chipWidth > right)
					ImGui::NewLine();
			}
			ImGui::PushID(static_cast<int>(chip));
			if (ImGui::SmallButton(label.c_str()) && openFile)
				openFile(file.relPath, 0);
			if (ImGui::IsItemHovered())
				ImGui::SetTooltip("%s\n%s", file.relPath.c_str(),
					file.pinned ? "Pinned by you" : file.edited ? "Edited in this chat" : "Read in this chat");
			ImGui::SameLine(0.0f, 0.0f);
			ImGui::PushStyleColor(ImGuiCol_Text, muted);
			const bool remove = ImGui::SmallButton(ICON_FA_XMARK);
			ImGui::PopStyleColor();
			if (ImGui::IsItemHovered())
				ImGui::SetTooltip(file.pinned ? "Unpin" : "Leave out of the next questions");
			if (remove && !timeline.IsBusy())
			{
				if (file.pinned)
					bridge.RemovePin(conversationId, file.relPath);
				else
					bridge.ExcludeFromWorkingSet(conversationId, file.relPath);
			}
			ImGui::PopID();
		}
		if (shown.size() > maxChips)
		{
			ImGui::SameLine();
			ImGui::TextColored(muted, "+%d", static_cast<int>(shown.size() - maxChips));
			if (ImGui::IsItemHovered())
			{
				ImGui::BeginTooltip();
				for (size_t rest = maxChips; rest < shown.size(); ++rest)
					ImGui::TextUnformatted(shown[rest]->relPath.c_str());
				ImGui::EndTooltip();
			}
		}
		ImGui::PopID();
		ImGui::PopStyleColor();
		ImGui::PopStyleVar(2);
	}

	void GUI_RedSquirrelChat::DrawFileChips(const RedSquirrelTheme& theme, const std::vector<Citation>& files, float width)
	{
		// Chips that wrap like words; each opens its file at the line.
		const float right = ImGui::GetCursorScreenPos().x + width - theme.metrics.Space(3) * 2.0f;
		ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, theme.metrics.Scaled(theme.metrics.radiusLarge));
		ImGui::PushStyleColor(ImGuiCol_Button, ToVec4(theme.Get(Token::Surface2)));
		for (size_t chip = 0; chip < files.size(); ++chip)
		{
			const Citation& file = files[chip];
			const size_t slash = file.relPath.rfind('/');
			std::string label = std::string(ICON_FA_FILE_CODE " ") + (slash == std::string::npos ? file.relPath : file.relPath.substr(slash + 1));
			if (file.line > 0)
				label += ":" + std::to_string(file.line);
			const float chipWidth = ImGui::CalcTextSize(label.c_str()).x + ImGui::GetStyle().FramePadding.x * 2.0f;
			if (chip > 0)
			{
				ImGui::SameLine();
				if (ImGui::GetCursorScreenPos().x + chipWidth > right)
					ImGui::NewLine();
			}
			ImGui::PushID(static_cast<int>(chip));
			if (ImGui::SmallButton(label.c_str()) && openFile)
				openFile(file.relPath, file.line);
			if (ImGui::IsItemHovered())
				ImGui::SetTooltip("%s", file.relPath.c_str());
			ImGui::PopID();
		}
		ImGui::PopStyleColor();
		ImGui::PopStyleVar();
	}

	void GUI_RedSquirrelChat::DrawReply(const RedSquirrelTheme& theme, const ChatEntry& entry, size_t index)
	{
		const float width = ImGui::GetContentRegionAvail().x;
		Card(theme, Token::ModelTintStart, Token::ModelTintEnd, width, [&] {
			ImGui::TextColored(ToVec4(theme.Get(Token::TextSecondary)), "%s", entry.model.c_str());
			if (!entry.traceId.empty() && !entry.streaming)
			{
				ImGui::SameLine();
				ImGui::PushID(static_cast<int>(index));
				if (ImGui::SmallButton(ICON_FA_LIST) && openTrace)
					openTrace(entry.traceId);
				if (ImGui::IsItemHovered())
					ImGui::SetTooltip("What it did: steps, tools and time");
				ImGui::PopID();
			}
			for (size_t phaseIndex = 0; phaseIndex < entry.phases.size(); ++phaseIndex)
			{
				const PhaseMark& mark = entry.phases[phaseIndex];
				const bool active = entry.streaming && phaseIndex + 1 == entry.phases.size();
				std::string label = PhaseLabel(mark.phase);
				if (active && !mark.detail.empty())
					label += "  " + mark.detail;
				if (phaseIndex > 0)
					ImGui::SameLine(0.0f, theme.metrics.Space(1));
				Pill(theme, theme.PhasePill(mark.phase), label.c_str(), active);
			}
			DrawContextRow(theme, entry, index, width);
			if (!entry.text.empty())
			{
				ImGui::Spacing();
				if (entry.failed)
					ImGui::TextColored(ToVec4(theme.Get(Token::Error)), "%s", entry.text.c_str());
				else
					DrawMarkdown(theme, MarkdownFor(index, entry.text), width - theme.metrics.Space(3) * 2.0f, codeFont);
			}
			if (entry.cancelled)
				ImGui::TextColored(ToVec4(theme.Get(Token::TextMuted)), ICON_FA_STOP "  Stopped");
			if (!entry.citations.empty())
			{
				ImGui::Spacing();
				DrawFileChips(theme, entry.citations, width);
			}
			if (entry.decision)
				DrawDecision(theme, *entry.decision, index);
		});
	}

	void GUI_RedSquirrelChat::DrawDecision(const RedSquirrelTheme& theme, const PendingDecision& decision, size_t index)
	{
		ImGui::PushID(static_cast<int>(index));
		ImGui::Spacing();
		if (decision.kind == DecisionKind::Plan)
		{
			auto plan = plans.find(index);
			if (plan == plans.end())
			{
				const Json parsed = Json::parse(decision.details, nullptr, false);
				PlanView view = PlanFromJson(parsed.is_object() ? parsed.value("plan", Json::object()) : Json::object());
				view.figure = FigureFromJson(parsed.is_object() ? parsed.value("figure", Json::object()) : Json::object());
				plan = plans.emplace(index, std::move(view)).first;
			}
			DrawPlanCard(theme, plan->second);
		}
		else
		{
			ImGui::TextColored(ToVec4(theme.Get(Token::Text)), ICON_FA_CODE_COMPARE "  Change: %s", decision.summary.c_str());
			if (const auto files = diffs.find(decision.proposalId); files != diffs.end())
			{
				ImGui::SameLine();
				if (ImGui::SmallButton(ICON_FA_UP_RIGHT_FROM_SQUARE " Full view") && openDiff)
					openDiff(decision.summary, files->second);
				for (const DiffFile& file : files->second)
					DrawDiffFile(theme, file, codeFont);
			}
		}
		ImGui::TextColored(ToVec4(theme.Get(Token::TextMuted)), "Review it, then decide. Nothing is written before you approve.");
		if (ImGui::Button(ICON_FA_CHECK "  Approve"))
			Decide("approve");
		ImGui::SameLine();
		if (ImGui::Button(ICON_FA_XMARK "  Reject"))
			Decide("reject");
		ImGui::SetNextItemWidth(theme.metrics.Scaled(260.0f));
		ImGui::InputTextWithHint("##note", "What should change?", revisionNote.data(), revisionNote.size());
		ImGui::SameLine();
		ImGui::BeginDisabled(revisionNote[0] == '\0');
		if (ImGui::Button(ICON_FA_PEN "  Revise"))
			Decide("revise");
		ImGui::EndDisabled();
		ImGui::PopID();
	}

	void GUI_RedSquirrelChat::DrawPills(const RedSquirrelTheme& theme)
	{
		if (settings.Appearance().showMascot)
		{
			const float size = ImGui::GetFrameHeight() * 1.8f;
			mascot.Draw(ImGui::GetWindowDrawList(), ImGui::GetCursorScreenPos(), size, theme, ImGui::GetTime());
			ImGui::Dummy(ImVec2(size, size));
			ImGui::SameLine();
		}

		// Model: only checked models can be chosen.
		const std::string label = selectedModel.empty() ? std::string("default model") : selectedModel;
		ImGui::SetNextItemWidth(theme.metrics.Scaled(240.0f));
		if (ImGui::BeginCombo("##RedSquirrelModel", label.c_str()))
		{
			if (ImGui::Selectable("default model", selectedModel.empty()))
				selectedModel.clear();
			for (const ModelRow& model : settings.Models())
			{
				ImGui::BeginDisabled(model.state != StatusState::Ready);
				if (ImGui::Selectable(model.target.c_str(), model.target == selectedModel))
					selectedModel = model.target;
				ImGui::EndDisabled();
				if (model.state != StatusState::Ready && ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
					ImGui::SetTooltip("Check this model in Settings first.");
			}
			ImGui::EndCombo();
		}
		ImGui::SameLine();
		bool modelReady = selectedModel.empty();
		for (const ModelRow& model : settings.Models())
			if (model.target == selectedModel && model.state == StatusState::Ready)
				modelReady = true;
		StatusDot(theme, modelReady ? StatusState::Ready : StatusState::Unchecked,
			modelReady ? "Ready" : "Not checked");

		// Mode: Ask reads only, Build plans and proposes changes for review.
		ImGui::SameLine(0.0f, theme.metrics.Space(4));
		if (ImGui::RadioButton("Ask", mode == ChatMode::Ask))
			mode = ChatMode::Ask;
		ImGui::SameLine();
		if (ImGui::RadioButton("Build", mode == ChatMode::Build))
			mode = ChatMode::Build;

		if (const auto phase = timeline.CurrentPhase())
		{
			ImGui::SameLine(0.0f, theme.metrics.Space(4));
			Pill(theme, theme.PhasePill(*phase), PhaseLabel(*phase), true);
		}
	}

	void GUI_RedSquirrelChat::DrawInput(const RedSquirrelTheme& theme)
	{
		const float radius = theme.metrics.Scaled(theme.metrics.radiusLarge);
		const float buttonSize = ImGui::GetFrameHeight() * 1.6f;
		ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, radius);
		ImGui::PushStyleColor(ImGuiCol_FrameBg, ToVec4(theme.Get(Token::Surface2)));
		const ImVec2 inputSize(ImGui::GetContentRegionAvail().x - buttonSize - theme.metrics.Space(2),
			ImGui::GetFrameHeight() * 3.0f);
		if (focusInput)
		{
			ImGui::SetKeyboardFocusHere();
			focusInput = false;
		}
		const bool submitted = ImGui::InputTextMultiline("##RedSquirrelInput", input.data(), input.size(), inputSize,
			ImGuiInputTextFlags_EnterReturnsTrue | ImGuiInputTextFlags_CtrlEnterForNewLine);
		ImGui::PopStyleColor();
		ImGui::SameLine();
		const bool busy = timeline.IsBusy();
		if (!busy)
			stopping = false;
		ImGui::BeginDisabled(repoId.empty() || stopping);
		const bool clicked = ImGui::Button(busy ? ICON_FA_STOP : ICON_FA_PAPER_PLANE, ImVec2(buttonSize, buttonSize));
		ImGui::EndDisabled();
		if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
			ImGui::SetTooltip(stopping ? "Stopping..." : busy ? "Stop" : "Send (Enter). Ctrl+Enter adds a new line.");
		ImGui::PopStyleVar();
		if (clicked && busy)
		{
			bridge.Cancel(conversationId);
			stopping = true;
		}
		else if (submitted || clicked)
		{
			Send();
			ImGui::SetKeyboardFocusHere(-1);
		}
	}
}

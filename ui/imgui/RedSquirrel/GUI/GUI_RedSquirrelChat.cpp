#include "GUI_RedSquirrelChat.h"
#include "GUI_RedSquirrelSessions.h"

#include "RedSquirrelLog.h"
#include <chrono>
#include <thread>
#include "RedSquirrelUiBackground.h"
#include "RedSquirrelWorkState.h"

#include <algorithm>
#include <cctype>
#include <filesystem>
#include <cstring>
#include <map>
#include <sstream>

#include "GUI_RedSquirrelAgentCopy.h"
#include "GUI_RedSquirrelBlocks.h"
#include "GUI_RedSquirrelWidgets.h"
#include "GUI_RedSquirrelMarkdown.h"
#include "RedSquirrelAgentCopyTargets.h"
#include "RedSquirrelCapabilities.h"
#include "IconsFontAwesome7.h"
#include "RedSquirrelPaths.h"
#include "RedSquirrelShare.h"
#include "GUI_RedSquirrelGreyed.h"
#include "GUI_RedSquirrelApaceLink.h"

namespace redsquirrel
{
	namespace
	{
		// The composer's send button: a rounded square in the accent with an arrow up; muted while there is nothing to
		// send, a stop square while an answer is being written. Drawn with lines, so it is crisp at any scale.
		bool SendButton(const RedSquirrelTheme& theme, bool busy, bool enabled, float size)
		{
			const ImVec2 min = ImGui::GetCursorScreenPos();
			ImGui::BeginDisabled(!enabled);
			const bool clicked = ImGui::InvisibleButton("##send", ImVec2(size, size));
			ImGui::EndDisabled();
			const bool hovered = enabled && ImGui::IsItemHovered();
			const bool held = enabled && ImGui::IsItemActive();
			if (hovered)
				ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
			const ImVec2 max(min.x + size, min.y + size);
			const ImVec2 centre((min.x + max.x) * 0.5f, (min.y + max.y) * 0.5f);
			ImDrawList* drawList = ImGui::GetWindowDrawList();
			const float rounding = theme.metrics.Scaled(8.0f);
			const Rgba white{ 1.0f, 1.0f, 1.0f, 1.0f };
			const Rgba black{ 0.0f, 0.0f, 0.0f, 1.0f };
			if (busy)
			{
				// Working: a quiet square in the error tone with the stop mark, brighter under the pointer.
				const Rgba fill = Mix(theme.Get(Token::Surface2), theme.Get(Token::Error), hovered ? 0.34f : 0.2f);
				drawList->AddRectFilled(min, max, ToU32(fill), rounding);
				drawList->AddRect(min, max, ToU32(Mix(theme.Get(Token::Border), theme.Get(Token::Error), 0.6f)), rounding);
				const float half = size * 0.15f;
				drawList->AddRectFilled(ImVec2(centre.x - half, centre.y - half), ImVec2(centre.x + half, centre.y + half),
					ToU32(theme.Get(enabled ? Token::Error : Token::TextMuted)), theme.metrics.Scaled(2.0f));
				return clicked;
			}
			const Rgba accent = theme.Get(Token::Accent);
			const Rgba fill = !enabled ? theme.Get(Token::Surface2) : held ? Mix(accent, black, 0.12f) : hovered ? Mix(accent, white, 0.12f) : accent;
			drawList->AddRectFilled(min, max, ToU32(fill), rounding);
			if (!enabled)
				drawList->AddRect(min, max, ToU32(theme.Get(Token::Border)), rounding);
			// The arrow: a stem and a chevron with round ends.
			const ImU32 ink = enabled ? ToU32(white) : ToU32(theme.Get(Token::TextMuted));
			const float thickness = (std::max)(1.5f, size * 0.075f);
			const float top = centre.y - size * 0.24f;
			drawList->AddLine(ImVec2(centre.x, centre.y + size * 0.24f), ImVec2(centre.x, top + thickness * 0.3f), ink, thickness);
			drawList->PathLineTo(ImVec2(centre.x - size * 0.19f, top + size * 0.19f));
			drawList->PathLineTo(ImVec2(centre.x, top));
			drawList->PathLineTo(ImVec2(centre.x + size * 0.19f, top + size * 0.19f));
			drawList->PathStroke(ink, ImDrawFlags_None, thickness);
			for (const ImVec2 end : { ImVec2(centre.x - size * 0.19f, top + size * 0.19f), ImVec2(centre.x + size * 0.19f, top + size * 0.19f),
					ImVec2(centre.x, centre.y + size * 0.24f), ImVec2(centre.x, top) })
				drawList->AddCircleFilled(end, thickness * 0.5f, ink, 12);
			return clicked;
		}
	}

	namespace
	{
		// Draws the content of `drawContent`, sized to fit, on a flat rounded fill (a bubble) or on nothing (an answer
		// reads like text on the page, as in the design spec).
		template <typename Content>
		void Card(const RedSquirrelTheme& theme, bool filled, float width, Content&& drawContent)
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
			if (filled)
				drawList->AddRectFilled(origin, cardMax, ToU32(theme.Get(Token::Surface2)), theme.metrics.Scaled(12.0f));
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

	GUI_RedSquirrelChat::GUI_RedSquirrelChat(RedSquirrelBridge& bridgeToUse, const GUI_RedSquirrelSettings& settingsToUse,
		RedSquirrelCoreSession& sessionToUse)
		: bridge(bridgeToUse), settings(settingsToUse), session(sessionToUse)
	{
	}

	void GUI_RedSquirrelChat::ResetView()
	{
		timeline.Clear();
		pendingPictures.clear();
		pictureCanvases.clear();
		answerCards.clear();
		plans.clear();
		diffs.clear();
		markdown.clear();
		decisionMarkdown.clear();
		openContext.clear();
		pinnedFiles.clear();
		workingFiles.clear();
		canTryAgain = false;
		scrollToBottom = true;
	}

	void GUI_RedSquirrelChat::StartNewConversation()
	{
		showRequested = true;
		conversationId.clear();   // a run of the current one keeps going in the background
		LeaveOpen();
		ResetView();
	}

	void GUI_RedSquirrelChat::OpenConversation(const std::string& id)
	{
		showRequested = true;   // also for the one already open: clicking it brings the chat forward
		if (id == conversationId)
			return;   // switching away leaves a running conversation running
		conversationId = id;
		ResetView();
		if (session.IsOpen())
		{
			// The messages and the run state come from the database: read on the background queue, shown when they are there.
			// Until then the question box waits (openLoading), so nothing is asked above a history that is not drawn yet.
			openToken.Bump();
			openLoading = true;
			const UiToken token = openToken.Capture();
			UiBackground::Instance().Post([this, id, token]
			{
				std::vector<MessageRecord> messages = session.Conversations().Messages(id);
				std::optional<ChatEvent> state = session.Chat().CurrentState(id);
				const bool reopened = !state && session.Chat().Reopen(id);   // a run saved when the app closed carries on
				UiBackground::Instance().ToUi(token, [this, id, messages = std::move(messages), state = std::move(state), reopened]
				{
					openLoading = false;
					if (conversationId != id)
						return;   // another conversation was opened meanwhile
					for (const MessageRecord& message : messages)
					{
						if (message.role == "user")
							timeline.AddUserMessage(message.content);
						else if (message.role == "meaning")
							timeline.AddMeaning(MeaningAnswerFromJson(Json::parse(message.content, nullptr, false)));
						else
							timeline.AddFinishedReply(message.content, "");
					}
					// A run still open in this session shows where it is; one saved when the app closed carries on.
					if (state)
					{
						timeline.BeginReply(selectedFlow);
						feed.Apply(*state);
						canTryAgain = state->kind == ChatEventKind::Paused;
					}
					else if (reopened)
						timeline.BeginReply("");
				});
			});
		}
		RefreshContext();
	}

	void GUI_RedSquirrelChat::RefreshContext()
	{
		if (conversationId.empty())
			return;
		bridge.ListPins(conversationId);
		bridge.GetWorkingSet(conversationId);
	}

	void GUI_RedSquirrelChat::SetRepository(const std::string& newRepoId, const std::string& rootPath)
	{
		if (newRepoId == repoId)
			return;
		repoId = newRepoId;
		conversationId.clear();   // a conversation belongs to one repository
		LeaveOpen();
		ResetView();
		sessionError.clear();
		session.BeginOpen(FromUtf8(rootPath));   // on the session's thread; TakeSessionOpened swaps it in
	}

	void GUI_RedSquirrelChat::TakeSessionOpened()
	{
		const std::optional<RedSquirrelCoreSession::OpenReport> report = session.TakeOpened();
		if (!report)
			return;
		if (!report->ok)
		{
			sessionError = report->error;
			timeline.AddNotice("The chat cannot open this repository: " + sessionError);
		}
		if (sessionOpened)
			sessionOpened();
	}

	void GUI_RedSquirrelChat::Send()
	{
		const std::string question(input.data());
		if (question.empty() || repoId.empty())
			return;   // while a step works, the service turns the message into a note for it
		if (const std::string busy = indexBusy ? indexBusy() : std::string(); !busy.empty() && question.rfind("/review", 0) != 0)
		{
			timeline.AddNotice("Indexing is still running (" + busy + "). Ask again when it has finished: the answer needs the whole index. "
				"Your question stays in the box.");
			scrollToBottom = true;
			return;
		}
		// Whatever goes wrong below (the database busy, a file gone) is said in the chat; it never ends the app.
		try
		{
			SendChecked(question);
		}
		catch (const std::exception& problem)
		{
			Log(LogLevel::Error, std::string("Chat: ") + problem.what());
			timeline.AddNotice(std::string("That did not work: ") + problem.what() + ". Try again in a moment.");
			scrollToBottom = true;
		}
	}

	void GUI_RedSquirrelChat::SendChecked(const std::string& question)
	{
		WorkState::Instance().RememberPrompt("chat", question);
		if (question[0] == '/' && question.rfind("/review", 0) != 0)
		{
			RunTool(question);   // "/code/callers ResetHoming": the command itself, offline or not
			return;
		}
		if (question.rfind("/review", 0) == 0)
		{
			std::fill(input.begin(), input.end(), '\0');
			std::istringstream words(question.substr(7));
			std::string base, head;
			words >> base >> head;   // "/review", "/review origin/main", "/review origin/main origin/feature/x"
			timeline.AddUserMessage(question);
			timeline.AddNotice("Preparing the review" + (head.empty() ? std::string() : " of " + head) + "...");
			bridge.PrepareReview(repoId, base, head);
			scrollToBottom = true;
			return;
		}
		if (question.rfind("/explain", 0) == 0)
		{
			std::fill(input.begin(), input.end(), '\0');
			RunExplainCommand(question);   // drawn from the index here; no model, no tokens
			return;
		}
		if (openLoading)
		{
			timeline.AddNotice("The conversation is still loading. Ask again in a moment; your question stays in the box.");
			return;
		}
		if (!session.IsOpen())
		{
			timeline.AddNotice(session.Opening() ? "The repository is still opening. Ask again in a moment; your question stays in the box."
				: sessionError.empty() ? "Open a repository first." : "The chat cannot open this repository: " + sessionError);
			return;
		}
		if (const std::string slot = RedSquirrelCapabilities::Setting("model_slot");
			(slot == "local" && RedSquirrelCapabilities::Check(Feature::AskModelSlot).allowed) || slot == "rules")
		{
			AskWithSlot(question, slot);   // the model slot is set: the local model or the rules answer, and the answer says which
			return;
		}
		const auto flows = session.Flows();
		const bool offlineFlow = std::any_of(flows.begin(), flows.end(), [&](const FlowEntry& flow) { return flow.name == selectedFlow && !flow.needsModel; });
		if (!RedSquirrelCapabilities::Chat() && !offlineFlow)
		{
			AskOffline(question);   // no model: the index answers, as cards
			return;
		}
		std::fill(input.begin(), input.end(), '\0');
		scrollToBottom = true;
		const std::shared_ptr<const QuickModel> quick = session.Quick();
		if (conversationId.empty())
		{
			conversationId = session.Conversations().Create(session.RepositoryId(), TitleFallback(question)).id;
			GUI_RedSquirrelSessions::RememberChat(conversationId, sessionId);   // a new chat belongs to the active session
			if (conversationsChanged)
				conversationsChanged();
			if (quick)
				RunQuick([quick, id = conversationId, question] { return QuickResult{ "title", id, question, quick->Title(question) }; });
		}
		if (selectedFlow != "Auto")
			SendTo(selectedFlow, question);
		else if (!quick)
			SendTo(FlowByKeywords(question), question);
		else
		{
			timeline.AddUserMessage(question);   // shown at once; the flow follows when the quick model has chosen
			RunQuick([quick, id = conversationId, question] { return QuickResult{ "flow", id, question, quick->ChooseFlow(question) }; });
		}
	}

	void GUI_RedSquirrelChat::AskOffline(const std::string& question)
	{
		if (question.empty() || !session.IsOpen())
			return;
		if (const std::string busy = indexBusy ? indexBusy() : std::string(); !busy.empty())
		{   // a follow-up chip while the index is rebuilt: the same answer as Send gives
			timeline.AddNotice("Indexing is still running (" + busy + "). Ask again when it has finished: the answer needs the whole index.");
			scrollToBottom = true;
			return;
		}
		std::fill(input.begin(), input.end(), '\0');
		scrollToBottom = true;
		if (conversationId.empty())
		{
			conversationId = session.Conversations().Create(session.RepositoryId(), TitleFallback(question)).id;
			GUI_RedSquirrelSessions::RememberChat(conversationId, sessionId);   // a new chat belongs to the active session
			if (conversationsChanged)
				conversationsChanged();
		}
		timeline.AddUserMessage(question);
		session.Conversations().AddMessage(conversationId, "user", question);
		// Off the UI thread: the ranker reads every name once per index, which takes a moment the first time.
		RunQuick([this, id = conversationId, question] { return QuickResult{ "meaning", id, question, MeaningAnswerToJson(session.AskOffline(question)).dump(-1, ' ', false, Json::error_handler_t::replace) }; });
	}

	// The model slot decides who answers: the local model when it is Ready, else the index (the rule-based path), and the answer says so.
	void GUI_RedSquirrelChat::AskWithSlot(const std::string& question, const std::string& slot)
	{
		if (localRun)
		{
			const std::scoped_lock lock(localRun->mutex);
			if (!localRun->finished)
			{
				timeline.AddNotice("The local model is still answering. Press Stop first; your question stays in the box.");
				scrollToBottom = true;
				return;
			}
		}
		std::fill(input.begin(), input.end(), '\0');
		scrollToBottom = true;
		if (conversationId.empty())
		{
			conversationId = session.Conversations().Create(session.RepositoryId(), TitleFallback(question)).id;
			GUI_RedSquirrelSessions::RememberChat(conversationId, sessionId);
			if (conversationsChanged)
				conversationsChanged();
		}
		timeline.AddUserMessage(question);
		session.Conversations().AddMessage(conversationId, "user", question);
		const LocalModelManager& model = LocalModelManager::Shared();
		const AnswerChoice choice = ChooseAnswerSource(slot, model.State(), model.State() == LocalModelManager::Status::Failed ? model.Message() : std::string());
		if (choice.local)
		{
			StartLocalAnswer(question);
			return;
		}
		timeline.AddNotice(choice.note);   // never a hidden fallback
		answerState = "Working";
		answerSource = "rules";
		++rulesPending;
		RunQuick([this, id = conversationId, question] { return QuickResult{ "meaning", id, question, MeaningAnswerToJson(session.AskOffline(question)).dump(-1, ' ', false, Json::error_handler_t::replace) }; });
	}

	void GUI_RedSquirrelChat::StartLocalAnswer(const std::string& question)
	{
		timeline.BeginReply("Local model");
		answerState = "Streaming";
		answerSource = "local";
		auto run = std::make_shared<LocalRun>();
		run->conversationId = conversationId;
		SubmitOptions options;
		options.lane = TaskLane::Interactive;
		TaskHub::Instance().Submit("Local model answer", TaskKind::Model, [run, question](TaskContext&)
		{
			LocalAnswer answer = LocalModelManager::Shared().Ask(question, [run](std::string_view piece)
			{
				const std::scoped_lock lock(run->mutex);
				run->pending.append(piece);
			}, &run->stop);
			const std::scoped_lock lock(run->mutex);
			run->answer = std::move(answer);
			run->finished = true;
		}, options);
		localRun = std::move(run);
	}

	void GUI_RedSquirrelChat::TakeLocalRun()
	{
		if (!localRun)
			return;
		std::string pieces;
		bool finished = false;
		LocalAnswer answer;
		{
			const std::scoped_lock lock(localRun->mutex);
			pieces.swap(localRun->pending);
			finished = localRun->finished;
			if (finished)
				answer = localRun->answer;
		}
		if (!pieces.empty())
		{
			timeline.OnToken(pieces);
			scrollToBottom = true;
		}
		if (!finished)
			return;
		const std::string id = localRun->conversationId;
		localRun.reset();
		char line[96] = {};
		std::snprintf(line, sizeof(line), "%d tokens, %.1f s, %.1f tokens/s", answer.tokens, answer.seconds, answer.TokensPerSecond());
		if (!answer.error.empty())
		{
			// The model went away while it wrote: said in the answer, with the model's state in Settings.
			timeline.OnError("The local model did not finish: " + answer.error);
			answerState = "Error";
		}
		else if (answer.stopped)
		{
			timeline.OnToken(std::string("\n\n") + line);
			timeline.OnCancelled();
			answerState = "Stopped";
		}
		else
		{
			timeline.OnAnswer(answer.text + "\n\n" + line);
			answerState = "Done";
		}
		if (session.IsOpen() && !id.empty() && !answer.text.empty())
			session.Conversations().AddMessage(id, "assistant", answer.text + "\n\n" + line + (answer.stopped ? " (stopped)" : ""));
		if (conversationsChanged)
			conversationsChanged();
		scrollToBottom = true;
	}

	Json GUI_RedSquirrelChat::AnswerStateJson() const
	{
		return { { "answer_state", answerState }, { "answer_source", answerSource } };
	}

	std::string GUI_RedSquirrelChat::RulesAnswerText(const std::string& question)
	{
		if (!session.IsOpen())
			return {};
		const MeaningAnswer answer = session.AskOffline(question);
		std::string text = answer.summary;
		for (const MeaningCard& card : answer.cards)
			text += "\n" + card.title + (card.relPath.empty() ? std::string() : " (" + card.relPath + ")");
		return text;
	}

	void GUI_RedSquirrelChat::RunQuick(std::function<QuickResult()> task)
	{
		for (auto done = quickTaskIds.begin(); done != quickTaskIds.end();)   // drop the finished ones
		{
			TaskInfo info;
			done = (!TaskHub::Instance().Find(*done, info) || IsFinished(info.state)) ? quickTaskIds.erase(done) : std::next(done);
		}
		const UiToken token = quickToken.Capture();
		SubmitOptions options;
		options.lane = TaskLane::Interactive;
		quickTaskIds.push_back(TaskHub::Instance().Submit("Chat quick task", TaskKind::Model, [this, token, task = std::move(task)](TaskContext&) {
			QuickResult result;
			try
			{
				result = task();
			}
			catch (const std::exception& problem)
			{   // said in the chat on the next frame instead of lost in the task
				result = QuickResult{ "error", {}, {}, problem.what() };
			}
			// Back to the UI thread; dropped when the chat is gone (token).
			UiBackground::Instance().ToUi(token, [this, result = std::move(result)]() mutable
			{
				std::scoped_lock lock(quickMutex);
				quickResults.push_back(std::move(result));
			});
		}, options));
	}

	GUI_RedSquirrelChat::~GUI_RedSquirrelChat()
	{
		quickToken.Bump();
		for (const TaskId id : quickTaskIds)
			TaskHub::Instance().Cancel(id);
		for (const TaskId id : quickTaskIds)   // the tasks use this chat (session, timeline): they end before it goes
		{
			TaskInfo info;
			while (TaskHub::Instance().Find(id, info) && !IsFinished(info.state))
				std::this_thread::sleep_for(std::chrono::milliseconds(2));
		}
	}

	void GUI_RedSquirrelChat::TakeQuickResults()
	{
		std::vector<QuickResult> results;
		{
			std::scoped_lock lock(quickMutex);
			results.swap(quickResults);
		}
		for (const QuickResult& result : results)
		try
		{
			if (result.kind == "error")
			{
				if (rulesPending > 0)
				{
					--rulesPending;
					answerState = "Error";
				}
				Log(LogLevel::Error, "Chat task: " + result.answer);
				timeline.AddNotice("That did not work: " + result.answer + ". Try again in a moment.");
				scrollToBottom = true;
			}
			else if (result.kind == "meaning" && session.IsOpen())
			{
				if (rulesPending > 0)
				{
					--rulesPending;
					answerState = "Done";   // the rule-based answer for a slot question is here
					answerSource = "rules";
				}
				session.Conversations().AddMessage(result.conversationId, "meaning", result.answer);
				if (result.conversationId != conversationId)
					continue;   // kept with its chat; shown when that chat is opened
				MeaningAnswer answer = MeaningAnswerFromJson(Json::parse(result.answer, nullptr, false));
				const std::string picture = answer.picture;
				const std::string target = answer.pictureTarget;
				timeline.AddMeaning(std::move(answer));
				if (!picture.empty())
					RequestPicture(picture, target, 2);   // the picture beside the cards, drawn from the index too
				scrollToBottom = true;
			}
			else if (result.kind == "cards")
			{
				// "<entry>:<stamp>"; the cards of a chat that is not open any more are dropped (they are rebuilt when it is opened again).
				const std::size_t colon = result.question.find(':');
				if (result.conversationId == conversationId && colon != std::string::npos)
				{
					const std::size_t index = static_cast<std::size_t>(std::strtoull(result.question.c_str(), nullptr, 10));
					const auto found = answerCards.find(index);
					if (found != answerCards.end() && found->second.stamp == static_cast<std::size_t>(std::strtoull(result.question.c_str() + colon + 1, nullptr, 10)))
						found->second.cards = std::make_shared<const std::vector<AtlasMiniCard>>(AtlasMiniCardsFromJson(Json::parse(result.answer, nullptr, false)));
				}
			}
			else if (result.kind == "title" && session.IsOpen())
			{
				session.Conversations().Rename(result.conversationId, result.answer);
				if (conversationsChanged)
					conversationsChanged();
			}
			else if (result.kind == "flow" && result.conversationId == conversationId)
			{
				timeline.AddNotice("Auto chose " + result.answer + ".");
				SendTo(result.answer, result.question);
			}
		}
		catch (const std::exception& problem)
		{
			Log(LogLevel::Error, std::string("Chat: ") + problem.what());
			timeline.AddNotice(std::string("That did not work: ") + problem.what() + ". Try again in a moment.");
		}
	}

	void GUI_RedSquirrelChat::SendTo(const std::string& flow, const std::string& question)
	{
		if (!session.IsOpen())
			return;
		const bool shownAlready = selectedFlow == "Auto" && session.Quick() != nullptr;
		switch (session.Chat().Send(conversationId, flow, question, selectedModel))
		{
		case SendOutcome::Started:
			if (!shownAlready)
				timeline.AddUserMessage(question);
			timeline.BeginReply(flow + (selectedModel.empty() ? "" : " · " + selectedModel));
			canTryAgain = false;
			break;
		case SendOutcome::Steered:
			// Not a separate line: that would end the streaming reply. The pills show "note waiting"
			// until the step takes it, then the step's details show it.
			break;
		case SendOutcome::Busy:
			timeline.AddNotice("A plan or change waits for your decision, or the last step failed; decide or try again first.");
			break;
		case SendOutcome::UnknownFlow:
			timeline.AddNotice("There is no playbook called " + flow + ".");
			break;
		}
	}

	const char* GUI_RedSquirrelChat::RunBadge(const std::string& id) const
	{
		if (!session.IsOpen())
			return nullptr;
		const std::optional<RunStatus> status = session.Chat().StatusOf(id);
		if (!status)
			return nullptr;
		switch (*status)
		{
		case RunStatus::Idle:
		case RunStatus::Running: return ICON_FA_CIRCLE_NOTCH;
		case RunStatus::Waiting: return ICON_FA_HAND;
		case RunStatus::Paused:  return ICON_FA_TRIANGLE_EXCLAMATION;
		default:                 return nullptr;
		}
	}

	bool GUI_RedSquirrelChat::AnyRunWorking() const
	{
		return session.IsOpen() && session.Chat().AnyRunning();
	}

	void GUI_RedSquirrelChat::TryAgain()
	{
		if (!session.IsOpen() || !session.Chat().Continue(conversationId))
			return;
		canTryAgain = false;
		timeline.BeginReply(selectedFlow);
		scrollToBottom = true;
	}

	void GUI_RedSquirrelChat::TakeChatEvents()
	{
		TakeQuickResults();
		TakeLocalRun();
		{
			// What happened to the model on this PC is said where the person is looking, not only in Settings.
			const LocalModelManager& model = LocalModelManager::Shared();
			const int restarts = model.Restarts();
			const LocalModelManager::Status now = model.State();
			if (restarts > seenRestarts)
			{
				timeline.AddNotice("The model stopped and was restarted.");
				scrollToBottom = true;
			}
			seenRestarts = restarts;   // a Start by hand sets the count back to 0
			if (now == LocalModelManager::Status::Failed && seenModelStatus != LocalModelManager::Status::Failed)
			{
				if (const std::string why = model.Message(); !why.empty())
					timeline.AddNotice(why);
				scrollToBottom = true;
			}
			seenModelStatus = now;
		}
		if (!session.IsOpen())
			return;
		for (const ChatEvent& event : session.Chat().TakeEvents())
		{
			if (event.kind == ChatEventKind::Finished && conversationsChanged)
				conversationsChanged();   // any conversation: its reply moved it to the top
			if (event.conversationId != conversationId)
				continue;   // another conversation's run; CurrentState shows it when that one opens
			if (event.kind == ChatEventKind::ToolCall && event.text.rfind("explain_view ", 0) == 0)
			{
				// The model asked for a picture; draw the same one here from the index.
				const Json arguments = Json::parse(event.text.substr(13), nullptr, false);
				if (arguments.is_object())
					RequestPicture(arguments.value("view", ""), arguments.value("target", ""), arguments.value("depth", 3));
			}
			if (feed.Apply(event))
				scrollToBottom = true;
			if (event.kind == ChatEventKind::Paused)
			{
				canTryAgain = true;
				pausedByPerson = event.text.rfind("Paused after", 0) == 0;
			}
			if (event.kind == ChatEventKind::Paused || event.kind == ChatEventKind::Finished || event.kind == ChatEventKind::Waiting)
				pauseAsked = false;
			if (event.kind == ChatEventKind::Finished)
				RefreshContext();
		}
	}

	bool GUI_RedSquirrelChat::CanUndo() const
	{
		return !repoId.empty() && !timeline.IsBusy() && !historyBusy;
	}

	void GUI_RedSquirrelChat::Prefill(const std::string& text)
	{
		showRequested = true;
		const size_t length = (std::min)(text.size(), input.size() - 1);
		std::fill(input.begin(), input.end(), '\0');
		std::copy_n(text.begin(), length, input.begin());
		focusInput = true;
	}

	void GUI_RedSquirrelChat::PinFile(const std::string& relPath)
	{
		if (conversationId.empty())
		{
			// No chat open: a new one starts with the file pinned, so the pin is never lost.
			if (!session.IsOpen())
				return;
			conversationId = session.Conversations().Create(session.RepositoryId(), "About " + std::filesystem::path(relPath).filename().string()).id;
			GUI_RedSquirrelSessions::RememberChat(conversationId, sessionId);   // a new chat belongs to the active session
			ResetView();
			showRequested = true;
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
		if (!session.IsOpen() || !session.Chat().Decide(conversationId, std::strcmp(decision, "approve") == 0, note))
			return;
		std::fill(revisionNote.begin(), revisionNote.end(), '\0');
		timeline.ResolveDecision();
		timeline.BeginReply(selectedFlow);
		scrollToBottom = true;
	}

	void GUI_RedSquirrelChat::OnEvent(const Event& event)
	{
		switch (event.type)
		{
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
		case EventType::Proposal:
			if (event.ok)
			{
				const auto found = diffs.find(event.payload.value("id", ""));
				auto files = DiffFilesFromProposal(event.payload);
				if (found != diffs.end() && !files.empty())
					found->second = std::move(files);
			}
			break;
		case EventType::Explain:
			if (const auto pending = pendingPictures.find(event.text); pending != pendingPictures.end())
			{
				if (event.ok)
				{
					ExplainView view = ExplainFromJson(event.payload);
					pictureCanvases[pending->second] = { FigureOf(view), {} };
					timeline.SetPicture(pending->second, std::move(view));
				}
				else
					timeline.SetPictureFailed(pending->second, event.error);
				pendingPictures.erase(pending);
				scrollToBottom = true;
			}
			break;
		case EventType::Review:
			if (event.ctxRepo != repoId)
				break;
			if (event.ok)
			{
				timeline.AddNotice("Saved " + event.payload.value("summary", "") + " as " + event.payload.value("path", "") +
					"; drag it into Copilot, Teams or the pull request.");
				std::string error;
				OpenWithSystem(FromUtf8(event.payload.value("folder", "")), error);
			}
			else
				timeline.AddNotice("Could not prepare the review: " + event.error);
			scrollToBottom = true;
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
			mascot.SetMood(MascotMood::Waiting, now);   // ears up: it needs you
		else if (last && last->failed)
			mascot.SetMood(MascotMood::Failed, now);
		else if (last && last->cancelled)
			mascot.SetMood(MascotMood::Paused, now);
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
		TakeChatEvents();   // before drawing, also while the window is hidden, so no event waits
		UpdateMascot(ImGui::GetTime());
		if (showRequested)
		{
			ImGui::SetNextWindowFocus();   // in front of whatever shares its place
			showRequested = false;
		}
		if (!ImGui::Begin(ICON_FA_COMMENTS "  Chat###RedSquirrel/Chat"))
		{
			ImGui::End();
			return;
		}
		HandleShortcuts();
		// The context panel takes a column on the right when the chat has the centre to itself and room for both.
		const bool panelFits = contextPanelAllowed && ImGui::GetContentRegionAvail().x > theme.metrics.Scaled(760.0f);
		const bool panelOpen = panelFits && RedSquirrelCapabilities::Setting("ask_context_panel") != "off";
		const float panelWidth = !panelFits ? 0.0f : panelOpen ? theme.metrics.Scaled(300.0f) : ImGui::GetFrameHeight() + theme.metrics.Scaled(8.0f);
		const bool inColumn = panelWidth > 0.0f
			&& ImGui::BeginChild("##askMain", ImVec2(-(panelWidth + ImGui::GetStyle().ItemSpacing.x), 0.0f), ImGuiChildFlags_None,
				ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
		if (panelWidth > 0.0f && !inColumn)
		{
			ImGui::EndChild();
			ImGui::SameLine();
			DrawContextPanel(theme, panelOpen);
			ImGui::End();
			return;
		}
		const bool hasContext = !pinnedFiles.empty() || !workingFiles.empty();
		const float spacing = ImGui::GetStyle().ItemSpacing.y;
		const float composerHeight = ImGui::GetTextLineHeight() * 3.0f + ImGui::GetFrameHeight() + theme.metrics.Space(3) * 3 + paletteHeight;
		// Under the messages: the composer card, and above it the Try again pill and the context chips when there are any.
		// Nothing goes below the card (the squirrel lives in the companion), so it sits on the window's bottom padding.
		const float pillsHeight = canTryAgain && !timeline.IsBusy() ? ImGui::GetFrameHeightWithSpacing() : 0.0f;
		const float footerHeight = composerHeight + pillsHeight + spacing + (hasContext ? ImGui::GetFrameHeightWithSpacing() : 0.0f)
			+ (backgroundTasks && !backgroundTasks().empty() ? ImGui::GetFrameHeightWithSpacing() : 0.0f);
		PageHeader(theme, ICON_FA_COMMENTS, "Ask", "Who calls what, where a value changes, what a change would break: answered from the index of your code.");
		// While the index is rebuilt, the chat says so at its top where it is seen, not only after a question.
		if (const std::string busy = indexBusy ? indexBusy() : std::string(); !busy.empty())
		{
			Banner(theme, Token::Warning, ICON_FA_HOURGLASS_HALF "  Indexing", (busy + ". Ask answers once the index is complete; "
				"a question asked now stays in the box.").c_str());
			ImGui::Spacing();
		}
		else if (const std::string note = indexNote ? indexNote() : std::string(); !note.empty())
		{
			Banner(theme, Token::Info, ICON_FA_HOURGLASS_HALF "  Indexing", (note + ". Ask works now; who calls what may be incomplete "
				"until the links are saved.").c_str());
			ImGui::Spacing();
		}
		if (session.Opening())
		{
			Banner(theme, Token::Info, ICON_FA_HOURGLASS_HALF "  Opening", "The repository is being opened for the chat. Ask works in a moment.");
			ImGui::Spacing();
		}
		if (ImGui::BeginChild("##RedSquirrelMessages", ImVec2(0.0f, -footerHeight)))
			DrawMessages(theme);
		ImGui::EndChild();
		DrawBackgroundTray(theme);
		DrawContextChips(theme);
		DrawPills(theme);
		DrawInput(theme);
		if (inColumn)
		{
			ImGui::EndChild();
			ImGui::SameLine();
			DrawContextPanel(theme, panelOpen);
		}
		ImGui::End();
	}

	// The tray: one chip per thing running in the background, each with a small head that says how it is going.
	void GUI_RedSquirrelChat::DrawBackgroundTray(const RedSquirrelTheme& theme)
	{
		if (!backgroundTasks)
			return;
		const std::vector<BackgroundTask> tasks = backgroundTasks();
		if (tasks.empty())
			return;
		const float head = ImGui::GetTextLineHeight() * 1.25f;
		for (size_t index = 0; index < tasks.size(); ++index)
		{
			const BackgroundTask& task = tasks[index];
			ImGui::PushID(static_cast<int>(index));
			const ImVec2 textSize = ImGui::CalcTextSize(task.label.c_str());
			const ImVec2 chip(head + textSize.x + theme.metrics.Scaled(22.0f), head + theme.metrics.Scaled(8.0f));
			if (index > 0 && ImGui::GetContentRegionAvail().x > chip.x)
				ImGui::SameLine();
			const ImVec2 origin = ImGui::GetCursorScreenPos();
			if (ImGui::InvisibleButton("##task", chip) && task.open)
				task.open();
			ImDrawList* drawList = ImGui::GetWindowDrawList();
			drawList->AddRectFilled(origin, ImVec2(origin.x + chip.x, origin.y + chip.y),
				ToU32(theme.Get(ImGui::IsItemHovered() ? Token::CardEnd : Token::Surface2)), chip.y * 0.5f);
			GUI_RedSquirrelMascot::DrawHead(drawList, ImVec2(origin.x + theme.metrics.Scaled(6.0f), origin.y + (chip.y - head) * 0.5f), head, task.state,
				theme, ImGui::GetTime());
			DrawLoggedText(drawList, ImVec2(origin.x + head + theme.metrics.Scaled(12.0f), origin.y + (chip.y - textSize.y) * 0.5f), ToU32(theme.Get(task.state == MascotHead::Waiting ? Token::Warning : Token::TextSecondary)), task.label.c_str());
			ImGui::PopID();
		}
	}

	void GUI_RedSquirrelChat::DrawMessages(const RedSquirrelTheme& theme)
	{
		const auto& entries = timeline.Entries();
		// One squirrel in the app: the companion in the side bar (large on Home). An empty chat just starts lower down.
		if (entries.empty() && !repoId.empty())
		{
			// The squirrel greets an empty chat, as on Home; it shows the chat's own mood.
			ImGui::Dummy(ImVec2(0.0f, ImGui::GetContentRegionAvail().y * 0.12f));
			const float figure = (std::min)(theme.metrics.Scaled(120.0f), ImGui::GetContentRegionAvail().y * 0.22f);
			const ImVec2 at(ImGui::GetCursorScreenPos().x + (ImGui::GetContentRegionAvail().x - figure) * 0.5f, ImGui::GetCursorScreenPos().y);
			mascot.Draw(ImGui::GetWindowDrawList(), at, figure, theme, ImGui::GetTime(), false);
			ImGui::Dummy(ImVec2(0.0f, figure + theme.metrics.Scaled(8.0f)));
		}
		else if (entries.empty())
			ImGui::Dummy(ImVec2(0.0f, ImGui::GetContentRegionAvail().y * 0.3f));
		const auto centred = [&](const char* text)
		{
			ImGui::SetCursorPosX((std::max)(0.0f, (ImGui::GetContentRegionAvail().x - ImGui::CalcTextSize(text).x) * 0.5f + ImGui::GetCursorPosX()));
			TextColoredWrapped(ToVec4(theme.Get(Token::TextMuted)), "%s", text);
		};
		if (repoId.empty())
			centred("Open a folder (top left) to start: RedSquirrel indexes it on this PC.");
		else if (entries.empty())
		{
			// The chat's first view: a title and questions made from what was open last, one click to put in the box.
			ImGui::Dummy(ImVec2(0.0f, theme.metrics.Scaled(4.0f)));
			std::vector<std::string> questions;
			for (const RecentItem& item : WorkState::Instance().Recent({}, 6))
			{
				if (item.kind == "function" || item.kind == "page")
					questions.push_back("Who calls " + item.title + ", and what would break if it changed?");
				else if (item.kind == "class")
					questions.push_back("How is " + item.title + " used, and what do its derived classes change?");
				else if (item.kind == "file")
					questions.push_back("What does " + item.title + " do, and who relies on it?");
				else if (item.kind == "review")
					questions.push_back("Review the branch " + item.title + ": what should I look at first?");
				if (questions.size() == 3)
					break;
			}
			if (questions.empty())
				questions = { "Where does this repository start?", "What are the main parts and how do they depend on each other?" };
			const float width = (std::min)(ImGui::GetContentRegionAvail().x - theme.metrics.Scaled(40.0f), theme.metrics.Scaled(560.0f));
			ImGui::SetCursorPosX(ImGui::GetCursorPosX() + (ImGui::GetContentRegionAvail().x - width) * 0.5f);
			SectionLabel(theme, "Try asking");
			if (!RedSquirrelCapabilities::Chat())
				TextColoredWrapped(ToVec4(theme.Get(Token::TextMuted)), "Answered from the index on this PC: no model, nothing leaves it.");
			for (std::size_t index = 0; index < questions.size(); ++index)
			{
				ImGui::PushID(static_cast<int>(index));
				ImGui::SetCursorPosX(ImGui::GetCursorPosX() + (ImGui::GetContentRegionAvail().x - width) * 0.5f);
				if (ChoiceCard(theme, "##suggest", ICON_FA_COMMENT_DOTS "  Try", questions[index].c_str(), false, width))
					Prefill(questions[index]);
				ImGui::PopID();
			}
		}
		for (size_t index = 0; index < entries.size(); ++index)
		{
			if (entries[index].isPicture)
				DrawPicture(theme, entries[index], index);
			else if (entries[index].notice)
				TextColoredWrapped(ToVec4(theme.Get(Token::TextMuted)), ICON_FA_CLOCK_ROTATE_LEFT "  %s", entries[index].text.c_str());
			else if (entries[index].fromUser)
				DrawUserBubble(theme, entries[index]);
			else if (entries[index].meaning)
			{
				const MeaningAnswer& meaning = *entries[index].meaning;
				if (!meaning.card.Empty() && meaning.understood)
					WantAnswerCards(index, meaning.summary.size() + meaning.cards.size() + 1, [&meaning] { return MeaningCandidateKeys(meaning); });
				DrawMeaning(theme, meaning, index);
			}
			else
			{
				const ChatEntry& reply = entries[index];
				if (!reply.streaming && !reply.failed && !reply.cancelled && !reply.text.empty())
					WantAnswerCards(index, reply.text.size() + reply.citations.size() + 1, [&reply]
					{
						std::vector<std::string> cited;
						for (const ChatCitation& citation : reply.citations)
							cited.push_back(citation.relPath);
						return AnswerCandidateKeys(reply.text, cited);
					});
				DrawReply(theme, reply, index);
			}
		}
		if (localRun)
		{
			bool writing = false;
			{
				const std::scoped_lock lock(localRun->mutex);
				writing = !localRun->finished;
			}
			if (writing && MotionButton(ICON_FA_STOP "  Stop##localanswer"))
				localRun->stop = true;   // closes the connection; what was written stays, marked Stopped
		}
		if (scrollToBottom || scrollSettle > 0)
		{
			// A card measures itself on its first frames: stay at the bottom a few more, so it is seen whole.
			ImGui::SetScrollHereY(1.0f);
			scrollSettle = scrollToBottom ? 4 : scrollSettle - 1;
			scrollToBottom = false;
		}
	}

	void GUI_RedSquirrelChat::WantAnswerCards(size_t index, std::size_t stamp, const std::function<std::vector<std::string>()>& candidateKeys)
	{
		if (!session.IsOpen() || conversationId.empty())
			return;
		AnswerCardsEntry& entry = answerCards[index];
		if (entry.asked && entry.stamp == stamp)
			return;
		entry = AnswerCardsEntry();
		entry.asked = true;
		entry.stamp = stamp;
		std::vector<std::string> keys = candidateKeys();
		if (keys.empty())
		{
			entry.cards = std::make_shared<const std::vector<AtlasMiniCard>>();
			return;
		}
		RunQuick([this, id = conversationId, keys = std::move(keys), index, stamp] {
			const std::vector<AtlasMiniCard> cards = session.AnswerAtlasCards(keys);
			return QuickResult{ "cards", id, std::to_string(index) + ":" + std::to_string(stamp),
				AtlasMiniCardsToJson(cards).dump(-1, ' ', false, Json::error_handler_t::replace) };
		});
	}

	void GUI_RedSquirrelChat::RunExplainCommand(const std::string& text)
	{
		// "/explain impact Axis::Home depth=2"; short names work too: calls, classes, cycles, modules, file.
		static const std::map<std::string, std::string> kinds = { { "modules", "module_map" }, { "module_map", "module_map" },
			{ "calls", "call_flow" }, { "call_flow", "call_flow" }, { "impact", "impact" }, { "classes", "class_tree" },
			{ "class_tree", "class_tree" }, { "cycles", "include_cycles" }, { "include_cycles", "include_cycles" },
			{ "file", "file_impact" }, { "file_impact", "file_impact" } };
		std::vector<std::string> words;
		std::istringstream stream(text);
		for (std::string word; stream >> word;)
			words.push_back(word);
		const auto kind = words.size() > 1 ? kinds.find(words[1]) : kinds.end();
		if (kind == kinds.end())
		{
			timeline.AddNotice("Use /explain <modules|calls|impact|classes|cycles|file> [function, class or file] [depth=N]");
			scrollToBottom = true;
			return;
		}
		int depth = 3;
		std::string target;
		for (size_t index = 2; index < words.size(); ++index)
		{
			if (words[index].rfind("depth=", 0) == 0)
				depth = (std::max)(1, (std::min)(5, std::atoi(words[index].c_str() + 6)));
			else
				target += (target.empty() ? "" : " ") + words[index];
		}
		timeline.AddUserMessage(text);
		RequestPicture(kind->second, target, depth);
	}

	void GUI_RedSquirrelChat::RequestPicture(const std::string& kind, const std::string& target, int depth)
	{
		if (kind.empty() || repoId.empty())
			return;
		const std::string tag = "chat:" + std::to_string(++pictureSerial);
		pendingPictures[tag] = timeline.AddPicture("Drawing " + kind + (target.empty() ? "" : " of " + target) + "...");
		bridge.Explain(repoId, kind, target, depth, tag);
		scrollToBottom = true;
	}

	void GUI_RedSquirrelChat::DrawPicture(const RedSquirrelTheme& theme, const ChatEntry& entry, size_t index)
	{
		const float width = ImGui::GetContentRegionAvail().x;
		Card(theme, false, width, [&] {
			ImGui::TextUnformatted(ICON_FA_DIAGRAM_PROJECT "  ");
			ImGui::SameLine(0.0f, 0.0f);
			ImGui::TextWrapped("%s", entry.text.c_str());
			if (!entry.picture)
			{
				if (entry.failed)
					TextColoredWrapped(ToVec4(theme.Get(Token::Error)), "Could not draw it. Check that the repository is indexed, then ask again.");
				return;
			}
			const ExplainView& view = *entry.picture;
			TextColoredWrapped(ToVec4(theme.Get(Token::TextSecondary)), "%s", view.summary.c_str());
			PictureCanvas& canvas = pictureCanvases[index];
			ImGui::PushID(static_cast<int>(index));
			DrawGraphCanvas(theme, canvas.figure, canvas.view, ImVec2(width - theme.metrics.Space(6), theme.metrics.Scaled(220.0f)), false);
			if (canvas.view.clicked >= 0 && canvas.view.clicked < static_cast<int>(view.nodes.size()) && openFile)
			{
				const ExplainNode& node = view.nodes[static_cast<size_t>(canvas.view.clicked)];
				if (!node.relPath.empty())
					openFile(node.relPath, node.line);
			}
			for (const std::string& note : view.notes)
				TextColoredWrapped(ToVec4(theme.Get(Token::TextMuted)), "%s", note.c_str());
			std::string target;
			for (const ExplainNode& node : view.nodes)
				if (node.focus)
					target = node.id;
			if (openPicture && ChipButton(theme, ICON_FA_DIAGRAM_PROJECT " Open in Atlas"))
				openPicture(view.kind, target);
			ImGui::PopID();
		});
	}

	void GUI_RedSquirrelChat::DrawUserBubble(const RedSquirrelTheme& theme, const ChatEntry& entry)
	{
		const float available = ImGui::GetContentRegionAvail().x;
		const float padding = theme.metrics.Space(3);
		const float maxWidth = available * 0.75f;
		const ImVec2 textSize = ImGui::CalcTextSize(entry.text.c_str(), nullptr, false, maxWidth - padding * 2.0f);
		const float width = (std::min)(maxWidth, textSize.x + padding * 2.0f);
		ImGui::SetCursorPosX(ImGui::GetCursorPosX() + available - width);
		Card(theme, true, width, [&] { ImGui::TextWrapped("%s", entry.text.c_str()); });
	}

	// Parsed again only when the text grew (streaming), never per frame.
	const std::vector<MarkdownBlock>& GUI_RedSquirrelChat::DecisionMarkdownFor(size_t index, const std::string& text)
	{
		ParsedText& parsed = decisionMarkdown[index];
		if (parsed.length != text.size() || parsed.blocks.empty())
		{
			parsed.blocks = ParseMarkdown(text);
			parsed.length = text.size();
		}
		return parsed.blocks;
	}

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
		if (MotionSelectable(label.c_str(), false, ImGuiSelectableFlags_None, ImVec2(ImGui::CalcTextSize(label.c_str()).x, 0.0f)))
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
			if (ChipButton(theme, label.c_str()) && openFile)
				openFile(file.relPath, 0);
			if (ImGui::IsItemHovered())
				ImGui::SetTooltip("%s\n%s", file.relPath.c_str(),
					file.pinned ? "Pinned by you" : file.edited ? "Edited in this chat" : "Read in this chat");
			ImGui::SameLine(0.0f, 0.0f);
			ImGui::PushStyleColor(ImGuiCol_Text, muted);
			const bool remove = ChipButton(theme, ICON_FA_XMARK);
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
			TextColoredWrapped(muted, "+%d", static_cast<int>(shown.size() - maxChips));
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

	void GUI_RedSquirrelChat::DrawFileChips(const RedSquirrelTheme& theme, const std::vector<ChatCitation>& files, float width)
	{
		// Chips that wrap like words; each opens its file at the line.
		const float right = ImGui::GetCursorScreenPos().x + width - theme.metrics.Space(3) * 2.0f;
		ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, theme.metrics.Scaled(theme.metrics.radiusLarge));
		ImGui::PushStyleColor(ImGuiCol_Button, ToVec4(theme.Get(Token::Surface2)));
		for (size_t chip = 0; chip < files.size(); ++chip)
		{
			const ChatCitation& file = files[chip];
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
			if (ChipButton(theme, label.c_str()) && openFile)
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
		Card(theme, false, width, [&] {
			{
				const MascotHead state = entry.failed ? MascotHead::Failed : entry.cancelled ? MascotHead::Paused
					: entry.decision ? MascotHead::Waiting : !entry.streaming ? MascotHead::Done
					: entry.phases.empty() || entry.phases.back().phase == Phase::Thinking || entry.phases.back().phase == Phase::Planning ? MascotHead::Thinking
					: MascotHead::Working;
				const float head = ImGui::GetTextLineHeight() * 1.2f;
				const ImVec2 at = ImGui::GetCursorScreenPos();
				GUI_RedSquirrelMascot::DrawHead(ImGui::GetWindowDrawList(), ImVec2(at.x, at.y - head * 0.1f), head, state, theme, ImGui::GetTime());
				ImGui::Dummy(ImVec2(head + theme.metrics.Scaled(4.0f), ImGui::GetTextLineHeight()));
				ImGui::SameLine();
			}
			TextColoredWrapped(ToVec4(theme.Get(Token::TextSecondary)), "%s", entry.model.c_str());
			if (!entry.traceId.empty() && !entry.streaming)
			{
				ImGui::SameLine();
				ImGui::PushID(static_cast<int>(index));
				if (ChipButton(theme, ICON_FA_LIST) && openTrace)
					openTrace(entry.traceId);
				if (ImGui::IsItemHovered())
					ImGui::SetTooltip("What it did: steps, tools and time");
				// The run's tokens and model calls; the tooltip lists them per step.
				if (const RunTrace* trace = feed.Trace(entry.traceId); trace != nullptr && trace->usage.input + trace->usage.output > 0)
				{
					int calls = 0;
					for (const NodeTokens& step : trace->nodeTokens)
						calls += step.calls;
					const auto compact = [](int count) {
						return (count >= 1000 ? std::to_string(count / 1000) + "." + std::to_string(count % 1000 / 100) + "K" : std::to_string(count));
					};
					ImGui::SameLine();
					const std::string chip = std::string(ICON_FA_COINS "  ") + compact(trace->usage.input + trace->usage.output) + " tokens" +
						(calls > 0 ? " · " + std::to_string(calls) + (calls == 1 ? " call" : " calls") : std::string());
					ChipButton(theme, (chip + "##tokens").c_str());
					if (ImGui::IsItemHovered())
					{
						ImGui::BeginTooltip();
						ImGui::Text("%d in, %d out%s", trace->usage.input, trace->usage.output,
							trace->usage.cacheRead > 0 ? (", " + std::to_string(trace->usage.cacheRead) + " from cache").c_str() : "");
						for (const NodeTokens& step : trace->nodeTokens)
							ImGui::TextDisabled("%s: %d in, %d out, %d %s", step.name.c_str(), step.usage.input, step.usage.output, step.calls,
								step.calls == 1 ? "call" : "calls");
						ImGui::EndTooltip();
					}
				}
				ImGui::PopID();
			}
			// What it went through, quietly: "Thinking · Planning · Building", the current step in the accent colour.
			for (size_t phaseIndex = 0; phaseIndex < entry.phases.size(); ++phaseIndex)
			{
				const PhaseMark& mark = entry.phases[phaseIndex];
				const bool active = entry.streaming && phaseIndex + 1 == entry.phases.size();
				std::string label = PhaseLabel(mark.phase);
				if (active && !mark.detail.empty())
					label += " (" + mark.detail + ")";
				ImGui::SameLine(0.0f, theme.metrics.Space(1));
				if (phaseIndex > 0)
				{
					TextDisabledWrapped("\xc2\xb7");
					ImGui::SameLine(0.0f, theme.metrics.Space(1));
				}
				const Token tone = active ? Token::Accent : mark.phase == Phase::Failed ? Token::Error : Token::TextMuted;
				TextColoredWrapped(ToVec4(theme.Get(tone)), "%s", label.c_str());
			}
			DrawContextRow(theme, entry, index, width);
			if (!entry.text.empty())
			{
				ImGui::Spacing();
				if (entry.failed)
				{
					TextColoredWrapped(ToVec4(theme.Get(Token::Error)), "%s", entry.text.c_str());
					TextColoredWrapped(ToVec4(theme.Get(Token::TextMuted)), "Nothing was changed. Ask again, or check the model in Settings > Models.");
				}
				else
					DrawMarkdown(theme, MarkdownFor(index, entry.text), width - theme.metrics.Space(3) * 2.0f, codeFont);
			}
			if (entry.cancelled)
				TextColoredWrapped(ToVec4(theme.Get(Token::TextMuted)), ICON_FA_STOP "  Stopped");
			if (!entry.citations.empty())
			{
				ImGui::Spacing();
				DrawFileChips(theme, entry.citations, width);
			}
			DrawAtlasMiniCards(theme, index);
			if (entry.decision)
				DrawDecision(theme, *entry.decision, index);
		});
	}

	void GUI_RedSquirrelChat::DrawFlowDecision(const RedSquirrelTheme& theme, const PendingDecision& decision, size_t index)
	{
		// A flow run's plan is Markdown and its change a unified diff, both straight from the agent.
		if (decision.kind == DecisionKind::Plan)
		{
			TextColoredWrapped(ToVec4(theme.Get(Token::Text)), ICON_FA_LIST_CHECK "  %s", decision.summary.c_str());
			DrawMarkdown(theme, DecisionMarkdownFor(index, decision.text), ImGui::GetContentRegionAvail().x, codeFont);
			return;
		}
		TextColoredWrapped(ToVec4(theme.Get(Token::Text)), ICON_FA_CODE_COMPARE "  %s", decision.summary.c_str());
		const std::vector<DiffFile> files = FilesFromUnified(decision.text);
		if (files.empty())
		{
			// No diff in the answer: show what the agent wrote instead.
			DrawMarkdown(theme, DecisionMarkdownFor(index, decision.text), ImGui::GetContentRegionAvail().x, codeFont);
			return;
		}
		ImGui::SameLine();
		if (ChipButton(theme, ICON_FA_UP_RIGHT_FROM_SQUARE " Full view") && openDiff)
			openDiff(decision.summary, files);
		for (const DiffFile& file : files)
			DrawDiffFile(theme, file, codeFont);
	}

	void GUI_RedSquirrelChat::DrawDecision(const RedSquirrelTheme& theme, const PendingDecision& decision, size_t index)
	{
		ImGui::PushID(static_cast<int>(index));
		ImGui::Spacing();
		// The decision as one card: what changes, the checks, then the choice. Approve is the one accent button.
		if (!BeginFlatCard(theme, "##decision"))
		{
			EndFlatCard();
			ImGui::PopID();
			return;
		}
		if (!decision.text.empty())
			DrawFlowDecision(theme, decision, index);
		else if (decision.kind == DecisionKind::Plan)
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
			TextColoredWrapped(ToVec4(theme.Get(Token::Text)), ICON_FA_CODE_COMPARE "  Change: %s", decision.summary.c_str());
			if (const auto files = diffs.find(decision.proposalId); files != diffs.end())
			{
				ImGui::SameLine();
				if (ChipButton(theme, ICON_FA_UP_RIGHT_FROM_SQUARE " Full view") && openDiff)
					openDiff(decision.summary, files->second);
				for (const DiffFile& file : files->second)
					DrawDiffFile(theme, file, codeFont);
			}
		}
		ImGui::Spacing();
		TextColoredWrapped(ToVec4(theme.Get(Token::TextMuted)), "Review it, then decide. Nothing is written before you approve.");
		const Rgba accent = theme.Get(Token::Accent);
		ImGui::PushStyleColor(ImGuiCol_Button, ToVec4(accent));
		ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ToVec4(Mix(accent, theme.Get(Token::Text), 0.15f)));
		ImGui::PushStyleColor(ImGuiCol_ButtonActive, ToVec4(Mix(accent, theme.Get(Token::Surface0), 0.15f)));
		ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(1.0f, 1.0f, 1.0f, 1.0f));
		if (MotionButton(ICON_FA_CHECK "  Approve"))
			Decide("approve");
		ImGui::PopStyleColor(4);
		ImGui::SameLine();
		ImGui::SetNextItemWidth(theme.metrics.Scaled(240.0f));
		ImGui::InputTextWithHint("##note", "What should change?", revisionNote.data(), revisionNote.size());
		ImGui::SameLine();
		ImGui::BeginDisabled(revisionNote[0] == '\0');
		if (MotionButton(ICON_FA_PEN "  Revise"))
			Decide("revise");
		ImGui::EndDisabled();
		ImGui::SameLine();
		ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0, 0, 0, 0));
		if (MotionButton(ICON_FA_XMARK "  Reject"))
			Decide("reject");
		ImGui::PopStyleColor();
		EndFlatCard();
		ImGui::PopID();
	}

	void GUI_RedSquirrelChat::DrawPills(const RedSquirrelTheme& theme)
	{


		if (canTryAgain && !timeline.IsBusy())
		{
			ImGui::SameLine(0.0f, theme.metrics.Space(4));
			if (MotionButton(pausedByPerson ? ICON_FA_PLAY "  Carry on" : ICON_FA_ROTATE_RIGHT "  Try again"))
				TryAgain();
			if (ImGui::IsItemHovered())
				ImGui::SetTooltip(pausedByPerson ? "Runs the next step; the steps before it are kept."
					: "Runs the step that failed once more; the steps before it are kept.");
		}
		if (session.IsOpen() && session.Chat().NoteWaiting(conversationId))
		{
			ImGui::SameLine(0.0f, theme.metrics.Space(4));
			TextColoredWrapped(ToVec4(theme.Get(Token::TextMuted)), ICON_FA_ENVELOPE "  note waiting for the next step");
		}

		if (pauseAsked)
		{
			ImGui::SameLine(0.0f, theme.metrics.Space(4));
			TextColoredWrapped(ToVec4(theme.Get(Token::Warning)), ICON_FA_PAUSE "  pausing after this step");
		}
		if (const auto phase = timeline.CurrentPhase())
		{
			ImGui::SameLine(0.0f, theme.metrics.Space(4));
			Pill(theme, theme.PhasePill(*phase), PhaseLabel(*phase), true);
		}
	}

	// The flow and the model, as two small pills at the bottom of the input card.
	void GUI_RedSquirrelChat::DrawPickers(const RedSquirrelTheme& theme)
	{
		ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, ImGui::GetFrameHeight() * 0.5f);
		ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(theme.metrics.Space(3), ImGui::GetStyle().FramePadding.y));
		ImGui::PushStyleColor(ImGuiCol_FrameBg, ToVec4(theme.Get(Token::Surface2)));
		ImGui::PushStyleColor(ImGuiCol_Button, ToVec4(theme.Get(Token::Surface2)));
		// The mode: Ask, Build, Auto or a flow, as one pill.
		DrawModePill(theme);

		// Model: for the agents of a flow that name none themselves.
		ImGui::SameLine();
		const std::string slot = RedSquirrelCapabilities::Setting("model_slot");   // "local" or "rules" wins over the models below
		const std::string label = slot == "local" ? std::string("Local model") : slot == "rules" ? std::string("Rules (no model)")
			: selectedModel.empty() ? std::string("default model") : selectedModel;
		ImGui::SetNextItemWidth(ImGui::CalcTextSize(label.c_str()).x + ImGui::GetFrameHeight() + ImGui::GetStyle().FramePadding.x * 2);
		if (ImGui::BeginCombo("##RedSquirrelModel", label.c_str()))
		{
			if (MotionSelectable("Local model", slot == "local"))
				RedSquirrelCapabilities::SetSetting("model_slot", "local");
			if (MotionSelectable("default model", slot.empty() && selectedModel.empty()))
			{
				RedSquirrelCapabilities::SetSetting("model_slot", "");
				selectedModel.clear();
			}
			if (session.IsOpen())
				for (const std::string& name : session.ProviderNames())
					if (MotionSelectable(name.c_str(), slot.empty() && name == selectedModel))
					{
						RedSquirrelCapabilities::SetSetting("model_slot", "");
						selectedModel = name;
					}
			ImGui::EndCombo();
		}

		ImGui::PopStyleColor(2);
		ImGui::PopStyleVar(2);
	}

	// One card, as in the design: what you type on top, the flow and model pills and the send button under it.
	void GUI_RedSquirrelChat::DrawInput(const RedSquirrelTheme& theme)
	{
		const float radius = theme.metrics.Scaled(12.0f);
		const float buttonSize = ImGui::GetFrameHeight();   // one control high, like the pills beside it
		const float lineHeight = ImGui::GetTextLineHeight();
		const float padding = theme.metrics.Space(3);
		// The palette grows the card upwards while "/" leads the box, and folds away when it does not.
		// Its rows as DrawPalette lays them out: the area chips, up to six tools, the hint, each with the item spacing.
		const float spacing = ImGui::GetStyle().ItemSpacing.y;
		const float tools = input[0] == '/' ? static_cast<float>((std::min)(PaletteMatches(input.data()).size(), static_cast<std::size_t>(6))) : 0.0f;
		const float paletteTarget = input[0] != '/' ? 0.0f : tools * (lineHeight + theme.metrics.Scaled(10.0f) + spacing)
			+ (lineHeight + theme.metrics.Scaled(4.0f) + spacing) + (lineHeight + spacing) + spacing * 2.0f;
		paletteHeight += (paletteTarget - paletteHeight) * (std::min)(1.0f, ImGui::GetIO().DeltaTime * 14.0f);
		if (std::fabs(paletteTarget - paletteHeight) < 0.5f)
			paletteHeight = paletteTarget;
		const float cardHeight = lineHeight * 3.0f + buttonSize + padding * 3 + paletteHeight;
		ImGui::PushStyleVar(ImGuiStyleVar_ChildRounding, radius);
		ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(padding, padding));
		ImGui::PushStyleColor(ImGuiCol_ChildBg, ToVec4(theme.Get(Token::Surface1)));
		ImGui::PushStyleColor(ImGuiCol_Border, ToVec4(focusedInput ? theme.Get(Token::Accent) : theme.Get(Token::Border)));
		ImGui::BeginChild("##RedSquirrelComposer", ImVec2(0.0f, cardHeight), ImGuiChildFlags_Borders | ImGuiChildFlags_AlwaysUseWindowPadding,
			ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
		ImGui::PopStyleColor(2);
		ImGui::PopStyleVar(2);

		if (focusInput)
		{
			ImGui::SetKeyboardFocusHere();
			focusInput = false;
		}
		ImGui::PushStyleColor(ImGuiCol_FrameBg, ImVec4(0, 0, 0, 0));
		ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(0.0f, 0.0f));
		if (paletteHeight > 1.0f)
			DrawPalette(theme, paletteHeight);
		bool submitted = ImGui::InputTextMultiline("##RedSquirrelInput", input.data(), input.size(),
			ImVec2(ImGui::GetContentRegionAvail().x, lineHeight * 3.0f), ImGuiInputTextFlags_EnterReturnsTrue | ImGuiInputTextFlags_CtrlEnterForNewLine
			| ImGuiInputTextFlags_WordWrap   // long questions wrap onto the next line instead of scrolling out of sight
			| (input[0] == '/' ? ImGuiInputTextFlags_CallbackCompletion : 0), input[0] == '/' ? &GUI_RedSquirrelChat::CompleteTool : nullptr, this);
		if (input[0] == '/' && ImGui::IsItemActive())
		{
			if (ImGui::IsKeyPressed(ImGuiKey_DownArrow))
				++paletteSelected;
			if (ImGui::IsKeyPressed(ImGuiKey_UpArrow))
				--paletteSelected;
		}
		focusedInput = ImGui::IsItemActive();
#ifdef REDSQUIRREL_WITH_APACE_LINK
		// "run <name>": APACE's processes are offered above the input; a click sends the phrase like Enter does.
		submitted = GUI_RedSquirrelApaceLink::Instance().DrawRunSuggestions(theme, input.data(), input.size(), focusedInput, submitted) || submitted;
#endif
		ImGui::PopStyleVar();
		ImGui::PopStyleColor();
		if (input[0] == '\0' && !focusedInput)
		{
			// The hint wraps once and is cut with an ellipsis in a narrow window, never clipped mid-letter.
			FittedStyle hint;
			hint.lines = 2;
			hint.tooltip = false;
			DrawFittedText(ImGui::GetWindowDrawList(), ImGui::GetItemRectMin(), ImGui::GetItemRectMax(),
				repoId.empty() ? "Open a repository to ask about it" : RedSquirrelCapabilities::Chat() ? "Ask about the code, or say what to build...  ( / for tools )"
				: "Ask about the code: who calls, where is, what breaks...  ( / for tools )", ToU32(theme.Get(Token::TextMuted)), hint);
		}

		ImGui::SetCursorPosY(ImGui::GetCursorPosY() + padding * 0.5f);
		if (RedSquirrelCapabilities::Chat())
			DrawPickers(theme);
		else
			DrawOfflineChip(theme);   // no flows or models offline: what answers instead

		const bool busy = timeline.IsBusy();
		if (!busy)
			stopping = false;
		const float gap = ImGui::GetStyle().ItemSpacing.x;
		if (busy)
		{
			// Pause after this step: the working step finishes and its result is kept, then the run waits for Carry on.
			ImGui::SameLine(ImGui::GetContentRegionMax().x - buttonSize * 2 - gap);
			ImGui::SetCursorPosY(ImGui::GetCursorPosY() - (buttonSize - ImGui::GetFrameHeight()) * 0.5f);
			ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, buttonSize * 0.5f);
			ImGui::BeginDisabled(pauseAsked || stopping);
			if (IconOnlyButton(ICON_FA_PAUSE "##pauseAfterStep", ImVec2(buttonSize, buttonSize)) && session.IsOpen()
				&& session.Chat().PauseAfterStep(conversationId))
				pauseAsked = true;
			ImGui::EndDisabled();
			ImGui::PopStyleVar();
			if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
				ImGui::SetTooltip(pauseAsked ? "Pausing after this step..." : "Pause after this step: it finishes, then the run waits for Carry on.");
		}
		else
		{
			// The tools: every command of this repository, the same as typing "/". Shown, so they can be found.
			ImGui::SameLine(ImGui::GetContentRegionMax().x - buttonSize * 3 - gap * 2);
			ImGui::SetCursorPosY(ImGui::GetCursorPosY() - (buttonSize - ImGui::GetFrameHeight()) * 0.5f);
			ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, buttonSize * 0.5f);
			if (IconOnlyButton(ICON_FA_TOOLBOX "##tools", ImVec2(buttonSize, buttonSize)) && input[0] != '/')
			{
				std::snprintf(input.data(), input.size(), "/");
				focusInput = true;
			}
			ImGui::PopStyleVar();
			if (ImGui::IsItemHovered())
				ImGui::SetTooltip("Tools: run any command of this repository (callers, explain_view, story_check, ...). Same as typing /");
			// What was typed kept as a header, a footer or a context card: instructions that go with every request.
			ImGui::SameLine(ImGui::GetContentRegionMax().x - buttonSize * 2 - gap);
			ImGui::SetCursorPosY(ImGui::GetCursorPosY() - (buttonSize - ImGui::GetFrameHeight()) * 0.5f);
			if (const std::optional<CardShape> shape = KeepAsButton(theme, "##keepInput", input[0] != '\0' && session.IsOpen(), buttonSize))
			{
				KeepText(*shape, std::string(input.data()));
				std::fill(input.begin(), input.end(), '\0');
			}
		}
		ImGui::SameLine(ImGui::GetContentRegionMax().x - buttonSize);
		const bool typed = std::any_of(input.begin(), std::find(input.begin(), input.end(), '\0'), [](char letter) { return !std::isspace(static_cast<unsigned char>(letter)); });
		const bool canSend = !repoId.empty() && !stopping && (busy || typed);
		const bool clicked = SendButton(theme, busy, canSend, buttonSize);
		if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
			ImGui::SetTooltip(stopping ? "Stopping..." : busy ? "Stop. Enter sends what you typed as a note to the working step."
				: input[0] == '\0' ? "Type a question first. Enter sends, Ctrl+Enter adds a new line." : "Send (Enter). Ctrl+Enter adds a new line.");
		ImGui::EndChild();
		if (clicked && busy)
		{
			if (localRun)
				localRun->stop = true;   // the local model's answer; it ends within a piece
			else if (session.IsOpen())
				session.Chat().Cancel(conversationId);
			stopping = !localRun;
		}
		else if (submitted || clicked)
		{
			Send();
			focusInput = true;
		}
	}

	// The composer's line offline: no flow or model to pick, so it says what answers instead.
	void GUI_RedSquirrelChat::DrawOfflineChip(const RedSquirrelTheme& theme)
	{
		DrawModePill(theme);
		// The model picker stays visible, greyed, with the reason in its tooltip.
		ImGui::SameLine();
		{
			const FeatureState modelSlot = RedSquirrelCapabilities::Check(Feature::AskModelSlot);
			BeginGreyed(modelSlot);
			ImGui::SetNextItemWidth(ImGui::CalcTextSize("default model").x + ImGui::GetFrameHeight() + ImGui::GetStyle().FramePadding.x * 2);
			if (ImGui::BeginCombo("##RedSquirrelModelOff", "default model"))
				ImGui::EndCombo();
			EndGreyed(modelSlot);
		}
		ImGui::SameLine();
		ImGui::AlignTextToFramePadding();
		// Room left of the tools, keep-as and send buttons at the right; cut with an ellipsis when narrow.
		const float room = ImGui::GetContentRegionAvail().x - (ImGui::GetFrameHeight() + ImGui::GetStyle().ItemSpacing.x) * 3.0f - ImGui::GetStyle().ItemSpacing.x
			- (ImGui::CalcTextSize("default model").x + ImGui::GetFrameHeight() + ImGui::GetStyle().FramePadding.x * 2 + ImGui::GetStyle().ItemSpacing.x);   // less the greyed model picker
		const ImVec4 muted = ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled);
		FittedText("answered from the index  \xC2\xB7  / for tools", room, &muted);
		if (ImGui::IsItemHovered())
			ImGui::SetTooltip("No model: questions are answered from the index, nothing leaves this PC.\n"
				"Type / at the start for every command by area: /code/callers, /git/branch_diff, /ui/screenshot ...");
	}

	// An offline answer: a chip saying where it came from, the summary, the cards by group, then questions to ask next.
	// Every card opens its page in the Atlas and its file in the side bar; a question card asks itself.
	void GUI_RedSquirrelChat::DrawMeaning(const RedSquirrelTheme& theme, const MeaningAnswer& answer, size_t index)
	{
		ImGui::PushID(static_cast<int>(index) + 50000);
		const float width = ImGui::GetContentRegionAvail().x;
		{
			const bool tool = answer.entry.rfind("tool:", 0) == 0;
			const std::string label = tool ? std::string(ICON_FA_TERMINAL "  tool \xC2\xB7 ") + answer.entry.substr(5)
				+ (answer.card.title.empty() ? std::string() : " \xC2\xB7 " + answer.card.title)
				: std::string(ICON_FA_MAGNIFYING_GLASS "  ") + (!answer.understood ? "not understood yet" : answer.entry == "meaning" ? "by meaning" : "answered from the index");
			PillStyle style = TintedPill(theme, tool ? Token::SynString : Token::Success, 0.16f);
			style.surface = Token::Surface1;
			style.hoverLift = 0.0f;
			style.height = ImGui::GetTextLineHeight() + theme.metrics.Scaled(6.0f);
			DrawPill(theme, (label + "##answerChip").c_str(), style);
		}
		// With a card, the reply above it is one line: the card says the rest.
		const bool hasCard = !answer.card.Empty();
		std::string summary = answer.summary;
		if (hasCard)
		{
			// The first sentence of the first line with words: a full stop with a space after it (a file name's dot is
			// not one), never inside a code fence; with nothing left, the whole reply stays.
			const std::size_t start = summary.find_first_not_of(" \t\r\n");
			std::string first = start == std::string::npos ? std::string() : summary.substr(start);
			const std::size_t period = first.find(". ");
			const std::size_t line = first.find('\n');
			first = first.substr(0, (std::min)(period == std::string::npos ? first.size() : period + 1, line));
			if (const std::size_t fence = first.find("```"); fence != std::string::npos)
				first = first.substr(0, fence);
			if (first.find_first_not_of(" \t") != std::string::npos)
				summary = first;
		}
		if (!summary.empty())
			DrawMarkdown(theme, ParseMarkdown(summary), width, codeFont);
		ImGui::Spacing();
		if (hasCard)
			DrawAnswerCard(theme, answer.card, index);
#ifdef REDSQUIRREL_WITH_APACE_LINK
		if (answer.entry == "apace_run")
			GUI_RedSquirrelApaceLink::Instance().DrawRunCard(theme, answer.subject, index);
#endif
		if (hasCard)
			DrawAtlasMiniCards(theme, index);

		// The cards, in the groups the command gave them (Callers, Derived, Files, ...); folded under the answer card.
		bool showResults = !hasCard;
		if (hasCard && !answer.cards.empty())
		{
			const std::string fold = "All " + std::to_string(answer.cards.size()) + (answer.cards.size() == 1 ? " result" : " results") + "##allResults";
			showResults = ImGui::TreeNodeEx(fold.c_str(), ImGuiTreeNodeFlags_SpanAvailWidth);
		}
		std::size_t first = showResults ? 0 : answer.cards.size();
		while (first < answer.cards.size())
		{
			std::size_t last = first;
			while (last < answer.cards.size() && answer.cards[last].group == answer.cards[first].group)
				++last;
			if (!answer.cards[first].group.empty())
				TextColoredWrapped(ToVec4(theme.Get(Token::TextMuted)), "%s", answer.cards[first].group.c_str());
			std::vector<GridCard> cards;
			for (std::size_t card = first; card < last; ++card)
			{
				const MeaningCard& found = answer.cards[card];
				cards.push_back({ found.title, found.kind, found.detail, "", found.kind == "question" ? Token::Accent : Token::Border, {} });
			}
			const int clicked = CardGrid(theme, ("##meaning" + std::to_string(first)).c_str(), cards, 230.0f, codeFont);
			if (clicked >= 0)
			{
				const MeaningCard& found = answer.cards[first + static_cast<std::size_t>(clicked)];
				if (found.key.rfind("ask:", 0) == 0)
					Prefill(found.key.substr(4));
				else if (!found.key.empty() && openKey)
					openKey(found.key);
			}
			// Families: a card that stands for names differing only in words not asked. Its chip lists them; a name opens its page.
			for (std::size_t card = first; card < last; ++card)
			{
				const MeaningCard& found = answer.cards[card];
				if (found.variants.empty())
					continue;
				const std::string familyId = std::to_string(index) + "/" + std::to_string(card);
				const bool expanded = openFamilies.count(familyId) > 0;
				ImGui::PushID(static_cast<int>(card) + 70000);
				// The whole family counts, not only the closest names the card lists (familySize includes the card itself).
				const std::size_t others = found.familySize > 1 ? found.familySize - 1 : found.variants.size();
				const std::string chip = std::string(expanded ? ICON_FA_CHEVRON_DOWN : ICON_FA_LAYER_GROUP) + "  " + found.title + "  +" +
					std::to_string(others);
				if (ChipButton(theme, chip.c_str()))
				{
					if (expanded)
						openFamilies.erase(familyId);
					else
						openFamilies.insert(familyId);
				}
				if (ImGui::IsItemHovered())
					ImGui::SetTooltip("%zu more names of this family; the closest %zu are listed", others, found.variants.size());
				if (expanded)
				{
					ImGui::Indent(theme.metrics.Scaled(16.0f));
					for (std::size_t variant = 0; variant < found.variants.size(); ++variant)
					{
						const std::string& name = found.variants[variant];
						if (variant > 0)
							ImGui::SameLine();
						if (ImGui::GetContentRegionAvail().x < ImGui::CalcTextSize(name.c_str()).x + theme.metrics.Scaled(32.0f))
							ImGui::NewLine();
						ImGui::PushID(static_cast<int>(variant));
						if (ChipButton(theme, name.c_str()) && openKey)
							openKey("symbol:" + name);
						ImGui::PopID();
					}
					if (others > found.variants.size())
					{
						// The rest of the family: a symbol search on the words the family shares.
						std::string words;
						for (const std::string& word : found.familyWords)
							words += (words.empty() ? "" : " ") + word;
						if (words.empty())
							words = found.title;
						ImGui::SameLine();
						if (ImGui::GetContentRegionAvail().x < theme.metrics.Scaled(140.0f))
							ImGui::NewLine();
						if (ChipButton(theme, (ICON_FA_MAGNIFYING_GLASS "  and " + std::to_string(others - found.variants.size()) + " more").c_str()))
							RunTool("/code/search_symbols " + words + " limit=100");
					}
					ImGui::Unindent(theme.metrics.Scaled(16.0f));
				}
				ImGui::PopID();
			}
			first = last;
		}
		if (hasCard && !answer.cards.empty() && showResults)
			ImGui::TreePop();
		// A search or grep result (a slash command): every hit with a place gets the shared Copy to agent, the lines around it or its Atlas card.
		if (answer.entry.rfind("tool:", 0) == 0 && answer.understood)
		{
			std::vector<std::size_t> hits;
			for (std::size_t card = 0; card < answer.cards.size() && hits.size() < 30; ++card)
				if (answer.cards[card].kind != "question" && (!answer.cards[card].relPath.empty() || answer.cards[card].key.rfind("symbol:", 0) == 0))
					hits.push_back(card);
			if (!hits.empty() && ImGui::TreeNodeEx(("Copy a hit to an agent  " + std::to_string(hits.size()) + "##copyHits").c_str(), ImGuiTreeNodeFlags_SpanAvailWidth))
			{
				for (const std::size_t card : hits)
				{
					const MeaningCard& found = answer.cards[card];
					ImGui::PushID(static_cast<int>(card) + 80000);
					const AgentCopyRequest request = found.key.rfind("symbol:", 0) == 0 || found.line <= 0 ? AgentCopyForCard(!found.key.empty() ? found.key : "file:" + found.relPath)
						: AgentCopyForCodeHit(found.relPath, found.line);
					CopyToAgentButton(theme, "##hitAgent", request.cacheId, [request] { return request.arguments; }, true);
					ImGui::SameLine();
					ImGui::TextUnformatted(FitToWidth(found.title + (found.relPath.empty() ? std::string() : "  " + found.relPath + (found.line > 0 ? ":" + std::to_string(found.line) : std::string())),
						ImGui::GetContentRegionAvail().x, codeFont).c_str());
					ImGui::PopID();
				}
				ImGui::TreePop();
			}
		}
		if ((answer.cards.empty() || answer.entry == "code" || answer.entry == "fetch:function") && !answer.text.empty() && answer.understood
			&& (!hasCard || answer.card.layer == "file" || answer.card.layer == "module"))
		{
			if (BeginFlatCard(theme, "##meaningText"))
			{
				if (codeFont != nullptr)
					ImGui::PushFont(codeFont);
				ImGui::TextUnformatted(answer.text.c_str());
				if (codeFont != nullptr)
					ImGui::PopFont();
			}
			EndFlatCard();
		}

		// What to ask next, one click each.
		for (std::size_t next = 0; next < answer.next.size(); ++next)
		{
			if (next > 0)
				ImGui::SameLine();
			if (ImGui::GetContentRegionAvail().x < ImGui::CalcTextSize(answer.next[next].c_str()).x + theme.metrics.Scaled(40.0f))
				ImGui::NewLine();
			ImGui::PushID(static_cast<int>(next));
			if (ChipButton(theme, (ICON_FA_ARROW_RIGHT "  " + answer.next[next]).c_str()))
				try
				{
					AskOffline(answer.next[next]);
				}
				catch (const std::exception& problem)
				{
					timeline.AddNotice(std::string("That did not work: ") + problem.what() + ". Try again in a moment.");
				}
			ImGui::PopID();
		}

		// Not understood: teach it once. The question becomes a shape with its subject as {x}.
		if (!answer.understood && answer.entry.rfind("tool:", 0) != 0)
		{
			if (teaching != index)
				TextColoredWrapped(ToVec4(theme.Get(Token::TextMuted)), "The index has no match. Ask with a name from the code (\"who calls integrate\"), or teach this question once.");
			if (teaching != index && MotionButton(ICON_FA_GRADUATION_CAP "  Teach this question"))
			{
				teaching = index;
				teachSubject[0] = '\0';
				teachMessage.clear();
			}
			if (teaching == index && BeginFlatCard(theme, "##teach"))
			{
				static const char* const kLabels[] = { "who calls it", "what it calls", "find the name", "find the text", "search the docs",
					"its class family", "what the file holds", "who reads or writes it", "by meaning" };
				static const char* const kCommands[] = { "callers", "callees", "search_symbols", "find_text", "search_docs", "class_hierarchy",
					"file_overview", "users", "meaning" };
				static const char* const kArguments[] = { "symbol", "symbol", "query", "pattern", "query", "class", "path", "symbol", "" };
				static const char* const kSlots[] = { "symbol", "symbol", "text", "text", "text", "class", "file", "symbol", "topic" };
				TextDisabledWrapped("When I ask \"%s\", answer with", answer.question.c_str());
				ImGui::SetNextItemWidth(theme.metrics.Scaled(240.0f));
				ImGui::Combo("##teachCommand", &teachCommand, kLabels, 9);
				ImGui::TextUnformatted("The name or words in the question it is about (left empty: none)");
				ImGui::SetNextItemWidth(-1.0f);
				ImGui::InputText("##teachSubject", teachSubject.data(), teachSubject.size());
				if (MotionButton(ICON_FA_FLOPPY_DISK "  Save to my phrasebook"))
				{
					std::string pattern;
					for (const char letter : answer.question)
						pattern.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(letter))));
					while (!pattern.empty() && (pattern.back() == '?' || pattern.back() == ' ' || pattern.back() == '.'))
						pattern.pop_back();
					std::string subject(teachSubject.data());
					std::transform(subject.begin(), subject.end(), subject.begin(), [](unsigned char letter) { return static_cast<char>(std::tolower(letter)); });
					if (const std::size_t at = subject.empty() ? std::string::npos : pattern.find(subject); at != std::string::npos)
						pattern.replace(at, subject.size(), "{x}");
					const bool withSubject = pattern.find("{x}") != std::string::npos;
					teachMessage = Phrasebook::Teach(session.PersonalPhrasebook(), pattern, kCommands[teachCommand], withSubject ? kArguments[teachCommand] : "",
						withSubject ? kSlots[teachCommand] : "none") ? "Saved. Ask it again." : "Could not save the phrasebook. Check Settings > Your data, then try again.";
				}
				if (!teachMessage.empty())
				{
					ImGui::SameLine();
					TextColoredWrapped(ToVec4(theme.Get(Token::Success)), "%s", teachMessage.c_str());
				}
			}
			if (teaching == index)
				EndFlatCard();
		}
		ImGui::Dummy(ImVec2(0.0f, theme.metrics.Space(2)));
		ImGui::PopID();
	}

	namespace
	{
		// Each area its own colour, in the palette and on the cards it answers with.
		Token AreaTone(const std::string& area)
		{
			if (area == "code") return Token::Accent;
			if (area == "git") return Token::Info;
			if (area == "view") return Token::SynKeyword;
			if (area == "memory") return Token::Success;
			if (area == "settings") return Token::Warning;
			if (area == "ui") return Token::SynString;
			return Token::SynType;
		}

		// A fuzzy fit: every letter of the query in order. Prefixes, word starts and letters in a row count more; -1: no fit.
		int FuzzyScore(const std::string& query, const std::string& text)
		{
			if (query.empty())
				return 1;
			std::string lower(text);
			std::transform(lower.begin(), lower.end(), lower.begin(), [](unsigned char letter) { return static_cast<char>(std::tolower(letter)); });
			std::size_t from = 0;
			int score = 100;
			int run = 0;
			for (std::size_t index = 0; index < query.size(); ++index)
			{
				const std::size_t found = lower.find(static_cast<char>(std::tolower(static_cast<unsigned char>(query[index]))), from);
				if (found == std::string::npos)
					return -1;
				run = (index > 0 && found == from) ? run + 1 : 0;
				score += run * 5 - static_cast<int>(found - from);
				if (found == 0 || lower[found - 1] == '_' || lower[found - 1] == '/')
					score += 8;
				from = found + 1;
			}
			return (score + (lower.rfind(query, 0) == 0 ? 30 : 0));
		}

		// "/code/call reset" -> area "code", query "call", rest "reset".
		void SplitTool(const std::string& line, std::string& area, std::string& query, std::string& rest)
		{
			const std::size_t space = line.find(' ');
			std::string path = line.substr(1, space == std::string::npos ? std::string::npos : space - 1);
			rest = space == std::string::npos ? std::string() : line.substr(space + 1);
			std::transform(path.begin(), path.end(), path.begin(), [](unsigned char letter) { return static_cast<char>(std::tolower(letter)); });
			const std::size_t slash = path.find('/');
			area = slash == std::string::npos ? std::string() : path.substr(0, slash);
			query = slash == std::string::npos ? path : path.substr(slash + 1);
		}
	}

	std::vector<GUI_RedSquirrelChat::PaletteItem> GUI_RedSquirrelChat::PaletteMatches(const std::string& line) const
	{
		std::vector<PaletteItem> items;
		if (line.empty() || line[0] != '/' || !session.IsOpen())
			return items;
		std::string area, query, rest;
		SplitTool(line, area, query, rest);
		for (const Command* command : session.Commands().List())
		{
			if (!area.empty() && command->area.rfind(area, 0) != 0)
				continue;
			const int score = (std::max)(FuzzyScore(query, command->name), FuzzyScore(query, command->area + "/" + command->name) - 5);
			if (score >= 0)
				items.push_back({ command, score });
		}
		std::stable_sort(items.begin(), items.end(), [](const PaletteItem& left, const PaletteItem& right) { return left.score > right.score; });
		return items;
	}

	int GUI_RedSquirrelChat::CompleteTool(ImGuiInputTextCallbackData* data)
	{
		auto* chat = static_cast<GUI_RedSquirrelChat*>(data->UserData);
		const std::string line(data->Buf, static_cast<std::size_t>(data->BufTextLen));
		const std::vector<PaletteItem> items = chat->PaletteMatches(line);
		if (items.empty())
			return 0;
		const PaletteItem& picked = items[static_cast<std::size_t>(std::clamp(chat->paletteSelected, 0, static_cast<int>(items.size()) - 1))];
		std::string area, query, rest;
		SplitTool(line, area, query, rest);
		const std::string completed = "/" + picked.command->area + "/" + picked.command->name + " " + rest;
		data->DeleteChars(0, data->BufTextLen);
		data->InsertChars(0, completed.c_str());
		chat->paletteSelected = 0;
		return 0;
	}

	void GUI_RedSquirrelChat::DrawPalette(const RedSquirrelTheme& theme, float height)
	{
		const std::string line(input.data());
		const std::vector<PaletteItem> items = PaletteMatches(line);
		paletteSelected = items.empty() ? 0 : std::clamp(paletteSelected, 0, static_cast<int>((std::min)(items.size(), static_cast<std::size_t>(6))) - 1);
		std::string area, query, rest;
		SplitTool(line, area, query, rest);
		ImGui::BeginChild("##palette", ImVec2(0.0f, height - ImGui::GetStyle().ItemSpacing.y), ImGuiChildFlags_None,
			ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
		ImDrawList* drawList = ImGui::GetWindowDrawList();
		// The areas as a row of coloured chips; the one typed is filled, a click starts it.
		std::vector<std::string> areas;
		if (session.IsOpen())
			for (const Command* command : session.Commands().List())
				if (std::find(areas.begin(), areas.end(), command->area) == areas.end())
					areas.push_back(command->area);
		ImGui::TextDisabled("/");
		for (const std::string& name : areas)
		{
			ImGui::SameLine(0.0f, theme.metrics.Scaled(6.0f));
			const bool active = !area.empty() && name.rfind(area, 0) == 0;
			PillStyle style = TintedPill(theme, AreaTone(name), active ? 0.55f : 0.18f);
			style.plainText = active;
			style.height = ImGui::GetTextLineHeight() + theme.metrics.Scaled(4.0f);
			if (DrawPill(theme, name.c_str(), style))
			{
				std::snprintf(input.data(), input.size(), "/%s/", name.c_str());
				focusInput = true;
			}
		}
		// The best commands, the picked one lit in its area's colour.
		const float rowHeight = ImGui::GetTextLineHeight() + theme.metrics.Scaled(10.0f);
		const float width = ImGui::GetContentRegionAvail().x;
		for (std::size_t index = 0; index < items.size() && index < 6; ++index)
		{
			const Command& command = *items[index].command;
			const Token tone = AreaTone(command.area);
			ImGui::PushID(static_cast<int>(index));
			const ImVec2 min = ImGui::GetCursorScreenPos();
			if (ImGui::InvisibleButton("##tool", ImVec2(width, rowHeight)))
			{
				std::snprintf(input.data(), input.size(), "/%s/%s %s", command.area.c_str(), command.name.c_str(), rest.c_str());
				focusInput = true;
			}
			if (ImGui::IsItemHovered())
				paletteSelected = static_cast<int>(index);
			const bool picked = static_cast<int>(index) == paletteSelected;
			const ImVec2 max(min.x + width, min.y + rowHeight);
			if (picked)
			{
				drawList->AddRectFilled(min, max, ToU32(Mix(theme.Get(Token::Surface2), theme.Get(tone), 0.22f)), rowHeight * 0.5f);
				drawList->AddRectFilled(ImVec2(min.x + 3.0f, min.y + rowHeight * 0.25f), ImVec2(min.x + 6.0f, max.y - rowHeight * 0.25f), ToU32(theme.Get(tone)), 2.0f);
			}
			const float textY = min.y + (rowHeight - ImGui::GetTextLineHeight()) * 0.5f;
			float x = min.x + theme.metrics.Scaled(14.0f);
			DrawLoggedText(drawList, ImVec2(x, textY), ToU32(theme.Get(tone)), command.area.c_str());
			x += ImGui::CalcTextSize(command.area.c_str()).x;
			DrawLoggedText(drawList, ImVec2(x, textY), ToU32(theme.Get(Token::TextMuted)), "/");
			x += ImGui::CalcTextSize("/").x;
			DrawLoggedText(drawList, ImVec2(x, textY), ToU32(theme.Get(Token::Text)), command.name.c_str());
			x += ImGui::CalcTextSize(command.name.c_str()).x + theme.metrics.Scaled(14.0f);
			DrawFittedText(drawList, ImVec2(x, textY), ImVec2((std::max)(x, max.x - theme.metrics.Scaled(8.0f)), max.y), command.summary, ToU32(theme.Get(Token::TextMuted)));
			ImGui::PopID();
		}
		// What the picked one takes: required names bold, optional ones with their default.
		if (!items.empty())
		{
			const Command& command = *items[static_cast<std::size_t>(paletteSelected)].command;
			std::string hint = ICON_FA_TERMINAL "  /" + command.area + "/" + command.name;
			for (const CommandParameter& parameter : command.parameters)
				hint += parameter.required ? "  <" + parameter.name + ">" : "  [" + parameter.name + (parameter.defaultValue.is_null() ? "" : "=" + (parameter.defaultValue.is_string()
					? parameter.defaultValue.get<std::string>() : parameter.defaultValue.dump())) + "]";
			ImGui::TextDisabled("%s     Tab completes, Enter runs", hint.c_str());
		}
		else
			ImGui::TextDisabled("No tool fits /%s%s", area.empty() ? "" : (area + "/").c_str(), query.c_str());
		ImGui::EndChild();
	}

	void GUI_RedSquirrelChat::RunTool(const std::string& line)
	{
		if (!session.IsOpen())
			return;
		std::string area, query, rest;
		SplitTool(line, area, query, rest);
		const std::vector<PaletteItem> items = PaletteMatches(line);
		const Command* command = session.Commands().Find(query);
		if (command == nullptr && !items.empty())
			command = items[static_cast<std::size_t>(std::clamp(paletteSelected, 0, static_cast<int>(items.size()) - 1))].command;
		paletteSelected = 0;
		std::fill(input.begin(), input.end(), '\0');
		if (command == nullptr)
		{
			timeline.AddNotice("No tool fits " + line + ". Type / to see them all.");
			return;
		}
		// The words after it: name=value pairs, the rest one value for the first parameter it needs.
		Json arguments = Json::object();
		std::string loose;
		std::istringstream words(rest);
		for (std::string word; words >> word;)
		{
			const std::size_t equals = word.find('=');
			if (equals != std::string::npos && equals > 0)
				arguments[word.substr(0, equals)] = word.substr(equals + 1);
			else
				loose += (loose.empty() ? "" : " ") + word;
		}
		const CommandParameter* first = nullptr;
		for (const CommandParameter& parameter : command->parameters)
			if (!arguments.contains(parameter.name) && (first == nullptr || (parameter.required && !first->required)))
				first = &parameter;
		if (!loose.empty() && first != nullptr)
			arguments[first->name] = loose;
		for (const CommandParameter& parameter : command->parameters)
			if (arguments.contains(parameter.name) && arguments[parameter.name].is_string()
				&& (parameter.kind == ParameterKind::Integer || parameter.kind == ParameterKind::Number))
				arguments[parameter.name] = std::atof(arguments[parameter.name].get<std::string>().c_str());
		const std::string shown = "/" + command->area + "/" + command->name + (rest.empty() ? "" : " " + rest);
		scrollToBottom = true;
		if (conversationId.empty())
		{
			conversationId = session.Conversations().Create(session.RepositoryId(), TitleFallback(shown)).id;
			GUI_RedSquirrelSessions::RememberChat(conversationId, sessionId);   // a new chat belongs to the active session
			if (conversationsChanged)
				conversationsChanged();
		}
		timeline.AddUserMessage(shown);
		session.Conversations().AddMessage(conversationId, "user", shown);
		RunQuick([this, id = conversationId, shown, name = command->name, path = command->area + "/" + command->name, arguments]
		{
			const CommandResult result = session.Commands().Run(name, arguments, { "ui", CommandTier::Navigate, id, {} });
			MeaningAnswer answer;
			answer.question = shown;
			answer.entry = "tool:" + path;
			answer.text = result.text;
			answer.understood = result.error.empty();
			answer.cards = CardsFromCommand(result.data, result.text, name == "find_text" ? "line" : name == "search_docs" ? "doc" : "function");
			answer.summary = !result.error.empty() ? "`/" + path + "` could not run: " + result.error
				: answer.cards.empty() ? std::string() : std::to_string(answer.cards.size()) + (answer.cards.size() == 1 ? " result." : " results.");
			return QuickResult{ "meaning", id, shown, MeaningAnswerToJson(answer).dump(-1, ' ', false, Json::error_handler_t::replace) };
		});
	}

	void GUI_RedSquirrelChat::DrawModePill(const RedSquirrelTheme& theme)
	{
		struct Mode
		{
			const char* name;
			const char* icon;
			Token tone;
			const char* what;
			bool needsModel;
		};
		static const Mode kModes[] = {
			{ "Ask", ICON_FA_COMMENTS, Token::Info, "Answers with context; the pages and files it used land in the Atlas and Recent work", false },
			{ "Build", ICON_FA_HAMMER, Token::Accent, "Say what to change: a plan, then a diff to review", true },
			{ "Auto", ICON_FA_WAND_MAGIC_SPARKLES, Token::SynKeyword, "Ask or Build, chosen for each message", true },
		};
		const bool connected = RedSquirrelCapabilities::Chat();
		// Offline the chat asks the index, unless a flow that needs no model was chosen.
		const auto flows = session.IsOpen() ? session.Flows() : std::vector<FlowEntry>{};
		const bool offlineFlow = std::any_of(flows.begin(), flows.end(), [&](const FlowEntry& flow) { return flow.name == selectedFlow && !flow.needsModel; });
		const std::string current = connected || offlineFlow ? selectedFlow : std::string("Ask");
		const Mode* shown = nullptr;
		for (const Mode& mode : kModes)
			if (current == mode.name)
				shown = &mode;
		const Token tone = shown != nullptr ? (connected ? shown->tone : Token::Success) : Token::SynType;
		const std::string label = std::string(shown != nullptr ? shown->icon : ICON_FA_DIAGRAM_PROJECT) + "  " + current + (connected ? "" : " · offline")
			+ "  " ICON_FA_CHEVRON_UP;
		DrawPill(theme, (label + "##mode").c_str(), TintedPill(theme, tone));
		if (!BeginHoverPanel("##modes", theme.metrics.Scaled(420.0f), true, false, theme.metrics.Scaled(6.0f)))
			return;
		const auto row = [&](const char* name, const char* icon, Token rowTone, const char* what, bool enabled)
		{
			ImGui::PushID(name);
			const float rowHeight = ImGui::GetTextLineHeight() * 2.0f + theme.metrics.Scaled(12.0f);
			const ImVec2 rowMin = ImGui::GetCursorScreenPos();
			const float rowWidth = ImGui::GetContentRegionAvail().x;
			ImGui::BeginDisabled(!enabled);
			if (ImGui::InvisibleButton("##row", ImVec2(rowWidth, rowHeight)))
			{
				selectedFlow = name;
				ImGui::CloseCurrentPopup();
			}
			ImGui::EndDisabled();
			const bool lit = ImGui::IsItemHovered() || current == name;
			ImDrawList* list = ImGui::GetWindowDrawList();
			if (lit)
				list->AddRectFilled(rowMin, ImVec2(rowMin.x + rowWidth, rowMin.y + rowHeight), ToU32(Mix(theme.Get(Token::Surface2), theme.Get(rowTone), 0.2f)),
					theme.metrics.Scaled(10.0f));
			const float pad = theme.metrics.Scaled(10.0f);
			const float top = rowMin.y + theme.metrics.Scaled(6.0f);
			const float right = rowMin.x + rowWidth - pad;
			DrawFittedText(list, ImVec2(rowMin.x + pad, top), ImVec2(right, top + ImGui::GetTextLineHeight()), std::string(icon) + "  " + name,
				ToU32(theme.Get(enabled ? rowTone : Token::TextMuted)));
			DrawFittedText(list, ImVec2(rowMin.x + pad, top + ImGui::GetTextLineHeight()), ImVec2(right, rowMin.y + rowHeight), enabled ? what : RedSquirrelCapabilities::Check(Feature::Chat).reason,
				ToU32(theme.Get(Token::TextMuted)));
			ImGui::PopID();
		};
		for (const Mode& mode : kModes)
			row(mode.name, mode.icon, connected ? mode.tone : Token::Success, mode.what, connected || !mode.needsModel);
		if (session.IsOpen())
		{
			// The flows by section, in a list of their own that scrolls; offline the ones without a model step still run.
			ImGui::Separator();
			ImGui::TextDisabled("Playbooks");
			ImGui::BeginChild("##modeFlows", ImVec2(0.0f, theme.metrics.Scaled(300.0f)));
			std::string section;
			for (const FlowEntry& flow : flows)
			{
				if (flow.name == "Ask" || flow.name == "Build")
					continue;
				if (flow.section != section)
				{
					section = flow.section;
					ImGui::TextDisabled("%s", section.c_str());
				}
				row(flow.name.c_str(), flow.needsModel ? ICON_FA_DIAGRAM_PROJECT : ICON_FA_BOLT, Token::SynType,
					flow.description.empty() ? "a playbook of steps" : flow.description.c_str(), connected || !flow.needsModel);
			}
			ImGui::EndChild();
		}
		ImGui::Separator();
		ImGui::TextDisabled(ICON_FA_TERMINAL "  / at the start of the box: every tool, by area");
		EndHoverPanel();
	}
}

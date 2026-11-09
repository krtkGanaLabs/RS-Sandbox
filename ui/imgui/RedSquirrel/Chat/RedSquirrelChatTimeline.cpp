#include "RedSquirrelChatTimeline.h"

#include <cctype>

namespace redsquirrel
{
	Phase RedSquirrelChatTimeline::PhaseForNode(std::string_view nodeName)
	{
		// Flow node names ("Plan", "Approve change") and the older agent node ids ("await_plan").
		std::string lower(nodeName);
		for (char& character : lower)
			character = static_cast<char>(std::tolower(static_cast<unsigned char>(character)));
		const std::string_view node = lower;
		if (node.substr(0, 7) == "approve")
			return Phase::Review;
		if (node == "change")
			return Phase::Building;
		if (node == "plan")
			return Phase::Planning;
		if (node.substr(0, 4) == "step" || node == "apply_change")
			return Phase::Building;
		if (node == "await_plan" || node == "await_approval")
			return Phase::Review;
		if (node == "finalize")
			return Phase::Done;
		return Phase::Thinking;
	}

	void RedSquirrelChatTimeline::AddUserMessage(std::string text)
	{
		ChatEntry entry;
		entry.fromUser = true;
		entry.text = std::move(text);
		entries.push_back(std::move(entry));
	}

	void RedSquirrelChatTimeline::AddNotice(std::string text)
	{
		ChatEntry entry;
		entry.notice = true;
		entry.text = std::move(text);
		entries.push_back(std::move(entry));
	}

	size_t RedSquirrelChatTimeline::AddPicture(std::string what)
	{
		ChatEntry entry;
		entry.isPicture = true;
		entry.text = std::move(what);
		entries.push_back(std::move(entry));
		return (entries.size() - 1);
	}

	void RedSquirrelChatTimeline::SetPicture(size_t index, ExplainView view)
	{
		if (index >= entries.size() || !entries[index].isPicture)
			return;
		entries[index].text = view.title;
		entries[index].picture = std::move(view);
	}

	void RedSquirrelChatTimeline::SetPictureFailed(size_t index, std::string reason)
	{
		if (index >= entries.size() || !entries[index].isPicture)
			return;
		entries[index].failed = true;
		entries[index].text = std::move(reason);
	}

	void RedSquirrelChatTimeline::AddMeaning(MeaningAnswer answer)
	{
		ChatEntry entry;
		entry.text = answer.summary;
		entry.model = "offline meaning search";
		entry.meaning = std::move(answer);
		entries.push_back(std::move(entry));
	}

	void RedSquirrelChatTimeline::AddFinishedReply(std::string text, std::string model)
	{
		ChatEntry entry;
		entry.text = std::move(text);
		entry.model = std::move(model);
		entries.push_back(std::move(entry));
	}

	void RedSquirrelChatTimeline::Clear()
	{
		entries.clear();
	}

	void RedSquirrelChatTimeline::BeginReply(std::string model)
	{
		ChatEntry entry;
		entry.model = std::move(model);
		entry.streaming = true;
		entry.phases.push_back({ Phase::Thinking, "", false });
		entries.push_back(std::move(entry));
	}

	ChatEntry* RedSquirrelChatTimeline::ActiveReply()
	{
		if (entries.empty() || entries.back().fromUser || !entries.back().streaming)
			return nullptr;
		return &entries.back();
	}

	void RedSquirrelChatTimeline::OnStage(std::string_view node, std::string detail)
	{
		ChatEntry* reply = ActiveReply();
		if (reply == nullptr)
			return;
		const Phase phase = PhaseForNode(node);
		if (!reply->phases.empty() && reply->phases.back().phase == phase && !reply->phases.back().finished)
		{
			reply->phases.back().detail = std::move(detail);   // same phase, newer detail
			return;
		}
		if (!reply->phases.empty())
			reply->phases.back().finished = true;
		reply->phases.push_back({ phase, std::move(detail), false });
	}

	void RedSquirrelChatTimeline::OnToken(std::string_view text)
	{
		if (ChatEntry* reply = ActiveReply())
			reply->text.append(text);
	}

	void RedSquirrelChatTimeline::FinishPhases(Phase finalPhase)
	{
		ChatEntry* reply = ActiveReply();
		if (reply == nullptr)
			return;
		for (PhaseMark& mark : reply->phases)
			mark.finished = true;
		if (reply->phases.empty() || reply->phases.back().phase != finalPhase)
			reply->phases.push_back({ finalPhase, "", true });
		reply->streaming = false;
	}

	void RedSquirrelChatTimeline::OnContext(std::vector<ChatCitation> files, int tokens)
	{
		ChatEntry* reply = ActiveReply();
		if (reply == nullptr)
			return;
		reply->contextFiles = std::move(files);
		reply->contextTokens = tokens;
	}

	void RedSquirrelChatTimeline::OnAnswer(std::string text, std::vector<ChatCitation> citations)
	{
		ChatEntry* reply = ActiveReply();
		if (reply == nullptr)
			return;
		if (!text.empty())
			reply->text = std::move(text);   // the final answer replaces streamed partial text
		reply->citations = std::move(citations);
		FinishPhases(Phase::Done);
	}

	void RedSquirrelChatTimeline::OnDecision(PendingDecision decision)
	{
		ChatEntry* reply = ActiveReply();
		if (reply == nullptr)
			return;
		reply->decision = std::move(decision);
		FinishPhases(Phase::Review);
	}

	void RedSquirrelChatTimeline::OnError(std::string message)
	{
		ChatEntry* reply = ActiveReply();
		if (reply == nullptr)
			return;
		reply->failed = true;
		if (reply->text.empty())
			reply->text = std::move(message);
		FinishPhases(Phase::Failed);
	}

	void RedSquirrelChatTimeline::SetTraceId(std::string traceId)
	{
		if (ChatEntry* reply = ActiveReply(); reply != nullptr)
			reply->traceId = std::move(traceId);
	}

	void RedSquirrelChatTimeline::OnCancelled()
	{
		ChatEntry* reply = ActiveReply();
		if (reply == nullptr)
			return;
		reply->cancelled = true;
		for (PhaseMark& mark : reply->phases)
			mark.finished = true;
		reply->streaming = false;
	}

	void RedSquirrelChatTimeline::ResolveDecision()
	{
		for (auto entry = entries.rbegin(); entry != entries.rend(); ++entry)
		{
			if (entry->decision)
			{
				entry->decision.reset();
				return;
			}
		}
	}

	bool RedSquirrelChatTimeline::IsBusy() const
	{
		return (!entries.empty() && !entries.back().fromUser && entries.back().streaming);
	}

	std::optional<Phase> RedSquirrelChatTimeline::CurrentPhase() const
	{
		if (!IsBusy() || entries.back().phases.empty())
			return std::nullopt;
		return entries.back().phases.back().phase;
	}
}

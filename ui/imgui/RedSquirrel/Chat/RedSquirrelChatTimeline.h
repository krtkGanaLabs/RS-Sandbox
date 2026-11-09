#pragma once

#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "RedSquirrelExplainView.h"
#include "RedSquirrelMeaningSearch.h"

#include "RedSquirrelTheme.h"

namespace redsquirrel
{
	struct PhaseMark
	{
		Phase phase = Phase::Thinking;
		std::string detail;
		bool finished = false;
	};

	enum class DecisionKind { Plan, Change };

	// A file (and line, if known) an answer was based on.
	struct ChatCitation
	{
		std::string relPath;
		int line = 0;
	};

	struct PendingDecision
	{
		DecisionKind kind = DecisionKind::Change;
		std::string proposalId;      // for a change
		std::string summary;         // plan title or change summary
		std::string details;         // plan or diff payload as JSON text, drawn by the card (older runs)
		std::string text;            // the plan (Markdown) or the change (unified diff) of a flow run
	};

	struct ChatEntry
	{
		bool fromUser = false;
		bool notice = false;      // a one-line note from RedSquirrel itself, e.g. an undo
		std::string text;
		std::string model;           // provider:model that answered
		std::vector<PhaseMark> phases;
		bool streaming = false;
		bool failed = false;
		bool cancelled = false;
		std::vector<ChatCitation> citations;
		std::vector<ChatCitation> contextFiles;   // what the question started with, found locally
		int contextTokens = 0;
		std::string traceId;      // what the run did, for the trace window
		std::optional<PendingDecision> decision;
		bool isPicture = false;            // a picture of the code; text says what while it is drawn
		std::optional<ExplainView> picture;
		std::optional<MeaningAnswer> meaning;   // offline meaning search: answered from the index, drawn as cards
	};

	// The conversation as the chat shows it. No ImGui, no JSON: the GUI feeds it
	// decoded bridge events and draws what is here. UI thread only.
	class RedSquirrelChatTimeline
	{
	public:
		void AddUserMessage(std::string text);
		void AddNotice(std::string text);
		// A picture of the code that is still being made; returns its place for SetPicture.
		size_t AddPicture(std::string what);
		void SetPicture(size_t index, ExplainView view);
		void SetPictureFailed(size_t index, std::string reason);
		void AddFinishedReply(std::string text, std::string model);   // from saved history
		void AddMeaning(MeaningAnswer answer);
		void Clear();
		void BeginReply(std::string model);
		void OnStage(std::string_view node, std::string detail);
		void OnToken(std::string_view text);
		void OnContext(std::vector<ChatCitation> files, int tokens);
		void OnAnswer(std::string text, std::vector<ChatCitation> citations = {});
		void SetTraceId(std::string traceId);   // of the active reply
		void OnDecision(PendingDecision decision);
		void OnError(std::string message);
		void OnCancelled();
		void ResolveDecision();      // the user answered; the run continues

		bool IsBusy() const;
		std::optional<Phase> CurrentPhase() const;
		const std::vector<ChatEntry>& Entries() const { return entries; }

		static Phase PhaseForNode(std::string_view node);

	private:
		ChatEntry* ActiveReply();
		void FinishPhases(Phase finalPhase);

		std::vector<ChatEntry> entries;
	};
}

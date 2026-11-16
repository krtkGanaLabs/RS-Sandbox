#pragma once

// The Confirm card of an MCP job (docs/plans/mcp.md): the server (rs mcp-agent) writes pending_approval.json when an outside agent calls an approve-class
// tool; the app shows the card on the job page and writes approval_answer.json; the server reads the answers back and tells the outside agent.
// Both files sit in the job's folder. Nothing here acts on the tool: an answer is only recorded.

#include <filesystem>
#include <optional>
#include <string>
#include <vector>

#include <nlohmann/json.hpp>

namespace redsquirrel
{
	constexpr const char* kMcpAnswerApproved = "approved";
	constexpr const char* kMcpAnswerDeclined = "declined";
	// What the outside agent is told for a declined card, and what the card says after Approve (ADO writes come in a later step).
	constexpr const char* kMcpDeclinedText = "declined by the person";
	constexpr const char* kMcpApprovedText = "Approved; ADO writes come later";

	struct AgentMcpApprovalCard
	{
		int id = 0;                 // 1, 2, 3 ... in the order the tool calls came
		std::string tool;           // ado.comment
		std::string question;       // Post comment to Azure DevOps?
		std::string accept;         // Post comment
		std::string time;
		nlohmann::json arguments = nlohmann::json::object();
		std::string executor = "mcp";   // which executor asked
	};

	struct AgentMcpApprovalAnswer
	{
		int id = 0;                 // the card's id
		std::string tool;
		std::string answer;         // approved or declined
		std::string time;
	};

	std::filesystem::path AgentMcpPendingPath(const std::filesystem::path& jobFolder);   // pending_approval.json
	std::filesystem::path AgentMcpAnswerPath(const std::filesystem::path& jobFolder);    // approval_answer.json

	// Every card the server wrote, oldest first. A missing or damaged file reads as no cards.
	std::vector<AgentMcpApprovalCard> AgentMcpReadCards(const std::filesystem::path& jobFolder);
	// Every answer recorded, oldest first. A missing or damaged file reads as no answers.
	std::vector<AgentMcpApprovalAnswer> AgentMcpReadAnswers(const std::filesystem::path& jobFolder);
	// The oldest card without an answer.
	std::optional<AgentMcpApprovalCard> AgentMcpNextPending(const std::filesystem::path& jobFolder);
	// Records the answer for a card (approved or declined). False with the reason: unknown answer word, no such card, or the card is answered already.
	// Written whole to a temporary file and moved over, so the server never reads half a file. File IO: call it off the UI thread.
	bool AgentMcpWriteAnswer(const std::filesystem::path& jobFolder, int cardId, const std::string& answer, const std::string& time, std::string& error);
	// The answer recorded for a card, or an empty string.
	std::string AgentMcpAnswerFor(const std::filesystem::path& jobFolder, int cardId);
}

#include "RedSquirrelAgentMcpApproval.h"

#include <fstream>
#include <sstream>
#include <system_error>

namespace redsquirrel
{
	namespace
	{
		using Json = nlohmann::json;

		Json ReadJsonFile(const std::filesystem::path& path)
		{
			std::ifstream file(path, std::ios::binary);
			if (!file)
				return Json();
			std::ostringstream text;
			text << file.rdbuf();
			return (Json::parse(text.str(), nullptr, false));
		}
	}

	std::filesystem::path AgentMcpPendingPath(const std::filesystem::path& jobFolder)
	{
		return (jobFolder / "pending_approval.json");
	}

	std::filesystem::path AgentMcpAnswerPath(const std::filesystem::path& jobFolder)
	{
		return (jobFolder / "approval_answer.json");
	}

	std::vector<AgentMcpApprovalCard> AgentMcpReadCards(const std::filesystem::path& jobFolder)
	{
		std::vector<AgentMcpApprovalCard> cards;
		const Json document = ReadJsonFile(AgentMcpPendingPath(jobFolder));
		if (!document.is_object() || !document.contains("cards") || !document["cards"].is_array())
			return cards;
		int position = 0;
		for (const Json& row : document["cards"])
		{
			++position;
			if (!row.is_object())
				continue;
			AgentMcpApprovalCard card;
			card.id = (row.contains("id") && row["id"].is_number_integer()) ? row["id"].get<int>() : position;   // a file of the first version has no ids
			card.tool = row.value("tool", std::string());
			card.question = row.value("question", std::string());
			card.accept = row.value("accept", std::string());
			card.time = row.value("time", std::string());
			card.executor = row.value("executor", std::string("mcp"));
			if (row.contains("arguments") && row["arguments"].is_object())
				card.arguments = row["arguments"];
			cards.push_back(std::move(card));
		}
		return cards;
	}

	std::vector<AgentMcpApprovalAnswer> AgentMcpReadAnswers(const std::filesystem::path& jobFolder)
	{
		std::vector<AgentMcpApprovalAnswer> answers;
		const Json document = ReadJsonFile(AgentMcpAnswerPath(jobFolder));
		if (!document.is_object() || !document.contains("answers") || !document["answers"].is_array())
			return answers;
		for (const Json& row : document["answers"])
		{
			if (!row.is_object() || !row.contains("id") || !row["id"].is_number_integer())
				continue;
			answers.push_back({ row["id"].get<int>(), row.value("tool", std::string()), row.value("answer", std::string()), row.value("time", std::string()) });
		}
		return answers;
	}

	std::string AgentMcpAnswerFor(const std::filesystem::path& jobFolder, int cardId)
	{
		for (const AgentMcpApprovalAnswer& answer : AgentMcpReadAnswers(jobFolder))
			if (answer.id == cardId)
				return answer.answer;
		return std::string();
	}

	std::optional<AgentMcpApprovalCard> AgentMcpNextPending(const std::filesystem::path& jobFolder)
	{
		for (const AgentMcpApprovalCard& card : AgentMcpReadCards(jobFolder))
			if (AgentMcpAnswerFor(jobFolder, card.id).empty())
				return card;
		return std::nullopt;
	}

	bool AgentMcpWriteAnswer(const std::filesystem::path& jobFolder, int cardId, const std::string& answer, const std::string& time, std::string& error)
	{
		if (answer != kMcpAnswerApproved && answer != kMcpAnswerDeclined)
		{
			error = "The answer must be approved or declined";
			return false;
		}
		std::string tool;
		bool known = false;
		for (const AgentMcpApprovalCard& card : AgentMcpReadCards(jobFolder))
			if (card.id == cardId)
			{
				known = true;
				tool = card.tool;
			}
		if (!known)
		{
			error = "There is no card " + std::to_string(cardId) + " waiting";
			return false;
		}
		std::vector<AgentMcpApprovalAnswer> answers = AgentMcpReadAnswers(jobFolder);
		for (const AgentMcpApprovalAnswer& recorded : answers)
			if (recorded.id == cardId)
			{
				error = "Card " + std::to_string(cardId) + " is answered already (" + recorded.answer + ")";
				return false;
			}
		answers.push_back({ cardId, tool, answer, time });
		Json rows = Json::array();
		for (const AgentMcpApprovalAnswer& row : answers)
			rows.push_back({ { "id", row.id }, { "tool", row.tool }, { "answer", row.answer }, { "time", row.time } });
		const std::filesystem::path target = AgentMcpAnswerPath(jobFolder);
		const std::filesystem::path temporary = target.string() + ".tmp";
		{
			std::ofstream file(temporary, std::ios::binary | std::ios::trunc);
			if (!file)
			{
				error = "Could not write " + temporary.string();
				return false;
			}
			file << Json{ { "version", 1 }, { "answers", rows } }.dump(2);
			if (!file.good())
			{
				error = "Could not write " + temporary.string();
				return false;
			}
		}
		std::error_code moveError;
		std::filesystem::rename(temporary, target, moveError);   // replaces the old file on both Windows and POSIX
		if (moveError)
		{
			error = "Could not save the answer: " + moveError.message();
			return false;
		}
		return true;
	}
}

#pragma once

#include <optional>
#include <string>
#include <vector>

#include "RedSquirrelDatabase.h"

namespace redsquirrel
{
	struct ConversationRecord
	{
		std::string id;
		std::string repositoryId;
		std::string title;
		std::string createdAt;
		std::string updatedAt;
	};

	struct MessageRecord
	{
		std::string id;
		std::string conversationId;
		std::string role;      // "user" or "assistant"
		std::string content;
		std::string createdAt;
	};

	// Conversations and their messages, per repository, newest first.
	class ConversationStore
	{
	public:
		explicit ConversationStore(Database& database) : database(database.ForApp()) {}

		ConversationRecord Create(const std::string& repositoryId, const std::string& title);
		std::optional<ConversationRecord> Get(const std::string& conversationId);
		std::vector<ConversationRecord> List(const std::string& repositoryId, int limit = 50);
		void Rename(const std::string& conversationId, const std::string& title);
		void Remove(const std::string& conversationId);

		MessageRecord AddMessage(const std::string& conversationId, const std::string& role, const std::string& content);
		std::vector<MessageRecord> Messages(const std::string& conversationId, int limit = 200);   // oldest first

	private:
		Database& database;
	};
}

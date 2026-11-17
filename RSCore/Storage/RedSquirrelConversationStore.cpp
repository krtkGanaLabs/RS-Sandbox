#include "RedSquirrelConversationStore.h"

#include <algorithm>

#include "RedSquirrelIds.h"

namespace redsquirrel
{
	namespace
	{
		ConversationRecord ReadConversation(Statement& row)
		{
			return { row.Text(0), row.Text(1), row.Text(2), row.Text(3), row.Text(4) };
		}
	}

	ConversationRecord ConversationStore::Create(const std::string& repositoryId, const std::string& title)
	{
		const std::string now = NowUtc();
		ConversationRecord conversation{ RandomId(), repositoryId, title, now, now };
		database.Write("conversations.create", [&](Connection& connection)
		{
			connection.Prepare("INSERT INTO conversations(id, repo_id, title, created_at, updated_at) VALUES (?, ?, ?, ?, ?)")
				.Bind(1, conversation.id).Bind(2, repositoryId).Bind(3, title).Bind(4, now).Bind(5, now).Run();
		});
		return conversation;
	}

	std::optional<ConversationRecord> ConversationStore::Get(const std::string& conversationId)
	{
		Statement row = database.ForThisThread().Prepare(
			"SELECT id, repo_id, title, created_at, updated_at FROM conversations WHERE id = ?");
		row.Bind(1, conversationId);
		if (!row.Step())
			return std::nullopt;
		return ReadConversation(row);
	}

	std::vector<ConversationRecord> ConversationStore::List(const std::string& repositoryId, int limit)
	{
		Statement rows = database.ForThisThread().Prepare(
			"SELECT id, repo_id, title, created_at, updated_at FROM conversations WHERE repo_id = ? ORDER BY updated_at DESC LIMIT ?");
		rows.Bind(1, repositoryId).Bind(2, limit);
		std::vector<ConversationRecord> conversations;
		while (rows.Step())
			conversations.push_back(ReadConversation(rows));
		return conversations;
	}

	void ConversationStore::Rename(const std::string& conversationId, const std::string& title)
	{
		database.Write("conversations.rename", [&](Connection& connection)
		{
			connection.Prepare("UPDATE conversations SET title = ? WHERE id = ?").Bind(1, title).Bind(2, conversationId).Run();
		});
	}

	void ConversationStore::Remove(const std::string& conversationId)
	{
		database.Write("conversations.remove", [&](Connection& connection)
		{
			connection.Prepare("DELETE FROM conversations WHERE id = ?").Bind(1, conversationId).Run();
		});
	}

	MessageRecord ConversationStore::AddMessage(const std::string& conversationId, const std::string& role, const std::string& content)
	{
		MessageRecord message{ RandomId(), conversationId, role, content, NowUtc() };
		database.Write("messages.add", [&](Connection& connection)
		{
		connection.Prepare("INSERT INTO messages(id, conversation_id, role, content, created_at) VALUES (?, ?, ?, ?, ?)")
			.Bind(1, message.id).Bind(2, conversationId).Bind(3, role).Bind(4, content).Bind(5, message.createdAt).Run();
		connection.Prepare("UPDATE conversations SET updated_at = ? WHERE id = ?").Bind(1, message.createdAt).Bind(2, conversationId).Run();
		});   // both rows or none: the job is one savepoint
		return message;
	}

	std::vector<MessageRecord> ConversationStore::Messages(const std::string& conversationId, int limit)
	{
		// The newest messages, returned oldest first; rowid breaks ties within the same second.
		Statement rows = database.ForThisThread().Prepare(
			"SELECT id, conversation_id, role, content, created_at FROM messages WHERE conversation_id = ? "
			"ORDER BY created_at DESC, rowid DESC LIMIT ?");
		rows.Bind(1, conversationId).Bind(2, limit);
		std::vector<MessageRecord> messages;
		while (rows.Step())
			messages.push_back({ rows.Text(0), rows.Text(1), rows.Text(2), rows.Text(3), rows.Text(4) });
		std::reverse(messages.begin(), messages.end());
		return messages;
	}
}

#include "RedSquirrelWorkingSetStore.h"

#include <unordered_set>

#include "RedSquirrelIds.h"

namespace redsquirrel
{
	void WorkingSetStore::Add(const std::string& conversationId, const std::vector<std::string>& relPaths, FileUse use)
	{
		// Fire and forget: the chat records what it read while it works. List waits for these first.
		database.Pending().Add(database.WriteAsync("working_set.add", [relPaths, conversationId, use, stamp = NowUtc()](Connection& connection)
		{
		std::unordered_set<std::string> seen;
		for (const std::string& relPath : relPaths)
		{
			if (!seen.insert(relPath).second)
				continue;
			connection
				.Prepare("INSERT INTO working_set(conversation_id, rel_path, source, updated_at) VALUES (?, ?, ?, ?) "
					"ON CONFLICT(conversation_id, rel_path) DO UPDATE SET updated_at = excluded.updated_at, "
					"source = CASE WHEN excluded.source = 'edited' THEN 'edited' ELSE working_set.source END")
				.Bind(1, conversationId).Bind(2, relPath).Bind(3, use == FileUse::Edited ? "edited" : "read").Bind(4, stamp)
				.Run();
		}
		}));
	}

	std::vector<WorkingSetEntry> WorkingSetStore::List(const std::string& conversationId, int limit)
	{
		database.Pending().WaitAll();
		Statement row = database.ForThisThread().Prepare(
			"SELECT rel_path, source FROM working_set WHERE conversation_id = ? AND excluded = 0 "
			"ORDER BY updated_at DESC, rel_path LIMIT ?");
		row.Bind(1, conversationId).Bind(2, limit);
		std::vector<WorkingSetEntry> entries;
		while (row.Step())
			entries.push_back({ row.Text(0), row.Text(1) == "edited" ? FileUse::Edited : FileUse::Read });
		return entries;
	}

	void WorkingSetStore::Exclude(const std::string& conversationId, const std::string& relPath)
	{
		database.Pending().Add(database.WriteAsync("working_set.exclude", [conversationId, relPath](Connection& connection)
		{
			connection.Prepare("UPDATE working_set SET excluded = 1 WHERE conversation_id = ? AND rel_path = ?")
				.Bind(1, conversationId).Bind(2, relPath).Run();
		}));
	}
}

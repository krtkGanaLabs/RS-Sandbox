#include "RedSquirrelWorkingSetStore.h"

#include <unordered_set>

#include "RedSquirrelIds.h"

namespace redsquirrel
{
	void WorkingSetStore::Add(const std::string& conversationId, const std::vector<std::string>& relPaths, FileUse use)
	{
		Connection& connection = database.ForThisThread();
		const std::string stamp = NowUtc();
		std::unordered_set<std::string> seen;
		Transaction transaction(connection);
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
		transaction.Commit();
	}

	std::vector<WorkingSetEntry> WorkingSetStore::List(const std::string& conversationId, int limit)
	{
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
		database.ForThisThread()
			.Prepare("UPDATE working_set SET excluded = 1 WHERE conversation_id = ? AND rel_path = ?")
			.Bind(1, conversationId).Bind(2, relPath).Run();
	}
}

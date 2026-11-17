#include "RedSquirrelMemoryStore.h"

#include <cctype>
#include <sstream>

#include "RedSquirrelChat.h"
#include "RedSquirrelIds.h"

namespace redsquirrel
{
	namespace
	{
		std::string Lower(std::string text)
		{
			for (char& character : text)
				character = static_cast<char>(std::tolower(static_cast<unsigned char>(character)));
			return text;
		}

		bool HasEveryWord(const std::string& text, const std::string& query)
		{
			const std::string haystack = Lower(text);
			std::istringstream words(Lower(query));
			for (std::string word; words >> word;)
				if (haystack.find(word) == std::string::npos)
					return false;
			return true;
		}

		Handoff HandoffFrom(Statement& row)
		{
			Handoff handoff{ row.Text(0), row.Text(1), row.Text(2), {}, row.Text(4), row.Text(5) };
			const Json files = Json::parse(row.Text(3), nullptr, false);
			if (files.is_array())
				for (const Json& file : files)
					if (file.is_object())
						handoff.files.push_back({ file.value("path", ""), file.value("sha256", "") });
			return handoff;
		}
	}

	std::string MemoryStore::Remember(const std::string& repositoryId, const std::string& kind, const std::string& content,
		const std::string& sourcePath, const std::string& sourceHash)
	{
		const std::string id = RandomId();
		// Fire and forget: the entry is queued and the id comes back at once; a read waits for it.
		database.Pending().Add(database.WriteAsync("memory.remember", [id, repositoryId, kind, content, sourcePath, sourceHash, stamp = NowUtc()](Connection& connection)
		{
			Statement insert = connection.Prepare(
				"INSERT INTO memory(id, scope, repo_id, kind, content, source_path, source_hash, created_at) VALUES (?, 'repository', ?, ?, ?, ?, ?, ?)");
			insert.Bind(1, id).Bind(2, repositoryId).Bind(3, kind).Bind(4, content);
			if (sourcePath.empty())
				insert.BindNull(5).BindNull(6);
			else
				insert.Bind(5, sourcePath).Bind(6, sourceHash);
			insert.Bind(7, stamp).Run();
		}));
		return id;
	}

	std::vector<MemoryEntry> MemoryStore::Recall(const std::string& repositoryId, const std::string& query, int limit)
	{
		database.Pending().WaitAll();
		Statement rows = database.ForThisThread().Prepare(
			"SELECT id, kind, content, COALESCE(source_path, ''), COALESCE(source_hash, ''), created_at FROM memory "
			"WHERE repo_id = ? ORDER BY created_at DESC, id LIMIT 2000");
		rows.Bind(1, repositoryId);
		std::vector<MemoryEntry> entries;
		while (rows.Step() && static_cast<int>(entries.size()) < limit)
		{
			MemoryEntry entry{ rows.Text(0), rows.Text(1), rows.Text(2), rows.Text(3), rows.Text(4), rows.Text(5) };
			if (HasEveryWord(entry.content + " " + entry.sourcePath, query))
				entries.push_back(std::move(entry));
		}
		return entries;
	}

	std::optional<MemoryEntry> MemoryStore::Get(const std::string& id)
	{
		database.Pending().WaitAll();
		Statement row = database.ForThisThread().Prepare(
			"SELECT id, kind, content, COALESCE(source_path, ''), COALESCE(source_hash, ''), created_at FROM memory WHERE id = ?");
		row.Bind(1, id);
		if (!row.Step())
			return std::nullopt;
		return MemoryEntry{ row.Text(0), row.Text(1), row.Text(2), row.Text(3), row.Text(4), row.Text(5) };
	}

	bool MemoryStore::Forget(const std::string& id)
	{
		database.Pending().WaitAll();
		return database.Write("memory.forget", [&](Connection& connection) -> bool
		{
			connection.Prepare("DELETE FROM memory WHERE id = ?").Bind(1, id).Run();
			return (connection.Changes() > 0);
		});
	}

	std::string MemoryStore::SaveHandoff(const std::string& repositoryId, const Handoff& handoff)
	{
		Json files = Json::array();
		for (const HandoffFile& file : handoff.files)
			files.push_back({ { "path", file.path }, { "sha256", file.sha256 } });
		const std::string id = RandomId();
		database.Pending().Add(database.WriteAsync("memory.handoff", [id, repositoryId, title = handoff.title, content = handoff.content,
			filesText = files.dump(), author = handoff.author, stamp = NowUtc()](Connection& connection)
		{
			connection.Prepare("INSERT INTO handoffs(id, repo_id, title, content, files, author, created_at) VALUES (?, ?, ?, ?, ?, ?, ?)")
				.Bind(1, id).Bind(2, repositoryId).Bind(3, title).Bind(4, content).Bind(5, filesText)
				.Bind(6, author).Bind(7, stamp).Run();
		}));
		return id;
	}

	std::optional<Handoff> MemoryStore::LoadHandoff(const std::string& repositoryId, const std::string& id)
	{
		database.Pending().WaitAll();
		Statement row = database.ForThisThread().Prepare(id.empty()
			? "SELECT id, title, content, files, author, created_at FROM handoffs WHERE repo_id = ?1 ORDER BY created_at DESC, rowid DESC LIMIT 1"
			: "SELECT id, title, content, files, author, created_at FROM handoffs WHERE repo_id = ?1 AND id = ?2");
		row.Bind(1, repositoryId);
		if (!id.empty())
			row.Bind(2, id);
		if (!row.Step())
			return std::nullopt;
		return HandoffFrom(row);
	}

	std::vector<Handoff> MemoryStore::Handoffs(const std::string& repositoryId, int limit)
	{
		database.Pending().WaitAll();
		Statement rows = database.ForThisThread().Prepare(
			"SELECT id, title, content, files, author, created_at FROM handoffs WHERE repo_id = ? ORDER BY created_at DESC, rowid DESC LIMIT ?");
		rows.Bind(1, repositoryId).Bind(2, limit);
		std::vector<Handoff> handoffs;
		while (rows.Step())
			handoffs.push_back(HandoffFrom(rows));
		return handoffs;
	}
}

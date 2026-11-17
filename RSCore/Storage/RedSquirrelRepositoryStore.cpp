#include "RedSquirrelRepositoryStore.h"

#include "RedSquirrelIds.h"

namespace redsquirrel
{
	namespace
	{
		constexpr const char* kColumns = "SELECT id, name, root_path, parser_backend, created_at, last_indexed_at, file_count, symbol_count FROM repositories";

		RepositoryRecord Read(const Statement& row)
		{
			return { row.Text(0), row.Text(1), row.Text(2), row.Text(3), row.Text(4), row.Text(5), row.Int(6), row.Int(7) };
		}
	}

	RepositoryRecord RepositoryStore::Upsert(const std::string& name, const std::string& rootPath,
		const std::string& parserBackend)
	{
		const std::string id = RepositoryId(rootPath);
		// Nothing to change: no write, so a busy writer never holds this caller up.
		if (const std::optional<RepositoryRecord> existing = Get(id); existing && existing->name == name && existing->parserBackend == parserBackend)
			return *existing;
		database.ForThisThread()
			.Prepare("INSERT INTO repositories(id, name, root_path, parser_backend, created_at) VALUES (?, ?, ?, ?, ?) "
				"ON CONFLICT(id) DO UPDATE SET name = excluded.name, parser_backend = excluded.parser_backend")
			.Bind(1, id).Bind(2, name).Bind(3, rootPath).Bind(4, parserBackend).Bind(5, NowUtc())
			.Run();
		return *Get(id);
	}

	std::optional<RepositoryRecord> RepositoryStore::Get(const std::string& id)
	{
		Statement row = database.ForThisThread().Prepare(std::string(kColumns) + " WHERE id = ?");
		row.Bind(1, id);
		if (!row.Step())
			return std::nullopt;
		return Read(row);
	}

	std::vector<RepositoryRecord> RepositoryStore::List()
	{
		Statement row = database.ForThisThread().Prepare(std::string(kColumns) + " ORDER BY created_at DESC");
		std::vector<RepositoryRecord> repositories;
		while (row.Step())
			repositories.push_back(Read(row));
		return repositories;
	}

	void RepositoryStore::MarkIndexed(const std::string& id)
	{
		database.ForThisThread().Prepare("UPDATE repositories SET last_indexed_at = ? WHERE id = ?")
			.Bind(1, NowUtc()).Bind(2, id).Run();
		RefreshCounts(id);
	}

	void RepositoryStore::RefreshCounts(const std::string& id)
	{
		database.ForThisThread().Prepare("UPDATE repositories SET file_count = (SELECT COUNT(*) FROM files WHERE repo_id = ?1), "
			"symbol_count = (SELECT COUNT(*) FROM symbols WHERE repo_id = ?1) WHERE id = ?1")
			.Bind(1, id).Run();
	}

	void RepositoryStore::Remove(const std::string& id)
	{
		database.ForThisThread().Prepare("DELETE FROM repositories WHERE id = ?").Bind(1, id).Run();
	}
}

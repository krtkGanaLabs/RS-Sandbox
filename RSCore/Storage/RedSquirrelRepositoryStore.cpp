#include "RedSquirrelRepositoryStore.h"

#include <unordered_set>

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
		database.Write("repositories.upsert", [&](Connection& connection)
		{
			connection.Prepare("INSERT INTO repositories(id, name, root_path, parser_backend, created_at) VALUES (?, ?, ?, ?, ?) "
				"ON CONFLICT(id) DO UPDATE SET name = excluded.name, parser_backend = excluded.parser_backend")
				.Bind(1, id).Bind(2, name).Bind(3, rootPath).Bind(4, parserBackend).Bind(5, NowUtc())
				.Run();
		});
		const RepositoryRecord saved = *Get(id);
		Mirror(saved);   // before the caller can index: the index tables refer to this row
		return saved;
	}

	void RepositoryStore::Mirror(const RepositoryRecord& repository)
	{
		if (&index == &database)
			return;
		index.Write("repositories.mirror", [&](Connection& connection)
		{
			Statement upsert = connection.Prepare(
				"INSERT INTO repositories(id, name, root_path, parser_backend, created_at, last_indexed_at, file_count, symbol_count) "
				"VALUES (?, ?, ?, ?, ?, ?, ?, ?) ON CONFLICT(id) DO UPDATE SET name = excluded.name, root_path = excluded.root_path, "
				"parser_backend = excluded.parser_backend, last_indexed_at = excluded.last_indexed_at, file_count = excluded.file_count, "
				"symbol_count = excluded.symbol_count");
			upsert.Bind(1, repository.id).Bind(2, repository.name).Bind(3, repository.rootPath).Bind(4, repository.parserBackend)
				.Bind(5, repository.createdAt);
			if (repository.lastIndexedAt.empty())
				upsert.BindNull(6);
			else
				upsert.Bind(6, repository.lastIndexedAt);
			upsert.Bind(7, repository.fileCount).Bind(8, repository.symbolCount).Run();
		});
	}

	void RepositoryStore::EnsureMirrored()
	{
		if (&index == &database)
			return;
		std::unordered_set<std::string> mirrored;
		{
			Statement row = index.ForThisThread().Prepare("SELECT id FROM repositories");
			while (row.Step())
				mirrored.insert(row.Text(0));
		}
		for (const RepositoryRecord& repository : List())
			if (mirrored.count(repository.id) == 0)
				Mirror(repository);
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
		database.Write("repositories.indexed", [&](Connection& connection)
		{
			connection.Prepare("UPDATE repositories SET last_indexed_at = ? WHERE id = ?").Bind(1, NowUtc()).Bind(2, id).Run();
		});
		RefreshCounts(id);
	}

	void RepositoryStore::RefreshCounts(const std::string& id)
	{
		// Counted in the index file (a reader: it never waits for the index writer), kept on the row in the app file.
		std::int64_t files = 0;
		std::int64_t symbols = 0;
		{
			Statement count = index.ForThisThread().Prepare("SELECT (SELECT COUNT(*) FROM files WHERE repo_id = ?1), "
				"(SELECT COUNT(*) FROM symbols WHERE repo_id = ?1)");
			count.Bind(1, id);
			if (count.Step())
			{
				files = count.Int(0);
				symbols = count.Int(1);
			}
		}
		database.Write("repositories.counts", [&](Connection& connection)
		{
			connection.Prepare("UPDATE repositories SET file_count = ?, symbol_count = ? WHERE id = ?").Bind(1, files).Bind(2, symbols).Bind(3, id).Run();
		});
		if (const std::optional<RepositoryRecord> repository = Get(id))
			Mirror(*repository);
	}

	void RepositoryStore::Remove(const std::string& id)
	{
		database.Write("repositories.remove", [&](Connection& connection)
		{
			connection.Prepare("DELETE FROM repositories WHERE id = ?").Bind(1, id).Run();
		});
		if (&index != &database)
			index.Write("repositories.remove", [&](Connection& connection)
			{
				connection.Prepare("DELETE FROM repositories WHERE id = ?").Bind(1, id).Run();   // the index rows follow (cascade)
			});
	}
}

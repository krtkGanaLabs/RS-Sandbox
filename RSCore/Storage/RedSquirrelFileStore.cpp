#include "RedSquirrelFileStore.h"

#include "RedSquirrelIds.h"

namespace redsquirrel
{
	namespace
	{
		constexpr const char* kColumns = "SELECT id, repo_id, rel_path, language, size_bytes, sha256, mtime_ns, parse_status, "
			"parse_error, indexed_at FROM files";

		FileRecord Read(const Statement& row)
		{
			return { row.Text(0), row.Text(1), row.Text(2), row.Text(3), row.Int(4), row.Text(5), row.Int(6),
				ParseStatusFrom(row.Text(7)), row.Text(8), row.Text(9) };
		}
	}

	const char* ParseStatusName(ParseStatus status)
	{
		switch (status)
		{
		case ParseStatus::Pending: return "pending";
		case ParseStatus::Ok: return "ok";
		case ParseStatus::Partial: return "partial";
		case ParseStatus::Failed: return "failed";
		case ParseStatus::Skipped: return "skipped";
		}
		return "pending";
	}

	ParseStatus ParseStatusFrom(std::string_view name)
	{
		for (const ParseStatus status : { ParseStatus::Ok, ParseStatus::Partial, ParseStatus::Failed, ParseStatus::Skipped })
			if (name == ParseStatusName(status))
				return status;
		return ParseStatus::Pending;
	}

	std::unordered_map<std::string, StoredFileState> FileStore::StoredStates(const std::string& repositoryId)
	{
		Statement row = database.ForThisThread().Prepare("SELECT id, sha256, parse_status FROM files WHERE repo_id = ?");
		row.Bind(1, repositoryId);
		std::unordered_map<std::string, StoredFileState> states;
		while (row.Step())
			states[row.Text(0)] = { row.Text(1), ParseStatusFrom(row.Text(2)) };
		return states;
	}

	void FileStore::Save(const std::string& repositoryId, const std::vector<ScannedFile>& files)
	{
		database.WriteChunked("files.save", [&](Connection& connection)
		{
		WriterParts parts(database);   // short parts: a big scan never holds the write lock for long
		Statement insert = connection.Prepare(
			"INSERT INTO files(id, repo_id, rel_path, language, size_bytes, sha256, mtime_ns, parse_status) "
			"VALUES (?, ?, ?, ?, ?, ?, ?, 'pending') "
			"ON CONFLICT(id) DO UPDATE SET rel_path = excluded.rel_path, language = excluded.language, "
			"size_bytes = excluded.size_bytes, mtime_ns = excluded.mtime_ns, "
			"parse_status = CASE WHEN files.sha256 = excluded.sha256 THEN files.parse_status ELSE 'pending' END, "
			"sha256 = excluded.sha256");
		for (const ScannedFile& file : files)
		{
			insert.Bind(1, file.id).Bind(2, repositoryId).Bind(3, file.relPath).Bind(4, LanguageName(file.language))
				.Bind(5, static_cast<std::int64_t>(file.sizeBytes)).Bind(6, file.sha256).Bind(7, file.mtimeNs).Run();
			insert.Reset();
			parts.Boundary();
		}
		parts.Commit();
		});
	}

	std::vector<std::string> FileStore::RemoveMissing(const std::string& repositoryId, const std::unordered_set<std::string>& presentIds)
	{
		Connection& connection = database.ForThisThread();
		std::vector<std::string> gone;
		Statement row = connection.Prepare("SELECT id FROM files WHERE repo_id = ?");
		row.Bind(1, repositoryId);
		while (row.Step())
			if (presentIds.count(row.Text(0)) == 0)
				gone.push_back(row.Text(0));
		if (gone.empty())
			return gone;
		database.WriteChunked("files.remove", [&](Connection& writeConnection)
		{
		WriterParts parts(database);
		Statement remove = writeConnection.Prepare("DELETE FROM files WHERE id = ?");
		for (const std::string& id : gone)
		{
			remove.Bind(1, id).Run();
			remove.Reset();
			parts.Boundary();
		}
		parts.Commit();
		});
		return gone;
	}

	void FileStore::SetStatuses(const std::vector<FileStatusUpdate>& updates)
	{
		if (updates.empty())
			return;
		const std::string stamp = NowUtc();
		database.WriteChunked("files.statuses", [&](Connection& connection)
		{
		WriterParts parts(database);
		Statement update = connection.Prepare("UPDATE files SET parse_status = ?, parse_error = ?, indexed_at = ? WHERE id = ?");
		for (const FileStatusUpdate& file : updates)
		{
			update.Bind(1, ParseStatusName(file.status));
			if (file.error.empty())
				update.BindNull(2);
			else
				update.Bind(2, file.error);
			update.Bind(3, stamp).Bind(4, file.fileId).Run();
			update.Reset();
			parts.Boundary();
		}
		parts.Commit();
		});
	}

	std::optional<FileRecord> FileStore::Get(const std::string& fileId)
	{
		Statement row = database.ForThisThread().Prepare(std::string(kColumns) + " WHERE id = ?");
		row.Bind(1, fileId);
		if (!row.Step())
			return std::nullopt;
		return Read(row);
	}

	std::optional<FileRecord> FileStore::GetByPath(const std::string& repositoryId, const std::string& relPath)
	{
		return Get(FileId(repositoryId, relPath));   // the id ignores case and slashes
	}

	std::vector<FileRecord> FileStore::List(const std::string& repositoryId, const std::string& prefix, int limit)
	{
		Statement row = database.ForThisThread().Prepare(std::string(kColumns) +
			" WHERE repo_id = ? AND rel_path LIKE ? ESCAPE '\\' ORDER BY rel_path LIMIT ?");
		std::string pattern;
		for (const char character : prefix)
		{
			if (character == '%' || character == '_' || character == '\\')
				pattern.push_back('\\');
			pattern.push_back(character);
		}
		row.Bind(1, repositoryId).Bind(2, pattern + "%").Bind(3, limit);
		std::vector<FileRecord> files;
		while (row.Step())
			files.push_back(Read(row));
		return files;
	}

	int FileStore::Count(const std::string& repositoryId)
	{
		Statement row = database.ForThisThread().Prepare("SELECT COUNT(*) FROM files WHERE repo_id = ?");
		row.Bind(1, repositoryId);
		row.Step();
		return static_cast<int>(row.Int(0));
	}
}

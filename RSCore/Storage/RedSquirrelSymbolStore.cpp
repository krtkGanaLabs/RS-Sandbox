#include "RedSquirrelSymbolStore.h"

namespace redsquirrel
{
	int SymbolStore::ReplaceForFiles(const std::vector<FileSymbols>& files)
	{
		if (files.empty())
			return 0;
		// A file's symbols are replaced together; between files the write lock is let go now and then (a first run
		// writes millions of rows, and the chat and the settings must not wait for all of them).
		return database.WriteChunked("symbols.replace", [&](Connection& connection) -> int
		{
		WriterParts parts(database);
		Statement remove = connection.Prepare("DELETE FROM symbols WHERE file_id = ?");
		Statement insert = connection.Prepare(
			"INSERT INTO symbols(id, repo_id, file_id, kind, name, qualified_name, start_line, end_line, signature, "
			"parent_symbol_id, is_definition) VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?) "
			"ON CONFLICT(id) DO NOTHING");   // two declarations on one line with one name: keep the first
		int written = 0;
		for (const FileSymbols& file : files)
		{
			remove.Bind(1, file.fileId).Run();
			remove.Reset();
			for (const SymbolRecord& symbol : file.symbols)
			{
				insert.Bind(1, symbol.id).Bind(2, symbol.repositoryId).Bind(3, symbol.fileId).Bind(4, symbol.kind)
					.Bind(5, symbol.name).Bind(6, symbol.qualifiedName).Bind(7, symbol.startLine).Bind(8, symbol.endLine);
				if (symbol.signature.empty())
					insert.BindNull(9);
				else
					insert.Bind(9, symbol.signature);
				if (symbol.parentSymbolId.empty())
					insert.BindNull(10);
				else
					insert.Bind(10, symbol.parentSymbolId);
				insert.Bind(11, symbol.isDefinition ? 1 : 0).Run();
				written += connection.Changes();
				insert.Reset();
			}
			parts.Boundary();
		}
		parts.Commit();
		return written;
		});
	}

	std::vector<SymbolRecord> SymbolStore::Query(const std::string& where, const std::vector<std::string>& values)
	{
		Statement row = database.ForThisThread().Prepare(
			"SELECT id, repo_id, file_id, kind, name, qualified_name, start_line, end_line, signature, parent_symbol_id, "
			"is_definition FROM symbols WHERE " + where);
		for (std::size_t index = 0; index < values.size(); ++index)
			row.Bind(static_cast<int>(index) + 1, values[index]);
		std::vector<SymbolRecord> symbols;
		while (row.Step())
			symbols.push_back({ row.Text(0), row.Text(1), row.Text(2), row.Text(3), row.Text(4), row.Text(5),
				static_cast<int>(row.Int(6)), static_cast<int>(row.Int(7)), row.Text(8), row.Text(9), row.Int(10) != 0 });
		return symbols;
	}

	std::vector<SymbolRecord> SymbolStore::ForFile(const std::string& fileId)
	{
		return Query("file_id = ? ORDER BY start_line", { fileId });
	}

	std::vector<SymbolRecord> SymbolStore::ForRepository(const std::string& repositoryId)
	{
		return Query("repo_id = ? ORDER BY file_id, start_line", { repositoryId });
	}

	std::vector<SymbolRecord> SymbolStore::ByQualifiedName(const std::string& repositoryId, const std::string& qualifiedName)
	{
		return Query("repo_id = ? AND qualified_name = ?", { repositoryId, qualifiedName });
	}

	std::vector<SymbolRecord> SymbolStore::ByName(const std::string& repositoryId, const std::string& name)
	{
		return Query("repo_id = ? AND name = ?", { repositoryId, name });
	}

	std::vector<SymbolRecord> SymbolStore::ByQualifiedSuffix(const std::string& repositoryId, const std::string& qualifiedSuffix)
	{
		// substr rather than LIKE: '_' is common in C++ names and is a LIKE wildcard.
		const std::string scopedSuffix = "::" + qualifiedSuffix;
		return Query("repo_id = ? AND substr(qualified_name, -length(?)) = ?", { repositoryId, scopedSuffix, scopedSuffix });
	}

	int SymbolStore::Count(const std::string& repositoryId)
	{
		Statement row = database.ForThisThread().Prepare("SELECT COUNT(*) FROM symbols WHERE repo_id = ?");
		row.Bind(1, repositoryId);
		row.Step();
		return static_cast<int>(row.Int(0));
	}
}

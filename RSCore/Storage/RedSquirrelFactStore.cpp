#include "RedSquirrelFactStore.h"

namespace redsquirrel
{
	void FactStore::Save(const std::string& repositoryId, const std::vector<FileFacts>& files)
	{
		if (files.empty())
			return;
		database.WriteChunked("facts.save", [&](Connection& connection)
		{
		WriterParts parts(database);
		Statement upsert = connection.Prepare(
			"INSERT INTO file_facts(file_id, repo_id, parser_version, facts) VALUES (?, ?, ?, ?) "
			"ON CONFLICT(file_id) DO UPDATE SET parser_version = excluded.parser_version, facts = excluded.facts");
		for (const FileFacts& file : files)
		{
			upsert.Bind(1, file.fileId).Bind(2, repositoryId).Bind(3, file.parserVersion).Bind(4, file.facts).Run();
			upsert.Reset();
			parts.Boundary();
		}
		parts.Commit();
		});
	}

	std::unordered_map<std::string, std::string> FactStore::ParserVersions(const std::string& repositoryId)
	{
		Statement row = database.ForThisThread().Prepare("SELECT file_id, parser_version FROM file_facts WHERE repo_id = ?");
		row.Bind(1, repositoryId);
		std::unordered_map<std::string, std::string> versions;
		while (row.Step())
			versions[row.Text(0)] = row.Text(1);
		return versions;
	}

	std::vector<FileFacts> FactStore::ForRepository(const std::string& repositoryId)
	{
		Statement row = database.ForThisThread().Prepare("SELECT file_id, parser_version, facts FROM file_facts WHERE repo_id = ?");
		row.Bind(1, repositoryId);
		std::vector<FileFacts> files;
		while (row.Step())
			files.push_back({ row.Text(0), row.Text(1), row.Text(2) });
		return files;
	}

	std::unordered_map<std::string, std::string> FactStore::ForFiles(const std::string& repositoryId, const std::vector<std::string>& fileIds)
	{
		Statement row = database.ForThisThread().Prepare("SELECT facts FROM file_facts WHERE repo_id = ? AND file_id = ?");
		std::unordered_map<std::string, std::string> facts;
		for (const std::string& fileId : fileIds)
		{
			row.Bind(1, repositoryId).Bind(2, fileId);
			if (row.Step())
				facts.emplace(fileId, row.Text(0));
			row.Reset();
		}
		return facts;
	}
}

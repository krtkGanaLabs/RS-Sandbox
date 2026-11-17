#include "RedSquirrelDocumentStore.h"

namespace redsquirrel
{
	std::string DocumentSection::QualifiedName() const
	{
		std::string name;
		for (const std::string& ancestor : ancestors)
			name += ancestor + " > ";
		return (name + heading);
	}

	int DocumentStore::ReplaceForFiles(const std::string& repositoryId, const std::vector<FileSections>& files)
	{
		if (files.empty())
			return 0;
		return database.WriteChunked("documents.replace", [&](Connection& connection) -> int
		{
		WriterParts parts(database);   // a file's sections stay together; the parts stay short
		Statement remove = connection.Prepare("DELETE FROM doc_chunks WHERE file_id = ?");
		Statement insert = connection.Prepare(
			"INSERT INTO doc_chunks(heading, body, repo_id, file_id, rel_path, start_line, end_line) VALUES (?, ?, ?, ?, ?, ?, ?)");
		int written = 0;
		for (const FileSections& file : files)
		{
			remove.Bind(1, file.fileId).Run();
			remove.Reset();
			for (const DocumentSection& section : file.sections)
			{
				insert.Bind(1, section.QualifiedName()).Bind(2, section.body).Bind(3, repositoryId).Bind(4, file.fileId)
					.Bind(5, file.relPath).Bind(6, section.startLine).Bind(7, section.endLine).Run();
				insert.Reset();
				++written;
			}
			parts.Boundary();
		}
		parts.Commit();
		return written;
		});
	}

	void DocumentStore::RemoveForFiles(const std::vector<std::string>& fileIds)
	{
		if (fileIds.empty())
			return;
		database.WriteChunked("documents.remove", [&](Connection& connection)
		{
		WriterParts parts(database);
		Statement remove = connection.Prepare("DELETE FROM doc_chunks WHERE file_id = ?");
		for (const std::string& fileId : fileIds)
		{
			remove.Bind(1, fileId).Run();
			remove.Reset();
			parts.Boundary();
		}
		parts.Commit();
		});
	}

	int DocumentStore::Count(const std::string& repositoryId)
	{
		Statement row = database.ForThisThread().Prepare("SELECT COUNT(*) FROM doc_chunks WHERE repo_id = ?");
		row.Bind(1, repositoryId);
		row.Step();
		return static_cast<int>(row.Int(0));
	}
}

#pragma once

#include <string>
#include <vector>

#include "RedSquirrelDatabase.h"

namespace redsquirrel
{
	struct DocumentSection
	{
		std::string heading;
		int level = 1;
		int startLine = 0;
		int endLine = 0;
		std::string body;
		std::vector<std::string> ancestors;

		std::string QualifiedName() const;   // "Building > Windows"
	};

	struct FileSections
	{
		std::string fileId;
		std::string relPath;
		std::vector<DocumentSection> sections;
	};

	// The prose under document headings, in the doc_chunks search table. A search table takes
	// no foreign key, so removing a file's rows is written out here.
	class DocumentStore
	{
	public:
		explicit DocumentStore(Database& database) : database(database.ForIndex()) {}

		int ReplaceForFiles(const std::string& repositoryId, const std::vector<FileSections>& files);
		void RemoveForFiles(const std::vector<std::string>& fileIds);
		int Count(const std::string& repositoryId);

	private:
		Database& database;
	};
}

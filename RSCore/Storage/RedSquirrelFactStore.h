#pragma once

#include <string>
#include <unordered_map>
#include <vector>

#include "RedSquirrelDatabase.h"

namespace redsquirrel
{
	struct FileFacts
	{
		std::string fileId;
		std::string parserVersion;
		std::string facts;   // encoded by FactsCodec
	};

	// The parser's findings per code file; rows go with their file.
	class FactStore
	{
	public:
		explicit FactStore(Database& database) : database(database.ForIndex()) {}

		void Save(const std::string& repositoryId, const std::vector<FileFacts>& files);   // one transaction
		std::unordered_map<std::string, std::string> ParserVersions(const std::string& repositoryId);
		std::vector<FileFacts> ForRepository(const std::string& repositoryId);
		// The saved facts of these files, by file id; a file without facts is missing from the result.
		std::unordered_map<std::string, std::string> ForFiles(const std::string& repositoryId, const std::vector<std::string>& fileIds);

	private:
		Database& database;
	};
}

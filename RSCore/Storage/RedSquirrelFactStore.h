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
		explicit FactStore(Database& database) : database(database) {}

		void Save(const std::string& repositoryId, const std::vector<FileFacts>& files);   // one transaction
		std::unordered_map<std::string, std::string> ParserVersions(const std::string& repositoryId);
		std::vector<FileFacts> ForRepository(const std::string& repositoryId);

	private:
		Database& database;
	};
}

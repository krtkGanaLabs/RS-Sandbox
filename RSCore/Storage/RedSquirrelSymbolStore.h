#pragma once

#include <string>
#include <utility>
#include <vector>

#include "RedSquirrelDatabase.h"

namespace redsquirrel
{
	struct SymbolRecord
	{
		std::string id;
		std::string repositoryId;
		std::string fileId;
		std::string kind;
		std::string name;
		std::string qualifiedName;
		int startLine = 0;
		int endLine = 0;
		std::string signature;
		std::string parentSymbolId;
		bool isDefinition = true;
	};

	struct FileSymbols
	{
		std::string fileId;
		std::vector<SymbolRecord> symbols;
	};

	// Symbols are derived per file, so parsing a file again replaces its whole set. The search
	// table (symbols_fts) follows through triggers.
	class SymbolStore
	{
	public:
		explicit SymbolStore(Database& database) : database(database.ForIndex()) {}

		int ReplaceForFiles(const std::vector<FileSymbols>& files);   // one transaction
		std::vector<SymbolRecord> ForFile(const std::string& fileId);
		std::vector<SymbolRecord> ForRepository(const std::string& repositoryId);
		std::vector<SymbolRecord> ByQualifiedName(const std::string& repositoryId, const std::string& qualifiedName);
		std::vector<SymbolRecord> ByName(const std::string& repositoryId, const std::string& name);
		std::vector<SymbolRecord> ByQualifiedSuffix(const std::string& repositoryId, const std::string& qualifiedSuffix);   // "Class::Method" inside any namespace
		int Count(const std::string& repositoryId);

	private:
		std::vector<SymbolRecord> Query(const std::string& where, const std::vector<std::string>& values);

		Database& database;
	};
}

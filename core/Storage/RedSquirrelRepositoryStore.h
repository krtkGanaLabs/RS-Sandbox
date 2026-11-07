#pragma once

#include <optional>
#include <string>
#include <vector>

#include "RedSquirrelDatabase.h"

namespace redsquirrel
{
	struct RepositoryRecord
	{
		std::string id;
		std::string name;
		std::string rootPath;        // as the person gave it, so it opens again
		std::string parserBackend;
		std::string createdAt;
		std::string lastIndexedAt;   // empty until the first index run
	};

	class RepositoryStore
	{
	public:
		explicit RepositoryStore(Database& database) : database(database) {}

		RepositoryRecord Upsert(const std::string& name, const std::string& rootPath,
			const std::string& parserBackend = "treesitter");
		std::optional<RepositoryRecord> Get(const std::string& id);
		std::vector<RepositoryRecord> List();   // newest first
		void MarkIndexed(const std::string& id);
		void Remove(const std::string& id);

	private:
		Database& database;
	};
}

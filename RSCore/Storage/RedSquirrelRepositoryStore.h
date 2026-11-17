#pragma once

#include <cstdint>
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
		std::int64_t fileCount = -1;     // kept on the row (set when an index run ends); -1 until counted
		std::int64_t symbolCount = -1;
	};

	class RepositoryStore
	{
	public:
		explicit RepositoryStore(Database& database) : database(database.ForApp()), index(database.ForIndex()) {}

		RepositoryRecord Upsert(const std::string& name, const std::string& rootPath,
			const std::string& parserBackend = "treesitter");
		std::optional<RepositoryRecord> Get(const std::string& id);
		std::vector<RepositoryRecord> List();   // newest first
		void MarkIndexed(const std::string& id);   // also recounts files and symbols
		void RefreshCounts(const std::string& id);   // counts them (slow on a big index): not for a request the window waits for
		void Remove(const std::string& id);

		// Makes sure index.db has a row for every repository of app.db (its tables refer to it); cheap when it has.
		void EnsureMirrored();

	private:
		void Mirror(const RepositoryRecord& repository);   // app.db is the list; index.db keeps a copy of each row for its foreign keys

		Database& database;   // app.db: the list
		Database& index;      // index.db (the same file when the database is not split)
	};
}

#pragma once

#include <string>
#include <string_view>
#include <vector>

#include "RedSquirrelDatabase.h"

namespace redsquirrel
{
	struct Migration
	{
		std::string_view name;
		std::string_view sql;
	};

	const std::vector<Migration>& AllMigrations();

	// Applies the ones this database has not seen yet; returns their names. The whole history of the single file.
	std::vector<std::string> ApplyMigrations(Connection& connection);

	// The two files of the split: index.db (files, symbols, graph, facts, index runs, working set, documents) and app.db
	// (settings, conversations, memory, ADO copy, repositories). Each has its own list, versioned by name in its own
	// schema_migrations. Both start from the single file's history (so an old file upgrades the same way), then drop the
	// tables of the other side ("0100_split_*"); what is added later belongs to one side only.
	enum class DatabaseKind
	{
		Index,
		App,
	};

	std::vector<std::string> ApplyMigrations(Connection& connection, DatabaseKind kind);
	const std::vector<std::string>& AppTableNames();    // the tables app.db holds, in parent-before-child order
	const std::vector<std::string>& IndexTableNames();  // the tables index.db holds
}

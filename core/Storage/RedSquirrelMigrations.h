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

	// Applies the ones this database has not seen yet; returns their names.
	std::vector<std::string> ApplyMigrations(Connection& connection);
}

#pragma once

#include <optional>
#include <string>

#include "RedSquirrelDatabase.h"

namespace redsquirrel
{
	// Small per-user settings as text by key (the model list, ...). Never secrets: keys stay in the
	// environment or the Windows Credential Manager.
	class AppConfigStore
	{
	public:
		explicit AppConfigStore(Database& database) : database(database) {}

		std::optional<std::string> Get(const std::string& key);
		void Set(const std::string& key, const std::string& value);
		void Remove(const std::string& key);

	private:
		Database& database;
	};
}

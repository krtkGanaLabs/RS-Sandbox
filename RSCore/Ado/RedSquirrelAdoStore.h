#pragma once

#include <optional>
#include <string>

#include "RedSquirrelAdo.h"
#include "RedSquirrelDatabase.h"

namespace redsquirrel::ado
{
	// The last sync's copy per repository (table ado_cache), so the views, the commands, `rs` and agents
	// read the same data, also with sync off or no network. Any thread; each uses its own connection.
	class AdoStore
	{
	public:
		explicit AdoStore(Database& database) : database(database) {}

		std::optional<AdoSnapshot> Load(const std::string& repositoryId);
		void Save(const std::string& repositoryId, const AdoSnapshot& snapshot);
		void Forget(const std::string& repositoryId);   // "Forget ADO data": the copy goes, the settings stay

	private:
		Database& database;
	};
}

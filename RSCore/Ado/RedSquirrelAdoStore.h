#pragma once

#include <atomic>
#include <optional>
#include <string>

#include "RedSquirrelAdo.h"
#include "RedSquirrelDatabase.h"
#include "RedSquirrelDbWriter.h"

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
		// The copy already as JSON (serialised in the CPU pool by the sync). With a writer set, the database writer
		// thread does the write and this waits for it; without, it writes on the calling (network owner) thread.
		void SaveJson(const std::string& repositoryId, const std::string& json, std::int64_t fetchedAt);
		void UseWriter(DbWriter* writer) { this->writer = writer; }
		void Forget(const std::string& repositoryId);   // "Forget ADO data": the copy goes, the settings stay

	private:
		Database& database;
		std::atomic<DbWriter*> writer{ nullptr };
	};
}

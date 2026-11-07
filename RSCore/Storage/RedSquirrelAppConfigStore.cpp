#include "RedSquirrelAppConfigStore.h"

namespace redsquirrel
{
	std::optional<std::string> AppConfigStore::Get(const std::string& key)
	{
		Statement row = database.ForThisThread().Prepare("SELECT value FROM app_config WHERE key = ?");
		row.Bind(1, key);
		if (!row.Step())
			return std::nullopt;
		return row.Text(0);
	}

	void AppConfigStore::Set(const std::string& key, const std::string& value)
	{
		database.ForThisThread()
			.Prepare("INSERT INTO app_config(key, value) VALUES (?, ?) ON CONFLICT(key) DO UPDATE SET value = excluded.value")
			.Bind(1, key).Bind(2, value).Run();
	}

	void AppConfigStore::Remove(const std::string& key)
	{
		database.ForThisThread().Prepare("DELETE FROM app_config WHERE key = ?").Bind(1, key).Run();
	}
}

#include "RedSquirrelAdoStore.h"

namespace redsquirrel::ado
{
	std::optional<AdoSnapshot> AdoStore::Load(const std::string& repositoryId)
	{
		Statement row = database.ForThisThread().Prepare("SELECT snapshot FROM ado_cache WHERE repo_id = ?");
		row.Bind(1, repositoryId);
		AdoSnapshot snapshot;
		if (!row.Step() || !SnapshotFromJson(row.Text(0), snapshot))
			return std::nullopt;
		return snapshot;
	}

	void AdoStore::Save(const std::string& repositoryId, const AdoSnapshot& snapshot)
	{
		database.ForThisThread().Prepare(
			"INSERT INTO ado_cache(repo_id, snapshot, fetched_at) VALUES (?, ?, ?) "
			"ON CONFLICT(repo_id) DO UPDATE SET snapshot = excluded.snapshot, fetched_at = excluded.fetched_at")
			.Bind(1, repositoryId).Bind(2, SnapshotToJson(snapshot)).Bind(3, snapshot.fetchedAt).Run();
	}

	void AdoStore::Forget(const std::string& repositoryId)
	{
		database.ForThisThread().Prepare("DELETE FROM ado_cache WHERE repo_id = ?").Bind(1, repositoryId).Run();
	}
}

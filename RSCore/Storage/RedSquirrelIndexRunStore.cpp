#include "RedSquirrelIndexRunStore.h"

#include "RedSquirrelIds.h"

namespace redsquirrel
{
	const char* IndexStatusName(IndexStatus status)
	{
		switch (status)
		{
		case IndexStatus::Queued: return "queued";
		case IndexStatus::Scanning: return "scanning";
		case IndexStatus::Parsing: return "parsing";
		case IndexStatus::Resolving: return "resolving";
		case IndexStatus::WritingGraph: return "writing_graph";
		case IndexStatus::Completed: return "completed";
		case IndexStatus::Failed: return "failed";
		case IndexStatus::Cancelled: return "cancelled";
		}
		return "queued";
	}

	namespace
	{
		IndexStatus IndexStatusFrom(std::string_view name)
		{
			for (int value = 0; value <= static_cast<int>(IndexStatus::Cancelled); ++value)
				if (name == IndexStatusName(static_cast<IndexStatus>(value)))
					return static_cast<IndexStatus>(value);
			return IndexStatus::Queued;
		}
	}

	IndexRun IndexRunStore::Start(const std::string& repositoryId, const std::string& backend)
	{
		IndexRun run;
		run.id = RandomId();
		run.repositoryId = repositoryId;
		run.backend = backend;
		run.startedAt = NowUtc();
		database.Write("index_runs.start", [&](Connection& connection)
		{
			connection.Prepare("INSERT INTO index_runs(id, repo_id, status, backend, started_at) VALUES (?, ?, ?, ?, ?)")
				.Bind(1, run.id).Bind(2, repositoryId).Bind(3, IndexStatusName(run.status)).Bind(4, backend).Bind(5, run.startedAt)
				.Run();
		});
		return run;
	}

	void IndexRunStore::Save(const IndexRun& run)
	{
		database.Write("index_runs.save", [&](Connection& connection)
		{
		Statement update = connection.Prepare(
			"UPDATE index_runs SET status = ?, finished_at = ?, files_total = ?, files_parsed = ?, files_failed = ?, "
			"symbols_written = ?, edges_written = ?, error = ? WHERE id = ?");
		update.Bind(1, IndexStatusName(run.status));
		if (run.finishedAt.empty())
			update.BindNull(2);
		else
			update.Bind(2, run.finishedAt);
		update.Bind(3, run.filesTotal).Bind(4, run.filesParsed).Bind(5, run.filesFailed).Bind(6, run.symbolsWritten)
			.Bind(7, run.edgesWritten);
		if (run.error.empty())
			update.BindNull(8);
		else
			update.Bind(8, run.error);
		update.Bind(9, run.id).Run();
		});
	}

	std::optional<IndexRun> IndexRunStore::Latest(const std::string& repositoryId)
	{
		Statement row = database.ForThisThread().Prepare(
			"SELECT id, repo_id, status, backend, started_at, finished_at, files_total, files_parsed, files_failed, "
			"symbols_written, edges_written, error FROM index_runs WHERE repo_id = ? ORDER BY started_at DESC LIMIT 1");
		row.Bind(1, repositoryId);
		if (!row.Step())
			return std::nullopt;
		return IndexRun{ row.Text(0), row.Text(1), IndexStatusFrom(row.Text(2)), row.Text(3), row.Text(4), row.Text(5),
			static_cast<int>(row.Int(6)), static_cast<int>(row.Int(7)), static_cast<int>(row.Int(8)),
			static_cast<int>(row.Int(9)), static_cast<int>(row.Int(10)), row.Text(11) };
	}
}

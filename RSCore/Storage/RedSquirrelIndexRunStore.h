#pragma once

#include <optional>
#include <string>

#include "RedSquirrelDatabase.h"

namespace redsquirrel
{
	enum class IndexStatus { Queued, Scanning, Parsing, Resolving, WritingGraph, Completed, Failed, Cancelled };
	const char* IndexStatusName(IndexStatus status);

	// One index run, saved after every stage so the UI shows real numbers and a crash leaves a record.
	struct IndexRun
	{
		std::string id;
		std::string repositoryId;
		IndexStatus status = IndexStatus::Queued;
		std::string backend;
		std::string startedAt;
		std::string finishedAt;
		int filesTotal = 0;
		int filesParsed = 0;
		int filesFailed = 0;
		int symbolsWritten = 0;
		int edgesWritten = 0;
		std::string error;
		int filesLinked = 0;   // files whose links were made again: all of them, or only those a change reaches (not stored)
		int filesReused = 0;   // taken from the shared index or an imported pack instead of parsed (not stored)
	};

	class IndexRunStore
	{
	public:
		explicit IndexRunStore(Database& database) : database(database.ForIndex()) {}

		IndexRun Start(const std::string& repositoryId, const std::string& backend);
		void Save(const IndexRun& run);
		std::optional<IndexRun> Latest(const std::string& repositoryId);

	private:
		Database& database;
	};
}

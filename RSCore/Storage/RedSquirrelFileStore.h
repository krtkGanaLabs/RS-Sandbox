#pragma once

#include <optional>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include "RedSquirrelDatabase.h"
#include "RedSquirrelScanner.h"

namespace redsquirrel
{
	enum class ParseStatus { Pending, Ok, Partial, Failed, Skipped };
	const char* ParseStatusName(ParseStatus status);
	ParseStatus ParseStatusFrom(std::string_view name);

	struct FileRecord
	{
		std::string id;
		std::string repositoryId;
		std::string relPath;
		std::string language;
		std::int64_t sizeBytes = 0;
		std::string sha256;
		std::int64_t mtimeNs = 0;
		ParseStatus parseStatus = ParseStatus::Pending;
		std::string parseError;
		std::string indexedAt;
	};

	struct StoredFileState
	{
		std::string sha256;
		ParseStatus parseStatus = ParseStatus::Pending;
	};

	struct FileStatusUpdate
	{
		std::string fileId;
		ParseStatus status = ParseStatus::Ok;
		std::string error;
	};

	class FileStore
	{
	public:
		explicit FileStore(Database& database) : database(database.ForIndex()) {}

		// What the last run left behind, by file id; read before saving a new scan.
		std::unordered_map<std::string, StoredFileState> StoredStates(const std::string& repositoryId);
		// One transaction. A file whose content changed goes back to pending.
		void Save(const std::string& repositoryId, const std::vector<ScannedFile>& files);
		// Removes files no longer on disk (their symbols and facts go with them); returns their ids.
		std::vector<std::string> RemoveMissing(const std::string& repositoryId, const std::unordered_set<std::string>& presentIds);
		void SetStatuses(const std::vector<FileStatusUpdate>& updates);   // one transaction

		std::optional<FileRecord> Get(const std::string& fileId);
		std::optional<FileRecord> GetByPath(const std::string& repositoryId, const std::string& relPath);
		std::vector<FileRecord> List(const std::string& repositoryId, const std::string& prefix = "", int limit = 5000);
		int Count(const std::string& repositoryId);

	private:
		Database& database;
	};
}

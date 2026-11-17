#pragma once

#include <optional>
#include <string>
#include <vector>

#include "RedSquirrelDatabase.h"

namespace redsquirrel
{
	// What a person, a model or a host wants remembered about a repository: personal by default,
	// kept in RedSquirrel's database. An entry about a file keeps that file's hash, so it can say when
	// the file has changed since (stale).
	struct MemoryEntry
	{
		std::string id;
		std::string kind;         // fact, decision, note, preference
		std::string content;
		std::string sourcePath;   // empty when it is about no file
		std::string sourceHash;
		std::string createdAt;
	};

	struct HandoffFile
	{
		std::string path;
		std::string sha256;
	};

	struct Handoff
	{
		std::string id;
		std::string title;
		std::string content;
		std::vector<HandoffFile> files;
		std::string author;
		std::string createdAt;
	};

	class MemoryStore
	{
	public:
		explicit MemoryStore(Database& database) : database(database.ForApp()) {}

		std::string Remember(const std::string& repositoryId, const std::string& kind, const std::string& content,
			const std::string& sourcePath = {}, const std::string& sourceHash = {});
		// Entries whose text has every word of the query (all when it is empty), newest first.
		std::vector<MemoryEntry> Recall(const std::string& repositoryId, const std::string& query, int limit = 20);
		std::optional<MemoryEntry> Get(const std::string& id);
		bool Forget(const std::string& id);

		std::string SaveHandoff(const std::string& repositoryId, const Handoff& handoff);
		std::optional<Handoff> LoadHandoff(const std::string& repositoryId, const std::string& id);   // empty id: the newest
		std::vector<Handoff> Handoffs(const std::string& repositoryId, int limit = 20);

	private:
		Database& database;
	};
}

#pragma once

#include <atomic>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <string>
#include <unordered_map>

#include "RedSquirrelDatabase.h"
#include "RedSquirrelIndexPipeline.h"
#include "RedSquirrelRepositoryStore.h"
#include "RedSquirrelSharedIndex.h"

namespace redsquirrel
{
	// A prebuilt index and Atlas for a team, in one file: the parser's facts of every code file with the content hash
	// they were made from, and the Atlas texts. It says which repository it is for (its first commit, the same on every
	// PC), the commit it was built at and the schema and versions it was built with. Importing checks the repository,
	// adds the Atlas texts the person does not have yet, and runs an index that takes the facts of every file whose
	// content is the pack's, so only the files that differ from that commit are parsed. No key, token, chat, memory,
	// setting or UserData goes into a pack: only what the index and the Atlas know about the code.
	inline constexpr const char* kIndexPackFormat = "redsquirrel-index-pack";
	inline constexpr int kIndexPackVersion = 1;

	// A pack is trusted input (import one only from colleagues), but a broken or hostile file must not exhaust the PC:
	// what is read from one is capped.
	inline constexpr std::uintmax_t kMaxPackBytes = 2ull * 1024 * 1024 * 1024;
	inline constexpr std::int64_t kMaxPackFiles = 500000;
	inline constexpr std::size_t kMaxPackFactsBytes = 16u * 1024 * 1024;   // one file's facts
	inline constexpr std::size_t kMaxPackAtlasBytes = 32u * 1024 * 1024;
	inline constexpr std::size_t kMaxPackValueBytes = 4096;               // one pack_info value

	struct IndexPackInfo
	{
		std::string format;
		int packVersion = 0;
		int indexSchema = 0;
		std::string parserVersion;
		std::string resolverVersion;
		std::string appVersion;
		std::string repositoryIdentity;   // the first commit(s) of its history, comma separated
		std::string remote;               // origin, without a user name or password
		std::string commit;               // HEAD when it was built
		std::string branch;
		std::string createdAt;
		int files = 0;                    // code files with facts
		int atlasTexts = 0;
		int uncommitted = 0;              // files that differed from the commit when it was built
		std::string sha256;               // of the pack file itself, so people can tell packs apart (not stored in it)
	};

	// The first commit(s) of the repository's history, sorted and comma separated; empty when it is no git clone.
	std::string RepositoryIdentity(const std::filesystem::path& root);
	// "https://name:token@host/x.git" -> "https://host/x.git" (a password with '/' too), "user@host:x.git" ->
	// "host:x.git"; anything after '?' goes too.
	std::string RemoteWithoutCredentials(const std::string& url);

	struct IndexPackExport
	{
		bool ok = false;
		std::string error;
		IndexPackInfo info;
	};

	// Writes the pack of a repository's index (and the Atlas texts kept in atlasWrittenFile, when it exists). The
	// file is written beside and renamed at the end, so a pack is never half written. Only files parsed (ok or partial)
	// with facts this build accepts go in. Blocks; run it on the TaskHub; `cancel` ends it early (nothing is written).
	IndexPackExport ExportIndexPack(Database& database, const RepositoryRecord& repository, const std::filesystem::path& atlasWrittenFile,
		const std::filesystem::path& packFile, const std::atomic<bool>* cancel = nullptr);

	struct IndexPackContents
	{
		IndexPackInfo info;
		IndexOptions::SeedPointer facts;   // by path; null when not asked for or unreadable
		std::string atlasJson;             // the Atlas texts as their store keeps them; empty when none
		std::string error;
	};

	IndexPackContents ReadIndexPack(const std::filesystem::path& packFile, bool withFacts = true);

	// Empty when the pack is for this repository and this build can use it; else why not, in a sentence.
	std::string CheckIndexPack(const IndexPackInfo& info, const std::filesystem::path& root);

	struct IndexPackImport
	{
		bool ok = false;
		std::string error;
		IndexPackInfo info;
		IndexOptions::SeedPointer seed;   // for the index run that follows: IndexService::StartFrom or options.seed
		int atlasTextsAdded = 0;
	};

	// Reads and checks the pack and adds its Atlas texts to the ones in atlasWrittenFile (the person's own stay). The
	// index run is the caller's: start it with the seed. Blocks; run it on the TaskHub.
	IndexPackImport PrepareIndexPackImport(const std::filesystem::path& packFile, const std::filesystem::path& root,
		const std::filesystem::path& atlasWrittenFile);

	// Keeps which pack a repository's index was imported from (its hash, commit and source), in index_info.
	void RecordImportedPack(Database& database, const std::string& repositoryId, const IndexPackInfo& info);

	// One line for people: "12,345 files at 1a2b3c4 (main), built 2026-11-11 by 0.9.11".
	std::string DescribeIndexPack(const IndexPackInfo& info);
}

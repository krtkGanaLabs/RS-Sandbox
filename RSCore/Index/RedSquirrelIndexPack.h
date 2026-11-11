#pragma once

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
	};

	// The first commit(s) of the repository's history, sorted and comma separated; empty when it is no git clone.
	std::string RepositoryIdentity(const std::filesystem::path& root);
	// "https://name:token@host/x.git" -> "https://host/x.git"; anything after '?' goes too.
	std::string RemoteWithoutCredentials(const std::string& url);

	struct IndexPackExport
	{
		bool ok = false;
		std::string error;
		IndexPackInfo info;
	};

	// Writes the pack of a repository's index (and the Atlas texts kept in atlasWrittenFile, when it exists). The
	// file is written beside and renamed at the end, so a pack is never half written. Blocks; run it on the TaskHub.
	IndexPackExport ExportIndexPack(Database& database, const RepositoryRecord& repository, const std::filesystem::path& atlasWrittenFile,
		const std::filesystem::path& packFile);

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

	// One line for people: "12,345 files at 1a2b3c4 (main), built 2026-11-11 by 0.9.11".
	std::string DescribeIndexPack(const IndexPackInfo& info);
}

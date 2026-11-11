#pragma once

#include <filesystem>
#include <string>
#include <vector>

#include "RedSquirrelChat.h"
#include "RedSquirrelDatabase.h"

namespace redsquirrel
{
	struct FolderFile
	{
		std::string relPath;
		int symbols = 0;
		int classes = 0;
	};

	struct FolderClass
	{
		std::string name;      // qualified
		std::string relPath;
		int line = 0;
		int members = 0;
	};

	struct SubFolder
	{
		std::string relPath;
		int files = 0;         // indexed files under it
		bool hidden = false;   // a name starting with '.'
	};

	// A folder of the repository for a person: its files with code, the classes in them and its sub-folders, from the
	// index and the disk. The findings are added by the view from its last static run.
	struct FolderSummary
	{
		std::string relPath;           // "" or "." for the repository's root
		int files = 0;                 // indexed files under it, sub-folders included
		int filesHere = 0;             // indexed files right in it
		int filesOnDisk = 0;           // files right in it on disk, indexed or not
		int symbols = 0;
		int classes = 0;
		int functions = 0;
		std::vector<FolderFile> topFiles;        // the most symbols first, at most 12
		std::vector<FolderClass> mainClasses;    // the most members first, at most 10
		std::vector<SubFolder> subFolders;       // by name
	};

	// True when relPath names a folder inside root (not a file, not outside it).
	bool IsRepositoryFolder(const std::filesystem::path& root, const std::string& relPath);
	FolderSummary ReadFolderSummary(Database& database, const std::string& repositoryId, const std::filesystem::path& root, const std::string& relPath);
	Json FolderSummaryToJson(const FolderSummary& summary);
	FolderSummary FolderSummaryFromJson(const Json& json);
}

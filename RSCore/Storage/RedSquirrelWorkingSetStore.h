#pragma once

#include <string>
#include <vector>

#include "RedSquirrelDatabase.h"

namespace redsquirrel
{
	enum class FileUse { Read, Edited };

	struct WorkingSetEntry
	{
		std::string relPath;
		FileUse use = FileUse::Read;
	};

	// The files a conversation already used, so follow-up questions start from them.
	class WorkingSetStore
	{
	public:
		explicit WorkingSetStore(Database& database) : database(database.ForIndex()) {}

		// Adds or refreshes; "edited" is never downgraded, and files the person removed stay removed.
		void Add(const std::string& conversationId, const std::vector<std::string>& relPaths, FileUse use);
		std::vector<WorkingSetEntry> List(const std::string& conversationId, int limit = 20);   // newest first
		void Exclude(const std::string& conversationId, const std::string& relPath);

	private:
		Database& database;
	};
}

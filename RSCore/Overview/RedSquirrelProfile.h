#pragma once

#include <filesystem>
#include <string>
#include <vector>

#include "RedSquirrelDatabase.h"

namespace redsquirrel
{
	// What a code base is, computed after indexing and ready to quote to the model when a question
	// is about the whole repository. Evidence, not analysis: nothing here calls a model. Each section
	// carries a hash of its inputs, so only sections whose inputs changed are written again.
	struct ProfileSection
	{
		std::string name;     // structure, types, entrypoints, build, docs
		std::string content;
		std::string sourceHash;

		int Tokens() const { return (static_cast<int>(content.size()) / 3 + 8); }
	};

	std::vector<ProfileSection> BuildProfile(Connection& connection, const std::string& repositoryId,
		const std::filesystem::path& root);

	class ProfileStore
	{
	public:
		explicit ProfileStore(Database& database) : database(database) {}

		// Writes the sections whose hash changed; returns how many.
		int Save(const std::string& repositoryId, const std::vector<ProfileSection>& sections);
		std::vector<ProfileSection> Load(const std::string& repositoryId);

	private:
		Database& database;
	};
}

#pragma once

#include "RedSquirrelCommandRegistry.h"
#include "RedSquirrelViewCommands.h"

namespace redsquirrel
{
	// The Atlas written by an agent (area "atlas"). atlas_slots hands over the places to write and the facts each may use
	// (the project and its parts, or the files, most used first); atlas_write stores the texts, written in the same
	// "[id]" form a model answers in, into the repository's .redsquirrel/atlas-written.json, which the Atlas shows when
	// the person has no text of their own for a place. So Claude Code or Copilot can write a whole Atlas through rs mcp.
	void AddAtlasCommands(CommandRegistry& registry, const ViewSources& sources);

	// Where a repository keeps the Atlas texts it shares with everyone who has the code.
	std::filesystem::path SharedAtlasFile(const std::filesystem::path& root);
}

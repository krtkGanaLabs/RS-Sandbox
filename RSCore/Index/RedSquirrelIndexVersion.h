#pragma once

#include <string>
#include <string_view>

#include "RedSquirrelDatabase.h"

namespace redsquirrel
{
	// What a build may reuse of an index another build wrote. The index lives per user (%LOCALAPPDATA%\RedSquirrel), so a
	// new install or version folder opens the same one; it must not parse and link everything again for a version
	// number alone. The parser and the resolver each have a version, raised with every change, and a "compatible
	// since": stored results from that version on are used as they are (a full re-index refreshes them by hand). Only
	// a change that makes old results unreadable or wrong raises "compatible since", and only then is the work redone.
	bool VersionAccepted(std::string_view stored, std::string_view compatibleSince);   // numeric; newer is fine too
	bool ParserVersionAccepted(std::string_view stored);     // CppParser::kVersion's family
	bool ResolverVersionAccepted(std::string_view stored);   // Resolver::kVersion's family

	// The index as a whole: its tables and the facts format. Table changes go through the migrations (cheap, in
	// place); this number is raised only when the stored facts or links of an older build cannot be used at all.
	inline constexpr int kIndexSchema = 1;
	inline constexpr int kIndexSchemaCompatibleSince = 1;

	struct IndexSchemaCheck
	{
		int stored = 0;          // 0: not recorded yet (a database from before this check)
		bool rebuild = false;    // the facts and links were dropped: the next runs parse and link again
		bool newerBuild = false; // written by a newer build; used as it is
	};

	// Reads the schema the database was written with, records this build's when it is newer, and drops the parsed facts
	// and the link fingerprints only when they are older than kIndexSchemaCompatibleSince. Call once at start.
	IndexSchemaCheck CheckIndexSchema(Connection& connection);
}

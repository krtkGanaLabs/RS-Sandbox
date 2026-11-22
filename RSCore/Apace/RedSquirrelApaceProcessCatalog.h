#pragma once

#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

namespace redsquirrel
{
	// The names of APACE's processes as last listed: fetched when the link connects (and on Refresh), not polled. The
	// last list is kept per APACE workspace and port in the user data, so the names can be offered while APACE is not
	// running. Names are exact: an underscore in front is part of the name.
	struct ApaceProcessCatalog
	{
		std::vector<std::string> names;
		double fetchedAt = 0.0;      // seconds since 1970; 0: never fetched
		bool fromCache = false;      // not from this connection: "from last connect, <time>"
		bool simulator = false;      // listed by the stand-in, not by APACE

		bool Known() const { return fetchedAt > 0.0; }
		bool Has(std::string_view name) const;
	};

	// One list per workspace and port: "<port>|<workspace>".
	std::string ApaceCatalogKey(const std::string& workspace, int port);

	// The kept lists are one small JSON file. Reading and writing touch the disk: never on the UI thread.
	ApaceProcessCatalog ReadApaceCatalog(const std::filesystem::path& file, const std::string& key);
	bool WriteApaceCatalog(const std::filesystem::path& file, const std::string& key, const ApaceProcessCatalog& catalog);

	// What to offer while a name is typed: the names that hold the typed text (case and underscores ignored), those
	// that start with it first; all names, in their order, while nothing is typed. At most `most`.
	std::vector<std::string> SuggestApaceProcesses(std::string_view typed, const std::vector<std::string>& names, std::size_t most = 8);

	// "Did you mean": the names closest to one that is not in the list, nearest first, at most `most`; none when
	// nothing is near.
	std::vector<std::string> ClosestApaceProcesses(std::string_view wanted, const std::vector<std::string>& names, std::size_t most = 3);
}

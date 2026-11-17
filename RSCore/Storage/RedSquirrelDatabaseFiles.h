#pragma once

#include <filesystem>
#include <string>

namespace redsquirrel
{
	// The two database files of one app folder. StorageSettings::databaseFile names the INDEX file (files, symbols, graph,
	// facts, index runs, working set, documents index); the app file (settings, conversations, memory, ADO copy,
	// repositories) lies beside it: "app.db" for the default names ("redsquirrel.db", "index.db"), "<name>-app.db" for
	// any other, so two data sets can share a folder.
	struct DatabaseFiles
	{
		std::filesystem::path index;    // the databaseFile
		std::filesystem::path app;
		std::filesystem::path single;   // where a single file of older builds is looked for when `index` is not there
	};

	DatabaseFiles DeriveDatabaseFiles(const std::filesystem::path& databaseFile);

	struct SplitOutcome
	{
		bool needed = false;     // there was a single file and no app file yet
		bool ok = true;          // false: the single file is untouched, `error` says why
		std::string error;
		int rowsCopied = 0;      // app rows now in app.db
		std::filesystem::path backup;   // the copy of the single file that was kept
	};

	// First start after the split: when a single file exists and the app file does not, builds the app file from the
	// single file's app tables (on a copy of it, which stays as "<file>.pre-split.bak") and puts it in place; a single file
	// named "redsquirrel.db" beside a missing "index.db" becomes that. The app tables leave the index file when its
	// migrations run next ("0100_split_index"), in one transaction. Any failure removes what was built and leaves the
	// single file as it was. Never throws; the reason is logged and returned.
	SplitOutcome SplitLegacyDatabase(const DatabaseFiles& files);
}

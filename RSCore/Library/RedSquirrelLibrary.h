#pragma once

#include <filesystem>
#include <functional>
#include <string>
#include <vector>

#include "RedSquirrelAppConfigStore.h"
#include "RedSquirrelDatabase.h"

namespace redsquirrel
{
	// A folder of documents read into the document index next to the code: a SharePoint library that
	// OneDrive syncs, a team share, any folder. Read only: RedSquirrel never writes into it. Its files appear
	// in the index as "@<name>/<path>", so search, the context seed and agents see them, labelled.
	struct LibrarySource
	{
		std::string name;                 // letters, digits, '-' and '_'; the prefix "@name/"
		std::filesystem::path folder;
	};

	// The libraries a person added (app config "doc_libraries"). Writing checks names and folders and returns
	// the problem, empty when stored. The app's Settings and panel write them; no command does.
	std::vector<LibrarySource> ReadLibraries(AppConfigStore& config);
	std::string WriteLibraries(AppConfigStore& config, const std::vector<LibrarySource>& libraries);

	struct LibraryScanResult
	{
		int added = 0;
		int updated = 0;
		int removed = 0;
		int unchanged = 0;
		int sections = 0;
		std::vector<std::string> cloudOnly;                         // in the library, but only in the cloud: not read
		std::vector<std::pair<std::string, std::string>> failed;    // path, reason
	};

	// True when a file is a OneDrive placeholder whose content lives only in the cloud; reading it would
	// download it. Windows only; elsewhere always false.
	bool IsCloudOnly(const std::filesystem::path& file);

	// Reads the library's .md, .markdown, .txt and .docx files (up to 20 MB, hidden folders and Word lock files
	// skipped), only those whose SHA-256 changed since the last scan, into doc_chunks; removes the files that
	// went. Cloud-only files are listed, not read, and keep what was indexed before.
	LibraryScanResult ScanLibrary(Database& database, const std::string& repositoryId, const LibrarySource& library,
		const std::function<bool(const std::filesystem::path&)>& cloudOnly = IsCloudOnly);

	// A library file's text for the reader and agents: Markdown and text as they are, Word as Markdown.
	std::string ReadLibraryText(const std::filesystem::path& file, std::string& error);

	// "@name/sub/spec.docx" back to the file on disk; empty when no library has that name or the path leaves it.
	std::filesystem::path LibraryFile(const std::vector<LibrarySource>& libraries, const std::string& indexedPath);

	struct SpecMention
	{
		std::string path;      // "@name/..."
		std::string heading;
		std::string excerpt;
	};
	// Library sections that name a code symbol, best first: "specs that mention this" on an Atlas page.
	std::vector<SpecMention> SpecsMentioning(Database& database, const std::string& repositoryId, const std::string& name, int limit = 8);
}

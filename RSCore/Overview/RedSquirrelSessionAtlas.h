#pragma once

#include <atomic>
#include <filesystem>
#include <map>
#include <memory>
#include <mutex>
#include <set>
#include <string>
#include <vector>

#include "RedSquirrelAtlasPage.h"
#include "RedSquirrelAtlasWriter.h"
#include "RedSquirrelChangeSet.h"

namespace redsquirrel
{
	// A session's view of the Atlas (a pull request or a branch): the global Atlas for everything the session did not
	// change, and its own pages only for the files and symbols it changed. Nothing is indexed or written for a session;
	// the changed files are read from git at the session's head and parsed in memory. Built again with the previous
	// overlay, a file whose blobs did not move is carried over as it is, so only what changed since is parsed.
	struct SessionSymbol
	{
		std::string qualifiedName;
		std::string name;
		std::string kind;
		int startLine = 0;
		int endLine = 0;
		std::string signature;
	};

	struct SessionFile
	{
		std::string relPath;      // head side; the base side for a deleted file
		std::string oldPath;      // a renamed file's base path
		char status = 'M';        // A, M, D, R
		std::string baseBlob;
		std::string headBlob;
		std::vector<ChangedSymbol> changes;      // symbol by symbol, base to head
		std::vector<SessionSymbol> headSymbols;  // what the file defines at the head
		std::vector<std::string> headLines;      // the file at the head, for the code of a changed symbol
		std::string skipped;      // why it was not read: "binary", "a Git LFS pointer", "larger than 2 MB"; empty when read
		std::string renamedTo;    // a renamed file's old path: where it went
	};

	struct SessionOverlay
	{
		std::string sessionId;
		std::string repositoryId;
		std::string base;         // as asked, or the default branch found
		std::string head;
		std::string mergeBase;
		std::string headCommit;
		std::map<std::string, SessionFile> files;   // the changed C++ files, by path
		std::set<std::string> symbols;              // qualified names the session changed
		int rebuilt = 0;          // files read and parsed for this overlay
		int reused = 0;           // files carried over from the previous overlay (same blobs)
		std::string error;        // no overlay (git could not compare, or stopped)
		std::string warning;      // files git could not read: left out, they show the global page

		bool ChangesFile(const std::string& relPath) const { return (files.count(relPath) > 0); }
		// A qualified name matches only itself; a short name (no "::") matches a changed symbol's last part.
		bool ChangesSymbol(const std::string& qualifiedName) const;
		// Whether a page belongs to the session: a changed file, or a changed symbol. Every other page is the global
		// one, reused as it is.
		bool Owns(const std::string& kind, const std::string& name) const;
	};

	// Compares head with its merge base with `base` (empty: main, then master, then their origin/ copies). The session is
	// its committed head: uncommitted edits in the working tree are the global Atlas's (the index reads the working tree).
	// Blocks on git: run it on the TaskHub. With `previous` (the same session's last overlay) unchanged files are not
	// read again; `cancel` ends it early with error "Stopped".
	SessionOverlay BuildSessionOverlay(const std::filesystem::path& root, const std::string& sessionId, const std::string& repositoryId,
		const std::string& base, const std::string& head, const SessionOverlay* previous = nullptr, const std::atomic<bool>* cancel = nullptr);

	// The session's page for a page it owns: the global page's frame with the session's own facts on top (a banner, what
	// changed, what the file defines at the head, a changed function's code at the head). A page it does not own comes
	// back as it was given.
	AtlasPage SessionPage(const AtlasPage& global, const SessionOverlay& overlay, const std::string& kind, const std::string& name);

	// The text for one Atlas place: the session's own for a changed file, else the global one (written once, reused).
	const AtlasWritten* SessionText(const AtlasWrittenStore& global, const AtlasWrittenStore& session, const SessionOverlay& overlay,
		const std::string& slotId);
	// Where the texts written for a session's changed files are kept, next to the repository's own.
	std::filesystem::path SessionAtlasFile(const std::filesystem::path& dataFolder, const std::string& repositoryId, const std::string& sessionId);

	// The overlays of the open sessions, read by the UI and the page requests as snapshots. Any thread.
	class SessionAtlasCache
	{
	public:
		std::shared_ptr<const SessionOverlay> Get(const std::string& sessionId) const;
		void Put(std::shared_ptr<const SessionOverlay> overlay);
		void Forget(const std::string& sessionId);

	private:
		mutable std::mutex mutex;
		std::map<std::string, std::shared_ptr<const SessionOverlay>> overlays;
	};
}

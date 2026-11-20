#pragma once

#include <filesystem>
#include <functional>
#include <future>
#include <memory>
#include <mutex>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include "RedSquirrelAtlasPage.h"
#include "RedSquirrelStaticChecks.h"
#include "RedSquirrelTheme.h"
#include "imgui.h"

namespace redsquirrel
{
	// The context of the file or symbol on show, shared by the Code view and the PR diff, which stay two views: marks in
	// the gutter on the lines with findings, and a rail at the right with the findings (the last static run, or the
	// file checked on demand), the callers and the tests that reach it (the index), the story criterion in a PR
	// session, and the jumps between the two views ("Open in diff", "Open at tip").
	class GUI_RedSquirrelCodeOverlays
	{
	public:
		enum class View { Code, Diff };
		// The active session, as far as the rail needs it.
		struct Session
		{
			std::string label;              // "!1174" or the branch; empty in Global and in sessions without a change
			std::string branch;
			std::set<std::string> files;    // what its change touches
			bool pullRequest = false;
		};

		// The open repository's folder; another one drops what was read or checked for the last.
		void SetRoot(const std::filesystem::path& folder);
		void SetLastRun(std::function<std::shared_ptr<const StaticRun>()> run) { lastRun = std::move(run); }
		// The Atlas's pages: the callers and the tests come from a file's or a symbol's "Who uses it".
		void SetPages(std::function<const AtlasPage*(const std::string& key)> pages) { pageFor = std::move(pages); }
		void SetCriterion(std::function<std::string(const std::string& branch, const std::string& relPath, const std::string& symbol)> find)
		{
			criterionFor = std::move(find);
		}
		void SetOpenInDiff(std::function<void(const std::string& branch, const std::string& relPath, int line)> open) { openInDiff = std::move(open); }
		void SetOpenAtTip(std::function<void(const std::string& relPath, int line)> open) { openAtTip = std::move(open); }
		void SetOpenName(std::function<void(const std::string& name)> open) { openName = std::move(open); }
		void SetSession(Session active) { session = std::move(active); }

		bool Shown() const { return shown; }
		void SetShown(bool on) { shown = on; }
		void Toggle() { shown = !shown; }
		// The rail's width beside a view `available` wide; 0 when it is off or there is no room.
		float RailWidth(const RedSquirrelTheme& theme, float available) const;
		// Line -> the tone of its worst finding, for the gutter; empty when the overlays are off or nothing is known.
		const std::map<int, Token>& GutterMarks(const std::string& relPath);
		// The rail for one file (and the symbol at the line, when known). goLine moves the view to a line of the file.
		void DrawRail(const RedSquirrelTheme& theme, View view, const std::string& relPath, const std::string& symbol, int line, ImVec2 size,
			const std::function<void(int)>& goLine);
		// For the ui state: what the rail shows for the file last drawn.
		std::string RailFile() const { return railFile; }
		std::size_t RailFindings() const { return railFindings; }
		bool Checked(const std::string& relPath);
		// The last static run's findings under a folder, for its summary: known only from a run over the whole repository
		// or that folder. Files with the most findings first.
		struct FolderFindings
		{
			bool known = false;
			std::string source;
			std::size_t count = 0;
			std::vector<std::pair<std::string, std::size_t>> files;
		};
		const FolderFindings& FindingsUnder(const std::string& folder);
		// Starts the checks on one file on a worker (the rail shows "checking..."); empty when started, else why not.
		std::string CheckNow(const std::string& relPath);
		bool Checking() const { return checking.has_value(); }

	private:
		struct FileFindings
		{
			bool known = false;              // from a run that read the file, or checked here
			std::string source;              // "last run 2026-11-10 21:04" or "checked now"
			std::vector<StaticFinding> findings;
			std::map<int, Token> marks;
			std::filesystem::file_time_type written{};   // checked here: the file's time then; an edit drops the result
		};
		// One file being checked on a worker; the future is the result's hand-over between the threads.
		struct CheckedFile
		{
			std::string message;   // why it was not checked; empty when it was
			std::vector<StaticFinding> findings;
			std::filesystem::file_time_type written{};
		};
		struct CheckedSlot
		{
			std::mutex mutex;
			bool ready = false;
			CheckedFile value;   // set by the task, taken by TakeChecked
		};
		struct Pending
		{
			std::string key;
			std::string relPath;
			std::shared_ptr<CheckedSlot> result;
		};
		std::string Key(const std::string& relPath) const { return (root.generic_string() + "|" + relPath); }
		bool SameRoot(const std::string& folder) const;
		void TakeChecked();   // a finished check moves into checkedHere
		const FileFindings& Findings(const std::string& relPath);
		void Mark(FileFindings& file) const;
		void DrawUses(const RedSquirrelTheme& theme, const char* title, const std::vector<const AtlasRow*>& rows, const char* id);

		std::filesystem::path root;
		std::function<std::shared_ptr<const StaticRun>()> lastRun;
		std::function<const AtlasPage*(const std::string&)> pageFor;
		std::function<std::string(const std::string&, const std::string&, const std::string&)> criterionFor;
		std::function<void(const std::string&, const std::string&, int)> openInDiff;
		std::function<void(const std::string&, int)> openAtTip;
		std::function<void(const std::string&)> openName;
		Session session;
		bool shown = false;
		std::shared_ptr<const StaticRun> runRead;          // the run the cache below was made from
		std::map<std::string, FileFindings> fromRun;       // by root and file (Key), from runRead
		std::map<std::string, FileFindings> checkedHere;   // by root and file, checked on demand (newer than any run)
		std::shared_ptr<const StaticRun> folderRunRead;    // the run folderFromRun was made from
		std::map<std::string, FolderFindings> folderFromRun;   // by root and folder (Key)
		std::optional<Pending> checking;
		std::map<std::string, std::string> checkMessages;  // by root and file: why it could not be checked
		std::string railFile;
		std::size_t railFindings = 0;
	};
}

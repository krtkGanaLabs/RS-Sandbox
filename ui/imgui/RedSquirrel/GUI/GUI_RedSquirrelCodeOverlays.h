#pragma once

#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <set>
#include <string>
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

		void SetRoot(const std::filesystem::path& folder) { root = folder; }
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
		std::string CheckNow(const std::string& relPath);   // the code.overlay.check action; empty when done, else why not

	private:
		struct FileFindings
		{
			bool known = false;              // from a run that read the file, or checked here
			std::string source;              // "last run 2026-11-10 21:04" or "checked now"
			std::vector<StaticFinding> findings;
			std::map<int, Token> marks;
		};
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
		bool shown = true;
		std::shared_ptr<const StaticRun> runRead;          // the run the cache below was made from
		std::map<std::string, FileFindings> fromRun;       // by file, from runRead
		std::map<std::string, FileFindings> checkedHere;   // by file, checked on demand (newer than any run)
		std::string railFile;
		std::size_t railFindings = 0;
	};
}

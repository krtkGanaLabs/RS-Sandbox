#pragma once

// The Log tab of the Tests place: the action log (RSCore/Common/RedSquirrelActionLog.h) as a timeline, the Nightly summary with a link to the
// Nightly tab, and "My runs", the cards a person defines to run again with one click. The data is RSCore's (the log, its filter and exports, the
// My runs model); this class only draws it, answers the log.* ui actions and the actionlog_* state keys of tests/ui/actionlog.rsui. It reads the log
// from memory (a copy, once per change) and never touches the disk on the UI thread: the cards are read and saved, and the exports written, on
// UiBackground. Nothing leaves this PC. UI thread only.

#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

#include "RedSquirrelActionLog.h"
#include "RedSquirrelActionLogView.h"
#include "RedSquirrelMyRuns.h"
#include "RedSquirrelSnapshot.h"
#include "RedSquirrelTheme.h"
#include "nlohmann/json.hpp"

namespace redsquirrel
{
	class GUI_RedSquirrelActionLogTab
	{
	public:
		struct Hooks
		{
			std::function<std::string()> repositoryRoot;               // the open repository; empty when none
			std::function<std::filesystem::path()> exportFolder;       // the Reports folder the existing report export writes to
			std::function<void()> exported;                            // after a file was written there (the Reports list reads the folder again)
			std::function<std::string()> stamp;                        // "20261118-145920", for file names
			std::function<std::string()> nightlyLine;                  // "Last night: Passed ..." or why there is none
			std::function<void()> openNightly;                         // shows the Nightly tab
			std::function<MyRunContext()> runContext;                  // what the build and the settings allow; the tab adds the script names
			std::function<std::string(const MyRunCard&)> runCard;      // starts a card: "" when started, else why not
			std::function<std::filesystem::path()> userDataFolder;     // where myruns.json lives
		};

		GUI_RedSquirrelActionLogTab();
		~GUI_RedSquirrelActionLogTab();
		void SetHooks(Hooks given) { hooks = std::move(given); }

		void Start();                                       // once: reads the cards
		void Frame();                                       // every frame: takes a new copy of the log when it changed
		void DrawSection(const RedSquirrelTheme& theme);
		nlohmann::json StateJson() const;                   // actionlog_* keys

		// The ui actions. Each returns "" when done, else the short message.
		std::string SetFilter(const std::string& kinds, const std::string& sources, const std::string& text, const std::string& detail);
		std::string Export();                               // CSV and Markdown of what the timeline shows, into the Reports folder
		std::string AddRun(const std::string& name, const std::string& kind, const std::string& target);
		std::string RemoveRun(const std::string& idOrName);
		std::string RunCardNamed(const std::string& idOrName);

	private:
		// What the worker threads hand back.
		struct Shared
		{
			std::mutex mutex;
			std::string notice;                             // the last result of a save or an export
			std::string exportCsv;
			std::string exportMarkdown;
			bool exportDone = false;
			Snapshot<std::vector<MyRunCard>> loadedCards;
			Snapshot<std::vector<std::string>> scriptNames;
		};

		void Refresh();
		void ReadScriptNames();
		void SaveCards();
		MyRunContext Context() const;
		std::string FilterText() const;
		const MyRunCard* FindCard(const std::string& idOrName) const;
		void DrawTimeline(const RedSquirrelTheme& theme);
		void DrawNightly(const RedSquirrelTheme& theme);
		void DrawMyRuns(const RedSquirrelTheme& theme);

		Hooks hooks;
		std::shared_ptr<Shared> shared = std::make_shared<Shared>();
		std::uint64_t seenRevision = ~0ull;
		bool dirty = true;
		ActionFilter filter;
		std::vector<ActionEntry> everything;                // the log in memory, oldest first
		std::vector<ActionEntry> timeline;                  // what matches the filter, newest first
		ActionCounts counts;
		std::map<std::string, std::string> lastOfKind;      // kind name -> "target | result" of its newest entry
		std::size_t detailHidden = 0;
		char searchText[160] = {};
		char nameText[64] = {};
		char targetText[256] = {};
		int newKind = 0;
		std::vector<MyRunCard> cards;
		std::uint64_t cardsSeen = 0;
		bool started = false;
		std::string scriptsFor;                             // the repository the script names were read for
		std::string notice;                                 // shown above My runs; also the last run's answer
		std::string sharedNoticeSeen;                       // the last notice taken from a worker
		std::string lastExportCsv;
		std::string lastExportMarkdown;
	};
}

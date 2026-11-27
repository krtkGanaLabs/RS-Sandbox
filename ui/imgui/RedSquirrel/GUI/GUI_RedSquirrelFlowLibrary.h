#pragma once

#include <filesystem>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <set>
#include <string>
#include <vector>

#include "RedSquirrelAsyncSnapshot.h"
#include "RedSquirrelCoreSession.h"
#include "RedSquirrelPresetLoader.h"
#include "RedSquirrelPresetLibrary.h"
#include "RedSquirrelTheme.h"

namespace redsquirrel
{
	// One flow as a card, the same in the Flows library and on Home: its name, one line on what it is for, a status
	// chip (ready, beta, future, built in, yours, the team's), whether it needs a model, its last run and its rating.
	struct FlowCardInfo
	{
		std::string key;          // "preset:<id>" or "flow:<name>"
		std::string name;
		std::string purpose;
		std::string section;      // as shown: "PR", "Ask & Atlas", ..., "Built in", "Mine & Team"
		std::string rawSection;   // the section as the preset names it ("Flow pack: Tests"), for the library's groups
		std::string status;       // "ready", "beta", "future: git_churn", "built in", "mine", "team"
		std::string needs;        // a future preset: what it still needs
		std::vector<std::string> tags;
		bool future = false;
		std::string unavailable;  // why it cannot run in this build ("TestBench is not in this build"); empty: available
		bool needsModel = false;
		std::string lastRun;      // "passed", "failed", "dry run done", "stopped"; empty: never run here
		std::string lastRunAt;    // "2026-11-11 14:02"
		bool lastRunFailed = false;
		int rating = 0;           // 0: none
	};
	// Draws the card `width` wide at the cursor; true when it was clicked. A future card is drawn faint.
	// With runClicked given, a card that can run here has a small Run button at its foot; *runClicked is set when it
	// was pressed (the card itself is then not clicked).
	bool DrawFlowCard(const RedSquirrelTheme& theme, const FlowCardInfo& card, float width, bool selected, bool* runClicked = nullptr);
	// The cards in as many columns as fit, at least minWidth each; the index of the one clicked, or -1.
	// With runClicked given the cards have their Run button; *runClicked is the index of the card whose button was
	// pressed, or -1.
	// With scrollTo given, the card with that key is scrolled into view once it is drawn, and *scrollTo is cleared.
	int FlowCardGrid(const RedSquirrelTheme& theme, const char* id, const std::vector<FlowCardInfo>& cards, float minWidth, const std::string& selectedKey,
		int* runClicked = nullptr, std::string* scrollTo = nullptr);

	// The groups the library page lists the playbooks under, in this order: Pinned, Mine, Verified, PR, Tests, Git, Code,
	// Agent jobs, Hidden. Every card is in exactly one group.
	const std::vector<std::string>& PlaybookGroupNames();
	// Verified: tagged "verified", or ready and its last run passed.
	bool PlaybookIsVerified(const FlowCardInfo& card);
	// The group of a card: Hidden before Pinned before Mine before Verified, then by its section and tags.
	std::string PlaybookGroupOf(const FlowCardInfo& card, bool pinned, bool hidden);

	// What the person set on the library page, kept in UserData/playbook-view.json: the playbooks pinned and hidden (by
	// card key) and which groups are open (a group not named there is closed, except Pinned).
	struct PlaybookViewData
	{
		std::set<std::string> pinned;
		std::set<std::string> hidden;
		std::map<std::string, bool> open;
	};

	// The last run of each flow and preset, kept in UserData/flow-runs.json so the cards can say how it went. UI thread.
	// The file is read and written on a worker: the cards show what is known and gain the saved runs when they arrive.
	class FlowRunLog
	{
	public:
		struct Entry
		{
			std::string result;   // passed, failed, dry run done, stopped
			std::string at;       // local time, "2026-11-11 14:02"
			bool failed = false;
		};
		void Note(const std::string& key, const std::string& result, bool failed);
		std::optional<Entry> Find(const std::string& key);
		// The keys run lately, the newest first.
		std::vector<std::string> Recent(std::size_t most);

	private:
		void Load();
		bool loaded = false;
		std::map<std::string, Entry> entries;
		std::set<std::string> noted;                       // keys noted here: the file's older copy never replaces them
		AsyncSnapshot<std::map<std::string, Entry>> read;  // the file, read once
		std::uint64_t readSeen = 0;
		AsyncSnapshot<int> write;                          // saves of the whole log, latest wins
	};

	// The Flows place's left side: every flow as a card, stacked by section (PR, Ask & Atlas, Tests, Code analysis,
	// Process, Flow pack, then the built-in flows and Mine & Team), with a search, a tag filter and New flow on top.
	// A card opens a preview at the right: the steps in order, what the flow asks for, Dry run, Run, Open in
	// editor and the rating. The editor sits beside the library; the library hands it what was asked for.
	class GUI_RedSquirrelFlowLibrary
	{
	public:
		explicit GUI_RedSquirrelFlowLibrary(RedSquirrelCoreSession& session) : session(session) {}

		// The two halves of the Flows page: the cards in one column (search, filters, sections), and the preview of the
		// chosen card (its steps, the run, the rating); DrawPreview is false, drawing nothing, while no card is chosen.
		void DrawList(const RedSquirrelTheme& theme);
		bool DrawPreview(const RedSquirrelTheme& theme);
		std::size_t PresetCount();

		// NewFrom: a new playbook under a name of its own, started from a card (the key) or blank (no key); the name
		// comes as the input. It is what the new-playbook picker and Duplicate ask for.
		enum class Request { None, Open, DryRun, Run, New, NewFrom };
		// What was asked for since the last call: a card's key ("preset:<id>", "flow:<name>") and the input to run with.
		bool TakeRequest(Request& what, std::string& key, std::string& input);
		// For the open repository; null without one, and null for the moment while the presets are read on a worker
		// (started on the first call; the cards appear when it is done). LibraryNow waits for it: for what a person or
		// a script just asked for (open, run, rate), never for drawing.
		FlowPresetLibrary* Library();
		FlowPresetLibrary* LibraryNow();
		// True while the open repository's presets are still being read.
		bool LibraryLoading() const { return presetLoader.Loading(session); }

		// The library's sections as shown: the shipped ones, then "Flow pack" for every section the pack brought.
		static std::string ShownSection(const std::string& section);
		// "beta", "ready" or "future: make_context, findings".
		static std::string StatusOf(const PresetEntry& entry);
		static bool IsFuture(const PresetEntry& entry) { return (entry.stage == "future"); }
		// What a future preset still needs ("make_context, findings"), from its future:<what> tags.
		static std::string NeedsOf(const PresetEntry& entry);
		// Offline only the presets without a model step run for real; connected, every preset that is not future.
		static bool Runnable(const PresetEntry& entry, bool connected);

		// Every flow as a card, in library order (presets, then the session's built-in and own flows).
		std::vector<FlowCardInfo> Cards();
		// For Home: the flows run lately, and beta presets to try that were not run yet.
		std::vector<FlowCardInfo> RecentCards(std::size_t most);
		std::vector<FlowCardInfo> SuggestedCards(std::size_t most);
		// The editor tells how a run of a card's flow ended.
		void NoteRun(const std::string& key, const std::string& result, bool failed) { runs.Note(key, result, failed); }

		// ui actions and state.
		void SetSection(const std::string& shown) { section = shown; }
		void SetTag(const std::string& name) { tag = name; }
		void SetSearch(const std::string& text) { search = text; }
		const std::string& Section() const { return section; }
		const std::string& Tag() const { return tag; }
		const std::string& Search() const { return search; }
		void StartFromTemplate() { OpenNewPicker(true); }   // the template popup, drawn by DrawList
		bool Filtered() const { return (!section.empty() || !tag.empty() || !search.empty() || !quick.empty()); }
		void ClearFilters() { section.clear(); tag.clear(); search.clear(); quick.clear(); }
		// The quick filter chips: "" all, "verified", "nomodel" (no model step), "week" (ran in the last 7 days).
		void SetQuickFilter(const std::string& name) { quick = name; }
		const std::string& QuickFilter() const { return quick; }
		// The library's groups: pinned and hidden playbooks, the groups that are open, and Show hidden. The state is read
		// from the file on a worker and saved on one after each change.
		bool IsPinned(const std::string& key) const { return (viewState.pinned.count(key) != 0); }
		bool IsHidden(const std::string& key) const { return (viewState.hidden.count(key) != 0); }
		void SetPinned(const std::string& key, bool on);
		void SetHidden(const std::string& key, bool on);
		bool GroupOpen(const std::string& group) const;
		void SetGroupOpen(const std::string& group, bool open);
		void CollapseAll();
		bool ShowHidden() const { return showHidden; }
		void SetShowHidden(bool on) { showHidden = on; }
		std::vector<PresetEntry> Shown();   // the presets the filters let through, in library order
		std::size_t ShownCards();           // every card the filters let through
		std::string Rate(const std::string& id, int rating, const std::string& note);   // empty when saved, else why not
		std::string Ask(Request what, const std::string& id);                          // a preset, as the sheet's buttons do
		std::string AskKey(Request what, const std::string& key);                       // any card
		std::string Preview(const std::string& key);   // opens the sheet on a card ("" closes it); empty when shown
		const std::string& PreviewKey() const { return sheetKey; }
		// The card of the playbook that was opened or saved: it stays highlighted in the list and is scrolled into view
		// once, also while the editor has the right side. "" forgets it.
		void Mark(const std::string& key) { markKey = key; scrollKey = key; }

	private:
		bool Matches(const FlowCardInfo& card) const;
		void LoadView();   // adopts playbook-view.json once the worker has read it (started on the first call)
		void SaveView();   // writes it on a worker
		void AskNew(const std::string& templateKey, const std::string& name);   // a new playbook from a card, or blank
		void OpenNewPicker(bool fromTemplate);                                  // the popup: a name and what to start from
		void DrawNewPicker(const RedSquirrelTheme& theme, const std::vector<FlowCardInfo>& all);
		void DrawSheet(const RedSquirrelTheme& theme, const FlowCardInfo& card);
		std::unique_ptr<FlowGraph> LoadCard(const std::string& key);
		std::optional<PresetFeedback> FeedbackOf(const std::string& id) const;
		void PumpLoads();                    // adopts what the workers finished: the library, the feedback, the flows
		void StartFeedbackLoad();            // reads flow-feedback.json on a worker
		void SaveFeedbackLater(const std::string& id, int rating, const std::string& note);

		using FeedbackMap = std::map<std::string, PresetFeedback>;

		RedSquirrelCoreSession& session;
		// The queue first: the workers below use it, and members are destroyed in reverse order (a worker is waited for first).
		std::mutex feedbackQueueMutex;
		struct QueuedFeedback { std::string id; int rating = 0; std::string note; };
		std::vector<QueuedFeedback> feedbackQueue;
		std::vector<std::string> feedbackErrors;            // why a save failed, shown as the notice
		PresetLoader presetLoader;                          // the presets, read on a worker
		std::filesystem::path libraryFor;                   // the repository root the cards are for
		AsyncSnapshot<FeedbackMap> feedbackLoad;            // flow-feedback.json, read on a worker
		std::uint64_t feedbackSeen = 0;
		FeedbackMap feedbackShown;                          // what the cards and the sheet show
		std::set<std::string> feedbackLocal;                // ids rated here: the file's copy never replaces them
		AsyncSnapshot<int> feedbackSave;                    // writes the queued ratings, in order
		FlowRunLog runs;
		std::string section;                // "" all, else a shown section
		std::string tag;                    // "" any
		std::string search;
		std::string quick;                  // "" all, "verified", "nomodel", "week"
		PlaybookViewData viewState;         // pinned, hidden, open groups
		bool viewLoaded = false;            // the read was started
		bool viewTouched = false;           // changed here: the file's older copy never replaces it
		bool showHidden = false;            // list the Hidden group
		std::set<std::string> allRows;      // groups listed in full (the others stop after a dozen rows)
		AsyncSnapshot<PlaybookViewData> viewRead;
		std::uint64_t viewSeen = 0;
		AsyncSnapshot<int> viewWrite;
		std::string sheetKey;               // the card the preview sheet shows; "" none
		std::string markKey;                // the card kept highlighted (the sheet's, or the one opened or saved); "" none
		std::string scrollKey;              // the card to scroll to on the next draw; "" none
		std::string sheetFor;               // the key the steps below were read for
		std::vector<std::string> sheetSteps;
		std::string sheetAsks;              // what the flow's Start asks for: question, branch, file
		std::string sheetInput;
		std::string noteDraft;
		bool editingNote = false;
		std::string notice;
		bool noticeWarns = false;
		bool newPickerAsked = false;        // open the new-playbook popup on the next frame it is drawn
		std::string newName;                // the name typed in the popup
		std::string newTemplate;            // the card to start from; "" blank
		Request pending = Request::None;
		std::string pendingKey;
		std::string pendingInput;
	};
}

#pragma once
#include <atomic>
#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <cstdint>
#include <mutex>
#include <set>
#include <string>
#include <thread>
#include <vector>

#include "GUI_RedSquirrelCitation.h"
#include "RedSquirrelGuidelines.h"
#include "RedSquirrelPrCheck.h"
#include "RedSquirrelStaticChecks.h"
#include "RedSquirrelTheme.h"
#include "nlohmann/json.hpp"

namespace redsquirrel
{
	// The static checks on a branch's changed files, kept to the lines the branch changed: one card per rule with its
	// findings, a level switch (L0 to L3), Accept and Hide per finding with Undo, Redo and Reset hidden. Shared by
	// My PRs (with Copy to Copilot / Claude) and a review's Checks tab. The checks run on their own thread when asked.
	// With them: the team's pull request rules on the branch's commits (a "PR hygiene" stack) and, beside the checks, the
	// review checklist of the team's guideline cards (open, ok or not ok with a note, kept in UserData per pull request).
	class GUI_RedSquirrelPrChecks
	{
	public:
		GUI_RedSquirrelPrChecks() = default;
		~GUI_RedSquirrelPrChecks();
		GUI_RedSquirrelPrChecks(const GUI_RedSquirrelPrChecks&) = delete;
		GUI_RedSquirrelPrChecks& operator=(const GUI_RedSquirrelPrChecks&) = delete;
		void SetRoot(const std::filesystem::path& folder);
		void SetReportsFolder(std::function<std::filesystem::path()> folder) { reportsFolder = std::move(folder); }   // where baselines are
		bool OnlyNew() const { return onlyNew; }
		void SetOnlyNew(bool on) { onlyNew = on; }
		void SetOpenFile(std::function<void(const std::string& relPath, int line)> open) { openFile = std::move(open); }
		void SetRepositoryId(const std::string& id) { repositoryId = id; }   // the checklist's key in UserData
		// A branch's pull request in the Azure DevOps copy: its description and work items feed the PR hygiene rules (run
		// again when the copy learns of the pull request later). Unset or known false: the branch alone.
		void SetPullRequestData(std::function<PrData(const std::string& branch)> lookup) { pullRequestData = std::move(lookup); }
		// ui action: one checklist item of the branch on show; state open, ok or not-ok. Empty when set, else why not.
		std::string SetGuideline(const std::string& id, const std::string& state, const std::string& note);
		const std::string& ShownBranch() const { return drawnBranch; }
		// report: the branch's built review (files with their patch and changed functions). With header and footer,
		// a Copy to Copilot / Claude button wraps the findings left in them.
		void Draw(const RedSquirrelTheme& theme, const std::string& branch, const nlohmann::json& report, const std::string* header = nullptr,
			const std::string* footer = nullptr);
		bool Running() const;   // a run is queued or going on in the task hub
		// ui actions: run, undo, redo, accept <key|#n>, hide <key|#n>; done at the next Draw, where the branch and the report are known.
		void Ask(const std::string& operation, const std::string& argument = {}) { pending.push_back({ operation, argument }); }
		struct Summary { bool ran = false; std::size_t found = 0; std::size_t hidden = 0; std::size_t accepted = 0; bool canUndo = false; bool canRedo = false; };
		Summary SummaryFor(const std::string& branch) const;
		const std::string& LastOutcome() const { return lastOutcome; }

	private:
		struct Found
		{
			StaticFinding finding;
			bool onChangedLine = false;
			bool isNew = true;   // not in the baseline (true when there is none)
			std::string key;   // check, file, line and message: stays the same between runs
		};
		struct Marks
		{
			std::set<std::string> hidden;
			std::set<std::string> accepted;
		};
		struct BranchChecks
		{
			bool ran = false;
			std::string when;
			int files = 0;
			int changedLines = 0;
			std::vector<Found> found;
			Marks marks;
			std::vector<Marks> undo;
			std::vector<Marks> redo;
			std::set<std::string> opened;   // rules whose whole list is shown
			bool marksLoaded = false;
			std::vector<StaticCheck> checkInfo;   // how the run's rules named and rated each check
			bool hygieneRan = false;              // the team has pull request rules and they ran on the branch's commits
			std::vector<StaticFinding> hygiene;   // their findings: commits, the description, the branch, the diff
			std::vector<std::string> hygieneNotes;
			bool hygienePrKnown = false;          // the run had the pull request of the copy; false: run again once it is known
			std::string hygieneBase;
			bool baselineKnown = false;           // a baseline was there to compare with
			std::string baselineSummary;          // "3 new, 2 fixed, 40 unchanged vs baseline (master)"
			// A check as this run rated it (level, severity, name), else the catalogue's; null when unknown.
			const StaticCheck* Info(const std::string& id) const
			{
				for (const StaticCheck& info : checkInfo)
					if (info.id == id)
						return &info;
				return FindStaticCheck(id);
			}
		};
		void Start(const std::string& branch, const nlohmann::json& report);
		// PR hygiene on the pool: the team's pull request rules on base..branch. Publishes only while the generation is its own.
		void StartHygiene(const std::string& branch, const std::string& base, const RuleSet& rules);
		// The second half of Start, on the UI thread once the files were looked at and the rules read on the background queue.
		void FinishStart(const std::string& branch, const std::string& baseName, std::vector<std::string> paths,
			std::shared_ptr<std::map<std::string, std::set<int>>> changed, std::shared_ptr<const RuleSet> rulesRead);
		bool starting = false;                       // Start waits for the background queue (files, rules)
		std::shared_ptr<const RuleSet> startedRules; // the rules the last run was started with: the hygiene poll uses them
		struct Hygiene
		{
			bool ran = false;
			bool prKnown = false;
			std::string base;
			std::vector<StaticFinding> findings;
			std::vector<std::string> notes;
		};
		std::map<std::string, std::unique_ptr<Hygiene>> hygieneResults;   // under mutex: finished runs by branch, picked up by Draw
		std::uint64_t hygieneTask = 0;
		std::atomic<bool> hygieneRunning{ false };
		double pullRequestPolledAt = -100.0;
		// The checklist beside the checks, built once per branch and rules, changed in place on a write.
		struct ChecklistCache
		{
			bool valid = false;
			std::string branch;
			std::string key;
			std::vector<GuidelineCard> cards;
			PrChecklist list;
		};
		ChecklistCache checklist;
		// The last Tests › Static run of the branch, read from the Reports folder (nothing runs here); looked at again every few seconds.
		// Read on a background thread (a folder scan and a JSON parse), never on the UI thread; the thread holds only this.
		struct AnalyserRead
		{
			std::mutex mutex;
			bool reading = false;
			bool found = false;
			std::string started;
			std::shared_ptr<const std::vector<StaticFinding>> all = std::make_shared<const std::vector<StaticFinding>>();   // the run's analyser findings
			std::uint64_t version = 0;        // moves on with each read, so the rows below are rebuilt only then
		};
		struct AnalyserCache
		{
			std::string branch;
			double readAt = -100.0;
			std::shared_ptr<AnalyserRead> read = std::make_shared<AnalyserRead>();
			// The findings on the PR's files, worst first: built when the read or the PR's files change, not every frame.
			std::shared_ptr<const std::vector<StaticFinding>> rowsOf;
			std::uint64_t rowsVersion = 0;
			std::string rowsFiles;
			std::vector<const StaticFinding*> rows;
			bool found = false;
			std::string started;
		};
		AnalyserCache analysers;
		std::set<std::string> dirtyNotes;   // card ids whose typed note is not saved yet
		int guidelinesFrame = -10;          // the last frame the checklist was drawn: a gap means the page was left
		void FlushNotes();
		bool SaveItem(const std::string& id, ChecklistState state, const std::string& note);
		void MigrateChecklist(const std::string& branch, const std::string& key);
		void DrawChecks(const RedSquirrelTheme& theme, const std::string& branch, const nlohmann::json& report, const std::string* header, const std::string* footer);
		void DrawAnalysers(const RedSquirrelTheme& theme, const std::string& branch, const nlohmann::json& report);
		void DrawHygiene(const RedSquirrelTheme& theme, const BranchChecks& state, const std::string& branch);
		void DrawGuidelines(const RedSquirrelTheme& theme, const std::string& branch);
		const RuleSet& GuideRules();
		std::string ChecklistKey(const std::string& branch) const;
		std::string RepositoryKey() const;
		std::string repositoryId;
		std::function<PrData(const std::string&)> pullRequestData;
		RuleSet guideRules = DefaultRules();
		bool guideReady = false;     // guideRules were read from the files (until then the checklist is not built)
		bool guideLoading = false;   // the read is on the background queue
		RulesFileWatch guideWatch;
		std::map<std::string, std::string> noteDrafts;   // checklist key|card: the note as typed, saved when the field is left
		std::string drawnBranch;
		void Change(BranchChecks& state, const std::string& branch, const Marks& next);
		void LoadMarks(BranchChecks& state, const std::string& branch);
		void SaveMarks(const BranchChecks& state, const std::string& branch);
		std::string Markdown(const BranchChecks& state, const std::string& branch, const std::vector<const Found*>& rows) const;

		std::filesystem::path root;
		std::function<void(const std::string&, int)> openFile;
		std::map<std::string, BranchChecks> branches;
		std::string Perform(const std::string& operation, const std::string& argument, const std::string& branch, const nlohmann::json& report);
		std::vector<std::pair<std::string, std::string>> pending;
		std::string lastOutcome;
		int level = 1;
		bool onlyChanged = true;
		bool onlyNew = false;   // New vs baseline: off, so nothing changes until it is asked for
		std::function<std::filesystem::path()> reportsFolder;
		std::string notice;

		std::uint64_t task = 0;   // the run's id in the task hub
		std::vector<std::uint64_t> launched;   // runs started here that may still be in the hub, waited for on the way out
		std::shared_ptr<std::atomic<std::uint64_t>> generation = std::make_shared<std::atomic<std::uint64_t>>(0);
		void DropRun();
		std::atomic<bool> running{ false };
		std::atomic<bool> cancel{ false };
		std::string runningFor;   // UI thread
		std::mutex mutex;
		std::unique_ptr<BranchChecks> result;   // under mutex: the finished run, picked up by Draw
		std::string resultFor;                  // under mutex
	};
}

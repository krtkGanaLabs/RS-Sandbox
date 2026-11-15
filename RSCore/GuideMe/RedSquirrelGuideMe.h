#pragma once

#include <filesystem>
#include <map>
#include <mutex>
#include <optional>
#include <string>
#include <vector>

#include "RedSquirrelUserData.h"
#include "nlohmann/json.hpp"

// Guide me routes (docs/plans/guideme.md): an ordered list of steps through the app, kept as data. A step ticks itself when the
// app event it waits for happens; nothing here runs a step, writes to a repository or uses the network.
namespace redsquirrel
{
	// The events a step may wait for (the list in data/guideme/routes.schema.json is the same).
	const std::vector<std::string>& GuideEvents();
	// The places a step may name, and the words a note may fill in ("{branch}").
	const std::vector<std::string>& GuidePlaces();
	const std::vector<std::string>& GuideNoteFields();

	struct GuideStep
	{
		std::string id;
		std::string place;       // git, pr, tests, ...
		std::string page;        // optional: the page of that place; also narrows a git.page.opened event
		std::string highlight;   // optional: the label of the control to use
		std::string title;
		std::string why;
		std::string doneOn;      // an app event
		std::string note;        // optional: one line for the summary, "{branch}" filled from the event
		bool required = false;   // cannot be skipped
	};

	struct GuideRoute
	{
		std::string id;
		int version = 1;
		std::string title;
		std::string goal;
		std::vector<GuideStep> steps;
		std::string file;        // the file name it was read from
	};

	struct GuideProblem
	{
		std::string file;
		std::string step;        // "step 3 'checks'" or empty for the route as a whole
		std::string reason;
		std::string Text() const;   // "review.json: step 3 'checks': unknown event 'pr.chekcs.ran'"
	};

	struct GuideLoad
	{
		std::vector<GuideRoute> routes;
		std::vector<GuideProblem> problems;
		int badFiles = 0;        // how many files failed (a file can have several problems)
		std::filesystem::path folder;
	};

	// One route file's text. Nothing when it has any problem (never half a route); the problems are added to `problems`.
	std::optional<GuideRoute> ParseGuideRoute(const std::string& text, const std::string& fileName, std::vector<GuideProblem>& problems);
	// Every *.json in the folder, sorted by name. A missing folder is one problem, not an error.
	GuideLoad LoadGuideRoutes(const std::filesystem::path& folder);
	// <program folder>/data/guideme/routes, else the source tree's; empty when none exists.
	std::filesystem::path GuideRoutesFolder();
	// A folder named by a person or a script: as given when it is there, else a relative one is looked for from the
	// program folder upwards and from the source tree (scripts name repository paths such as tests/ui/fixtures/...).
	std::filesystem::path ResolveGuideFolder(const std::string& folder);

	enum class GuideStepState { Open, Done, Skipped };
	const char* GuideStepStateName(GuideStepState state);   // open, done, skipped

	// An app event: its name and what it knows (branch, page, findings).
	struct GuideEvent
	{
		std::string name;
		std::map<std::string, std::string> data;
	};

	// Where the app reports events from any thread. The window drains it once a frame.
	class GuideEventBus
	{
	public:
		static GuideEventBus& Instance();
		void Emit(const std::string& name, std::map<std::string, std::string> data = {});
		std::vector<GuideEvent> Take();

	private:
		std::mutex mutex;
		std::vector<GuideEvent> pending;
	};

	struct GuideRouteProgress
	{
		bool started = false;
		bool finished = false;
		int passed = 0;     // done and skipped
		int total = 0;
	};

	// The route in front, the progress of every route per repository, and the rules for ticking and skipping.
	// Progress is kept in the "guideme" area of the UserData store (outside the repository), saved with the other areas.
	class GuideMe
	{
	public:
		GuideMe(UserDataStore& store, std::string (*clock)() = nullptr);   // clock: ISO time text; null: the system's

		void SetRoutes(GuideLoad load);
		const std::vector<GuideRoute>& Routes() const { return load.routes; }
		const std::vector<GuideProblem>& Problems() const { return load.problems; }
		int ProblemFiles() const { return load.badFiles; }
		const GuideRoute* FindRoute(const std::string& id) const;

		void SetRepository(const std::string& repoId);
		const std::string& Repository() const { return repository; }

		// Opens the route for this repository: its saved progress is picked up, or (a new or changed route) it starts at step 1.
		bool Start(const std::string& routeId);
		void Leave();    // the panel closes, progress stays
		void Close();    // after the summary, the same without the summary
		bool Skip(std::string* why = nullptr);   // the current step; false for a required one or when nothing is open
		void Restart(const std::string& routeId);   // forget this repository's progress on a route and start it again
		void ResetRepository();                       // forget all progress for this repository (the demo world)
		// Ticks every open step of the open route that waits for this event. How many ticked.
		int Emit(const GuideEvent& event);

		bool Active() const { return !active.empty(); }
		const std::string& ActiveRouteId() const { return active; }
		const GuideRoute* ActiveRoute() const { return FindRoute(active); }
		std::string CurrentStepId() const;   // the first open step; empty when none (finished) or no route
		GuideStepState StateOf(const std::string& stepId) const;
		std::string NoteOf(const std::string& stepId) const;
		GuideRouteProgress ProgressOf(const std::string& routeId) const;
		std::string ProgressText(const std::string& routeId) const;   // "3 of 5"
		std::string RestartNote() const { return restartNote; }       // why the route began again, shown once
		bool Finished() const;                                        // the open route has no open step

	private:
		struct Saved
		{
			int version = 0;
			std::map<std::string, std::pair<GuideStepState, std::string>> steps;
			std::string started, lastUsed, finished;
		};
		Saved Read(const std::string& routeId) const;
		void Write(const std::string& routeId, const Saved& saved);
		std::string Now() const;

		UserDataStore& store;
		std::string (*clock)();
		GuideLoad load;
		std::string repository;
		std::string active;
		std::string restartNote;
	};

	// "Reviewing {branch}" with the event's data; a field the event lacks becomes "-".
	std::string FillGuideNote(const std::string& note, const std::map<std::string, std::string>& data);
	// Whether an event ticks a step: same event, and (when the step names a page and the event brings one) the same page.
	bool GuideStepMatches(const GuideStep& step, const GuideEvent& event);
}

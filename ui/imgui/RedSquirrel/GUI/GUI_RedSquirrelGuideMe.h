#pragma once

#include <string>
#include <vector>

#include "GUI_RedSquirrelUiCall.h"
#include "RedSquirrelGuideMe.h"
#include "RedSquirrelTheme.h"

namespace redsquirrel
{
	// What the control a step points at gets while that step is open: a soft outline. The widgets call GuideMarkItem right
	// after they draw an item; without an open step the call costs one comparison.
	void SetGuideHighlight(const std::string& label, const Rgba& colour, bool pulse);   // empty label: none
	// The label as a person reads it ("<icon>  Run checks##id" is "Run checks"). The item just drawn is outlined when it is the target.
	void GuideMarkItem(const char* label);
	// The branch rows of a list carry one label for them all.
	inline constexpr const char* kGuideBranchRowLabel = "Focus on this branch";
	// A branch row is outlined only when it is the branch the step is about (the last branch the guide saw an event for);
	// with none known, the selected row. Never every row.
	void GuideMarkBranchRow(const std::string& branch, bool selected);

	// Guide me: the route picker (opened from Home) and the side panel with the open route's steps. UI thread only.
	// A drawer on the right edge over the places, never modal: the person keeps working in the app while a step is open.
	class GUI_RedSquirrelGuideMe
	{
	public:
		GUI_RedSquirrelGuideMe();   // progress goes to the app's UserDataStore

		void SetUiCall(UiCall call) { uiCall = std::move(call); }
		void SetRepository(const std::string& repoId);
		// Once a frame, before anything is drawn: the app events that happened tick the open route's steps.
		void Frame(const RedSquirrelTheme& theme);
		void Draw(const RedSquirrelTheme& theme);

		bool Open() const { return open; }
		// The width the drawer takes from the right edge while it is open, so the page beside it keeps its own room.
		float DrawerWidth(const RedSquirrelTheme& theme) const { return open ? theme.metrics.Scaled(340.0f) : 0.0f; }
		void SetOpen(bool shown) { open = shown; }
		void Reload(const std::string& folder);    // empty: the shipped folder
		void LoadDefault();
		bool Start(const std::string& routeId);    // opens the route's panel
		void Leave();
		bool Skip(std::string* why = nullptr);
		void Close();
		void DemoWorld();   // the walk's start: no progress for this repository, the shipped routes
		void Restart(const std::string& routeId);

		GuideMe& Model() { return guide; }
		const GuideMe& Model() const { return guide; }
		// The ui state: guideme_open, guideme_route, guideme_step, guideme_progress, guideme_step_state.<id>, guideme_problems, ...
		nlohmann::json StateJson() const;

		// Routes left half way in this repository, for Home: id, title, "3 of 5".
		struct Resumable { std::string id, title, progress; };
		std::vector<Resumable> Resumables() const;

	private:
		void DrawPicker(const RedSquirrelTheme& theme);
		void DrawRoute(const RedSquirrelTheme& theme);
		void DrawSummary(const RedSquirrelTheme& theme);
		void UpdateHighlight(const RedSquirrelTheme& theme);
		void Act(const char* action, const std::string& route = std::string());   // through the registered action, else directly
		void GoThere(const GuideStep& step);

		GuideMe guide;
		UiCall uiCall;
		std::string targetBranch;   // the branch of the last event that carried one; the step's outline goes on its row
		bool open = false;
		std::string loadedFrom;     // the folder the routes were read from, for the page
	};
}

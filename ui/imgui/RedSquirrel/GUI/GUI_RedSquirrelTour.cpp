// The tour: RedSquirrelApp --tour <folder> opens each place in turn and saves a screenshot of it, so the UI can be looked
// at (by a person or an agent) without clicking through it. It uses the person's own repository, layout and mode.
#include "GUI_RedSquirrelMainWindow.h"

#include "RedSquirrelCapabilities.h"
#include "RedSquirrelWorkState.h"

namespace redsquirrel
{
	namespace
	{
		std::string companionBefore;   // what the companion was before the tour made it a pill

		// The tour's agent page: what offline mode does, as an HTML card with a picture (drawn by Drey, no browser).
		std::string OfflinePage()
		{
			return R"html(<h2>Offline: nothing leaves this PC</h2>
<p>Everything below answers from RedSquirrel's own index of the code, without a model and without a network.</p>
<svg viewBox="0 0 560 170" width="560" height="170">
 <defs><marker id="arrow" markerWidth="8" markerHeight="8" refX="7" refY="4" orient="auto"><path d="M0,0 L8,4 L0,8 z" fill="currentColor"/></marker></defs>
 <rect x="10" y="65" width="120" height="40" rx="8" fill="#3b82f6" fill-opacity="0.2" stroke="#3b82f6"/>
 <text x="70" y="90" text-anchor="middle" fill="currentColor">Index (C++)</text>
 <g stroke="currentColor" fill="none" marker-end="url(#arrow)">
  <path d="M130 85 C 170 85, 170 25, 220 25"/><path d="M130 85 L 220 85"/><path d="M130 85 C 170 85, 170 145, 220 145"/>
 </g>
 <rect x="220" y="5" width="150" height="40" rx="8" fill="none" stroke="currentColor"/><text x="295" y="30" text-anchor="middle" fill="currentColor">Atlas and search</text>
 <rect x="220" y="65" width="150" height="40" rx="8" fill="none" stroke="currentColor"/><text x="295" y="90" text-anchor="middle" fill="currentColor">PR review, change set</text>
 <rect x="220" y="125" width="150" height="40" rx="8" fill="none" stroke="currentColor"/><text x="295" y="150" text-anchor="middle" fill="currentColor">Tests and flows</text>
 <rect x="410" y="65" width="140" height="40" rx="8" fill="#22c55e" fill-opacity="0.18" stroke="#22c55e"/><text x="480" y="90" text-anchor="middle" fill="currentColor">rs and rs mcp</text>
 <path d="M370 85 L 410 85" stroke="currentColor" fill="none" marker-end="url(#arrow)"/>
</svg>
<table><tr><th>Works offline</th><th>Waits for connected mode</th></tr>
<tr><td>Atlas, search, callers, pictures, meaning cards</td><td>Agent steps of flows</td></tr>
<tr><td>PR review, change set, Copy for agent</td><td>Azure DevOps sync (the stored copy still shows)</td></tr>
<tr><td>Tests, test flows, rs and rs mcp</td><td>Model answers in the chat</td></tr></table>)html";
		}
	}

	const std::vector<std::string>& GUI_RedSquirrelMainWindow::TourScenes()
	{
		// The offline story in order: the code from the index, the review without a model, Azure DevOps from the
		// stored copy, tests, flows, an agent's page, memory and settings. Nothing in it needs a network or a model.
		static const std::vector<std::string> scenes = { "home", "atlas", "page", "ask", "pr", "review", "merge", "storycheck", "prdraft", "story", "board", "tests",
			"testflow", "flows", "html", "memory", "settings", "pill" };
		return scenes;
	}

	void GUI_RedSquirrelMainWindow::ShowTourScene(const std::string& scene)
	{
		if (companionBefore.empty())
			companionBefore = RedSquirrelCapabilities::Setting("companion");
		showTests = false;          // the floating windows of earlier scenes close, so each shot shows one thing
		htmlCards.open = false;
		reviewPanel.CloseDraft();
		if (scene == "home")
			ShowPlace(4);
		else if (scene == "atlas")
		{
			ShowPlace(0);
			atlas.Open("overview", "");
		}
		else if (scene == "page")
		{
			// The last page, file or class worked on; the overview when there is none yet.
			ShowPlace(0);
			for (const RecentItem& item : WorkState::Instance().Recent({}, 12))
				if (item.kind != "review" && item.kind != "chat" && item.kind != "note")
				{
					atlas.OpenPage(item.key);
					break;
				}
		}
		else if (scene == "ask")
		{
			// A question answered from the index alone: cards, families and a picture, no model.
			ShowPlace(0);
			chat.AskOffline("what does main call");
		}
		else if (scene == "pr")
			ShowPlace(1);
		else if (scene == "review")
		{
			// The branch checked out, against its base; nothing to review on the base itself.
			ShowPlace(1);
			const GitSnapshot snapshot = bridge.Git().Snapshot();
			if (!snapshot.branch.empty() && snapshot.branch != snapshot.base)
				reviewPanel.Review(snapshot.branch);
		}
		else if (scene == "memory")
			ShowPlace(2);
		else if (scene == "flows")
			ShowPlace(5);
		else if (scene == "settings")
			settings.Open();   // as the header's button: the Settings page in the reader
		else if (scene == "pill")
		{
			ShowPlace(0);
			RedSquirrelCapabilities::SetSetting("companion", "pill");
		}
		else if (scene == "merge" || scene == "board" || scene == "story" || scene == "storycheck" || scene == "prdraft")
		{
			// Azure DevOps on recorded APACE replies: the same pages with or without a network or a sign-in.
			RedSquirrelCapabilities::SetSetting("companion", companionBefore.empty() ? "full" : companionBefore);
			ShowPlace(1);
			reviewPanel.ShowAdoDemo(scene == "board", scene == "story" ? 1145 : 0);
			if (scene == "storycheck")
				reviewPanel.ScrollMergeToStoryCheck();   // the branch against its story, at the foot of the Merge page
			if (scene == "prdraft")
				reviewPanel.OpenDemoDraft();               // the description written from the change and the story
		}
		else if (scene == "tests")
		{
			reviewPanel.EndAdoDemo();
			ShowPlace(0);
			showTests = true;
			testPanel.Refresh();
		}
		else if (scene == "testflow")
		{
			// A test suite as a flow: the first one under Tests, else the Flows page as it is.
			ShowPlace(5);
			for (const FlowEntry& entry : bridge.Session().Flows())
				if (entry.section == "Tests")
				{
					flowEditor.OpenFlow(entry.name);
					break;
				}
		}
		else if (scene == "html")
		{
			ShowPlace(0);
			std::string problem;
			htmlCards.Show(bridge.Session().Root(), "Offline: what runs on this PC", OfflinePage(), "", "tour", problem);
		}
	}

	void GUI_RedSquirrelMainWindow::ShowScriptPlace(const std::string& place)
	{
		if (place == "ask")
			ShowChatView();
		else
			ShowPlace(place == "pr" ? 1 : place == "memory" ? 2 : place == "home" ? 4 : place == "flows" ? 5 : place == "tests" ? 6 : 0);
	}

	bool GUI_RedSquirrelMainWindow::TourReady(const std::string& fallbackRepository)
	{
		static bool fallbackAsked = false;
		if (navigator.RepositoryId().empty())
		{
			if (!fallbackAsked && !fallbackRepository.empty())
			{
				bridge.OpenRepository(fallbackRepository, "");
				fallbackAsked = true;
			}
			return false;
		}
		return (!navigator.Index().running);
	}

	void GUI_RedSquirrelMainWindow::EndTour()
	{
		showTests = false;
		htmlCards.open = false;
		RedSquirrelCapabilities::SetSetting("companion", companionBefore.empty() ? "full" : companionBefore);
		reviewPanel.EndAdoDemo();
		ShowPlace(4);
	}
}

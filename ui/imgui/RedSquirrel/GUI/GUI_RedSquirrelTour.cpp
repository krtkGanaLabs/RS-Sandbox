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
	}

	const std::vector<std::string>& GUI_RedSquirrelMainWindow::TourScenes()
	{
		static const std::vector<std::string> scenes = { "home", "atlas", "page", "pr", "review", "memory", "flows", "settings", "pill", "merge", "board" };
		return scenes;
	}

	void GUI_RedSquirrelMainWindow::ShowTourScene(const std::string& scene)
	{
		if (companionBefore.empty())
			companionBefore = RedSquirrelCapabilities::Setting("companion");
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
		else if (scene == "merge" || scene == "board")
		{
			// Azure DevOps on recorded APACE replies: the same pages with or without a network or a sign-in.
			RedSquirrelCapabilities::SetSetting("companion", companionBefore.empty() ? "full" : companionBefore);
			ShowPlace(1);
			reviewPanel.ShowAdoDemo(scene == "board");
		}
	}

	void GUI_RedSquirrelMainWindow::EndTour()
	{
		RedSquirrelCapabilities::SetSetting("companion", companionBefore.empty() ? "full" : companionBefore);
		reviewPanel.EndAdoDemo();
		ShowPlace(4);
	}
}

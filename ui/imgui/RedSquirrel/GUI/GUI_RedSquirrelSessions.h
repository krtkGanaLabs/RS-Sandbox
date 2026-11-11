#pragma once
#include <functional>
#include <map>
#include <string>
#include <vector>

#include "GUI_RedSquirrelUiCall.h"
#include "RedSquirrelColor.h"
#include "RedSquirrelTheme.h"

namespace redsquirrel
{
	// A session: one piece of work with its own tab group and history. Global is the whole repository; the others
	// come from the ADO sync (pull requests you review or opened), from active local branches, or by hand.
	struct WorkSession
	{
		enum class Kind { Global, Review, Mine, Branch, Manual };
		std::string id;          // "global", "pr:1174", "branch:story/1128", "manual:Investigation 1"
		std::string name;        // "!1174 SmartTimePlanner max", "story/1128", "Investigation 1"
		std::string detail;      // "you review", "yours", "local · 2 ahead", "by hand"
		std::string branch;      // the source branch, when there is one
		int pullRequest = 0;
		Kind kind = Kind::Global;
		int colour = 0;          // index into the session colours; 0 is Global's grey
	};

	// What the ADO sync and git give to make sessions from. Refreshed each frame from copies; cheap.
	struct SessionSeed
	{
		int pullRequest = 0;
		std::string title;
		std::string branch;
		bool mine = false;       // opened by you
		bool reviewer = false;   // names you as a reviewer
	};

	class GUI_RedSquirrelSessions
	{
	public:
		void SetUiCall(UiCall call) { uiCall = std::move(call); }
		GUI_RedSquirrelSessions();
		// Rebuilds the list: Global, the pull requests, the active branches (not already a pull request's), the ones by hand.
		void Refresh(const std::vector<SessionSeed>& pullRequests, const std::vector<std::string>& activeBranches);
		const std::vector<WorkSession>& All() const { return sessions; }
		const WorkSession& Active() const;
		// Makes one active; onSwitch runs with it, so the places show its tab group.
		void Activate(const std::string& id);
		std::string NewSession();   // makes one by hand and returns its id (the caller activates it)
		void OpenChooser() { chooserRequested = true; }   // the chip's popup opens on the next DrawChip
		bool Known(const std::string& id) const;
		void SetOnSwitch(std::function<void(const WorkSession&)> callback) { onSwitch = std::move(callback); }
		static Rgba Colour(int index);
		// The session each chat was started in, kept in UserData/sessions.json ("chats"). Chats from before have none:
		// they list under Global, and their links open in the active session.
		static void RememberChat(const std::string& conversationId, const std::string& sessionId);
		static std::string ChatSession(const std::string& conversationId);   // "" when none was kept
		static std::map<std::string, std::string> ChatSessions();             // every chat kept, chat id -> session id
		// The header chip: a dot in the session's colour, its name and a list to switch from.
		void DrawChip(const RedSquirrelTheme& theme);

	private:
		UiCall uiCall;   // buttons run the registered actions through it
		std::vector<WorkSession> sessions;
		std::vector<std::string> manual;   // names of the sessions made by hand, kept in UserData/sessions.json
		bool manualLoaded = false;
		bool chooserRequested = false;
		std::string activeId = "global";
		std::function<void(const WorkSession&)> onSwitch;
	};
}

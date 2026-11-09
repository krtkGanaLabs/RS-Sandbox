#pragma once

#include <string>

namespace redsquirrel
{
	// Whether RedSquirrel may use models. Offline: nothing leaves the PC and no model runs, not even a local one.
	enum class ModelMode
	{
		Offline,
		Connected
	};

	// What the UI offers, decided in one place from the model mode, so no panel decides it for itself.
	// Offline shows only the work that needs no model: reading code, diagrams and flowcharts, the review of a
	// branch, memory, and handing a question to an agent (copied, never sent). Everything that talks to a
	// model (the chat, flows, run traces, model settings, "Ask about" buttons) is hidden, not greyed out.
	class RedSquirrelCapabilities
	{
	public:
		static ModelMode Mode();
		static void Load();                   // reads the saved mode (setting model_mode); offline when unset
		static void SetMode(ModelMode mode);  // saves it; the session rebuilds its models from it

		static bool ChatPanel();       // the chat panel and Chats section: always; offline it answers with meaning search
		static bool Chat();            // the chat panel, the Chats section, "Ask about" buttons, run traces
		static bool Flows();           // the flow editor: always; offline it runs the flows that need no model
		static bool ModelFlows();      // list the flows that need a model: always when connected, offline when shown
		static bool ModelSettings();   // Settings: Models, Keys, Local model
		static bool Handoff();         // "Copy for agent": a question with its context, to paste into any agent

		static const char* Name(ModelMode mode);

		// The other app settings the UI keeps (ask_at_start, git_auto_fetch, review_on_switch, brief_asks_page):
		// read with their default, written through RSCore's checked list. UI thread.
		static std::string Setting(const std::string& key);
		static void SetSetting(const std::string& key, const std::string& value);
	};
}

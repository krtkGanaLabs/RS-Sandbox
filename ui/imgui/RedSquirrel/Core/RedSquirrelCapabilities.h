#pragma once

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
	// branch, memory, and handing a question to M365 Copilot (copied, never sent). Everything that talks to a
	// model (the chat, flows, run traces, model settings, "Ask about" buttons) is hidden, not greyed out.
	class RedSquirrelCapabilities
	{
	public:
		static ModelMode Mode();
		static void Load();                   // reads the saved mode (setting model_mode); offline when unset
		static void SetMode(ModelMode mode);  // saves it; the session rebuilds its models from it

		static bool Chat();            // the chat panel, the Chats section, "Ask about" buttons, run traces
		static bool Flows();           // the flow editor and its buttons
		static bool ModelSettings();   // Settings: Models, Keys, Local model
		static bool Handoff();         // "Copy for Copilot": a question with its context, to paste into M365 Copilot

		static const char* Name(ModelMode mode);
	};
}

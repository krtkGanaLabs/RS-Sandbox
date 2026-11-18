#pragma once

#include <string>

// Build switches for what needs a model or a remote provider. A placeholder for now: the real build flags come later
// and replace these two lines only (-DREDSQUIRREL_BUILD_MODELS=0 / -DREDSQUIRREL_BUILD_REMOTE=0).
#ifndef REDSQUIRREL_BUILD_MODELS
#define REDSQUIRREL_BUILD_MODELS 1
#endif
#ifndef REDSQUIRREL_BUILD_REMOTE
#define REDSQUIRREL_BUILD_REMOTE 1
#endif

namespace redsquirrel
{
	constexpr bool kBuildModels = (REDSQUIRREL_BUILD_MODELS != 0);   // a model can run in this build (local or remote)
	constexpr bool kBuildRemote = (REDSQUIRREL_BUILD_REMOTE != 0);   // a remote provider may be contacted in this build

	// Whether RedSquirrel may use models. Offline: nothing leaves the PC and no model runs, not even a local one.
	enum class ModelMode
	{
		Offline,
		Connected
	};

	// Everything that needs a model or a remote provider. The UI shows each of them; when the table says no, it greys
	// the control with the reason and never runs the action.
	enum class Feature
	{
		Chat,              // the model chat: Build, Auto, "Ask about" buttons, run traces
		ModelChains,       // running a chain that has a model step (a dry run needs no model)
		ModelSettings,     // Settings: Models, Local model (the pages stay listed, greyed)
		AskModelSlot,      // Ask's model picker: local model, default model, providers
		ReviewWithModel,   // the review's "with model" options (the Offline/Connected choice)
		AgentModelJobs,    // agent jobs that need a model to run
		PrDraftModel,      // the model-written pull request description
		RemoteProviders    // remote providers and keys (Settings keeps this panel hidden while offline)
	};

	struct FeatureState
	{
		bool allowed = false;
		const char* reason = "";   // empty when allowed; else the short words for the tooltip or line
	};

	constexpr const char* kReasonPhaseOne = "Off in Phase 1: waits for IT approval";
	constexpr const char* kReasonNotInBuild = "Not in this build";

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

		// The one table: {allowed, reason} per feature, from the mode and the build switches.
		static FeatureState Check(Feature feature);

		static bool ChatPanel();       // the chat panel and Chats section: always; offline it answers with meaning search
		static bool Chat();            // the chat panel, the Chats section, "Ask about" buttons, run traces
		static bool Flows();           // the flow editor: always; offline it runs the flows that need no model
		static bool ModelFlows();      // list the flows that need a model: always when connected, offline when shown
		static bool ModelSettings();   // Settings: Models, Keys, Local model
		static bool Handoff();         // "Copy to agent": a question with its context, to paste into any agent

		static const char* Name(ModelMode mode);

		// The other app settings the UI keeps (ask_at_start, git_auto_fetch, review_on_switch, brief_asks_page):
		// read with their default, written through RSCore's checked list. UI thread.
		static std::string Setting(const std::string& key);
		static void SetSetting(const std::string& key, const std::string& value);
	};
}

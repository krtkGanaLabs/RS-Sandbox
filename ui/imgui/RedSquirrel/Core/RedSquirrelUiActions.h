#pragma once

#include <atomic>
#include <condition_variable>
#include <deque>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

#include "RedSquirrelCommandRegistry.h"

namespace redsquirrel
{
	// What an action does to the app. Read and navigate only look and move; change writes a file or a setting; approve
	// decides for a person (a person only).
	enum class UiActionClass { Read, Navigate, Change, Approve };
	const char* UiActionClassName(UiActionClass kind);

	struct UiActionArgument
	{
		std::string name;
		std::string type;                  // text, choice, int, flag
		bool required = false;
		std::vector<std::string> choices;  // for choice
	};

	struct UiActionResult
	{
		bool ok = true;
		std::string text;
		static UiActionResult Done(std::string text) { return { true, std::move(text) }; }
		static UiActionResult Failed(std::string text) { return { false, std::move(text) }; }
	};

	// True only while a --script run drives the app (main sets it). The test-only actions and fixtures check it, in every build.
	bool ScriptRunActive();
	void SetScriptRunActive(bool running);

	// Who asks: a person (button, script) or a tool call. An AI caller changes nothing without an approval in the run.
	struct UiCaller
	{
		bool person = false;
		bool approved = false;
	};

	struct UiAction
	{
		std::string id;            // "pr.run_checks"
		std::string title;
		std::string description;   // one line
		std::vector<UiActionArgument> arguments;
		UiActionClass kind = UiActionClass::Navigate;
		std::function<bool()> enabled;                              // empty: always
		std::function<UiActionResult(const Json& arguments)> run;   // UI thread
	};

	// Every important button as a tool, by a stable id. The registry lives on the UI thread; a tool call from another
	// thread is queued and run at the next frame (Pump), and its result comes back when done (10 s at most). Works the
	// same standalone and hosted: it needs no test engine. No action takes or returns a key or a token.
	class UiActionHub
	{
	public:
		UiActionHub();   // registers ui.list (the enabled actions)
		void Register(UiAction action);   // an id that is taken replaces the old action; arguments named like a secret are refused
		std::vector<std::string> Ids() const;
		const UiAction* Find(const std::string& id) const;
		struct Info
		{
			std::string id, title, description, kind;
			std::vector<UiActionArgument> arguments;
			bool enabled = true;
		};
		std::vector<Info> List(bool enabledOnly) const;   // UI thread (runs the enabled predicates)

		// The rule for change and approve; empty when the caller may run the action.
		static std::string Refusal(const UiAction& action, const UiCaller& caller);
		// UI thread: checks the arguments and the rule, then runs.
		UiActionResult RunNow(const std::string& id, const Json& arguments, const UiCaller& caller);

		void SetStateProvider(std::function<Json()> provider) { stateProvider = std::move(provider); }
		std::string StateText(std::size_t limit = 4096);   // UI thread: the compact JSON of what is on screen, with the enabled action ids; 4 KB at most

		// The window calls these: Attach once it pumps every frame.
		void Attach() { attached = true; }
		bool Attached() const { return attached.load(); }
		void Pump();   // once per frame, UI thread

		// Any thread. Not attached (the CLI has no UI): says it needs the app.
		UiActionResult Call(const std::string& id, const Json& arguments, const UiCaller& caller, int timeoutMs = 10000);
		UiActionResult CallState(int timeoutMs = 10000);
		// Polls the state until it holds the text, or the time is up.
		UiActionResult WaitFor(const std::string& text, int seconds);

	private:
		struct Job
		{
			std::function<UiActionResult()> work;
			std::mutex mutex;
			std::condition_variable done;
			bool finished = false;
			std::atomic<bool> abandoned{ false };
			UiActionResult result;
		};
		UiActionResult Submit(std::function<UiActionResult()> work, int timeoutMs);

		std::vector<UiAction> actions;
		std::function<Json()> stateProvider;
		std::atomic<bool> attached{ false };
		std::mutex queueMutex;
		std::deque<std::shared_ptr<Job>> queue;
	};

	// ui_actions, ui_state and ui_wait_for (Navigate), ui_do (Navigate: read and navigate actions only) and
	// ui_do_approved (Approve: a person; the change and approve actions).
	void AddUiActionCommands(CommandRegistry& registry, std::shared_ptr<UiActionHub> hub);
	const std::vector<std::string>& UiActionCommandNames();   // what an agent may be given: not ui_do_approved
}

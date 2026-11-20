#include "RedSquirrelUiActions.h"
#include "RedSquirrelLog.h"
#include "RedSquirrelThreads.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <thread>

namespace redsquirrel
{
	namespace
	{
		constexpr std::size_t kQueueLimit = 32;

		bool LooksLikeSecret(const std::string& name)
		{
			std::string lower = name;
			std::transform(lower.begin(), lower.end(), lower.begin(), [](unsigned char letter) { return static_cast<char>(std::tolower(letter)); });
			for (const char* word : { "key", "token", "secret", "password" })
				if (lower.find(word) != std::string::npos)
					return true;
			return false;
		}

		Json InfoJson(const UiActionHub::Info& info)
		{
			Json entry = { { "id", info.id }, { "title", info.title }, { "description", info.description }, { "class", info.kind } };
			Json arguments = Json::array();
			for (const UiActionArgument& argument : info.arguments)
			{
				Json item = { { "name", argument.name }, { "type", argument.type }, { "required", argument.required } };
				if (!argument.choices.empty())
					item["choices"] = argument.choices;
				arguments.push_back(item);
			}
			entry["args"] = arguments;
			return entry;
		}
	}

	const char* UiActionClassName(UiActionClass kind)
	{
		switch (kind)
		{
		case UiActionClass::Read: return "read";
		case UiActionClass::Navigate: return "navigate";
		case UiActionClass::Change: return "change";
		default: return "approve";
		}
	}

	UiActionHub::UiActionHub()
	{
		Register({ "ui.list", "List actions", "Lists the actions that can run now, with what each takes.", {}, UiActionClass::Read, {},
			[this](const Json&)
			{
				Json listed = Json::array();
				for (const Info& info : List(true))
					listed.push_back(InfoJson(info));
				return UiActionResult::Done(listed.dump(-1, ' ', false, Json::error_handler_t::replace));
			} });
	}

	void UiActionHub::Register(UiAction action)
	{
		for (const UiActionArgument& argument : action.arguments)
			if (LooksLikeSecret(argument.name))
				return;   // no action takes a key or a token
		const auto old = std::find_if(actions.begin(), actions.end(), [&action](const UiAction& other) { return (other.id == action.id); });
		if (old != actions.end())
			*old = std::move(action);
		else
			actions.push_back(std::move(action));
	}

	std::vector<std::string> UiActionHub::Ids() const
	{
		std::vector<std::string> ids;
		for (const UiAction& action : actions)
			ids.push_back(action.id);
		return ids;
	}

	const UiAction* UiActionHub::Find(const std::string& id) const
	{
		const auto found = std::find_if(actions.begin(), actions.end(), [&id](const UiAction& action) { return (action.id == id); });
		return (found != actions.end() ? &*found : nullptr);
	}

	std::vector<UiActionHub::Info> UiActionHub::List(bool enabledOnly) const
	{
		std::vector<Info> listed;
		for (const UiAction& action : actions)
		{
			const bool enabled = !action.enabled || action.enabled();
			if (enabledOnly && !enabled)
				continue;
			listed.push_back({ action.id, action.title, action.description, UiActionClassName(action.kind), action.arguments, enabled });
		}
		return listed;
	}

	std::string UiActionHub::Refusal(const UiAction& action, const UiCaller& caller)
	{
		if (action.kind == UiActionClass::Approve && !caller.person)
			return action.id + " decides for a person: only a person runs it";
		if (action.kind == UiActionClass::Change && !caller.person && !caller.approved)
			return action.id + " changes something: it needs a person or an approval in the run";
		return {};
	}

	namespace
	{
		std::atomic<bool> scriptRunActive{ false };
	}

	bool ScriptRunActive()
	{
		return scriptRunActive.load();
	}

	void SetScriptRunActive(bool running)
	{
		scriptRunActive = running;
	}

	UiActionResult UiActionHub::RunNow(const std::string& id, const Json& arguments, const UiCaller& caller)
	{
		const UiAction* action = Find(id);
		if (action == nullptr || !action->run)
			return UiActionResult::Failed("There is no action called " + id);
		if (const std::string reason = Refusal(*action, caller); !reason.empty())
			return UiActionResult::Failed(reason);
		if (action->enabled && !action->enabled())
		{
			Log(LogLevel::Warning, "UI action " + id + " refused: not available right now (test-only actions run only during a script)");
			return UiActionResult::Failed(id + " is not available on this screen right now");
		}
		Json checked = arguments.is_object() ? arguments : Json::object();
		for (const UiActionArgument& argument : action->arguments)
		{
			if (!checked.contains(argument.name) || (checked[argument.name].is_string() && checked[argument.name].get<std::string>().empty()))
			{
				if (argument.required)
					return UiActionResult::Failed(id + " needs " + argument.name);
				continue;
			}
			if (argument.type == "choice" && !argument.choices.empty())
			{
				const std::string value = checked[argument.name].is_string() ? checked[argument.name].get<std::string>() : checked[argument.name].dump();
				if (std::find(argument.choices.begin(), argument.choices.end(), value) == argument.choices.end())
					return UiActionResult::Failed(argument.name + " must be one of: " + [&argument] { std::string all; for (const std::string& choice : argument.choices) all += (all.empty() ? "" : ", ") + choice; return all; }());
			}
			if (argument.type == "int" && checked[argument.name].is_string())
			{
				try { checked[argument.name] = std::stoi(checked[argument.name].get<std::string>()); }
				catch (...) { return UiActionResult::Failed(argument.name + " must be a number"); }
			}
		}
		const ScopedUiArea actionArea(action->id.c_str());   // thread-check lines name the action that asked for the IO
		try
		{
			return action->run(checked);
		}
		catch (const std::exception& problem)
		{
			return UiActionResult::Failed(id + " failed: " + problem.what());
		}
	}

	std::string UiActionHub::StateText(std::size_t limit)
	{
		Json state = stateProvider ? stateProvider() : Json::object();
		Json ids = Json::array();
		for (const Info& info : List(true))
			ids.push_back(info.id);
		state["actions"] = ids;
		std::string text = state.dump(-1, ' ', false, Json::error_handler_t::replace);
		while (text.size() > limit && !ids.empty())   // the ids go first: the rest is short
		{
			ids.erase(ids.size() - 1);
			state["actions"] = ids;
			state["actions_cut"] = true;
			text = state.dump(-1, ' ', false, Json::error_handler_t::replace);
		}
		return (text.size() > limit ? text.substr(0, limit) : text);
	}

	void UiActionHub::Pump()
	{
		std::deque<std::shared_ptr<Job>> taken;
		{
			const std::scoped_lock lock(queueMutex);
			taken.swap(queue);
		}
		for (const std::shared_ptr<Job>& job : taken)
		{
			if (job->abandoned)
				continue;
			UiActionResult result = job->work();
			{
				const std::scoped_lock lock(job->mutex);
				job->result = std::move(result);
				job->finished = true;
			}
			job->done.notify_all();
		}
	}

	UiActionResult UiActionHub::Submit(std::function<UiActionResult()> work, int timeoutMs)
	{
		if (!attached)
			return UiActionResult::Failed("This needs the app: the window is not running here");
		auto job = std::make_shared<Job>();
		job->work = std::move(work);
		{
			const std::scoped_lock lock(queueMutex);
			if (queue.size() >= kQueueLimit)
				return UiActionResult::Failed("The window has too many requests waiting");
			queue.push_back(job);
		}
		std::unique_lock lock(job->mutex);
		if (!job->done.wait_for(lock, std::chrono::milliseconds(timeoutMs), [&job] { return job->finished; }))
		{
			job->abandoned = true;
			return UiActionResult::Failed("The window did not answer in time");
		}
		return job->result;
	}

	UiActionResult UiActionHub::Call(const std::string& id, const Json& arguments, const UiCaller& caller, int timeoutMs)
	{
		return Submit([this, id, arguments, caller] { return RunNow(id, arguments, caller); }, timeoutMs);
	}

	UiActionResult UiActionHub::CallState(int timeoutMs)
	{
		return Submit([this] { return UiActionResult::Done(StateText()); }, timeoutMs);
	}

	UiActionResult UiActionHub::WaitFor(const std::string& text, int seconds)
	{
		const auto until = std::chrono::steady_clock::now() + std::chrono::seconds((std::clamp)(seconds, 1, 30));
		UiActionResult last;
		do
		{
			last = CallState();
			if (!last.ok || last.text.find(text) != std::string::npos)
				return last;
			std::this_thread::sleep_for(std::chrono::milliseconds(150));
		} while (std::chrono::steady_clock::now() < until);
		return UiActionResult::Failed("Not on screen after " + std::to_string(seconds) + " s: " + text + "\n" + last.text);
	}

	const std::vector<std::string>& UiActionCommandNames()
	{
		static const std::vector<std::string> names = { "ui_actions", "ui_do", "ui_state", "ui_wait_for" };
		return names;
	}

	void AddUiActionCommands(CommandRegistry& registry, std::shared_ptr<UiActionHub> hub)
	{
		const auto runAction = [hub](const Json& arguments, UiCaller caller)
		{
			Json actionArguments = Json::object();
			if (arguments.contains("args") && !arguments["args"].get<std::string>().empty())
			{
				actionArguments = Json::parse(arguments["args"].get<std::string>(), nullptr, false);
				if (!actionArguments.is_object())
					return CommandResult::Failed("args must be a JSON object, e.g. {\"branch\":\"story/1128\"}");
			}
			const UiActionResult done = hub->Call(arguments["id"].get<std::string>(), actionArguments, caller);
			CommandResult result;
			result.text = done.text;
			if (!done.ok)
				result.error = done.text;
			return result;
		};
		const std::vector<CommandParameter> doParameters = {
			{ "id", ParameterKind::Text, "The action id from ui_actions, e.g. pr.run_checks", true, {}, {}, {}, {} },
			{ "args", ParameterKind::Text, "The action's arguments as a JSON object", false, "", {}, {}, {} } };

		registry.Add({ "ui", "ui_actions", "List the actions of the app that can be run now, by id, with what each does and takes.", {},
			CommandTier::Navigate, [hub](const Json&)
			{
				if (!hub->Attached())
					return CommandResult::Failed("This needs the app: the window is not running here");
				const UiActionResult state = hub->Call("ui.list", Json::object(), { true, true });
				CommandResult result;
				result.text = state.text;
				if (!state.ok)
					result.error = state.text;
				return result;
			} });
		registry.Add({ "ui", "ui_do", "Run a read or navigate action of the app by id (show a place, open a page, run a check). Actions that change "
			"something need a person's approval.", doParameters, CommandTier::Navigate,
			[runAction](const Json& arguments) { return runAction(arguments, { false, false }); } });
		registry.Add({ "ui", "ui_do_approved", "Run any action of the app by id, after a person approved it in this run.", doParameters, CommandTier::Approve,
			[runAction](const Json& arguments) { return runAction(arguments, { true, true }); } });
		registry.Add({ "ui", "ui_state", "Say what is on screen now: the place, the session, the open tabs, counts and the enabled action ids.", {},
			CommandTier::Navigate, [hub](const Json&)
			{
				const UiActionResult state = hub->CallState();
				CommandResult result;
				result.text = state.text;
				if (!state.ok)
					result.error = state.text;
				return result;
			} });
		registry.Add({ "ui", "ui_wait_for", "Wait until the screen state holds a text (a place, a tab, an action id), at most the given seconds.",
			{ { "text", ParameterKind::Text, "Text of ui_state to wait for", true, {}, {}, {}, {} },
			  { "seconds", ParameterKind::Integer, "How long to wait", false, 5, {}, 1.0, 30.0 } },
			CommandTier::Navigate, [hub](const Json& arguments)
			{
				const UiActionResult state = hub->WaitFor(arguments["text"].get<std::string>(), arguments["seconds"].get<int>());
				CommandResult result;
				result.text = state.text;
				if (!state.ok)
					result.error = state.text;
				return result;
			} });
	}
}

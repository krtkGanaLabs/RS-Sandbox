#include <utility>
#include "RedSquirrelCommandRegistry.h"

#include <algorithm>
#include <chrono>
#include <exception>

namespace redsquirrel
{
	namespace
	{
		constexpr std::size_t kLoggedArgumentCharacters = 300;
		constexpr std::size_t kFullLogCharacters = 20000;   // the Full level, per field
	}

	CommandRegistry::CommandRegistry(CommandScope scope, std::shared_ptr<ActivityLog> log)
		: scope(std::move(scope)), log(std::move(log))
	{
	}

	void CommandRegistry::Add(Command command)
	{
		const std::string name = command.name;
		commands[name] = std::move(command);
	}

	const Command* CommandRegistry::Find(const std::string& name) const
	{
		const auto found = commands.find(name);
		return found != commands.end() ? &found->second : nullptr;
	}

	std::vector<const Command*> CommandRegistry::List(const std::string& area) const
	{
		std::vector<const Command*> listed;
		for (const auto& [name, command] : commands)
			if (area.empty() || command.area == area)
				listed.push_back(&command);
		std::stable_sort(listed.begin(), listed.end(), [](const Command* left, const Command* right) { return left->area < right->area; });
		return listed;
	}

	namespace
	{
		thread_local const CommandCaller* currentCaller = nullptr;

		// Sets the caller of the running command for this thread and restores the one before it, also when something is thrown.
		class CallerScope
		{
		public:
			explicit CallerScope(const CommandCaller& caller) : outer(std::exchange(currentCaller, &caller)) {}
			~CallerScope() { currentCaller = outer; }
			CallerScope(const CallerScope&) = delete;
			CallerScope& operator=(const CallerScope&) = delete;

		private:
			const CommandCaller* outer;
		};
	}

	const CommandCaller* CurrentCaller() { return currentCaller; }

	CommandResult CommandRegistry::Run(const std::string& name, const Json& arguments, const CommandCaller& caller) const
	{
		const auto started = std::chrono::steady_clock::now();
		const Command* command = Find(name);
		CommandResult result;
		Json checked;
		if (command == nullptr || !command->run)
			result = CommandResult::Failed("There is no command called " + name);
		else if (command->tier > caller.maxTier)
			result = CommandResult::Failed(name + " needs '" + std::string(CommandTierName(command->tier)) + "' rights, which " + caller.client + " does not have");
		else if (const std::string problem = CheckArguments(*command, arguments, checked); !problem.empty())
			result = CommandResult::Failed(problem);
		else
		{
			const CallerScope scope(caller);   // puts the previous caller back on every way out
			try
			{
				result = command->run(checked);
			}
			catch (const std::exception& problem)
			{
				result = CommandResult::Failed(name + " failed: " + problem.what());
			}
			catch (...)
			{
				result = CommandResult::Failed(name + " failed");
			}
		}

		if (log)
		{
			ActivityEntry entry;
			entry.client = caller.client;
			entry.repositoryId = scope.repositoryId;
			entry.commit = ReadGitHead(scope.root);
			entry.conversationId = caller.conversationId;
			entry.runId = caller.runId;
			entry.action = name;
			entry.tier = command != nullptr ? CommandTierName(command->tier) : "";
			const bool full = log->Detail() == ActivityDetail::Full;
			entry.arguments = LimitText(arguments.dump(), full ? kFullLogCharacters : kLoggedArgumentCharacters);
			if (full)
				entry.result = LimitText(result.text, kFullLogCharacters);
			entry.outcome = result.error.empty() ? "ok" : result.error;
			entry.durationMs = static_cast<int>(std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - started).count());
			log->Write(std::move(entry));
		}
		return result;
	}

	CommandTier DefaultMaxTier(const std::string& client)
	{
		return client == "ui" ? CommandTier::Approve : CommandTier::Change;
	}

	void AddCommandTools(ToolRegistry& tools, const CommandRegistry& commands, const std::vector<std::string>& names, CommandCaller caller)
	{
		for (const std::string& name : names)
		{
			const Command* command = commands.Find(name);
			if (command == nullptr)
				continue;
			tools.Add({ { command->name, command->summary, ParameterSchema(command->parameters) },
				[&commands, name, caller](const Json& arguments) -> ToolResult
				{
					const CommandResult result = commands.Run(name, arguments, caller);
					return result.error.empty() ? ToolResult{ result.text, false } : ToolResult{ result.error, true };
				},
				command->tier != CommandTier::Navigate });
		}
	}
}

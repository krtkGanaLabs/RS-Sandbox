#include "RedSquirrelAdoCommands.h"

#include "RedSquirrelAdoStore.h"
#include "RedSquirrelGitWorkspace.h"

namespace redsquirrel
{
	namespace
	{
		using namespace ado;

		const char* const noCopy = "No Azure DevOps copy yet: the app syncs it (Settings: ado_sync), then every command here reads it.";

		std::string Header(const AdoSnapshot& snapshot)
		{
			std::string header = "Azure DevOps copy from " + AgeText(snapshot.fetchedAt, NowSeconds());
			if (!snapshot.error.empty())
				header += " (last pass stopped: " + snapshot.error + ")";
			return (header + "\n\n");
		}

		CommandParameter Integer(const char* name, const char* description)
		{
			return { name, ParameterKind::Integer, description, false, 0, {}, 0.0, {} };
		}
	}

	const std::vector<std::string>& AdoCommandNames()
	{
		static const std::vector<std::string> names = { "ado_status", "ado_pr", "ado_item", "ado_board" };
		return names;
	}

	void AddAdoCommands(CommandRegistry& registry, const AdoSources& sources)
	{
		auto store = std::make_shared<AdoStore>(sources.database);
		const auto load = [store, sources] { return store->Load(sources.repositoryId); };

		registry.Add({ "ado", "ado_status", "Say when the Azure DevOps copy was made, who was signed in, and why the last pass stopped.", {},
			CommandTier::Navigate, [load](const Json&)
			{
				const std::optional<AdoSnapshot> snapshot = load();
				if (!snapshot)
					return CommandResult{ noCopy, Json::object(), {} };
				CommandResult result;
				result.text = Header(*snapshot) + std::to_string(snapshot->pullRequests.size()) + " active pull requests, " +
					std::to_string(snapshot->workItems.size()) + " work items" + (snapshot->signedInAs.empty() ? "" : ", read as " + snapshot->signedInAs) +
					(snapshot->boardError.empty() ? "" : "\n" + snapshot->boardError);
				result.data = { { "fetchedAt", snapshot->fetchedAt }, { "triedAt", snapshot->triedAt }, { "error", snapshot->error },
					{ "signedInAs", snapshot->signedInAs }, { "pullRequests", snapshot->pullRequests.size() }, { "workItems", snapshot->workItems.size() } };
				return result;
			} });

		registry.Add({ "ado", "ado_pr", "Show a pull request from the Azure DevOps copy: the merge checklist, its stories and the comment threads.",
			{ Integer("id", "The pull request's number; 0 looks it up by branch"),
			  { "branch", ParameterKind::Text, "The source branch; empty is the checked-out one", false, "", {}, {}, {} } },
			CommandTier::Navigate, [load, sources](const Json& arguments)
			{
				const std::optional<AdoSnapshot> snapshot = load();
				if (!snapshot)
					return CommandResult::Failed(noCopy);
				const int id = arguments["id"].get<int>();
				std::string branch = arguments["branch"].get<std::string>();
				if (id == 0 && branch.empty())
					branch = GitWorkspace(sources.root).CurrentBranch();
				const MergeView* view = id != 0 ? snapshot->FindPullRequest(id) : snapshot->ForBranch(branch);
				if (view == nullptr)
					return CommandResult::Failed(id != 0 ? "No active pull request " + std::to_string(id) + " in the copy"
					                                     : "No active pull request from " + branch + " in the copy");
				CommandResult result;
				result.text = Header(*snapshot) + MergeViewToMarkdown(*view);
				result.data = Json::parse(MergeViewToJson(*view));
				return result;
			} });

		registry.Add({ "ado", "ado_item", "Show one work item from the Azure DevOps copy: description, acceptance criteria and its pull requests.",
			{ { "id", ParameterKind::Integer, "The work item's number", true, {}, {}, 1.0, {} } },
			CommandTier::Navigate, [load](const Json& arguments)
			{
				const std::optional<AdoSnapshot> snapshot = load();
				if (!snapshot)
					return CommandResult::Failed(noCopy);
				const int id = arguments["id"].get<int>();
				const WorkItem* workItem = snapshot->FindWorkItem(id);
				if (workItem == nullptr)
					return CommandResult::Failed("Work item " + std::to_string(id) + " is not in the copy (only the board's and the pull requests' are kept)");
				CommandResult result;
				result.text = Header(*snapshot) + WorkItemToMarkdown(*workItem);
				result.data = { { "id", workItem->id }, { "title", workItem->title }, { "state", workItem->state }, { "assignedTo", workItem->assignedTo },
					{ "column", workItem->boardColumn }, { "pullRequests", workItem->pullRequests } };
				return result;
			} });

		registry.Add({ "ado", "ado_board", "Show the team's board from the Azure DevOps copy, column by column.",
			{ { "mine", ParameterKind::Toggle, "Only the signed-in person's stories", false, false, {}, {}, {} } },
			CommandTier::Navigate, [load](const Json& arguments)
			{
				const std::optional<AdoSnapshot> snapshot = load();
				if (!snapshot)
					return CommandResult::Failed(noCopy);
				CommandResult result;
				result.text = Header(*snapshot) + BoardToMarkdown(*snapshot, arguments["mine"].get<bool>());
				result.data = { { "columns", snapshot->boardColumns }, { "team", snapshot->team } };
				return result;
			} });
	}
}

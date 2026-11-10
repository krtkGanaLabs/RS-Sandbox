#include "RedSquirrelStoryCommands.h"

#include "RedSquirrelAdoStore.h"
#include "RedSquirrelGitStatus.h"
#include "RedSquirrelGitWorkspace.h"
#include "RedSquirrelReview.h"
#include "RedSquirrelStoryCheck.h"

namespace redsquirrel
{
	namespace
	{
		struct BranchStory
		{
			std::string branch;
			std::string base;
			std::optional<ado::AdoSnapshot> snapshot;
			const ado::WorkItem* story = nullptr;
			std::string storyNote;   // where the story came from, or why there is none
		};

		// The branch, its base and its story, from the arguments, the checkout and the Azure DevOps copy.
		std::string Resolve(const StorySources& sources, const Json& arguments, BranchStory& found)
		{
			found.branch = arguments["branch"].get<std::string>();
			if (found.branch.empty())
				found.branch = GitWorkspace(sources.root).CurrentBranch();
			found.snapshot = ado::AdoStore(sources.database).Load(sources.repositoryId);
			const ado::MergeView* pullRequest = found.snapshot ? found.snapshot->ForBranch(found.branch) : nullptr;
			found.base = arguments["base"].get<std::string>();
			if (found.base.empty())
				found.base = pullRequest != nullptr ? pullRequest->pullRequest.targetBranch : GitStatus(sources.root).Read().base;
			if (found.branch.empty() || found.base.empty())
				return "No branch or base: give branch and base";
			if (!IsSafeRef(found.branch) || !IsSafeRef(found.base))
				return ("Not a branch or commit name: " + (IsSafeRef(found.branch) ? found.base : found.branch));

			const int asked = arguments["story"].get<int>();
			const int fromBranch = StoryFromBranch(found.branch);
			if (!found.snapshot)
			{
				found.storyNote = "no Azure DevOps copy yet";
				return {};
			}
			if (asked != 0)
			{
				found.story = found.snapshot->FindWorkItem(asked);
				found.storyNote = found.story ? "asked for" : "story " + std::to_string(asked) + " is not in the Azure DevOps copy";
			}
			else if (pullRequest != nullptr && !pullRequest->workItems.empty())
			{
				found.story = found.snapshot->FindWorkItem(pullRequest->workItems.front().id);
				found.storyNote = "linked to pull request " + std::to_string(pullRequest->pullRequest.id);
			}
			else if (fromBranch != 0)
			{
				found.story = found.snapshot->FindWorkItem(fromBranch);
				found.storyNote = found.story ? "from the branch name" : "story " + std::to_string(fromBranch) + " is not in the Azure DevOps copy";
			}
			else
				found.storyNote = "no pull request links a story and the branch names no number";
			return {};
		}

		std::function<bool(const std::string&)> KnownSymbol(Database& database, const std::string& repositoryId)
		{
			return [&database, repositoryId](const std::string& name)
			{
				Statement row = database.ForThisThread().Prepare("SELECT 1 FROM symbols WHERE repo_id = ? AND (name = ? OR qualified_name = ?) LIMIT 1");
				row.Bind(1, repositoryId).Bind(2, name).Bind(3, name);
				return row.Step();
			};
		}

		std::vector<CommandParameter> Parameters()
		{
			return { { "branch", ParameterKind::Text, "The branch; empty is the checked-out one", false, "", {}, {}, {} },
				{ "base", ParameterKind::Text, "What it is compared with; empty is the pull request's target, else main or master", false, "", {}, {}, {} },
				{ "story", ParameterKind::Integer, "A work item number; 0 finds it from the pull request or the branch name", false, 0, {}, 0.0, {} } };
		}
	}

	const std::vector<std::string>& StoryCommandNames()
	{
		static const std::vector<std::string> names = { "story_check", "pr_draft" };
		return names;
	}

	void AddStoryCommands(CommandRegistry& registry, const StorySources& sources)
	{
		registry.Add({ "review", "story_check",
			"Check a branch against its story without a model: each acceptance criterion and scope bullet as seen, partly, not seen or "
			"a person's call, with the changed symbols, files and tests that match it.",
			Parameters(), CommandTier::Navigate, [sources](const Json& arguments)
			{
				BranchStory found;
				if (const std::string problem = Resolve(sources, arguments, found); !problem.empty())
					return CommandResult::Failed(problem);
				if (found.story == nullptr)
					return CommandResult::Failed("No story for " + found.branch + ": " + found.storyNote);
				ChangeSetOptions options;
				options.minConfidence = sources.minConfidence;
				const ChangeSet changeSet = BuildChangeSet(sources.database, sources.repositoryId, sources.root, found.base, found.branch, options);
				if (!changeSet.error.empty())
					return CommandResult::Failed(changeSet.error);
				const StoryCheck check = CheckStory(*found.story, changeSet, KnownSymbol(sources.database, sources.repositoryId));
				CommandResult result;
				result.text = found.branch + " against " + found.base + " · story " + found.storyNote + "\n\n" + StoryCheckToMarkdown(check);
				result.data = StoryCheckData(check, found.branch, found.base);
				return result;
			} });

		registry.Add({ "review", "pr_draft",
			"Draft a pull request title and description from a branch's change and its story: plain and short, the story's goal, what changed, "
			"the tests, the work item. No model; facts are included for one to reword.",
			Parameters(), CommandTier::Navigate, [sources](const Json& arguments)
			{
				BranchStory found;
				if (const std::string problem = Resolve(sources, arguments, found); !problem.empty())
					return CommandResult::Failed(problem);
				ChangeSetOptions options;
				options.minConfidence = sources.minConfidence;
				const ChangeSet changeSet = BuildChangeSet(sources.database, sources.repositoryId, sources.root, found.base, found.branch, options);
				if (!changeSet.error.empty())
					return CommandResult::Failed(changeSet.error);
				std::optional<StoryCheck> check;
				if (found.story != nullptr)
					check = CheckStory(*found.story, changeSet, KnownSymbol(sources.database, sources.repositoryId));
				CommandResult result;
				result.data = PullRequestDraftData(found.branch, found.story, found.storyNote, changeSet, check ? &*check : nullptr);
				result.text = result.data.value("title", std::string()) + "\n\n" + result.data.value("body", std::string());
				return result;
			} });
	}

	Json StoryCheckData(const StoryCheck& check, const std::string& branch, const std::string& base)
	{
		Json data = { { "story", check.storyId }, { "title", check.storyTitle }, { "branch", branch }, { "base", base }, { "criteria", Json::array() },
			{ "namedAndChanged", check.namedAndChanged }, { "namedNotChanged", check.namedNotChanged }, { "testsReaching", check.testsReaching } };
		for (const CriterionCheck& criterion : check.criteria)
			data["criteria"].push_back({ { "text", criterion.text }, { "from", criterion.from },
				{ "state", CriterionStateName(criterion.state) }, { "evidence", criterion.evidence } });
		return data;
	}

	Json PullRequestDraftData(const std::string& branch, const ado::WorkItem* story, const std::string& storyNote, const ChangeSet& changeSet, const StoryCheck* check)
	{
		const PullRequestDraft draft = DraftPullRequest(branch, story, changeSet, check);
		return { { "title", draft.title }, { "body", draft.body }, { "story", story ? story->id : 0 }, { "storyNote", storyNote },
			{ "facts", PullRequestFacts(branch, story, changeSet, check) }, { "instructions", pullRequestDraftInstructions } };
	}
}

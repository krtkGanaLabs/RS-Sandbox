#include "RedSquirrelReplayCommands.h"

#include <algorithm>
#include <cctype>
#include <sstream>

#include "RedSquirrelBranchReplay.h"
#include "RedSquirrelTools.h"

namespace redsquirrel
{
	namespace
	{
		constexpr std::size_t kMaxOutput = 8000;

		CommandParameter TextParameter(const char* name, const char* description, bool required, const char* value = "")
		{
			return { name, ParameterKind::Text, description, required, required ? Json() : Json(value), {}, {}, {} };
		}

		CommandParameter ChoiceParameter(const char* name, const char* description, std::vector<std::string> choices, const char* value)
		{
			return { name, ParameterKind::Choice, description, false, Json(value), std::move(choices), {}, {} };
		}

		BranchReplay Open(const std::filesystem::path& root, const std::filesystem::path& userDataFolder)
		{
			std::string problem;
			return BranchReplay(root, ReadReplaySetup(root, userDataFolder, problem));
		}

		// What a step did, as text: the outcome first, then the notes, then each command with its output.
		std::string Report(const ReplayResult& result)
		{
			std::string text = result.ok ? result.summary : (result.conflict ? result.problem + ". " + result.summary : "Stopped: " + result.problem);
			for (const std::string& note : result.notes)
				text += "\n- " + note;
			if (!result.commands.empty())
				text += "\n\n" + result.OutputText();
			return LimitText(text, kMaxOutput);
		}

		CommandResult Answer(const ReplayResult& result, bool failWhenStopped = true)
		{
			if (!result.ok && !result.conflict && failWhenStopped)
				return CommandResult::Failed(Report(result));
			CommandResult answer;
			answer.text = Report(result);
			answer.data = result.ToJson();
			return answer;
		}

		std::string Lower(std::string text)
		{
			std::transform(text.begin(), text.end(), text.begin(), [](unsigned char character) { return static_cast<char>(std::tolower(character)); });
			return text;
		}

		std::string PlanText(const std::vector<ReplayCommit>& commits, const std::string& summary)
		{
			std::ostringstream text;
			text << summary << "\n\n";
			std::string suggested;
			for (const ReplayCommit& commit : commits)
			{
				text << (commit.skip ? "skip  " : "pick  ") << commit.shortHash << "  ";
				if (commit.group > 0)
					text << "group " << commit.group << "  ";
				text << commit.subject;
				if (commit.reason != SkipReason::None)
					text << "   [" << SkipReasonText(commit.reason) << ": " << commit.because << "]";
				text << "\n";
				if (commit.skip)
					suggested += (suggested.empty() ? "" : " ") + commit.shortHash;
			}
			text << "\nSuggested to skip: " << (suggested.empty() ? "none" : suggested) << "\n";
			return text.str();
		}

		Json CommitsJson(const std::vector<ReplayCommit>& commits)
		{
			Json list = Json::array();
			for (const ReplayCommit& commit : commits)
				list.push_back({ { "hash", commit.hash }, { "short", commit.shortHash }, { "subject", commit.subject }, { "files", commit.files },
					{ "reason", SkipReasonName(commit.reason) }, { "because", commit.because }, { "skip", commit.skip }, { "group", commit.group } });
			return list;
		}

		// "suggested", "none", or the commits to skip by hash (at least 4 characters each); the problem when a hash is unknown.
		std::string ApplySkips(std::vector<ReplayCommit>& commits, const std::string& answer)
		{
			std::string words = Lower(answer);
			std::replace_if(words.begin(), words.end(), [](char character) { return character == ',' || character == ';' || character == '\n'; }, ' ');
			std::istringstream stream(words);
			std::vector<std::string> hashes;
			for (std::string word; stream >> word;)
				hashes.push_back(word);
			if (hashes.empty() || (hashes.size() == 1 && (hashes[0] == "suggested" || hashes[0] == "suggestion")))
				return std::string();
			for (ReplayCommit& commit : commits)
				commit.skip = false;
			if (hashes.size() == 1 && hashes[0] == "none")
				return std::string();
			for (const std::string& hash : hashes)
			{
				if (hash.size() < 4 || hash.find_first_not_of("0123456789abcdef") != std::string::npos)
					return "Not a commit hash: " + hash;
				const auto found = std::find_if(commits.begin(), commits.end(), [&hash](const ReplayCommit& commit) { return commit.hash.rfind(hash, 0) == 0; });
				if (found == commits.end())
					return "Not one of your commits: " + hash;
				found->skip = true;
			}
			return std::string();
		}

		std::string ConflictText(const std::vector<ConflictFile>& files)
		{
			if (files.empty())
				return "No file is in conflict.";
			std::ostringstream text;
			for (const ConflictFile& file : files)
			{
				text << "## " << file.path;
				if (!file.rule.empty())
					text << "  (the setup's rule takes " << file.rule << ")";
				text << "\n";
				if (file.deleted)
					text << "One side deleted it.\n";
				for (const ConflictHunk& hunk : file.hunks)
					text << "\nLine " << hunk.line << "\n--- master\n" << hunk.ours << "--- before\n" << hunk.base << "--- mine\n" << hunk.theirs;
				text << "\n";
			}
			return LimitText(text.str(), kMaxOutput);
		}
	}

	const std::vector<std::string>& ReplayWriteCommandNames()
	{
		static const std::vector<std::string> names = { "replay_fetch", "replay_backup", "replay_start", "replay_pick", "replay_resolve",
			"replay_apply_rules", "replay_resume", "replay_abort", "replay_run" };
		return names;
	}

	void AddReplayCommands(CommandRegistry& registry, const std::filesystem::path& root, const std::filesystem::path& userDataFolder)
	{
		registry.Add({ "git", "replay_check", "Check the repository before a branch replay: the branch checked out and a clean working tree.",
			{ TextParameter("branch", "The branch that must be checked out; empty for any but the main branch", false) }, CommandTier::Navigate,
			[root, userDataFolder](const Json& arguments)
			{
				BranchReplay replay = Open(root, userDataFolder);
				return Answer(replay.Check(arguments.value("branch", std::string())));
			} });

		registry.Add({ "git", "replay_setup", "Show the branch replay setup of this repository (main branch, names, conflict rules, build and test).", {},
			CommandTier::Navigate, [root, userDataFolder](const Json&)
			{
				std::string problem;
				const ReplaySetup setup = ReadReplaySetup(root, userDataFolder, problem);
				CommandResult result;
				result.data = ReplaySetupToJson(setup);
				result.text = (setup.source.empty() ? std::string("No setup file: the defaults.") : "From " + setup.source + ".") +
					(problem.empty() ? std::string() : " " + problem) + "\n" + result.data.dump(2);
				return result;
			} });

		registry.Add({ "git", "replay_fetch", "Fetch the remote for a branch replay; only the remote's branches move.", {}, CommandTier::Change,
			[root, userDataFolder](const Json&) { BranchReplay replay = Open(root, userDataFolder); return Answer(replay.Fetch()); } });

		registry.Add({ "git", "replay_backup", "Make the backup branch of the branch checked out and compare its hash, before a branch replay writes.",
			{ TextParameter("name", "The backup branch; empty for the setup's pattern (backup/<branch>-<date>)", false) }, CommandTier::Approve,
			[root, userDataFolder](const Json& arguments)
			{
				BranchReplay replay = Open(root, userDataFolder);
				return Answer(replay.Backup(arguments.value("name", std::string())));
			} });

		registry.Add({ "git", "replay_plan", "List the own commits to replay, oldest first, with what to skip (already in master, maybe squashed, add/revert pairs) and groups.",
			{}, CommandTier::Navigate, [root, userDataFolder](const Json&)
			{
				BranchReplay replay = Open(root, userDataFolder);
				std::vector<ReplayCommit> commits;
				const ReplayResult listed = replay.List(commits);
				if (!listed.ok)
					return CommandResult::Failed(Report(listed));
				CommandResult result;
				result.text = LimitText(PlanText(commits, listed.summary), kMaxOutput);
				result.data = { { "commits", CommitsJson(commits) }, { "result", listed.ToJson() } };
				return result;
			} });

		registry.Add({ "git", "replay_start", "Make the new branch at the remote main branch and record which commits to pick (after the backup).",
			{ TextParameter("skip", "The commits to leave out: 'suggested', 'none', or their hashes separated by spaces", false, "suggested"),
				TextParameter("branch", "The new branch; empty for the setup's pattern (<branch>-replay)", false) },
			CommandTier::Approve, [root, userDataFolder](const Json& arguments)
			{
				BranchReplay replay = Open(root, userDataFolder);
				std::vector<ReplayCommit> commits;
				const ReplayResult listed = replay.List(commits);
				if (!listed.ok)
					return CommandResult::Failed(Report(listed));
				if (const std::string problem = ApplySkips(commits, arguments.value("skip", std::string("suggested"))); !problem.empty())
					return CommandResult::Failed(problem);
				return Answer(replay.Start(commits, arguments.value("branch", std::string())));
			} });

		registry.Add({ "git", "replay_pick", "Cherry-pick the chosen commits group by group onto the new branch; stops on a conflict (not an error).", {},
			CommandTier::Approve, [root, userDataFolder](const Json&) { BranchReplay replay = Open(root, userDataFolder); return Answer(replay.PickAll()); } });

		registry.Add({ "git", "replay_conflicts", "Show the files in conflict of a branch replay, each region as master, before and mine.", {}, CommandTier::Navigate,
			[root, userDataFolder](const Json&)
			{
				const BranchReplay replay = Open(root, userDataFolder);
				CommandResult result;
				const std::vector<ConflictFile> files = replay.Conflicts();
				result.text = ConflictText(files);
				Json list = Json::array();
				for (const ConflictFile& file : files)
					list.push_back({ { "path", file.path }, { "regions", file.hunks.size() }, { "deleted", file.deleted }, { "rule", file.rule } });
				result.data = { { "files", list } };
				return result;
			} });

		registry.Add({ "git", "replay_resolve", "Resolve one conflicted file of a branch replay: keep master's side, mine, or both (master first).",
			{ TextParameter("path", "The file, relative to the repository", true), ChoiceParameter("take", "Which side", { "master", "mine", "both" }, "master") },
			CommandTier::Approve, [root, userDataFolder](const Json& arguments)
			{
				BranchReplay replay = Open(root, userDataFolder);
				const std::string path = arguments["path"].get<std::string>();
				if (path.empty() || path.front() == '-')
					return CommandResult::Failed("Not a file of the repository: " + path);
				const std::string take = arguments.value("take", std::string("master"));
				const ReplayResult resolved = replay.Resolve(path, take == "mine" ? ConflictChoice::Mine : take == "both" ? ConflictChoice::Both : ConflictChoice::Master);
				if (!resolved.ok || take == "both")
					return Answer(resolved);   // both: the person checks the order before it is marked resolved
				ReplayResult marked = replay.MarkResolved(path);
				marked.commands.insert(marked.commands.begin(), resolved.commands.begin(), resolved.commands.end());
				return Answer(marked);
			} });

		registry.Add({ "git", "replay_apply_rules", "Resolve the conflicted files the setup's conflict rules match (e.g. generated files take master).", {},
			CommandTier::Approve, [root, userDataFolder](const Json&) { BranchReplay replay = Open(root, userDataFolder); return Answer(replay.ApplyRules()); } });

		registry.Add({ "git", "replay_resume", "After resolving: continue the cherry-pick and pick the rest, or abort and put everything back.",
			{ TextParameter("choice", "continue or abort", false, "continue") }, CommandTier::Approve, [root, userDataFolder](const Json& arguments)
			{
				BranchReplay replay = Open(root, userDataFolder);
				const std::string choice = Lower(arguments.value("choice", std::string("continue")));
				if (choice.find("abort") != std::string::npos)
				{
					ReplayResult aborted = replay.Abort();
					if (aborted.ok)
						aborted.summary = "Aborted. " + aborted.summary;
					return Answer(aborted);
				}
				if (choice.find("continue") == std::string::npos && choice != "done" && choice != "yes")
					return CommandResult::Failed("Answer continue or abort");
				return Answer(replay.Continue());
			} });

		registry.Add({ "git", "replay_abort", "Abort a branch replay: the original branch checked out at its commit, the new branch deleted, the backup kept.", {},
			CommandTier::Approve, [root, userDataFolder](const Json&) { BranchReplay replay = Open(root, userDataFolder); return Answer(replay.Abort()); } });

		registry.Add({ "git", "replay_verify", "Verify a replayed branch: clean working tree, and the difference to master only in the picked commits' files.", {},
			CommandTier::Navigate, [root, userDataFolder](const Json&)
			{
				BranchReplay replay = Open(root, userDataFolder);
				return Answer(replay.Verify(), false);   // a failed check is an answer, not an error of the command
			} });

		registry.Add({ "git", "replay_run", "Run the setup's build or test command in the repository (a program and arguments, no shell).",
			{ ChoiceParameter("which", "build or test", { "build", "test" }, "build") }, CommandTier::Approve, [root, userDataFolder](const Json& arguments)
			{
				BranchReplay replay = Open(root, userDataFolder);
				return Answer(replay.RunConfigured(arguments.value("which", std::string("build")) == "test"), false);
			} });

		registry.Add({ "git", "replay_push_command", "Show the command to push the replayed branch, to copy. RedSquirrel never pushes.", {}, CommandTier::Navigate,
			[root, userDataFolder](const Json&)
			{
				const BranchReplay replay = Open(root, userDataFolder);
				CommandResult result;
				result.text = replay.PushCommand().empty() ? std::string("Nothing replayed yet, so nothing to push.") : replay.PushCommand();
				result.data = { { "command", replay.PushCommand() } };
				return result;
			} });

		registry.Add({ "git", "replay_steps", "Write the branch replay's steps as Markdown, to follow outside the app; with_setup adds this repository's setup.",
			{ { "with_setup", ParameterKind::Toggle, "Add the setup's names, rules, build and test commands and checklist", false, Json(false), {}, {}, {} },
				TextParameter("branch", "The branch to name in the commands; empty for the one checked out", false) },
			CommandTier::Navigate, [root, userDataFolder](const Json& arguments)
			{
				const BranchReplay replay = Open(root, userDataFolder);
				std::string branch = arguments.value("branch", std::string());
				if (branch.empty())
					branch = replay.State().Active() ? replay.State().originalBranch : replay.CurrentBranch();
				CommandResult result;
				result.text = ReplayMarkdown(replay.Setup(), arguments.value("with_setup", false), branch);
				return result;
			} });
	}
}

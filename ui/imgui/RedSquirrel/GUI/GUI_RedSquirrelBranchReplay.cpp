#include "GUI_RedSquirrelBranchReplay.h"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cctype>
#include <iterator>
#include <string>
#include <vector>
#include <chrono>
#include <cstring>
#include <fstream>
#include <thread>

#include "GUI_RedSquirrelAgentCopy.h"
#include "GUI_RedSquirrelThemeRuntime.h"
#include "GUI_RedSquirrelBlocks.h"
#include "GUI_RedSquirrelIcons.h"
#include "GUI_RedSquirrelWidgets.h"
#include "IconsFontAwesome7.h"
#include "RedSquirrelProcess.h"
#include "RedSquirrelShare.h"
#include "RedSquirrelUserData.h"
#include "imgui.h"

namespace redsquirrel
{
	namespace
	{
		// Splits a command line into words; double or single quotes keep spaces inside one word.
		std::vector<std::string> SplitWords(const std::string& line)
		{
			std::vector<std::string> words;
			std::string word;
			char quote = 0;
			bool inWord = false;
			for (const char character : line)
			{
				if (quote != 0)
				{
					if (character == quote)
						quote = 0;
					else
						word += character;
				}
				else if (character == '"' || character == '\'')
				{
					quote = character;
					inWord = true;
				}
				else if (std::isspace(static_cast<unsigned char>(character)))
				{
					if (inWord)
						words.push_back(word);
					word.clear();
					inWord = false;
				}
				else
				{
					word += character;
					inWord = true;
				}
			}
			if (inWord)
				words.push_back(word);
			return words;
		}

		enum class RunKind { NotGit, Incomplete, Push, ReadOnly, Write };

		// What the Run button may do with a line: never a push or a forced command, read-only at once, the rest after a confirm.
		RunKind ClassifyCommand(const std::string& line, std::vector<std::string>& arguments)
		{
			arguments.clear();
			if (line.find('<') != std::string::npos)
				return RunKind::Incomplete;
			const std::vector<std::string> words = SplitWords(line);
			if (words.empty() || words[0] != "git")
				return RunKind::NotGit;
			arguments.assign(words.begin() + 1, words.end());
			for (const std::string& word : arguments)
				if (word == "push" || word == "-f" || word.rfind("--force", 0) == 0)
					return RunKind::Push;
			std::size_t at = 0;
			while (at < arguments.size() && !arguments[at].empty() && arguments[at][0] == '-')
				at += (arguments[at] == "-c" || arguments[at] == "-C") ? 2 : 1;
			if (at >= arguments.size())
				return RunKind::Incomplete;
			const std::string& sub = arguments[at];
			const std::vector<std::string> rest(arguments.begin() + static_cast<std::ptrdiff_t>(at) + 1, arguments.end());
			const auto restHas = [&rest](std::initializer_list<const char*> names)
			{
				for (const std::string& word : rest)
					for (const char* name : names)
						if (word == name)
							return true;
				return false;
			};
			static const char* const readOnlySubs[] = { "status", "diff", "log", "show", "rev-parse", "cherry", "symbolic-ref", "ls-files", "merge-base", "rev-list", "describe", "blame", "shortlog" };
			for (const char* name : readOnlySubs)
				if (sub == name)
					return RunKind::ReadOnly;
			if (sub == "remote")
				return ((rest.empty() || restHas({ "get-url", "-v", "show" })) ? RunKind::ReadOnly : RunKind::Write);
			if (sub == "branch")
			{
				if (restHas({ "-d", "-D", "-m", "-M", "-c", "-C", "--delete", "--move", "--copy" }))
					return RunKind::Write;
				return ((rest.empty() || restHas({ "--list", "-l", "--show-current", "-a", "-r", "--contains", "--merged", "--no-merged", "-v", "-vv" })) ? RunKind::ReadOnly : RunKind::Write);
			}
			if (sub == "config")
				return (restHas({ "--get", "--list", "-l", "--get-all" }) ? RunKind::ReadOnly : RunKind::Write);
			if (sub == "stash")
				return ((!rest.empty() && (rest[0] == "list" || rest[0] == "show")) ? RunKind::ReadOnly : RunKind::Write);
			return RunKind::Write;
		}

		constexpr ReplayStep kSteps[] = { ReplayStep::Check, ReplayStep::Fetch, ReplayStep::Backup, ReplayStep::List, ReplayStep::Start,
			ReplayStep::Pick, ReplayStep::Verify, ReplayStep::Push };

		int Index(ReplayStep step)
		{
			return static_cast<int>(step);
		}

		bool TaskActive(TaskId id)
		{
			TaskInfo info;
			return (id != 0 && TaskHub::Instance().Find(id, info) && !IsFinished(info.state));
		}

		void CopyName(char* into, std::size_t size, const std::string& text)
		{
			std::strncpy(into, text.c_str(), size - 1);
			into[size - 1] = '\0';
		}

		std::string Outcome(const ReplayResult& result)
		{
			if (result.ok)
				return result.summary;
			return (result.conflict ? result.problem : "Stopped: " + result.problem);
		}

		std::string SafeFileName(std::string text)
		{
			for (char& character : text)
				if (!std::isalnum(static_cast<unsigned char>(character)) && character != '-' && character != '_')
					character = '-';
			return text;
		}
	}

	GUI_RedSquirrelBranchReplay::~GUI_RedSquirrelBranchReplay()
	{
		// A step on the hub holds its own copy of the shared state, so it may finish after the page; wait briefly anyway,
		// so quitting does not cut a git command short.
		for (int waited = 0; waited < 500 && std::any_of(launched.begin(), launched.end(), [](TaskId id) { return TaskActive(id); }); ++waited)
			std::this_thread::sleep_for(std::chrono::milliseconds(10));
	}

	void GUI_RedSquirrelBranchReplay::SetRoot(const std::filesystem::path& folder)
	{
		if (folder == root)
			return;
		root = folder;
		// One state per repository (A, B, then A again finds A's), so a step still running for one is never doubled.
		std::shared_ptr<Shared>& kept = sharedByRoot[folder];
		if (!kept)
			kept = std::make_shared<Shared>();
		shared = kept;
		choice.clear();
		choiceFrom = 0;
		sides.clear();
		namesFor.clear();
		confirmAbort = false;
		notice.clear();
		foldByPerson.clear();
		shownOpen.clear();
	}

	GUI_RedSquirrelBranchReplay::View GUI_RedSquirrelBranchReplay::Snapshot() const
	{
		std::lock_guard<std::mutex> lock(shared->mutex);
		return shared->view;
	}

	bool GUI_RedSquirrelBranchReplay::Busy() const
	{
		std::lock_guard<std::mutex> lock(shared->mutex);
		return !shared->view.busy.empty();
	}

	std::size_t GUI_RedSquirrelBranchReplay::WaitingSteps() const
	{
		std::lock_guard<std::mutex> lock(shared->mutex);
		return (shared->queue.Size());
	}

	bool GUI_RedSquirrelBranchReplay::PickInProgress() const
	{
		return shared->view.pickInProgress;
	}

	const std::string& GUI_RedSquirrelBranchReplay::CurrentBranch() const
	{
		std::lock_guard<std::mutex> lock(shared->mutex);
		return shared->view.currentBranch;
	}

	std::string GUI_RedSquirrelBranchReplay::LastOutcome() const
	{
		std::lock_guard<std::mutex> lock(shared->mutex);
		return shared->view.outcome;
	}

	void GUI_RedSquirrelBranchReplay::Launch(const std::string& title, ReplayStep step, Work work, bool write)
	{
		RequestQueue<Job>::Result result;
		{
			std::lock_guard<std::mutex> lock(shared->mutex);
			RequestQueue<Job>::Request request;
			request.title = title;
			request.kind = title;
			request.write = write;
			request.exclusive = write ? title : std::string();
			request.work = Job{ step, std::move(work) };
			result = shared->queue.Offer(std::move(request));
		}
		if (result.verdict == RequestQueue<Job>::Verdict::Refused)
		{
			refusal = result.reason;
			refusalAt = ImGui::GetCurrentContext() != nullptr ? ImGui::GetTime() : 0.0;
			return;
		}
		StartNext();
	}

	void GUI_RedSquirrelBranchReplay::StartNext()
	{
		RequestQueue<Job>::Request request;
		{
			std::lock_guard<std::mutex> lock(shared->mutex);
			if (shared->queue.Empty())
				return;
			if (!shared->view.busy.empty() && TaskActive(shared->task))
				return;   // the running step finishes first; the next frame starts this one
			shared->queue.Take(request);
			shared->view.busy = request.title;
			shared->view.busyStep = Index(request.work.step);
			++shared->view.revision;
		}
		Start(std::move(request));
	}

	void GUI_RedSquirrelBranchReplay::Start(RequestQueue<Job>::Request request)
	{
		const std::string title = request.title;
		const Work work = request.work.work;
		std::shared_ptr<Shared> state = shared;
		const std::filesystem::path folder = root;
		const TaskId id = TaskHub::Instance().Submit("Update branch · " + title, TaskKind::Git, [state, folder, work](TaskContext& context)
		{
			View local;
			{
				std::lock_guard<std::mutex> lock(state->mutex);
				local = state->view;
			}
			std::string problem;
			ReplaySetup setup = ReadReplaySetup(folder, UserDataFolder(), problem);
			BranchReplay replay(folder, setup);
			replay.SetCancel([&context] { return context.Cancelled(); });   // Stop in Activity ends a fetch, or the picks between groups
			local.setup = replay.Setup();   // frozen at the backup while a replay is under way
			local.setupProblem = problem;
			work(replay, local);
			// The view follows the repository, whatever the step did.
			local.state = replay.State();
			local.pickInProgress = replay.PickInProgress();
			local.currentBranch = replay.CurrentBranch();
			local.conflicts = local.pickInProgress ? replay.Conflicts() : std::vector<ConflictFile>();
			local.push = replay.PushCommand();
			if (local.outcomeOk)
				context.Message(local.outcome);
			else
				context.Fail(local.outcome);
			local.busy.clear();
			local.busyStep = -1;
			local.loaded = true;
			std::lock_guard<std::mutex> lock(state->mutex);
			local.revision = state->view.revision + 1;
			state->view = std::move(local);
			state->queue.Idle();
		},
		SubmitOptions{ TaskLane::Interactive, std::string(), 60.0 });
		launched.erase(std::remove_if(launched.begin(), launched.end(), [](TaskId old) { return !TaskActive(old); }), launched.end());
		launched.push_back(id);
		std::lock_guard<std::mutex> lock(shared->mutex);
		shared->task = id;
	}

	void GUI_RedSquirrelBranchReplay::Do(const std::string& operation, const std::string& argument)
	{
		// Each step records its result for its card and the banner; a step that wrote is followed by the reading ones it makes due.
		const auto record = [](View& view, ReplayStep step, const ReplayResult& result)
		{
			view.results[Index(step)] = result;
			view.outcome = Outcome(result);
			view.outcomeOk = result.ok || result.conflict;
		};
		const auto listCommits = [](BranchReplay& replay, View& view)
		{
			std::vector<ReplayCommit> commits;
			const ReplayResult listed = replay.List(commits);
			view.results[Index(ReplayStep::List)] = listed;
			if (listed.ok)
			{
				view.commits = commits;
				++view.commitsRevision;
			}
		};
		const auto verifyWhenDone = [](BranchReplay& replay, View& view)
		{
			if (replay.State().Done() && !replay.PickInProgress())
			{
				const ReplayResult pickOutcome = view.results[Index(ReplayStep::Pick)];
				const ReplayResult verified = replay.Verify();
				view.results[Index(ReplayStep::Verify)] = verified;
				view.outcome = pickOutcome.summary + (verified.ok ? ". " + verified.summary : ". Verify: " + verified.problem);
				view.outcomeOk = verified.ok;
			}
		};
		if (operation == "refresh")
		{
			Launch("check", ReplayStep::Check, [listCommits](BranchReplay& replay, View& view)
			{
				view.results[Index(ReplayStep::Check)] = replay.Check();
				const ReplayState& state = replay.State();
				if (state.Active() && state.backupVerified && !state.started)
					listCommits(replay, view);
				if (state.Done() && !replay.PickInProgress() && view.results.count(Index(ReplayStep::Verify)) == 0)
					view.results[Index(ReplayStep::Verify)] = replay.Verify();
			}, false);
		}
		else if (operation == "fetch")
			Launch("fetch", ReplayStep::Fetch, [record](BranchReplay& replay, View& view) { record(view, ReplayStep::Fetch, replay.Fetch()); });
		else if (operation == "backup")
		{
			Launch("backup", ReplayStep::Backup, [record, listCommits, argument](BranchReplay& replay, View& view)
			{
				const ReplayResult made = replay.Backup(argument);
				record(view, ReplayStep::Backup, made);
				if (made.ok)
					listCommits(replay, view);   // the skip form comes next; reading the commits changes nothing
			});
		}
		else if (operation == "skip")
		{
			const std::size_t equals = argument.find('=');
			const std::string hash = argument.substr(0, equals);
			const bool on = equals == std::string::npos || argument.substr(equals + 1) != "off";
			for (ReplayCommit& commit : choice)
				if (!hash.empty() && commit.hash.rfind(hash, 0) == 0)
					commit.skip = on;
		}
		else if (operation == "start")
		{
			const std::vector<ReplayCommit> picked = choice;
			Launch("new branch", ReplayStep::Start, [record, picked, argument](BranchReplay& replay, View& view)
			{
				record(view, ReplayStep::Start, replay.Start(picked, argument));
			});
		}
		else if (operation == "pick" || operation == "pick_all")
		{
			const bool all = operation == "pick_all";
			Launch(all ? "pick all" : "pick", ReplayStep::Pick, [record, verifyWhenDone, all](BranchReplay& replay, View& view)
			{
				record(view, ReplayStep::Pick, all ? replay.PickAll() : replay.PickNextGroup());
				verifyWhenDone(replay, view);
			});
		}
		else if (operation == "resolve" || operation == "mark" || operation == "mark_anyway")
		{
			const bool marking = operation != "resolve";
			const bool anyway = operation == "mark_anyway";
			const std::size_t equals = argument.rfind('=');
			const std::string path = marking || equals == std::string::npos ? argument : argument.substr(0, equals);
			const std::string take = marking || equals == std::string::npos ? std::string() : argument.substr(equals + 1);
			confirmAnyway.clear();
			Launch("resolve " + path, ReplayStep::Pick, [path, take, anyway](BranchReplay& replay, View& view)
			{
				ReplayResult result;
				if (!take.empty())
				{
					result = replay.Resolve(path, take == "mine" ? ConflictChoice::Mine : take == "both" ? ConflictChoice::Both : ConflictChoice::Master);
					if (!result.ok)
					{
						view.fileResults[path] = result;
						view.outcome = Outcome(result);
						view.outcomeOk = false;
						return;
					}
					if (take == "both")
					{
						// Both sides are in the file now; the person checks the order and marks it resolved.
						view.fileResults[path] = result;
						view.outcome = Outcome(result);
						view.outcomeOk = true;
						return;
					}
				}
				ReplayResult marked = replay.MarkResolved(path, anyway);
				marked.commands.insert(marked.commands.begin(), result.commands.begin(), result.commands.end());
				if (marked.ok && !result.summary.empty())
					marked.summary = result.summary + "; marked resolved";
				view.fileResults[path] = marked;
				view.outcome = Outcome(marked);
				view.outcomeOk = marked.ok;
			});
		}
		else if (operation == "rules")
		{
			Launch("conflict rules", ReplayStep::Pick, [](BranchReplay& replay, View& view)
			{
				const ReplayResult result = replay.ApplyRules();
				view.outcome = Outcome(result);
				view.outcomeOk = result.ok;
				for (const std::string& note : result.notes)
					view.outcome += "; " + note;
			});
		}
		else if (operation == "continue")
		{
			Launch("continue", ReplayStep::Pick, [record, verifyWhenDone](BranchReplay& replay, View& view)
			{
				record(view, ReplayStep::Pick, replay.Continue());
				view.fileResults.clear();
				verifyWhenDone(replay, view);
			});
		}
		else if (operation == "abort")
		{
			confirmAbort = false;
			Launch("abort", ReplayStep::Pick, [](BranchReplay& replay, View& view)
			{
				const ReplayResult result = replay.Abort();
				view.outcome = Outcome(result);
				view.outcomeOk = result.ok;
				if (!result.ok)
				{
					view.results[Index(ReplayStep::Pick)] = result;
					return;
				}
				// Back to the start: the steps read the repository again, the backup is named in the banner.
				view.results.clear();
				view.commits.clear();
				view.fileResults.clear();
				view.hasBuildResult = view.hasTestResult = false;
				view.aborted = true;
				view.results[Index(ReplayStep::Check)] = replay.Check();
			});
		}
		else if (operation == "verify")
			Launch("verify", ReplayStep::Verify, [record](BranchReplay& replay, View& view) { record(view, ReplayStep::Verify, replay.Verify()); });
		else if (operation == "build" || operation == "test")
		{
			const bool tests = operation == "test";
			Launch(tests ? "tests" : "build", ReplayStep::Verify, [tests](BranchReplay& replay, View& view)
			{
				const ReplayResult result = replay.RunConfigured(tests);
				(tests ? view.tests : view.build) = result;
				(tests ? view.hasTestResult : view.hasBuildResult) = true;
				view.outcome = Outcome(result);
				view.outcomeOk = result.ok;
			});
		}
		else if (operation == "forget")
		{
			Launch("forget", ReplayStep::Check, [](BranchReplay& replay, View& view)
			{
				replay.Forget();
				view.results.clear();
				view.commits.clear();
				view.fileResults.clear();
				view.aborted = false;
				view.outcome = "The replay is finished; its branches stay";
				view.outcomeOk = true;
				view.results[Index(ReplayStep::Check)] = replay.Check();
			});
		}
		else if (operation == "propose" && proposer)
		{
			const auto propose = proposer;
			const std::vector<ReplayCommit> commits = choice;
			Launch("proposal", ReplayStep::List, [propose, commits](BranchReplay& replay, View& view)
			{
				view.proposal = propose(commits, replay.PickInProgress() ? replay.Conflicts() : std::vector<ConflictFile>());
				++view.proposalRevision;
				view.outcome = "Proposed: check each choice, then confirm" + (view.proposal.note.empty() ? std::string() : " (" + view.proposal.note + ")");
				view.outcomeOk = true;
			}, false);
		}
		else if (operation == "toggle")
		{
			// A card's fold, by step index (the same as a click on its header row).
			const int index = std::atoi(argument.c_str());
			const auto shown = shownOpen.find(index);
			foldByPerson[index] = (shown == shownOpen.end() ? true : !shown->second);
		}
		else if (operation == "run_command")
		{
			// "<step>,<line>": the line of that step's card, as its Run button would take it.
			const int stepIndex = std::atoi(argument.c_str());
			const int lineIndex = argument.find(',') == std::string::npos ? 0 : std::atoi(argument.c_str() + argument.find(',') + 1);
			const View view = Snapshot();
			if (stepIndex < 0 || stepIndex > Index(ReplayStep::Push))
				return;
			const std::string shown = ShownCommand(view, static_cast<ReplayStep>(stepIndex));
			int found = 0;
			size_t from = 0;
			while (from < shown.size())
			{
				size_t to = shown.find('\n', from);
				if (to == std::string::npos)
					to = shown.size();
				if (to > from && found++ == lineIndex)
				{
					RequestRun(stepIndex, shown.substr(from, to - from));
					return;
				}
				from = to + 1;
			}
		}
		else if (operation == "copy_steps" || operation == "copy_steps_setup")
		{
			ImGui::SetClipboardText(StepsMarkdown(operation == "copy_steps_setup").c_str());
			notice = "Copied the steps as Markdown.";
		}
		else if (operation == "save_steps")
			SaveSteps(argument == "setup");
		else if (operation == "copy_push")
		{
			ImGui::SetClipboardText(Snapshot().push.c_str());
			notice = "Copied the push command.";
		}
	}

	void GUI_RedSquirrelBranchReplay::RunAdhoc(const std::string& line, bool write)
	{
		std::vector<std::string> arguments;
		if (ClassifyCommand(line, arguments) != RunKind::ReadOnly && ClassifyCommand(line, arguments) != RunKind::Write)
			return;
		{
			std::lock_guard<std::mutex> lock(shared->mutex);
			if (shared->adhoc.running.count(line) != 0)
				return;
			shared->adhoc.running.insert(line);
		}
		std::shared_ptr<Shared> state = shared;
		const std::filesystem::path folder = root;
		const TaskId id = TaskHub::Instance().Submit("Update branch · " + line, TaskKind::Git, [state, folder, line, arguments, write](TaskContext& context)
		{
			const ProcessResult result = RunProcess("git", arguments, folder, std::string(), std::chrono::seconds(60), { { "LC_ALL", "C" } });
			std::string text = "$ " + line + "\n" + result.output + result.errors;
			if (result.timedOut)
				text += "\n(stopped after 60 seconds)";
			else if (!result.Succeeded())
				text += "\n(exit code " + std::to_string(result.exitCode) + ")";
			{
				std::lock_guard<std::mutex> lock(state->mutex);
				state->adhoc.output[line] = text;
				++state->adhoc.runs[line];
				state->adhoc.running.erase(line);
				if (write)
					state->adhoc.wrote.insert(line);
				else
					state->adhoc.wrote.erase(line);
			}
			if (result.Succeeded())
				context.Message(line);
			else
				context.Fail(line);
		},
		SubmitOptions{ TaskLane::Interactive, "git.replay.cmd:" + line, 60.0 });
		launched.erase(std::remove_if(launched.begin(), launched.end(), [](TaskId old) { return !TaskActive(old); }), launched.end());
		launched.push_back(id);
	}

	void GUI_RedSquirrelBranchReplay::RequestRun(int stepIndex, const std::string& line)
	{
		std::vector<std::string> arguments;
		const RunKind kind = ClassifyCommand(line, arguments);
		if (kind == RunKind::Push)
		{
			notice = "RedSquirrel never pushes: copy the command and run it yourself.";
			return;
		}
		if (kind == RunKind::NotGit || kind == RunKind::Incomplete)
		{
			notice = "Not runnable from here: use this step's own button.";
			return;
		}
		if (kind == RunKind::ReadOnly)
		{
			RunAdhoc(line, false);
			return;
		}
		// A write: when it is the command of a step's Confirm, the button does what that Confirm does.
		const View view = Snapshot();
		if (!view.busy.empty())
		{
			notice = "Another step is running.";
			return;
		}
		std::vector<ReplayStep> candidates;
		if (stepIndex >= 0)
			candidates.push_back(static_cast<ReplayStep>(stepIndex));
		if (line.find("checkout -b") != std::string::npos)
			candidates.push_back(ReplayStep::List);   // Confirm new branch sits in the List card
		for (const ReplayStep step : candidates)
		{
			const ConfirmChoice confirm = ConfirmOf(view, step);
			if (confirm.label == nullptr)
				continue;
			const std::string shown = ShownCommand(view, step);
			std::string firstWrite;
			size_t from = 0;
			while (from < shown.size() && firstWrite.empty())
			{
				size_t to = shown.find('\n', from);
				if (to == std::string::npos)
					to = shown.size();
				const std::string candidate = shown.substr(from, to - from);
				std::vector<std::string> ignored;
				if (ClassifyCommand(candidate, ignored) == RunKind::Write)
					firstWrite = candidate;
				from = to + 1;
			}
			if (firstWrite == line || (step == ReplayStep::List && line.find("checkout -b") != std::string::npos))
			{
				Do(confirm.operation, confirm.argument);
				return;
			}
		}
		askedKey = std::to_string(stepIndex) + "|" + line;
	}

	void GUI_RedSquirrelBranchReplay::ProcessPending()
	{
		{
			// A step cancelled in Activity before it ran never reports back: the page is free again.
			std::lock_guard<std::mutex> lock(shared->mutex);
			if (!shared->view.busy.empty() && !TaskActive(shared->task))
			{
				shared->view.busy.clear();
				shared->view.busyStep = -1;
				shared->queue.Idle();
				shared->view.outcome = "The step was stopped before it ran";
				shared->view.outcomeOk = false;
			}
		}
		StartNext();
		std::vector<std::pair<std::string, std::string>> asked;
		asked.swap(pending);
		for (const auto& [operation, argument] : asked)
			Do(operation, argument);
	}

	std::string GUI_RedSquirrelBranchReplay::StepsMarkdown(bool withSetup) const
	{
		const View view = Snapshot();
		const std::string branch = view.state.Active() ? view.state.originalBranch : branchShown;
		return ReplayMarkdown(view.setup, withSetup, branch);
	}

	void GUI_RedSquirrelBranchReplay::SaveSteps(bool withSetup)
	{
		const std::filesystem::path folder = reportsFolder ? reportsFolder() : std::filesystem::path();
		if (folder.empty())
		{
			notice = "No reports folder: open a repository first.";
			return;
		}
		std::error_code error;
		std::filesystem::create_directories(folder, error);
		const std::filesystem::path file = folder / ("replay-steps-" + SafeFileName(branchShown) + (withSetup ? "-setup" : "") + ".md");
		std::ofstream(file, std::ios::binary | std::ios::trunc) << StepsMarkdown(withSetup);
		notice = "Saved " + file.filename().string() + " in Tests › Reports.";
	}

	GUI_RedSquirrelBranchReplay::StepState GUI_RedSquirrelBranchReplay::StateOf(const View& view, ReplayStep step) const
	{
		if (view.busyStep == Index(step))
			return StepState::Running;
		const auto found = view.results.find(Index(step));
		const bool ran = found != view.results.end();
		const bool ok = ran && found->second.ok;
		const ReplayState& state = view.state;
		const auto done = [this, &view](ReplayStep other) { return (StateOf(view, other) == StepState::Done); };
		switch (step)
		{
		case ReplayStep::Check:
			return (!ran ? StepState::Pending : ok ? StepState::Done : StepState::Problem);
		case ReplayStep::Fetch:
			if (state.Active() || ok)
				return StepState::Done;
			if (ran)
				return StepState::Problem;
			return (done(ReplayStep::Check) ? StepState::Waiting : StepState::Pending);
		case ReplayStep::Backup:
			if (state.backupVerified)
				return StepState::Done;
			if (ran)
				return StepState::Problem;
			return (done(ReplayStep::Fetch) ? StepState::Waiting : StepState::Pending);
		case ReplayStep::List:
			if (state.started)
				return StepState::Done;
			if (ran && !ok)
				return StepState::Problem;
			return (state.backupVerified ? StepState::Waiting : StepState::Pending);
		case ReplayStep::Start:
			if (state.started)
				return StepState::Done;
			if (ran && !ok)
				return StepState::Problem;
			return StepState::Pending;   // confirmed under the skip form, where the choice is made
		case ReplayStep::Pick:
			if (state.Done() && !view.pickInProgress)
				return StepState::Done;
			if (view.pickInProgress || (ran && found->second.conflict))
				return StepState::Waiting;
			if (ran && !ok)
				return StepState::Problem;
			return (state.started ? StepState::Waiting : StepState::Pending);
		case ReplayStep::Verify:
			if (ok)
				return StepState::Done;
			if (ran)
				return StepState::Problem;
			return (done(ReplayStep::Pick) ? StepState::Waiting : StepState::Pending);
		case ReplayStep::Push:
			return (done(ReplayStep::Verify) ? StepState::Waiting : StepState::Pending);
		}
		return StepState::Pending;
	}

	std::string GUI_RedSquirrelBranchReplay::Preview(const View& view, ReplayStep step) const
	{
		const ReplaySetup& setup = view.setup;
		const std::string branch = view.state.Active() ? view.state.originalBranch : branchShown;
		switch (step)
		{
		case ReplayStep::Check:
			return "git rev-parse --show-toplevel\ngit remote get-url " + setup.remote + "\ngit symbolic-ref --quiet --short HEAD\ngit status --porcelain=v1";
		case ReplayStep::Fetch:
			return ("git fetch " + setup.remote);
		case ReplayStep::Backup:
			return ("git branch " + std::string(backupName) + "\ngit rev-parse " + branch + " " + std::string(backupName));
		case ReplayStep::List:
			return ("git log --first-parent --no-merges --oneline " + setup.Upstream() + ".." + branch + "\ngit cherry -v " + setup.Upstream() + " " + branch);
		case ReplayStep::Start:
			return ("git checkout -b " + std::string(newBranchName) + " " + setup.Upstream() + "\ngit rev-parse HEAD " + setup.Upstream());
		case ReplayStep::Pick:
		{
			const ReplayState& state = view.state;
			if (!state.started || state.picked >= state.picks.size())
				return "git -c merge.conflictStyle=diff3 cherry-pick <the next group, oldest first>";
			std::string line = "git -c merge.conflictStyle=diff3 cherry-pick";
			for (std::size_t index = state.picked; index < state.picks.size() && state.groups[index] == state.groups[state.picked]; ++index)
				line += " " + state.picks[index].substr(0, 10);
			return line;
		}
		case ReplayStep::Verify:
			return ("git status --porcelain=v1\ngit diff " + setup.Upstream() + " --stat");
		case ReplayStep::Push:
		{
			if (!view.push.empty())
				return view.push;
			// Before a replay has started there is no new branch yet: the command as it will read, with the name the Start step proposes.
			ReplayCommand push;
			push.arguments = { "push", "-u", setup.remote, newBranchName[0] == '\0' ? "new-branch" : newBranchName };
			return push.Line();
		}
		}
		return std::string();
	}

	namespace
	{
		struct CommandInfo
		{
			std::string title;
			std::string effect;
		};

		// What one git command line does, in plain words, and whether it can be undone.
		CommandInfo DescribeCommand(const std::string& line)
		{
			const auto has = [&line](const char* part) { return line.find(part) != std::string::npos; };
			if (has("git branch") && !has(" -d") && !has(" -D"))
				return { "Create a backup branch", "Adds a new branch at the current commit. Nothing else changes. Undo: delete the branch." };
			if (has("git switch") || has("git checkout"))
				return { "Switch branch", "Changes the checked-out branch and the files in your working folder. Undo: switch back." };
			if (has("git fetch"))
				return { "Fetch from the remote", "Downloads new commits and branches; your files and branches stay as they are. Nothing to undo." };
			if (has("git cherry-pick"))
				return { "Apply a commit", "Copies a commit onto the current branch as a new commit. Undo: reset the branch to the commit before it." };
			if (has("git rebase"))
				return { "Replay commits onto the new base", "Rewrites the commits of this branch on top of the new base. Undo: reset to the backup branch." };
			if (has("git merge"))
				return { "Merge a branch", "Adds a merge commit to the current branch. Undo: reset the branch to the commit before it." };
			if (has("git push"))
				return { "Push to the remote", "Publishes the branch for everybody. A forced push replaces the remote history and cannot be undone from here." };
			if (has("git reset"))
				return { "Move the branch pointer", "Moves the branch to another commit and may discard changes in your files. Undo: only with the commit id (reflog)." };
			if (has("git status") || has("git diff") || has("git log") || has("git show") || has("git rev-parse"))
				return { "Look at the state", "Read-only: shows the state of the repository and changes nothing." };
			if (has("git add") || has("git commit"))
				return { "Record changes", "Stages or commits your changes. Undo: reset the branch to the commit before it." };
			if (has("git stash"))
				return { "Set changes aside", "Moves uncommitted changes to the stash. Undo: git stash pop." };
			return { "Run a command", "Runs this command in the repository folder." };
		}
	}

	void GUI_RedSquirrelBranchReplay::DrawCommandBlock(const RedSquirrelTheme& theme, const char* id, const std::string& commands, const std::string& output)
	{
		if (commands.empty())
			return;
		ImGui::PushID(id);
		AdhocState adhoc;
		std::string currentBusy;
		{
			std::lock_guard<std::mutex> lock(shared->mutex);
			adhoc = shared->adhoc;
			currentBusy = shared->view.busy;
		}
		bool openOutput = false;
		std::string ranOutput;
		{
			std::vector<std::string> lines;
			size_t from = 0;
			while (from < commands.size())
			{
				size_t to = commands.find('\n', from);
				if (to == std::string::npos)
					to = commands.size();
				if (to > from)
					lines.push_back(commands.substr(from, to - from));
				from = to + 1;
			}
			const float pad = theme.metrics.Scaled(8.0f);
			const float copyWidth = theme.metrics.Scaled(36.0f);
			for (size_t index = 0; index < lines.size(); ++index)
			{
				const std::string& line = lines[index];
				const CommandInfo info = DescribeCommand(line);
				ImGui::PushID(static_cast<int>(index));
				// A run since the last frame: its output opens, and a write makes the page read the repository again.
				const int runsNow = adhoc.runs.count(line) != 0 ? adhoc.runs.at(line) : 0;
				if (runsNow != adhocSeen[line])
				{
					adhocSeen[line] = runsNow;
					openOutput = true;
					if (adhoc.wrote.count(line) != 0)
						Ask("refresh");
				}
				if (adhoc.output.count(line) != 0)
					ranOutput += (ranOutput.empty() ? "" : "\n") + adhoc.output.at(line);
				const ImVec2 start = ImGui::GetCursorScreenPos();
				const float width = ImGui::GetContentRegionAvail().x;
				// One row: kind icon, title, then the command; the explanation follows as one muted line (half the old height).
				const float height = ImGui::GetTextLineHeightWithSpacing() + theme.metrics.Scaled(8.0f);
				ImDrawList* list = ImGui::GetWindowDrawList();
				list->AddRectFilled(start, ImVec2(start.x + width, start.y + height), ToU32(theme.Get(Token::Surface2)), theme.metrics.Scaled(6.0f));
				const ImVec2 titlePos(start.x + pad, start.y + theme.metrics.Scaled(4.0f));
				// The kind of step as a small icon before the title: fetch Sync, rebase/merge Merge, backup Backup, conflict Warning.
				const bool isConflict = line.find("--abort") != std::string::npos || line.find("--continue") != std::string::npos || line.find("checkout --") != std::string::npos;
				const char* kindIcon = isConflict ? icons::Warning : line.find("fetch") != std::string::npos ? icons::Sync
					: (line.find("rebase") != std::string::npos || line.find("merge") != std::string::npos || line.find("cherry-pick") != std::string::npos) ? icons::Merge
					: line.find("backup") != std::string::npos ? icons::Backup : icons::Commit;
				const Token kindTone = isConflict ? Token::Warning : Token::Accent;
				DrawLoggedText(list, titlePos, ToU32(theme.Get(kindTone)), kindIcon);
				DrawLoggedText(list, ImVec2(titlePos.x + theme.metrics.Scaled(22.0f), titlePos.y), ToU32(theme.Get(Token::Text)), info.title.c_str());
				const float titleColumn = theme.metrics.Scaled(22.0f) + (std::max)(ImGui::CalcTextSize(info.title.c_str()).x, theme.metrics.Scaled(130.0f)) + theme.metrics.Scaled(14.0f);
				// The right half is the command as a button: it runs the line (read-only at once, a write after its confirm).
				const float buttonLeft = (std::max)(start.x + width * 0.5f, titlePos.x + titleColumn);
				const float buttonWidth = (std::max)(theme.metrics.Scaled(60.0f), start.x + width - copyWidth - theme.metrics.Scaled(8.0f) - buttonLeft);
				const std::string runKey = std::to_string(blockStep) + "|" + line;
				std::vector<std::string> arguments;
				const RunKind kind = ClassifyCommand(line, arguments);
				const bool running = adhoc.running.count(line) != 0;
				const bool busy = !currentBusy.empty();
				// One invisible item over the card: the tooltip hangs on it; the button below may overlap it.
				ImGui::SetNextItemAllowOverlap();
				ImGui::InvisibleButton("##card", ImVec2(width, height));
				if (ImGui::IsItemHovered())
					ImGui::SetTooltip("%s\n\n%s", line.c_str(), info.effect.c_str());
				const ImVec2 after = ImGui::GetCursorScreenPos();
				ImGui::SetCursorScreenPos(ImVec2(buttonLeft, start.y + (height - ImGui::GetFrameHeight()) * 0.5f));
				const bool runnable = (kind == RunKind::ReadOnly || kind == RunKind::Write) && !running && !(kind == RunKind::Write && busy);
				ImGui::PushStyleVar(ImGuiStyleVar_ButtonTextAlign, ImVec2(0.0f, 0.5f));
				// It must read as a button: a filled, framed box with a run mark, not a line of text.
				ImGui::PushStyleVar(ImGuiStyleVar_FrameBorderSize, 1.0f);
				ImGui::PushStyleColor(ImGuiCol_Button, ToVec4(theme.Get(Token::Surface2)));
				ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ToVec4(Mix(theme.Get(Token::Surface2), theme.Get(Token::Accent), 0.25f)));
				ImGui::PushStyleColor(ImGuiCol_ButtonActive, ToVec4(Mix(theme.Get(Token::Surface2), theme.Get(Token::Accent), 0.45f)));
				ImGui::PushStyleColor(ImGuiCol_Border, ToVec4(theme.Get(Token::Border)));
				ImGui::BeginDisabled(!runnable);
				const std::string mark = kind == RunKind::ReadOnly ? ICON_FA_PLAY "  " : kind == RunKind::Write ? ICON_FA_PEN "  " : ICON_FA_BAN "  ";
				const bool pressed = MotionButton((mark + FitToWidth(line, buttonWidth - ImGui::GetStyle().FramePadding.x * 2.0f - ImGui::CalcTextSize(mark.c_str()).x) + "##runCommand").c_str(), ImVec2(buttonWidth, 0.0f));
				ImGui::EndDisabled();
				ImGui::PopStyleColor(4);
				ImGui::PopStyleVar(2);
				if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
				{
					if (kind == RunKind::Push)
						ImGui::SetTooltip("RedSquirrel never pushes: copy the command and run it yourself.");
					else if (kind == RunKind::NotGit || kind == RunKind::Incomplete)
						ImGui::SetTooltip("Not runnable from here: use this step's own button.");
					else if (running)
						ImGui::SetTooltip("Running ...");
					else if (kind == RunKind::Write && busy)
						ImGui::SetTooltip("Another step is running.");
					else
						ImGui::SetTooltip(kind == RunKind::ReadOnly ? "Click to run" : "Click, then confirm");
				}
				if (pressed)
					RequestRun(blockStep, line);
				ImGui::SetCursorScreenPos(ImVec2(start.x + width - copyWidth - theme.metrics.Scaled(4.0f), start.y + (height - ImGui::GetFrameHeight()) * 0.5f));
				if (ChipButton(theme, ICON_FA_COPY "##copyCommand"))
				{
					ImGui::SetClipboardText(line.c_str());
					notice = "Copied the command.";
				}
				if (ImGui::IsItemHovered())
					ImGui::SetTooltip("Copy this command");
				ImGui::SetCursorScreenPos(after);
				ImGui::Dummy(ImVec2(0.0f, theme.metrics.Scaled(2.0f)));
				TextDisabledWrapped("%s", info.effect.c_str());
				if (askedKey == runKey)
				{
					// A write that is not this step's own Confirm asks here first.
					ImGui::AlignTextToFramePadding();
					ImGui::TextUnformatted(("Run " + line + "?").c_str());
					ImGui::SameLine();
					if (MotionButton("Run##askRun"))
					{
						askedKey.clear();
						RunAdhoc(line, true);
					}
					ImGui::SameLine();
					if (MotionButton("Cancel##askCancel"))
						askedKey.clear();
				}
				ImGui::PopID();
			}
		}
		// What was just run comes first, so it is in view right under the rows.
		const std::string shownOutput = output.empty() ? ranOutput : (ranOutput.empty() ? output : ranOutput + "\n\n" + output);
		if (!shownOutput.empty())
		{
			if (openOutput)
				ImGui::SetNextItemOpen(true, ImGuiCond_Always);
			const bool scrollToOutput = openOutput;
			if (ImGui::TreeNodeEx("Output##output", ImGuiTreeNodeFlags_SpanAvailWidth))
			{
				if (scrollToOutput)
					ImGui::SetScrollHereY(0.3f);
				std::string output = shownOutput;
				const int lines = static_cast<int>(std::count(output.begin(), output.end(), '\n')) + 1;
				const float height = (std::min)(static_cast<float>(lines) * ImGui::GetTextLineHeightWithSpacing() + theme.metrics.Scaled(10.0f), theme.metrics.Scaled(220.0f));
				// Copy sits above the text, so it is in view as soon as the output opens.
				if (ChipButton(theme, ICON_FA_COPY " Copy output"))
				{
					ImGui::SetClipboardText(output.c_str());
					notice = "Copied the output.";
				}
				if (codeFont != nullptr)
					ImGui::PushFont(codeFont);
				ImGui::InputTextMultiline("##outputText", const_cast<char*>(output.c_str()), output.size() + 1, ImVec2(-1.0f, height), ImGuiInputTextFlags_ReadOnly);
				if (codeFont != nullptr)
					ImGui::PopFont();
				ImGui::TreePop();
			}
		}
		ImGui::PopID();
	}

	void GUI_RedSquirrelBranchReplay::DrawCommits(const RedSquirrelTheme& theme, const View& view)
	{
		if (choiceFrom != view.commitsRevision)
		{
			choice = view.commits;
			choiceFrom = view.commitsRevision;
		}
		if (proposalFrom != view.proposalRevision)
		{
			proposalFrom = view.proposalRevision;
			for (ReplayCommit& commit : choice)
				commit.skip = std::find(view.proposal.skip.begin(), view.proposal.skip.end(), commit.hash) != view.proposal.skip.end();
			for (const auto& [path, take] : view.proposal.takes)
				sides[path] = take == "mine" ? 1 : take == "both" ? 2 : 0;
		}
		if (choice.empty())
		{
			TextDisabledWrapped("No own commits on this branch that %s lacks: there is nothing to replay.", view.setup.Upstream().c_str());
			return;
		}
		TextDisabledWrapped("Oldest first. Ticked commits are left out. The reasons are suggestions: a \"maybe\" needs a look at both commits.");
		if (ImGui::BeginTable("##replayCommits", 4, ImGuiTableFlags_RowBg | ImGuiTableFlags_SizingStretchProp | ImGuiTableFlags_BordersInnerH))
		{
			ImGui::TableSetupColumn("Skip", ImGuiTableColumnFlags_WidthFixed, theme.metrics.Scaled(44.0f));
			ImGui::TableSetupColumn("Commit", ImGuiTableColumnFlags_WidthStretch, 3.0f);
			ImGui::TableSetupColumn("Why", ImGuiTableColumnFlags_WidthStretch, 2.0f);
			ImGui::TableSetupColumn("Group", ImGuiTableColumnFlags_WidthFixed, theme.metrics.Scaled(56.0f));
			ImGui::TableHeadersRow();
			int group = 0;
			const std::vector<std::string>* previous = nullptr;
			for (ReplayCommit& commit : choice)
			{
				// Groups follow the choice: consecutive picked commits that share a file go together.
				int shown = 0;
				if (!commit.skip)
				{
					bool overlaps = false;
					if (previous != nullptr)
						for (const std::string& file : commit.files)
							overlaps = overlaps || std::find(previous->begin(), previous->end(), file) != previous->end();
					group += overlaps ? 0 : 1;
					shown = group;
					previous = &commit.files;
				}
				ImGui::PushID(commit.hash.c_str());
				ImGui::TableNextRow();
				ImGui::TableNextColumn();
				ImGui::Checkbox(("##skip" + commit.shortHash).c_str(), &commit.skip);
				ImGui::TableNextColumn();
				if (codeFont != nullptr)
					ImGui::PushFont(codeFont);
				ImGui::TextColored(ToVec4(theme.Get(Token::TextMuted)), "%s", commit.shortHash.c_str());
				if (codeFont != nullptr)
					ImGui::PopFont();
				ImGui::SameLine();
				ImGui::TextWrapped("%s", commit.subject.c_str());
				if (ImGui::IsItemHovered() && !commit.files.empty())
				{
					std::string files;
					for (const std::string& file : commit.files)
						files += file + "\n";
					ImGui::SetTooltip("%s", files.c_str());
				}
				ImGui::TableNextColumn();
				if (commit.reason != SkipReason::None)
				{
					const Token tone = commit.reason == SkipReason::InMaster ? Token::Success : commit.reason == SkipReason::RevertPair ? Token::Info : Token::Warning;
					StatusChip(theme, SkipReasonText(commit.reason), tone);
					TextDisabledWrapped("%s", commit.because.c_str());
				}
				ImGui::TableNextColumn();
				if (shown > 0)
					ImGui::Text("%d", shown);
				else
					ImGui::TextDisabled("skip");
				ImGui::PopID();
			}
			ImGui::EndTable();
		}
		if (proposer && ChipButton(theme, ICON_FA_HAND " Propose with the model"))
			Do("propose", std::string());
	}

	void GUI_RedSquirrelBranchReplay::DrawConflicts(const RedSquirrelTheme& theme, const View& view)
	{
		if (view.conflicts.empty())
		{
			TextDisabledWrapped("Every conflicted file is marked resolved: continue to commit it and pick the rest.");
			return;
		}
		bool anyRule = false;
		for (const ConflictFile& file : view.conflicts)
			anyRule = anyRule || !file.rule.empty();
		if (anyRule && ChipButton(theme, ICON_FA_CIRCLE_CHECK " Confirm the setup's rules"))
			Do("rules", std::string());
		for (const ConflictFile& file : view.conflicts)
		{
			ImGui::PushID(file.path.c_str());
			if (BeginFlatCard(theme, "##conflictFile"))
			{
				ImGui::TextUnformatted((ICON_FA_CODE_COMPARE "  " + file.path).c_str());
				if (!file.rule.empty())
				{
					ImGui::SameLine();
					Tag(theme, ("rule: take " + file.rule).c_str());
				}
				// The conflict for an external agent: hunks and both commit messages, Large adds the whole sides and what master changed.
				ImGui::SameLine();
				CopyToAgentButton(theme, "##agentConflict", "conflict|" + file.path + "|" + std::to_string(file.hunks.size()),
					[path = file.path] { return Json{ { "kind", "conflict" }, { "path", path } }; });
				if (sides.count(file.path) == 0)
					sides[file.path] = file.rule == "mine" ? 1 : 0;
				int& side = sides[file.path];
				if (file.deleted)
					TextDisabledWrapped("One side deleted this file, the other changed it. Keep master or mine decides whether it stays.");
				else if (file.hunks.empty())
					TextDisabledWrapped("No conflict markers are left in it.");
				int shownHunks = 0;
				for (const ConflictHunk& hunk : file.hunks)
				{
					if (++shownHunks > 12)
					{
						TextDisabledWrapped("... %d more regions: open the file to see them.", static_cast<int>(file.hunks.size()) - 12);
						break;
					}
					ImGui::TextDisabled("Line %d", hunk.line);
					ImGui::PushID(hunk.line);
					if (ImGui::BeginTable("##hunk", 3, ImGuiTableFlags_BordersInnerV | ImGuiTableFlags_SizingStretchSame))
					{
						ImGui::TableSetupColumn("master (on the new branch)");
						ImGui::TableSetupColumn("before both");
						ImGui::TableSetupColumn("mine (the commit picked)");
						ImGui::TableHeadersRow();
						ImGui::TableNextRow();
						const std::string* parts[] = { &hunk.ours, &hunk.base, &hunk.theirs };
						const Token tones[] = { Token::Info, Token::Surface2, Token::Success };
						for (int column = 0; column < 3; ++column)
						{
							ImGui::TableNextColumn();
							ImGui::TableSetBgColor(ImGuiTableBgTarget_CellBg, ToU32(Mix(theme.Get(Token::Surface1), theme.Get(tones[column]), column == 1 ? 0.5f : 0.14f)));
							if (codeFont != nullptr)
								ImGui::PushFont(codeFont);
							const std::string& text = *parts[column];
							if (text.empty())
								ImGui::TextDisabled("(nothing)");
							else
								ImGui::TextUnformatted(text.c_str(), text.c_str() + text.size() - (text.back() == '\n' ? 1 : 0));
							if (codeFont != nullptr)
								ImGui::PopFont();
						}
						ImGui::EndTable();
					}
					ImGui::PopID();
				}
				ImGui::Spacing();
				ImGui::RadioButton("Keep master", &side, 0);
				ImGui::SameLine();
				ImGui::RadioButton("Keep mine", &side, 1);
				ImGui::SameLine();
				if (!file.deleted)
				{
					ImGui::RadioButton("Keep both", &side, 2);
					ImGui::SameLine();
				}
				if (ChipButton(theme, ICON_FA_PEN_TO_SQUARE " Open in editor"))
				{
					// The file opens in the program that edits it; a file Windows would run (a script, a program, a link) is not opened.
					const std::filesystem::path path = root / std::filesystem::path(std::u8string(reinterpret_cast<const char8_t*>(file.path.data()), file.path.size()));
					std::string extension = path.extension().string();
					std::transform(extension.begin(), extension.end(), extension.begin(), [](unsigned char letter) { return static_cast<char>(std::tolower(letter)); });
					static const char* const runnable[] = { ".bat", ".cmd", ".exe", ".com", ".lnk", ".js", ".jse", ".vbs", ".vbe", ".wsf", ".wsh", ".ps1", ".psm1",
						".msi", ".scr", ".hta", ".cpl", ".reg", ".url", ".pif", ".application", ".appref-ms" };
					std::string error;
					if (std::find(std::begin(runnable), std::end(runnable), extension) != std::end(runnable))
						notice = file.path + " would run, not open: open it in your editor yourself";
					else if (!OpenWithSystem(path, error))
						notice = error;
				}
				static const char* const sideNames[] = { "master", "mine", "both" };
				if (MotionButton((std::string(ICON_FA_CIRCLE_CHECK) + (side == 2 ? " Confirm keep both##" : " Confirm and mark resolved##") + file.path).c_str()))
					Do("resolve", file.path + "=" + sideNames[side]);
				ImGui::SameLine();
				if (ChipButton(theme, "Mark resolved (edited)"))
					Do("mark", file.path);
				ImGui::SameLine();
				if (confirmAnyway != file.path)
				{
					if (ChipButton(theme, "Mark resolved anyway"))
						confirmAnyway = file.path;
				}
				else
				{
					TextColoredWrapped(ToVec4(theme.Get(Token::Warning)), "Mark %s resolved although it may still have conflict markers?", file.path.c_str());
					if (MotionButton("Confirm mark anyway"))
						Do("mark_anyway", file.path);
					ImGui::SameLine();
					if (ChipButton(theme, "Not yet"))
						confirmAnyway.clear();
				}
				if (const auto found = view.fileResults.find(file.path); found != view.fileResults.end() && !found->second.ok)
					TextColoredWrapped(ToVec4(theme.Get(Token::Error)), "%s", found->second.problem.c_str());
			}
			EndFlatCard();
			ImGui::PopID();
		}
	}

	void GUI_RedSquirrelBranchReplay::DrawVerify(const RedSquirrelTheme& theme, const View& view)
	{
		if (ChipButton(theme, ICON_FA_ROTATE " Run verify"))
			Do("verify", std::string());
		ImGui::SameLine();
		if (launchTests && ChipButton(theme, "Run static checks"))
			launchTests(false);
		ImGui::SameLine();
		if (launchTests && ChipButton(theme, "Open test suites"))
			launchTests(true);
		if (!view.setup.buildCommand.empty() || !view.setup.testCommand.empty())
		{
			if (!view.setup.buildCommand.empty() && MotionButton("Confirm build"))
				Do("build", std::string());
			if (!view.setup.buildCommand.empty() && !view.setup.testCommand.empty())
				ImGui::SameLine();
			if (!view.setup.testCommand.empty() && MotionButton("Confirm tests"))
				Do("test", std::string());
		}
		else
			TextDisabledWrapped("The setup has no build or test command: build and test in your own tools (and on the machine where it matters).");
		for (const bool tests : { false, true })
		{
			if (!(tests ? view.hasTestResult : view.hasBuildResult))
				continue;
			const ReplayResult& result = tests ? view.tests : view.build;
			TextColoredWrapped(ToVec4(theme.Get(result.ok ? Token::Success : Token::Error)), "%s", Outcome(result).c_str());
			DrawCommandBlock(theme, tests ? "##testRun" : "##buildRun", result.CommandText(), result.OutputText());
		}
		if (!view.setup.checklist.empty())
		{
			SectionTitle(theme, "Before pushing");
			for (const std::string& item : view.setup.checklist)
				ImGui::BulletText("%s", item.c_str());
		}
	}

	void GUI_RedSquirrelBranchReplay::DrawAbort(const RedSquirrelTheme& theme, const View& view)
	{
		// While a replay is under way it can be undone from the step that waits: back to the original branch at its commit,
		// the new branch deleted, the backup kept.
		ImGui::Spacing();
		if (!confirmAbort)
		{
			if (ChipButton(theme, ICON_FA_ARROW_ROTATE_LEFT " Abort and put back"))
				confirmAbort = true;
			return;
		}
		TextColoredWrapped(ToVec4(theme.Get(Token::Warning)), "Abort the cherry-pick, check out %s at %s and delete %s? The backup %s stays.",
			view.state.originalBranch.c_str(), view.state.originalHead.substr(0, 7).c_str(),
			view.state.newBranch.empty() ? "nothing" : view.state.newBranch.c_str(), view.state.backupBranch.c_str());
		if (MotionButton("Confirm abort"))
			Do("abort", std::string());
		if (!view.outcomeOk)
		{
			// Abort could not finish (the backup moved, a checkout failed): forgetting the replay clears it, the branches stay.
			ImGui::SameLine();
			if (ChipButton(theme, "Forget this replay"))
				Do("forget", std::string());
		}
		ImGui::SameLine();
		if (ChipButton(theme, "Keep going"))
			confirmAbort = false;
	}

	void GUI_RedSquirrelBranchReplay::DrawStepBody(const RedSquirrelTheme& theme, const View& view, ReplayStep step)
	{
		const StepState state = StateOf(view, step);
		const auto found = view.results.find(Index(step));
		const bool busy = !view.busy.empty();
		if (found != view.results.end())
		{
			const ReplayResult& result = found->second;
			if (result.ok)
				ImGui::TextWrapped("%s", result.summary.c_str());
			else
				TextColoredWrapped(ToVec4(theme.Get(result.conflict ? Token::Warning : Token::Error)), "%s", result.problem.c_str());
			for (const std::string& note : result.notes)
				TextDisabledWrapped("%s", note.c_str());
		}
		const bool waiting = state == StepState::Waiting || state == StepState::Problem;
		if (step == ReplayStep::Push)
			TextDisabledWrapped("RedSquirrel never pushes. When the build and the tests pass, copy the command and push it yourself.");   // also while the card is not yet its turn
		// The command: what ran, or before it ran what will.
		const std::string shown = ShownCommand(view, step);
		const std::string id = std::string("##command") + ReplayStepName(step);
		DrawCommandBlock(theme, id.c_str(), shown, found != view.results.end() ? found->second.OutputText() : std::string());
		if (!waiting || busy)
			return;
		ImGui::Spacing();
		switch (step)
		{
		case ReplayStep::Check:
			if (ChipButton(theme, ICON_FA_ROTATE " Check again"))
				Do("refresh", std::string());
			break;
		case ReplayStep::Fetch:
			break;   // Confirm fetch is in the card's header row
		case ReplayStep::Backup:
			ImGui::SetNextItemWidth(theme.metrics.Scaled(320.0f));
			ImGui::InputText("Backup branch", backupName, sizeof(backupName));
			break;   // Confirm backup is in the card's header row
		case ReplayStep::List:
		{
			DrawCommits(theme, view);
			if (choice.empty())
				break;
			// The choice is confirmed together with the next step's write: the new branch and the picks it will hold.
			ImGui::Spacing();
			int skipped = 0;
			for (const ReplayCommit& commit : choice)
				skipped += commit.skip ? 1 : 0;
			TextDisabledWrapped("Next: makes %s at %s and checks it out; %d of %d commits will be picked (step 6).", newBranchName, view.setup.Upstream().c_str(),
				static_cast<int>(choice.size()) - skipped, static_cast<int>(choice.size()));
			ImGui::SetNextItemWidth(theme.metrics.Scaled(320.0f));
			ImGui::InputText("New branch", newBranchName, sizeof(newBranchName));
			break;   // Confirm new branch is in the card's header row
		}
		case ReplayStep::Start:
			break;
		case ReplayStep::Pick:
			if (view.pickInProgress)
			{
				DrawConflicts(theme, view);
				ImGui::Spacing();
				TextDisabledWrapped("Confirm continue (in the header row) commits what is resolved and picks the rest.");
			}
			else
			{
				const ReplayState& replay = view.state;
				TextDisabledWrapped("%d of %d picked.", static_cast<int>(replay.picked), static_cast<int>(replay.picks.size()));
				if (MotionButton("Confirm pick next group"))
					Do("pick", std::string());   // Confirm pick all is in the card's header row
			}
			break;
		case ReplayStep::Verify:
			DrawVerify(theme, view);
			break;
		case ReplayStep::Push:
			if (ChipButton(theme, ICON_FA_COPY " Copy push command"))
				Do("copy_push", std::string());
			ImGui::SameLine();
			if (ChipButton(theme, "Finish: forget this replay"))
				Do("forget", std::string());
			break;
		}
		if (view.state.Active() && Index(step) == currentStep && step != ReplayStep::Push)
			DrawAbort(theme, view);
	}

	std::string GUI_RedSquirrelBranchReplay::ShownCommand(const View& view, ReplayStep step) const
	{
		const StepState state = StateOf(view, step);
		const auto found = view.results.find(Index(step));
		const bool waiting = state == StepState::Waiting || state == StepState::Problem;
		const std::string ran = found != view.results.end() ? found->second.CommandText() : std::string();
		return ((ran.empty() || (waiting && step != ReplayStep::Check && step != ReplayStep::Pick)) ? Preview(view, step) : ran);
	}

	GUI_RedSquirrelBranchReplay::ConfirmChoice GUI_RedSquirrelBranchReplay::ConfirmOf(const View& view, ReplayStep step) const
	{
		const StepState state = StateOf(view, step);
		const bool canConfirm = (state == StepState::Waiting || state == StepState::Problem) && view.busy.empty();
		ConfirmChoice picked;
		if (canConfirm)
		{
			switch (step)
			{
			case ReplayStep::Fetch:
				picked.label = "Confirm fetch";
				picked.operation = "fetch";
				break;
			case ReplayStep::Backup:
			{
				picked.label = "Confirm backup";
				picked.operation = "backup";
				// The suggested name may be taken by an earlier backup today: then the engine numbers it (-2, -3 ...).
				const std::string suggested = BranchReplay::BackupNameFor(view.setup, view.state.Active() ? view.state.originalBranch : branchShown);
				picked.argument = (backupName == suggested ? std::string() : std::string(backupName));
				break;
			}
			case ReplayStep::List:
				if (!choice.empty())
				{
					picked.label = "Confirm new branch";
					picked.operation = "start";
					picked.argument = newBranchName;
				}
				break;
			case ReplayStep::Pick:
				picked.label = view.pickInProgress ? "Confirm continue" : "Confirm pick all";
				picked.operation = view.pickInProgress ? "continue" : "pick_all";
				break;
			default:
				break;
			}
		}
		return picked;
	}

	bool GUI_RedSquirrelBranchReplay::DrawCardHeader(const RedSquirrelTheme& theme, const View& view, ReplayStep step, bool open, const std::string& command,
		const std::string& title, const char* icon, const std::vector<HeaderChip>& chips)
	{
		const StepState state = StateOf(view, step);
		const ConfirmChoice confirm = ConfirmOf(view, step);
		const char* confirmLabel = confirm.label;
		const char* confirmOperation = confirm.operation;
		const std::string& confirmArgument = confirm.argument;
		const float pad = theme.metrics.Scaled(4.0f);
		const float rowHeight = ImGui::GetFrameHeight() + theme.metrics.Scaled(6.0f);
		const float width = ImGui::GetContentRegionAvail().x;
		const ImVec2 start = ImGui::GetCursorScreenPos();
		// The whole row is one invisible item; the texts and buttons are drawn over it and the buttons take their own clicks.
		ImGui::SetNextItemAllowOverlap();
		// The first card's toggle is "##cardToggle" and the others carry their number, so a script (or a test engine) that
		// names "##cardToggle" gets one card, not the last one drawn.
		const int stepIndex = static_cast<int>(step);
		const std::string toggleId = stepIndex == 0 ? std::string("##cardToggle") : ("##cardToggle" + std::to_string(stepIndex));
		const bool clicked = ImGui::InvisibleButton(toggleId.c_str(), ImVec2(width, rowHeight));
		if (ImGui::IsItemHovered() && !command.empty())
			ImGui::SetTooltip("%s", command.c_str());
		const float textY = start.y + (rowHeight - ImGui::GetTextLineHeight()) * 0.5f;
		// Draws `text` muted or tinted at x on the row, cut with "..." to `room` pixels.
		const auto putText = [&](float x, const std::string& text, Token tone, float room, bool code)
		{
			if (text.empty() || room < theme.metrics.Scaled(24.0f))
				return;
			if (code && codeFont != nullptr)
				ImGui::PushFont(codeFont);
			const std::string fitted = FitToWidth(text, room);
			ImGui::SetCursorScreenPos(ImVec2(x, textY));
			ImGui::PushStyleColor(ImGuiCol_Text, ToVec4(theme.Get(tone)));
			ImGui::TextUnformatted(fitted.c_str());
			ImGui::PopStyleColor();
			if (code && codeFont != nullptr)
				ImGui::PopFont();
		};
		float left = start.x + pad;
		putText(left, open ? ICON_FA_CHEVRON_DOWN : ICON_FA_CHEVRON_RIGHT, Token::TextMuted, theme.metrics.Scaled(40.0f), false);
		left += theme.metrics.Scaled(20.0f);
		ImGui::SetCursorScreenPos(ImVec2(left, textY));
		PushTextRole(theme, TextRole::Section);
		ImGui::PushStyleColor(ImGuiCol_Text, ToVec4(theme.Get(Token::Accent)));
		ImGui::TextUnformatted(icon);
		ImGui::PopStyleColor();
		ImGui::SameLine(0.0f, theme.metrics.Space(2));
		ImGui::TextUnformatted(title.c_str());
		const float titleRight = ImGui::GetItemRectMax().x;
		PopTextRole();
		left = titleRight + theme.metrics.Space(3);
		// Right side, from the edge: the chips, then Copy, then Confirm.
		float right = start.x + width - pad;
		PushTextRole(theme, TextRole::Caption);
		const float chipHeight = theme.metrics.Scaled(20.0f);
		for (auto chip = chips.rbegin(); chip != chips.rend(); ++chip)
		{
			right -= theme.metrics.Scaled(9.0f + 6.0f + 5.0f + 9.0f) + ImGui::CalcTextSize(chip->text.c_str()).x;
			ImGui::SetCursorScreenPos(ImVec2(right, start.y + (rowHeight - chipHeight) * 0.5f));
			StateChip(theme, chip->text.c_str(), chip->state);
			right -= theme.metrics.Space(2);
		}
		PopTextRole();
		const float buttonY = start.y + (rowHeight - ImGui::GetFrameHeight()) * 0.5f;
		if (!command.empty())
		{
			right -= theme.metrics.Scaled(36.0f);
			ImGui::SetCursorScreenPos(ImVec2(right, buttonY));
			if (ChipButton(theme, ICON_FA_COPY "##copyCommand"))
			{
				ImGui::SetClipboardText(command.c_str());
				notice = "Copied the command.";
			}
			if (ImGui::IsItemHovered())
				ImGui::SetTooltip("Copy this command");
			right -= theme.metrics.Scaled(6.0f);
		}
		if (confirmLabel != nullptr)
		{
			right -= ImGui::CalcTextSize(confirmLabel).x + ImGui::GetStyle().FramePadding.x * 2.0f;
			ImGui::SetCursorScreenPos(ImVec2(right, buttonY));
			if (MotionButton(confirmLabel))
				Do(confirmOperation, confirmArgument);
			right -= theme.metrics.Scaled(8.0f);
		}
		// A done or problem step's result line, then the one-line command preview, share what is left between the title and the buttons.
		std::string resultLine;
		const auto found = view.results.find(Index(step));
		if ((state == StepState::Done || state == StepState::Problem) && found != view.results.end())
		{
			resultLine = found->second.ok ? found->second.summary : found->second.problem;
			resultLine = resultLine.substr(0, resultLine.find('\n'));
		}
		const std::string firstLine = command.substr(0, command.find('\n'));
		const float room = right - left;
		float resultWidth = 0.0f;
		if (!resultLine.empty())
		{
			resultWidth = (std::min)(ImGui::CalcTextSize(resultLine.c_str()).x, room * 0.6f);
			putText(left, resultLine, Token::TextMuted, resultWidth, false);
			resultWidth += theme.metrics.Space(3);
		}
		putText(left + resultWidth, firstLine, Token::TextMuted, room - resultWidth, true);
		ImGui::SetCursorScreenPos(ImVec2(start.x, start.y + rowHeight));
		ImGui::Dummy(ImVec2(0.0f, 0.0f));
		return clicked;
	}

	void GUI_RedSquirrelBranchReplay::DrawStep(const RedSquirrelTheme& theme, const View& view, ReplayStep step)
	{
		const StepState state = StateOf(view, step);
		struct Look { const char* label; Token tone; };
		static const Look looks[] = { { "not yet", Token::TextMuted }, { "running", Token::Info }, { "done", Token::Success },
			{ "waiting for you", Token::Accent }, { "problem", Token::Error } };
		const Look& look = looks[static_cast<int>(state)];
		ImGui::PushID(Index(step));
		blockStep = Index(step);
		const bool firstLook = Index(step) == currentStep && scrolledAt != view.revision;
		if (firstLook)
		{
			scrolledAt = view.revision;
			scrollFrames = 4;
		}
		const bool scrollHere = Index(step) == currentStep && scrollFrames > 0;
		const float windowTop = ImGui::GetWindowPos().y;
		const float windowBottom = windowTop + ImGui::GetWindowHeight();
		if (firstLook)
		{
			// The step that needs the person comes into view by itself, unless its top is in view already.
			const float top = ImGui::GetCursorScreenPos().y;
			if (top < windowTop || top > windowTop + (windowBottom - windowTop) * 0.5f)
				ImGui::SetScrollHereY(0.04f);
		}
		const std::string title = std::to_string(Index(step) + 1) + "  " + ReplayStepTitle(step);
		const ChipState chipState = state == StepState::Done ? ChipState::Ok : state == StepState::Running ? ChipState::Info
			: state == StepState::Waiting ? ChipState::Warn : state == StepState::Problem ? ChipState::Bad : ChipState::Neutral;
		std::vector<HeaderChip> chips;
		if (step == ReplayStep::List || step == ReplayStep::Pick)
			chips.push_back({ step == ReplayStep::List ? "your judgment: what to skip" : "your judgment: each conflict", ChipState::Neutral });
		chips.push_back({ look.label, chipState });
		(void)look.tone;
		// One icon per step kind.
		static const char* const stepIcons[] = { icons::Checks, icons::Sync, icons::Backup, icons::Commit, icons::Branch, icons::Merge, icons::Test, icons::Ahead };
		const char* stepIcon = state == StepState::Problem ? icons::Warning : stepIcons[Index(step)];
		// A custom card: a folded one is its header row alone.
		ImGui::PushStyleColor(ImGuiCol_ChildBg, ToVec4(theme.Get(Token::Surface2)));
		ImGui::PushStyleColor(ImGuiCol_Border, ToVec4(theme.Get(Token::Border)));
		ImGui::PushStyleVar(ImGuiStyleVar_ChildRounding, theme.metrics.Scaled(10.0f));
		ImGui::PushStyleVar(ImGuiStyleVar_ChildBorderSize, 1.0f);
		ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(theme.metrics.Scaled(8.0f), theme.metrics.Scaled(2.0f)));
		const bool cardShown = ImGui::BeginChild("##replayStep", ImVec2(0.0f, 0.0f),
			ImGuiChildFlags_Borders | ImGuiChildFlags_AutoResizeY | ImGuiChildFlags_AlwaysUseWindowPadding, ImGuiWindowFlags_NoScrollbar);
		ImGui::PopStyleVar(3);
		ImGui::PopStyleColor(2);
		if (cardShown)
		{
			// Folded by default, except the step that needs action now and any step with a problem; the person's click overrides.
			const auto chosen = foldByPerson.find(Index(step));
			const bool open = chosen != foldByPerson.end() ? chosen->second : (Index(step) == currentStep || state == StepState::Problem);
			shownOpen[Index(step)] = open;
			if (DrawCardHeader(theme, view, step, open, ShownCommand(view, step), title, stepIcon, chips))
				foldByPerson[Index(step)] = !open;
			if (open)
			{
				// A pending step only names itself; the open ones show their command, output and what to do.
				ImGui::Spacing();
				if (state != StepState::Pending || step == ReplayStep::Push)   // Push says it never pushes before its turn too
					DrawStepBody(theme, view, step);
				else
					DrawCommandBlock(theme, ReplayStepName(step), Preview(view, step), std::string());
			}
		}
		ImGui::EndChild();
		blockStep = -1;
		if (scrollHere)
		{
			// Its Confirm sits at the bottom of the card: that end must be in view too.
			if (ImGui::GetCursorScreenPos().y > windowBottom)
				ImGui::SetScrollHereY(0.96f);
			--scrollFrames;
		}
		ImGui::PopID();
		ImGui::Spacing();
	}

	nlohmann::json GUI_RedSquirrelBranchReplay::StateJson() const
	{
		const View view = Snapshot();
		static const char* const stateNames[] = { "pending", "running", "done", "waiting", "problem" };
		nlohmann::json steps = nlohmann::json::object();
		std::string current;
		for (const ReplayStep step : kSteps)
		{
			const StepState state = StateOf(view, step);
			steps[ReplayStepName(step)] = stateNames[static_cast<int>(state)];
			if (current.empty() && (state == StepState::Waiting || state == StepState::Problem || state == StepState::Running))
				current = ReplayStepName(step);
		}
		int skipped = 0;
		for (const ReplayCommit& commit : choice)
			skipped += commit.skip ? 1 : 0;
		return { { "step", current }, { "steps", steps }, { "running", view.busy }, { "active", view.state.Active() }, { "backup", view.state.backupBranch },
			{ "new_branch", view.state.newBranch }, { "commits", choice.size() }, { "skipped", skipped }, { "picked", view.state.picked },
			{ "picks", view.state.picks.size() }, { "conflicts", view.conflicts.size() }, { "aborted", view.aborted }, { "outcome", view.outcome } };
	}

	void GUI_RedSquirrelBranchReplay::Draw(const RedSquirrelTheme& theme, const std::string& branch)
	{
		if (root.empty())
		{
			TextDisabledWrapped("Open a repository first.");
			return;
		}
		branchShown = branch;
		ProcessPending();
		View view = Snapshot();
		if (!view.loaded && view.busy.empty())
		{
			Do("refresh", std::string());
			view = Snapshot();
		}
		const std::string original = view.state.Active() ? view.state.originalBranch : branch;
		if (namesFor != original || (!view.state.Active() && view.state.backupBranch.empty() && backupName[0] == '\0'))
		{
			// The names the setup suggests, editable before their step is confirmed.
			CopyName(backupName, sizeof(backupName), BranchReplay::BackupNameFor(view.setup, original));
			CopyName(newBranchName, sizeof(newBranchName), BranchReplay::NewBranchFor(view.setup, original));
			namesFor = original;
		}

		{
			char oneLine[512];
			std::snprintf(oneLine, sizeof(oneLine), "Replays your own commits onto the latest %s on a new branch, one step at a time: for when %s moved underneath your branch "
				"(a squashed pull request). Every write waits for its Confirm; nothing is ever pushed.", view.setup.Upstream().c_str(), view.setup.mainBranch.c_str());
			PageHeader(theme, ICON_FA_ROTATE, "Update branch", oneLine);
		}
		if (BeginSectionCard(theme, "##replayInfo", "Setup", { HeaderChip{ view.setup.source.empty() ? "defaults" : "replay.json", ChipState::Neutral } }, icons::Tool))
		{
			KeyValue(theme, "Setup", view.setup.source.empty() ? "the defaults (add .redsquirrel/replay.json for your own)" : view.setup.source);
			GroupSeparator(theme, true);
			IconLabel(theme, icons::Tip, Token::TextMuted, "");
			ImGui::SameLine();
			TextDisabledWrapped("Team workflow: rebase onto master is preferred; merge master into your branch as the fallback; never merge your branch into master by hand \xE2\x80\x94 that happens through a pull request.");
			if (!view.setupProblem.empty())
				TextColoredWrapped(ToVec4(theme.Get(Token::Warning)), "%s", view.setupProblem.c_str());
			GroupSeparator(theme);
			if (SecondaryButton(theme, ICON_FA_COPY " Copy steps"))
				Do("copy_steps", std::string());
			ImGui::SameLine();
			if (SecondaryButton(theme, ICON_FA_COPY " Copy steps with setup"))
				Do("copy_steps_setup", std::string());
			ImGui::SameLine();
			if (SecondaryButton(theme, ICON_FA_FILE_EXPORT " Save steps as Markdown"))
				Do("save_steps", "setup");
			if (!notice.empty())
				TextDisabledWrapped("%s", notice.c_str());
		}
		EndSectionCard();
		ImGui::Dummy(ImVec2(0.0f, theme.metrics.Space(2)));

		if (!view.busy.empty())
			ThinProgress(theme, -1.0f, ("Running: " + view.busy + " (see Activity)").c_str());
		{
			std::string waitingTitles;
			{
				std::lock_guard<std::mutex> lock(shared->mutex);
				for (const auto& waiting : shared->queue.Waiting())
					waitingTitles += (waitingTitles.empty() ? "" : ", ") + waiting.title;
			}
			if (!waitingTitles.empty())
				ImGui::TextDisabled(ICON_FA_HOURGLASS_HALF "  Waiting for %s: %s", view.busy.empty() ? "a free slot" : view.busy.c_str(), waitingTitles.c_str());
			if (!refusal.empty() && ImGui::GetTime() - refusalAt < 8.0)
				TextColoredWrapped(ToVec4(theme.Get(Token::Error)), "%s", refusal.c_str());
		}
		if (!view.outcome.empty())
			Banner(theme, view.outcomeOk ? (view.aborted ? Token::Info : Token::Success) : Token::Error, view.outcomeOk ? "Last step" : "Problem", view.outcome.c_str());
		if (view.state.Active())
		{
			IconLabel(theme, icons::Backup, Token::Warning, "");
			ImGui::SameLine();
			TextDisabledWrapped("Backup: %s. Abort (in the step that waits) puts everything back as it was.", view.state.backupBranch.c_str());
		}
		ImGui::Dummy(ImVec2(0.0f, theme.metrics.Space(2)));
		currentStep = -1;
		for (const ReplayStep step : kSteps)
		{
			const StepState state = StateOf(view, step);
			if (state == StepState::Waiting || state == StepState::Problem)
			{
				currentStep = Index(step);
				break;
			}
		}
		for (const ReplayStep step : kSteps)
			DrawStep(theme, view, step);
	}
}

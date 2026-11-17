#include "RedSquirrelBisectJob.h"

#include <charconv>
#include <chrono>
#include <fstream>
#include <sstream>

#include "RedSquirrelAgentBranch.h"
#include "RedSquirrelAgentBuildTools.h"
#include "RedSquirrelAgentPacket.h"
#include "RedSquirrelGitService.h"
#include "RedSquirrelIds.h"
#include "RedSquirrelPaths.h"

namespace redsquirrel
{
	using Json = nlohmann::json;

	struct BisectJobState
	{
		BisectJobConfig config;
		std::mutex lock;
		std::shared_ptr<const BisectResult> result;
		bool userStateUnchanged = true;
		bool worktreeRemoved = false;
		// Working data of the steps, used on the thread of Advance only.
		AgentUserState userBefore;
		BisectResult working;
		std::filesystem::path worktree;
		std::string worktreeId;
		bool stopped = false;     // a step ended the walk (Needs you, stopped): later steps only journal that they did not run
		std::unique_ptr<BisectWalk> walk;
	};

	std::shared_ptr<const BisectResult> BisectJobHandle::Result() const
	{
		if (!state)
			return nullptr;
		std::lock_guard<std::mutex> guard(state->lock);
		return state->result;
	}

	bool BisectJobHandle::UserStateUnchanged() const
	{
		if (!state)
			return true;
		std::lock_guard<std::mutex> guard(state->lock);
		return state->userStateUnchanged;
	}

	bool BisectJobHandle::WorktreeRemoved() const
	{
		if (!state)
			return false;
		std::lock_guard<std::mutex> guard(state->lock);
		return state->worktreeRemoved;
	}

	std::vector<std::string> BisectStepTitles()
	{
		return { "Read the range", "Check the ends", "Bisect", "Summarize" };
	}

	std::string BisectJobTitle(const std::string& test)
	{
		return "Bisect " + test;
	}

	std::string BisectInputProblem(const std::filesystem::path& repoRoot, const std::string& good, const std::string& bad, const std::string& test)
	{
		if (repoRoot.empty())
			return "Open a repository first.";
		if (good.empty())
			return "The commit that is good is missing.";
		if (bad.empty())
			return "The commit that is bad is missing.";
		return BisectFilterProblem(test);
	}

	// ---- executors -----------------------------------------------------------------------------------------------------------------

	namespace
	{
		bool Unavailable(const AgentToolResult& answer)
		{
			return (answer.outcome != AgentToolOutcome::Allowed || answer.result.content.find("not connected here") != std::string::npos
				|| answer.result.content.rfind("No build command", 0) == 0);
		}

		std::string Short(const std::string& sha)
		{
			return sha.substr(0, 7);
		}

		long long Millis(std::chrono::steady_clock::time_point since)
		{
			return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - since).count();
		}

		std::string FirstLine(const std::string& text)
		{
			return text.substr(0, text.find('\n'));
		}
	}

	BisectExecutor BisectToolsExecutor(AgentToolBackend backend, const std::filesystem::path& personRepo)
	{
		BisectExecutor executor;
		executor.name = "tools";
		if (backend.build)
			executor.stopCheck = backend.build->cancelled;
		const auto sandboxOf = [personRepo](const std::filesystem::path& worktree, const std::string& sha)
		{
			AgentSandbox sandbox;
			sandbox.root = worktree;
			sandbox.personRepo = personRepo;
			sandbox.task = true;   // build and tests.run are not review tools; only these two are ever called here, and both are read-class
			sandbox.baseRev = sha;
			return sandbox;
		};
		executor.build = [backend, sandboxOf](const std::filesystem::path& worktree, const std::string& sha)
		{
			AgentToolSession session(sandboxOf(worktree, sha), backend);
			const AgentToolResult answer = session.Call("build", Json::object());
			BisectBuildResult result;
			result.unavailable = Unavailable(answer);
			result.ok = (!result.unavailable && !answer.result.isError);
			result.note = FirstLine(answer.result.content);
			return result;
		};
		executor.runTest = [backend, sandboxOf](const std::filesystem::path& worktree, const std::string& sha, const std::string& filter)
		{
			AgentToolSession session(sandboxOf(worktree, sha), backend);
			const AgentToolResult answer = session.Call("tests.run", { { "filter", filter } });
			BisectTestResult result;
			result.unavailable = Unavailable(answer);
			result.note = FirstLine(answer.result.content);
			if (!result.unavailable && !answer.result.isError)
			{
				if (answer.result.content.rfind("passed", 0) == 0)
					result.outcome = BisectTestOutcome::Passed;
				else if (answer.result.content.rfind("failed", 0) == 0)
					result.outcome = BisectTestOutcome::Failed;
			}
			return result;
		};
		return executor;
	}

	int BisectStubNumber(const std::filesystem::path& worktree)
	{
		std::ifstream input(worktree / "src" / "BisectStub.cpp", std::ios::binary);
		if (!input)
			return 0;
		std::stringstream text;
		text << input.rdbuf();
		const std::string body = text.str();
		const std::size_t at = body.find("return ");
		if (at == std::string::npos)
			return 0;
		const char* begin = body.data() + at + 7;
		const char* end = body.data() + body.size();
		int number = 0;
		const std::from_chars_result parsed = std::from_chars(begin, end, number);
		return (parsed.ec == std::errc() ? number : 0);
	}

	std::string BisectStubSubject(int number)
	{
		return "feat(stub): bisect change " + std::to_string(number);
	}

	BisectExecutor BisectScriptedExecutor(const BisectScript& script)
	{
		BisectExecutor executor;
		executor.name = "scripted";
		executor.build = [script](const std::filesystem::path& worktree, const std::string&)
		{
			BisectBuildResult result;
			const int number = BisectStubNumber(worktree);
			result.ok = !(number > 0 && number == script.noBuild);
			result.note = (result.ok ? "scripted: builds" : "scripted: this commit does not build");
			return result;
		};
		executor.runTest = [script](const std::filesystem::path& worktree, const std::string&, const std::string&)
		{
			BisectTestResult result;
			const int number = BisectStubNumber(worktree);
			const bool fails = (script.badFrom > 0 && number >= script.badFrom && number > 0);
			result.outcome = (fails ? BisectTestOutcome::Failed : BisectTestOutcome::Passed);
			result.note = (fails ? "scripted: failed" : "scripted: passed");
			return result;
		};
		return executor;
	}

	// ---- worktree ----------------------------------------------------------------------------------------------------------------------

	namespace
	{
		// git worktree add --detach at `sha`, outside your repository and its other worktrees. "" or why not.
		std::string MakeDetachedWorktree(const std::filesystem::path& dataFolder, const std::filesystem::path& repo, const std::string& slug, const std::string& id,
			const std::string& sha, std::filesystem::path& path)
		{
			const std::filesystem::path wanted = AgentWorktreePath(dataFolder, repo, slug, id);
			const AgentGitRun top = AgentGit(repo, { "rev-parse", "--show-toplevel" });
			const std::filesystem::path repoTop = (top.ok && !top.output.empty() ? FromUtf8(top.output) : repo);
			if (AgentIsInside(repoTop, wanted) || AgentIsInside(repo, wanted))
				return "The worktree would be inside your repository folder (" + ToUtf8(repoTop) + "), so the bisect did not start.";
			std::error_code error;
			if (std::filesystem::exists(wanted, error))
				return "The folder " + ToUtf8(wanted) + " already exists, so the bisect did not start.";
			std::filesystem::create_directories(wanted.parent_path(), error);
			if (error)
				return "The folder " + ToUtf8(wanted.parent_path()) + " could not be made: " + error.message();
			const AgentGitRun add = AgentGit(repo, { "worktree", "add", "--detach", ToUtf8(wanted), sha }, std::chrono::seconds(300));
			if (!add.ok)
			{
				GitReleaseRepository(wanted);
				std::filesystem::remove_all(wanted, error);
				AgentGit(repo, { "worktree", "prune" });
				return "git could not make the worktree: " + add.Text();
			}
			path = wanted;
			return std::string();
		}

		void RemoveWorktree(const std::filesystem::path& repo, const std::filesystem::path& path)
		{
			if (path.empty())
				return;
			GitReleaseRepository(path);
			AgentGit(repo, { "worktree", "remove", "--force", ToUtf8(path) }, std::chrono::seconds(120));
			std::error_code error;
			if (std::filesystem::exists(path, error))
				std::filesystem::remove_all(path, error);
			AgentGit(repo, { "worktree", "prune" });
			// The build folder of the build tool is a sibling of the worktree (<worktree>-build): it goes with it.
			const std::filesystem::path built = path.parent_path() / (path.filename().string() + "-build");
			if (std::filesystem::exists(built, error))
				std::filesystem::remove_all(built, error);
		}

		// The Needs-you text when nothing can be built or tested: the tool's own refusal ("No build command for ...") as it is, else the generic sentence.
		std::string UnavailableText(const std::string& note)
		{
			if (note.rfind("No build command", 0) == 0)
				return note;
			return ("Nothing can be built and tested here: " + note + ".");
		}

		std::string ResolveCommit(const std::filesystem::path& repo, const std::string& ref)
		{
			if (ref.empty() || ref[0] == '-')
				return std::string();
			const AgentGitRun run = AgentGit(repo, { "rev-parse", "--verify", "--quiet", ref + "^{commit}" });
			return (run.ok ? run.output : std::string());
		}
	}

	BisectSeed BisectSeedStubRange(const std::filesystem::path& dataFolder, const std::filesystem::path& repoRoot, const std::string& baseRef, const std::string& branch, int count)
	{
		BisectSeed seed;
		seed.branch = branch;
		if (count < 2 || count > 40)
		{
			seed.error = "count must be between 2 and 40";
			return seed;
		}
		if (!AgentGit(repoRoot, { "check-ref-format", "refs/heads/" + branch }).ok)
		{
			seed.error = "The name " + branch + " is not a valid branch name.";
			return seed;
		}
		const AgentGitRun current = AgentGit(repoRoot, { "symbolic-ref", "--quiet", "--short", "HEAD" });
		if (current.ok && current.output == branch)
		{
			seed.error = "You have " + branch + " checked out; it is not moved.";
			return seed;
		}
		seed.base = ResolveCommit(repoRoot, baseRef);
		if (seed.base.empty())
		{
			seed.error = "The commit " + baseRef + " cannot be read.";
			return seed;
		}
		std::filesystem::path path;
		const std::string id = AgentNewId(branch + seed.base);
		if (const std::string problem = MakeDetachedWorktree(dataFolder, repoRoot, "bisect-seed", id, seed.base, path); !problem.empty())
		{
			seed.error = problem;
			return seed;
		}
		std::string failure;
		for (int number = 1; number <= count && failure.empty(); ++number)
		{
			std::error_code error;
			std::filesystem::create_directories(path / "src", error);
			{
				std::ofstream file(path / "src" / "BisectStub.cpp", std::ios::binary | std::ios::trunc);
				if (!file)
				{
					failure = "The stub file could not be written.";
					break;
				}
				file << "// scripted bisect stub, commit " << number << "\nint BisectStub()\n{\n\treturn " << number << ";\n}\n";
			}
			const AgentGitRun added = AgentGit(path, { "add", "--", "src/BisectStub.cpp" });
			const AgentGitRun committed = AgentGit(path, { "-c", "user.name=RedSquirrel Stub", "-c", "user.email=stub@redsquirrel.local", "commit", "-q", "-m", BisectStubSubject(number) });
			if (!added.ok || !committed.ok)
			{
				failure = (added.ok ? committed.Text() : added.Text());
				break;
			}
			const AgentGitRun sha = AgentGit(path, { "rev-parse", "HEAD" });
			seed.shas.push_back(sha.output);
		}
		if (failure.empty())
		{
			const AgentGitRun moved = AgentGit(repoRoot, { "update-ref", "refs/heads/" + branch, seed.shas.back() });
			if (!moved.ok)
				failure = moved.Text();
		}
		RemoveWorktree(repoRoot, path);
		if (!failure.empty())
		{
			seed.error = failure;
			seed.shas.clear();
		}
		return seed;
	}

	// ---- the job -------------------------------------------------------------------------------------------------------------------------

	namespace
	{
		const char* BuildText(const BisectBuildResult& build)
		{
			return (build.ok ? "ok" : "failed");
		}

		// checkout -> build -> run the one test in the worktree; the row for the table. A stop reason ("" none) when nothing can be tried at all.
		struct Probe
		{
			BisectTry row;
			bool unavailable = false;
			std::string problem;   // checkout failed
			std::string note;
		};

		Probe TryCommit(BisectJobState& state, const std::string& role, int index, const std::string& sha, const std::string& subject)
		{
			const auto started = std::chrono::steady_clock::now();
			Probe probe;
			probe.row.role = role;
			probe.row.index = index;
			probe.row.sha = sha;
			probe.row.subject = subject;
			probe.row.build = "not built";
			probe.row.test = "not run";
			const AgentGitRun checkout = AgentGit(state.worktree, { "checkout", "--detach", "--quiet", sha }, std::chrono::seconds(300));
			if (!checkout.ok)
			{
				probe.problem = "git could not check out " + Short(sha) + " in the bisect worktree: " + checkout.Text();
				probe.row.millis = Millis(started);
				return probe;
			}
			const BisectExecutor& executor = state.config.executor;
			if (!executor.build || !executor.runTest)
			{
				probe.unavailable = true;
				probe.note = "no build and test executor";
				probe.row.millis = Millis(started);
				return probe;
			}
			const BisectBuildResult build = executor.build(state.worktree, sha);
			probe.row.build = BuildText(build);
			if (build.unavailable)
			{
				probe.unavailable = true;
				probe.note = (build.note.rfind("No build command", 0) == 0 ? build.note : std::string("the build tool is not connected here"));
				probe.row.build = "not built";
			}
			else if (build.ok)
			{
				const BisectTestResult test = executor.runTest(state.worktree, sha, state.config.test);
				if (test.unavailable)
				{
					probe.unavailable = true;
					probe.note = (test.note.rfind("No build command", 0) == 0 ? test.note : std::string("the test tool is not connected here"));
				}
				else if (test.outcome == BisectTestOutcome::Passed)
				{
					probe.row.test = "passed";
					probe.row.verdict = BisectVerdict::Good;
				}
				else if (test.outcome == BisectTestOutcome::Failed)
				{
					probe.row.test = "failed";
					probe.row.verdict = BisectVerdict::Bad;
				}
				else
					probe.row.verdict = BisectVerdict::Skip;
			}
			else
				probe.row.verdict = BisectVerdict::Skip;
			if (probe.note.empty())
				probe.note = build.note;
			probe.row.millis = Millis(started);
			return probe;
		}

		std::string RowResult(const BisectTry& row)
		{
			return "build " + row.build + ", test " + row.test + " -> " + BisectVerdictName(row.verdict) + " (" + std::to_string(row.millis) + " ms)";
		}

		std::string RowInputs(const BisectTry& row)
		{
			return row.role + " " + Short(row.sha) + " " + row.subject;
		}

		AgentJobFinding FindingOf(const BisectResult& result)
		{
			const BisectCommit* commit = result.FirstBadCommit();
			AgentJobFinding finding("bisect", (commit != nullptr && !commit->files.empty() ? commit->files.front() : std::string()), 0, (commit != nullptr ? "error" : "note"),
				BisectHeadline(result));
			finding.id = "bisect@" + result.test;
			finding.evidence = BisectWhy(result);
			finding.source = "rules";
			finding.explainedBy = "rules";
			finding.confidence = (result.end == BisectEnd::FirstBad ? "high" : "low");
			finding.rank = 1;
			finding.symbol = result.test;
			return finding;
		}
	}

	BisectJobHandle MakeBisectJob(const BisectJobConfig& config)
	{
		BisectJobHandle handle;
		if (const std::string problem = BisectInputProblem(config.repoRoot, config.good, config.bad, config.test); !problem.empty())
		{
			handle.error = problem;
			return handle;
		}
		const std::string title = BisectJobTitle(config.test);
		AgentPacket packet;
		packet.jobKind = AgentJobKind::Review;
		packet.taskTitle = title;
		packet.origin.repository = config.repositoryName;
		packet.contextMarkdown = "Find the first commit after `" + config.good + "` up to `" + config.bad + "` at which the test `" + config.test + "` fails.";
		packet.limits.maxSteps = 8;
		packet.limits.tokenBudget = 20000;
		FinishAgentPacket(packet);
		handle.id = AgentSlug(title) + "-" + AgentNewId(packet.contentId + config.good + config.bad + title);

		AgentJobRunSetup setup;
		setup.meta.id = handle.id;
		setup.meta.title = title;
		setup.meta.kind = "review";
		setup.meta.preset = kBisectPreset;
		setup.meta.packetId = packet.contentId;
		setup.meta.executor = "local";
		setup.meta.repo = AgentRepoKey(config.repoRoot);
		setup.meta.started = NowUtc();
		setup.meta.budget = AgentJobBudget::ForKind("review");
		setup.dataFolder = config.dataFolder;
		setup.script.kind = "review";
		setup.script.toolsJob = true;
		setup.script.collectNode = true;
		setup.script.noTokens = true;
		setup.script.stepMillis = 0;
		setup.script.model = "rules";
		for (const std::string& step : BisectStepTitles())
			setup.script.steps.push_back({ step, "", "" });
		setup.stepMillisNow = config.stepMillisNow;

		handle.state = std::make_shared<BisectJobState>();
		handle.state->config = config;
		handle.state->working.test = config.test;
		handle.state->worktreeId = AgentNewId(handle.id);
		const std::shared_ptr<BisectJobState> state = handle.state;
		const auto holder = std::make_shared<std::weak_ptr<AgentJobRun>>();

		const auto stop = [state](BisectEnd end, const std::string& problem)
		{
			state->working.end = end;
			state->working.problem = problem;
			state->stopped = true;
		};

		setup.doStep = [state, holder, stop](int index, std::string&) -> std::string
		{
			const std::shared_ptr<AgentJobRun> run = holder->lock();
			if (!run)
				return "The job is gone";
			const std::vector<std::string> titles = BisectStepTitles();
			const std::string step = titles[static_cast<std::size_t>(index)];
			const BisectJobConfig& config = state->config;
			BisectResult& working = state->working;
			const auto started = std::chrono::steady_clock::now();
			const auto row = [&](const std::string& tool, const std::string& inputs, const std::string& result)
			{
				run->AddToolEntry(step, tool, "read", "allowed", std::string(), inputs, result, Millis(started));
			};
			if (index == 0)
			{
				state->userBefore = AgentReadUserState(config.repoRoot);
				working.good = ResolveCommit(config.repoRoot, config.good);
				working.bad = ResolveCommit(config.repoRoot, config.bad);
				std::string result;
				if (working.good.empty())
					stop(BisectEnd::CannotRun, "The commit " + config.good + " cannot be read in this repository.");
				else if (working.bad.empty())
					stop(BisectEnd::CannotRun, "The commit " + config.bad + " cannot be read in this repository.");
				else if (!AgentGit(config.repoRoot, { "merge-base", "--is-ancestor", working.good, working.bad }).ok || working.good == working.bad)
					stop(BisectEnd::EmptyRange, "The commit " + config.bad + " is not after " + config.good + ", so there is no range to search.");
				else
				{
					const AgentGitRun log = AgentGit(config.repoRoot, { "log", "--first-parent", "--reverse", "--name-only", "--format=%x1e%H%x1f%an%x1f%aI%x1f%s", working.good + ".." + working.bad },
						std::chrono::seconds(120));
					if (!log.ok)
						stop(BisectEnd::CannotRun, "git could not list the commits: " + log.Text());
					else
					{
						working.range = BisectParseGitLog(log.output);
						if (working.range.empty())
							stop(BisectEnd::EmptyRange, "There is no commit between " + config.good + " and " + config.bad + ".");
						else
						{
							state->walk = std::make_unique<BisectWalk>(static_cast<int>(working.range.size()));
							working.budget = state->walk->Budget();
						}
					}
				}
				result = (state->stopped ? "no range: " + working.problem
					: std::to_string(working.range.size()) + (working.range.size() == 1 ? " commit" : " commits") + ", first parent, budget " + std::to_string(working.budget) + " steps");
				row("git.log", Short(working.good.empty() ? config.good : working.good) + ".." + Short(working.bad.empty() ? config.bad : working.bad) + " --first-parent", result);
				return std::string();
			}
			if (state->stopped)
			{
				row(index == 3 ? "bisect.summary" : "bisect.check", "-", "not run: " + BisectHeadline(working));
				if (index == 3)
				{
					RemoveWorktree(config.repoRoot, state->worktree);
					std::lock_guard<std::mutex> guard(state->lock);
					state->worktreeRemoved = true;
				}
				return std::string();
			}
			if (index == 1)
			{
				if (const std::string problem = MakeDetachedWorktree(config.dataFolder, config.repoRoot, "bisect", state->worktreeId, working.bad, state->worktree); !problem.empty())
				{
					stop(BisectEnd::CannotRun, problem);
					row("bisect.check", "worktree", "not run: " + problem);
					return std::string();
				}
				// The good end: the test must pass there. The bad end: it must fail there.
				const BisectCommit* firstOfRange = &working.range.front();
				const std::string goodSubject = "(the commit before " + Short(firstOfRange->sha) + ")";
				Probe good = TryCommit(*state, "good end", -1, working.good, goodSubject);
				{
					// Name the good end by its own subject.
					const AgentGitRun subject = AgentGit(config.repoRoot, { "show", "-s", "--format=%s", working.good });
					if (subject.ok && !subject.output.empty())
						good.row.subject = subject.output;
				}
				working.tries.push_back(good.row);
				row("bisect.check", RowInputs(good.row), RowResult(good.row));
				if (!good.problem.empty())
					stop(BisectEnd::CannotRun, good.problem);
				else if (good.unavailable)
					stop(BisectEnd::CannotRun, UnavailableText(good.note));
				else if (good.row.verdict == BisectVerdict::Bad)
					stop(BisectEnd::GoodNotGood, BisectGoodNotGoodText(good.row.subject));
				else if (good.row.verdict == BisectVerdict::Skip)
					stop(BisectEnd::EndDoesNotBuild, "The commit you named good (" + good.row.subject + ") does not build or its test could not run, so there is nothing to compare with.");
				if (state->stopped)
					return std::string();
				const BisectCommit& tip = working.range.back();
				Probe bad = TryCommit(*state, "bad end", static_cast<int>(working.range.size()) - 1, tip.sha, tip.subject);
				working.tries.push_back(bad.row);
				row("bisect.check", RowInputs(bad.row), RowResult(bad.row));
				if (!bad.problem.empty())
					stop(BisectEnd::CannotRun, bad.problem);
				else if (bad.unavailable)
					stop(BisectEnd::CannotRun, UnavailableText(bad.note));
				else if (bad.row.verdict == BisectVerdict::Good)
					stop(BisectEnd::BadNotBad, BisectBadNotBadText(bad.row.subject));
				else if (bad.row.verdict == BisectVerdict::Skip)
					stop(BisectEnd::EndDoesNotBuild, "The commit you named bad (" + bad.row.subject + ") does not build or its test could not run, so the failure cannot be reproduced.");
				return std::string();
			}
			if (index == 2)
			{
				while (const std::optional<int> next = state->walk->Next())
				{
					std::string which;
					if (run->StopRequested())
					{
						stop(BisectEnd::Stopped, "Stopped by you");
						break;
					}
					if (!run->BudgetLeft(which))
					{
						stop(BisectEnd::BudgetReached, "Budget reached: " + which);
						break;
					}
					const BisectCommit& commit = working.range[static_cast<std::size_t>(*next)];
					Probe probe = TryCommit(*state, "probe", *next, commit.sha, commit.subject);
					working.tries.push_back(probe.row);
					row("bisect.check", RowInputs(probe.row), RowResult(probe.row));
					if (!probe.problem.empty())
					{
						stop(BisectEnd::CannotRun, probe.problem);
						break;
					}
					if (probe.unavailable)
					{
						stop(BisectEnd::CannotRun, UnavailableText(probe.note));
						break;
					}
					state->walk->Record(*next, probe.row.verdict);
				}
				if (!state->stopped)
					BisectFinish(working, *state->walk);
				else if (working.end == BisectEnd::Stopped || working.end == BisectEnd::BudgetReached)
				{
					working.steps = state->walk->Steps();
					working.budget = state->walk->Budget();
				}
				return std::string();
			}
			// Summarize.
			if (working.end == BisectEnd::Running)
				BisectFinish(working, *state->walk);
			RemoveWorktree(config.repoRoot, state->worktree);
			{
				std::lock_guard<std::mutex> guard(state->lock);
				state->worktreeRemoved = true;
			}
			row("bisect.summary", std::to_string(working.tries.size()) + " tried commits", BisectHeadline(working));
			return std::string();
		};
		setup.collect = [state](std::vector<AgentJobFinding>& findings, std::string& note) -> std::string
		{
			auto result = std::make_shared<BisectResult>(state->working);
			result->good = (result->good.empty() ? state->config.good : result->good);
			result->bad = (result->bad.empty() ? state->config.bad : result->bad);
			if (result->end == BisectEnd::Running)
				result->end = BisectEnd::Stopped;
			if (result->budget == 0 && state->walk)
				result->budget = state->walk->Budget();
			const AgentUserState after = AgentReadUserState(state->config.repoRoot);
			findings.push_back(FindingOf(*result));
			note = BisectHeadline(*result);
			{
				std::lock_guard<std::mutex> guard(state->lock);
				state->userStateUnchanged = (!state->userBefore.Valid() || state->userBefore == after);
				state->result = result;
			}
			return note;
		};
		const std::function<void(const AgentJobMeta&)> after = config.onEnd;
		const std::filesystem::path dataFolder = config.dataFolder;
		const std::string id = handle.id;
		setup.onEnd = [state, dataFolder, id, after](const AgentJobMeta& meta)
		{
			std::shared_ptr<const BisectResult> result;
			bool removed = false;
			{
				std::lock_guard<std::mutex> guard(state->lock);
				result = state->result;
				removed = state->worktreeRemoved;
			}
			if (!removed)
			{
				RemoveWorktree(state->config.repoRoot, state->worktree);   // the job stopped before its last step
				std::lock_guard<std::mutex> guard(state->lock);
				state->worktreeRemoved = true;
			}
			if (result)
				BisectJobSaveResult(dataFolder, id, *result);
			if (after)
				after(meta);
		};
		handle.run = std::make_shared<AgentJobRun>(std::move(setup));
		*holder = handle.run;
		if (config.executor.stopCheck)
		{
			const std::weak_ptr<AgentJobRun> weak = handle.run;
			*config.executor.stopCheck = [weak]()
			{
				const std::shared_ptr<AgentJobRun> run = weak.lock();
				return (!run || run->CancelRequested());
			};
		}
		return handle;
	}

	bool BisectJobSaveResult(const std::filesystem::path& dataFolder, const std::string& id, const BisectResult& result)
	{
		const std::filesystem::path folder = AgentJobFolder(dataFolder, id);
		std::error_code error;
		std::filesystem::create_directories(folder, error);
		const std::filesystem::path temporary = folder / "bisect.json.tmp";
		{
			std::ofstream output(temporary, std::ios::binary);
			if (!output)
				return false;
			output << BisectResultToJson(result).dump(2);
		}
		std::filesystem::rename(temporary, folder / "bisect.json", error);
		return !error;
	}

	std::shared_ptr<const BisectResult> BisectJobLoadResult(const std::filesystem::path& dataFolder, const std::string& id)
	{
		std::ifstream input(AgentJobFolder(dataFolder, id) / "bisect.json", std::ios::binary);
		if (!input)
			return nullptr;
		std::stringstream text;
		text << input.rdbuf();
		const Json json = Json::parse(text.str(), nullptr, false);
		if (!json.is_object())
			return nullptr;
		return std::make_shared<const BisectResult>(BisectResultFromJson(json));
	}
}

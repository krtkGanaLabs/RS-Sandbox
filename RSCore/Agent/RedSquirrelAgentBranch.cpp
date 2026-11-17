#include "RedSquirrelAgentBranch.h"

#include <algorithm>
#include <atomic>
#include <cctype>
#include <fstream>
#include <mutex>
#include <optional>
#include <sstream>

#include "RedSquirrelGitService.h"
#include "RedSquirrelHash.h"
#include "RedSquirrelPaths.h"
#include "RedSquirrelProcess.h"

namespace redsquirrel
{
	using Json = nlohmann::json;

	namespace
	{
		AgentOutcome Fail(std::string problem)
		{
			AgentOutcome outcome;
			outcome.ok = false;
			outcome.problem = std::move(problem);
			return outcome;
		}

		AgentOutcome Succeed()
		{
			AgentOutcome outcome;
			outcome.ok = true;
			return outcome;
		}

		std::string TrimEnd(std::string text)
		{
			while (!text.empty() && (text.back() == '\n' || text.back() == '\r' || text.back() == ' ' || text.back() == '\t'))
				text.pop_back();
			return text;
		}

		std::vector<std::string> Lines(const std::string& text)
		{
			std::vector<std::string> lines;
			std::istringstream stream(text);
			std::string line;
			while (std::getline(stream, line))
			{
				if (!line.empty() && line.back() == '\r')
					line.pop_back();
				if (!line.empty())
					lines.push_back(line);
			}
			return lines;
		}

		std::filesystem::path Resolve(const std::filesystem::path& path)
		{
			std::error_code error;
			const std::filesystem::path resolved = std::filesystem::weakly_canonical(path, error);
			return (error ? path.lexically_normal() : resolved);
		}

		bool SameName(const std::filesystem::path& left, const std::filesystem::path& right)
		{
#ifdef _WIN32
			std::string a = ToUtf8(left);
			std::string b = ToUtf8(right);
			std::transform(a.begin(), a.end(), a.begin(), [](unsigned char letter) { return static_cast<char>(std::tolower(letter)); });
			std::transform(b.begin(), b.end(), b.begin(), [](unsigned char letter) { return static_cast<char>(std::tolower(letter)); });
			return (a == b);
#else
			return (left == right);
#endif
		}

		std::string KeyText(const std::filesystem::path& path)
		{
			std::string text = ToUtf8(Resolve(path));
#ifdef _WIN32
			std::transform(text.begin(), text.end(), text.begin(), [](unsigned char letter) { return static_cast<char>(std::tolower(letter)); });
#endif
			return text;
		}

		const char* ReviewNames[] = { "unreviewed", "accepted", "skipped", "edited" };

		// The refs of one job's undo point.
		std::string UndoRef(const AgentJobRecord& record)
		{
			return "refs/agent/" + record.Name() + "/undo";
		}

		std::string TempBranch(const AgentJobRecord& record)
		{
			return "agent-tmp/" + record.Name();
		}

		bool HasIdentityProblem(const std::string& text)
		{
			return (text.find("who you are") != std::string::npos || text.find("empty ident") != std::string::npos || text.find("unable to auto-detect") != std::string::npos
				|| text.find("Author identity unknown") != std::string::npos);
		}

		std::string FirstHunk(const std::filesystem::path& file)
		{
			std::ifstream stream(file, std::ios::binary);
			if (!stream)
				return std::string();
			std::string line;
			std::string hunk;
			bool inside = false;
			int count = 0;
			while (std::getline(stream, line) && count < 60)
			{
				if (!line.empty() && line.back() == '\r')
					line.pop_back();
				if (!inside && line.rfind("<<<<<<<", 0) == 0)
					inside = true;
				if (inside)
				{
					hunk += line + "\n";
					++count;
					if (line.rfind(">>>>>>>", 0) == 0)
						break;
				}
			}
			return TrimEnd(hunk);
		}
	}

	const char* AgentReviewName(AgentReview review)
	{
		return ReviewNames[static_cast<int>(review)];
	}

	int AgentJobRecord::Count(AgentReview review) const
	{
		return static_cast<int>(std::count_if(commits.begin(), commits.end(), [review](const AgentCommitRecord& commit) { return commit.review == review; }));
	}

	int AgentJobRecord::Live() const
	{
		return static_cast<int>(commits.size()) - Count(AgentReview::Skipped);
	}

	Json AgentJobToJson(const AgentJobRecord& record)
	{
		Json commits = Json::array();
		for (const AgentCommitRecord& commit : record.commits)
			commits.push_back({ { "change_id", commit.changeId }, { "sha", commit.sha }, { "subject", commit.subject }, { "body", commit.body }, { "why", commit.why },
				{ "tests_run", commit.testsRun }, { "tests_result", commit.testsResult }, { "files", commit.files }, { "added", commit.added }, { "removed", commit.removed },
				{ "review", AgentReviewName(commit.review) } });
		return { { "version", record.version }, { "id", record.id }, { "slug", record.slug }, { "packet_content_id", record.packetContentId }, { "title", record.title },
			{ "repo_root", record.repoRoot }, { "base_branch", record.baseBranch }, { "base_commit", record.baseCommit }, { "branch", record.branch },
			{ "worktree", record.worktree }, { "status", record.status }, { "step", record.step }, { "total_steps", record.totalSteps }, { "commits", commits },
			{ "worktree_removed", record.worktreeRemoved }, { "branch_deleted", record.branchDeleted }, { "previous_tip", record.previousTip }, { "error", record.error },
			{ "started_at", record.startedAt } };
	}

	bool AgentJobFromJson(const Json& json, AgentJobRecord& record)
	{
		if (!json.is_object() || json.value("version", 0) != 1 || json.value("id", std::string()).empty())
			return false;
		AgentJobRecord read;
		read.id = json.value("id", std::string());
		read.slug = json.value("slug", std::string());
		read.packetContentId = json.value("packet_content_id", std::string());
		read.title = json.value("title", std::string());
		read.repoRoot = json.value("repo_root", std::string());
		read.baseBranch = json.value("base_branch", std::string());
		read.baseCommit = json.value("base_commit", std::string());
		read.branch = json.value("branch", std::string());
		read.worktree = json.value("worktree", std::string());
		read.status = json.value("status", std::string("Running"));
		read.step = json.value("step", 0);
		read.totalSteps = json.value("total_steps", 0);
		read.worktreeRemoved = json.value("worktree_removed", false);
		read.branchDeleted = json.value("branch_deleted", false);
		read.previousTip = json.value("previous_tip", std::string());
		read.error = json.value("error", std::string());
		read.startedAt = json.value("started_at", static_cast<std::int64_t>(0));
		for (const Json& item : json.value("commits", Json::array()))
		{
			AgentCommitRecord commit;
			commit.changeId = item.value("change_id", std::string());
			commit.sha = item.value("sha", std::string());
			commit.subject = item.value("subject", std::string());
			commit.body = item.value("body", std::string());
			commit.why = item.value("why", std::string());
			commit.testsRun = item.value("tests_run", std::string());
			commit.testsResult = item.value("tests_result", std::string("not run"));
			commit.files = item.value("files", std::vector<std::string>());
			commit.added = item.value("added", 0);
			commit.removed = item.value("removed", 0);
			const std::string review = item.value("review", std::string("unreviewed"));
			for (int which = 0; which < 4; ++which)
				if (review == ReviewNames[which])
					commit.review = static_cast<AgentReview>(which);
			read.commits.push_back(std::move(commit));
		}
		if (read.status == "Running" || read.status == "Waiting for you")
			read.status = "Stopped";   // a job cannot go on across a restart: it ends here, its commits stay for review
		record = std::move(read);
		return true;
	}

	// ---- git ---------------------------------------------------------------------------------------------------------------

	namespace
	{
		thread_local AgentGitStats gitStats;
	}

	AgentGitStats AgentGitThreadStats()
	{
		return gitStats;
	}

	AgentGitRun AgentGit(const std::filesystem::path& folder, const std::vector<std::string>& arguments, std::chrono::seconds timeout, const std::string& input)
	{
		// No pager, no prompts, no editor, no signing and paths as they are: git must never wait for a person.
		std::vector<std::string> full = { "-c", "core.pager=", "-c", "credential.interactive=never", "-c", "core.quotepath=false", "-c", "advice.detachedHead=false",
			"-c", "commit.gpgsign=false", "-c", "core.editor=true" };
		full.insert(full.end(), arguments.begin(), arguments.end());
		static const ProcessEnvironment environment = { { "LC_ALL", "C" }, { "LANGUAGE", "C" }, { "GIT_TERMINAL_PROMPT", "0" }, { "GIT_EDITOR", "true" } };
		const auto began = std::chrono::steady_clock::now();
		// Through the folder's service (a worktree has its own): at most three git processes at once; a command that may
		// move a ref clears what the service kept.
		GitRequest request;
		request.args = std::move(full);
		request.input = input;
		request.timeout = timeout;
		request.environment = environment;
		const ProcessResult run = GitServiceFor(folder)->Execute(std::move(request), GitPriority::Normal);
		++gitStats.calls;
		gitStats.seconds += std::chrono::duration<double>(std::chrono::steady_clock::now() - began).count();
		AgentGitRun result;
		result.ok = run.Succeeded();
		result.exitCode = run.exitCode;
		result.output = TrimEnd(run.output);
		result.errors = TrimEnd(run.errors);
		if (run.timedOut)
			result.errors += (result.errors.empty() ? "" : "\n") + std::string("(stopped: git took longer than ") + std::to_string(timeout.count()) + " s)";
		return result;
	}

	AgentUserState AgentReadUserState(const std::filesystem::path& repoRoot)
	{
		AgentUserState state;
		const AgentGitRun branch = AgentGit(repoRoot, { "symbolic-ref", "--quiet", "--short", "HEAD" });
		state.branch = (branch.ok && !branch.output.empty() ? branch.output : std::string("(detached HEAD)"));
		const AgentGitRun head = AgentGit(repoRoot, { "rev-parse", "HEAD" });
		state.head = (head.ok ? head.output : std::string());
		const AgentGitRun status = AgentGit(repoRoot, { "--no-optional-locks", "status", "--porcelain" });
		state.status = (status.ok ? status.output : std::string("(status unreadable)"));
		return state;
	}

	// ---- names and places ----------------------------------------------------------------------------------------------------

	std::string AgentSlug(const std::string& title)
	{
		std::string slug;
		for (const char letter : title)
		{
			const unsigned char value = static_cast<unsigned char>(letter);
			if (std::isalnum(value) != 0 && value < 0x80)
				slug += static_cast<char>(std::tolower(value));
			else if (!slug.empty() && slug.back() != '-')
				slug += '-';
		}
		if (slug.size() > 24)
			slug.resize(24);
		while (!slug.empty() && slug.back() == '-')
			slug.pop_back();
		return (slug.empty() ? std::string("task") : slug);
	}

	std::string AgentNewId(const std::string& seed)
	{
		static std::mutex lock;
		static std::set<std::string> issued;
		static std::uint64_t serial = 0;
		std::lock_guard<std::mutex> guard(lock);
		for (;;)
		{
			Sha256 hash;
			hash.Update(seed);
			hash.Update(std::to_string(std::chrono::system_clock::now().time_since_epoch().count()));
			hash.Update(std::to_string(++serial));
			const std::string id = hash.HexDigest().substr(0, 6);
			if (issued.insert(id).second)
				return id;
		}
	}

	std::string AgentRepoKey(const std::filesystem::path& repoRoot)
	{
		std::filesystem::path name = Resolve(repoRoot).filename();
		if (name.empty())
			name = Resolve(repoRoot).parent_path().filename();
		std::string folder = ToUtf8(name);
		std::string clean;
		for (const char letter : folder)
		{
			const unsigned char value = static_cast<unsigned char>(letter);
			clean += ((std::isalnum(value) != 0 && value < 0x80) || letter == '-' || letter == '_' || letter == '.') ? letter : '_';
		}
		if (clean.empty())
			clean = "repo";
		Sha256 hash;
		hash.Update(KeyText(repoRoot));
		return clean + "-" + hash.HexDigest().substr(0, 8);
	}

	std::filesystem::path AgentRepoFolder(const std::filesystem::path& dataFolder, const std::filesystem::path& repoRoot)
	{
		return dataFolder / "agent" / FromUtf8(AgentRepoKey(repoRoot));
	}

	std::filesystem::path AgentWorktreePath(const std::filesystem::path& dataFolder, const std::filesystem::path& repoRoot, const std::string& slug, const std::string& id)
	{
		return AgentRepoFolder(dataFolder, repoRoot) / FromUtf8(slug + "-" + id);
	}

	bool AgentIsInside(const std::filesystem::path& parent, const std::filesystem::path& child)
	{
		const std::filesystem::path a = Resolve(parent);
		const std::filesystem::path b = Resolve(child);
		auto left = a.begin();
		auto right = b.begin();
		for (; left != a.end(); ++left, ++right)
		{
			if (left->empty())
				continue;   // a trailing separator
			if (right == b.end() || !SameName(*left, *right))
				return false;
		}
		return true;
	}

	// ---- the worktree ---------------------------------------------------------------------------------------------------------

	AgentOutcome AgentCreateWorktree(const std::filesystem::path& dataFolder, AgentJobRecord& record)
	{
		if (record.slug.empty() || record.id.empty() || record.repoRoot.empty())
			return Fail("The job has no name or repository, so no agent branch was made.");
		const std::filesystem::path repo = FromUtf8(record.repoRoot);
		const std::string branch = "agent/" + record.Name();

		const AgentGitRun inside = AgentGit(repo, { "rev-parse", "--is-inside-work-tree" });
		if (!inside.ok || inside.output != "true")
			return Fail("This folder is not a normal git working copy, so no agent branch was made.");
		const AgentGitRun head = AgentGit(repo, { "rev-parse", "--verify", "--quiet", (record.startFrom.empty() ? std::string("HEAD") : record.startFrom) + "^{commit}" });
		if (!head.ok || head.output.empty())
			return Fail(record.startFrom.empty() ? "The repository has no commit that can be read (an empty repository?), so no agent branch was made."
				: "The branch " + record.startFrom + " cannot be read, so no agent branch was made.");
		if (!AgentGit(repo, { "check-ref-format", "refs/heads/" + branch }).ok)
			return Fail("The name " + branch + " is not a valid branch name, so no agent branch was made.");
		if (AgentGit(repo, { "show-ref", "--verify", "--quiet", "refs/heads/" + branch }).ok)
			return Fail("The branch " + branch + " already exists, so no agent branch was made. An existing branch is never reused.");

		const std::filesystem::path path = AgentWorktreePath(dataFolder, repo, record.slug, record.id);
		const AgentGitRun top = AgentGit(repo, { "rev-parse", "--show-toplevel" });
		const std::filesystem::path repoTop = (top.ok && !top.output.empty() ? FromUtf8(top.output) : repo);
		if (AgentIsInside(repoTop, path) || AgentIsInside(repo, path))
			return Fail("The worktree would be inside your repository folder (" + ToUtf8(repoTop) + "), so no agent branch was made.");
		const AgentGitRun worktrees = AgentGit(repo, { "worktree", "list", "--porcelain" });
		for (const std::string& line : Lines(worktrees.output))
			if (line.rfind("worktree ", 0) == 0 && AgentIsInside(FromUtf8(line.substr(9)), path))
				return Fail("The worktree would be inside another worktree of this repository (" + line.substr(9) + "), so no agent branch was made.");
		std::error_code error;
		if (std::filesystem::exists(path, error))
			return Fail("The folder " + ToUtf8(path) + " already exists, so no agent branch was made.");
		std::filesystem::create_directories(path.parent_path(), error);
		if (error)
			return Fail("The folder " + ToUtf8(path.parent_path()) + " could not be made: " + error.message());

		const AgentGitRun branchName = AgentGit(repo, { "symbolic-ref", "--quiet", "--short", "HEAD" });
		const AgentGitRun add = AgentGit(repo, { "worktree", "add", "-b", branch, ToUtf8(path), head.output }, std::chrono::seconds(300));
		if (!add.ok)
		{
			GitReleaseRepository(path);
			std::filesystem::remove_all(path, error);
			AgentGit(repo, { "worktree", "prune" });
			return Fail("git could not make the worktree: " + add.Text());
		}
		record.branch = branch;
		record.worktree = ToUtf8(path);
		record.baseCommit = head.output;
		record.baseBranch = (!record.startFrom.empty() ? record.startFrom : (branchName.ok && !branchName.output.empty() ? branchName.output : std::string("(detached HEAD)")));
		record.worktreeRemoved = false;
		record.branchDeleted = false;
		return Succeed();
	}

	AgentOutcome AgentMakeCommit(AgentJobRecord& record, const AgentCommitSpec& spec)
	{
		if (record.worktree.empty() || record.worktreeRemoved)
			return Fail("There is no agent worktree to commit in.");
		const std::filesystem::path worktree = FromUtf8(record.worktree);
		std::error_code error;
		if (!std::filesystem::exists(worktree, error))
			return Fail("The agent worktree " + record.worktree + " is gone.");
		if (spec.subject.empty() || spec.subject.find('\n') != std::string::npos)
			return Fail("A commit needs a one-line subject.");
		std::vector<std::string> staged = { "add", "--" };
		for (const auto& [relative, content] : spec.files)
		{
			// Every path the executor names stays inside the worktree, and never in git's own folder.
			const std::filesystem::path wanted = FromUtf8(relative);
			for (const std::filesystem::path& part : wanted)
			{
				std::string name = ToUtf8(part);
				std::transform(name.begin(), name.end(), name.begin(), [](unsigned char letter) { return static_cast<char>(std::tolower(letter)); });
				if (name == ".git")
					return Fail("The path " + relative + " is not allowed in an agent commit.");
			}
			const std::optional<std::filesystem::path> target = InsideRoot(worktree, relative);
			if (!target)
				return Fail("The path " + relative + " leaves the agent worktree, so nothing was written.");
			std::filesystem::create_directories(target->parent_path(), error);
			std::ofstream out(*target, std::ios::binary | std::ios::trunc);
			if (!out)
				return Fail("The file " + relative + " could not be written.");
			out << content;
			out.close();
			staged.push_back(relative);
		}
		return CommitStaged(record, spec, staged);
	}

	AgentOutcome AgentCommitWritten(AgentJobRecord& record, const AgentCommitSpec& spec, const std::vector<std::string>& paths)
	{
		if (record.worktree.empty() || record.worktreeRemoved)
			return Fail("There is no agent worktree to commit in.");
		if (paths.empty())
			return Fail("Nothing was changed, so there is nothing to commit.");
		const std::filesystem::path worktree = FromUtf8(record.worktree);
		std::vector<std::string> staged = { "add", "--" };
		for (const std::string& relative : paths)
		{
			// Written by a tool that already checked it; checked again here, because this is the one place that stages.
			const std::optional<std::filesystem::path> target = InsideRoot(worktree, relative);
			if (!target)
				return Fail("The path " + relative + " leaves the agent worktree, so nothing was committed.");
			for (const std::filesystem::path& part : FromUtf8(relative))
			{
				std::string name = ToUtf8(part);
				std::transform(name.begin(), name.end(), name.begin(), [](unsigned char letter) { return static_cast<char>(std::tolower(letter)); });
				if (name == ".git")
					return Fail("The path " + relative + " is not allowed in an agent commit.");
			}
			staged.push_back(relative);
		}
		return CommitStaged(record, spec, staged);
	}

	AgentOutcome CommitStaged(AgentJobRecord& record, const AgentCommitSpec& spec, const std::vector<std::string>& staged)
	{
		if (spec.subject.empty() || spec.subject.find('\n') != std::string::npos)
			return Fail("A commit needs a one-line subject.");
		const std::filesystem::path worktree = FromUtf8(record.worktree);
		const AgentGitRun add = AgentGit(worktree, staged);
		if (!add.ok)
			return Fail("git add failed: " + add.Text());
		const std::string message = spec.subject + (spec.body.empty() ? std::string() : "\n\n" + spec.body) + "\n\nAgent-Job: " + record.Name() + "\n";
		AgentGitRun commit = AgentGit(worktree, { "commit", "-q", "-F", "-" }, std::chrono::seconds(120), message);
		if (!commit.ok && HasIdentityProblem(commit.Text()))   // no git identity set: the commit is the agent's own
			commit = AgentGit(worktree, { "-c", "user.name=RedSquirrel agent", "-c", "user.email=agent@redsquirrel.local", "commit", "-q", "-F", "-" }, std::chrono::seconds(120), message);
		if (!commit.ok)
			return Fail("git commit failed: " + commit.Text());
		const AgentGitRun sha = AgentGit(worktree, { "rev-parse", "HEAD" });
		AgentCommitRecord card;
		card.changeId = "c" + std::to_string(record.commits.size() + 1);
		card.sha = sha.output;
		card.subject = spec.subject;
		card.body = spec.body;
		card.why = spec.why;
		card.testsRun = spec.testsRun;
		card.testsResult = spec.testsResult;
		const AgentGitRun numbers = AgentGit(worktree, { "show", "--numstat", "--format=", "HEAD" });
		for (const std::string& line : Lines(numbers.output))
		{
			const std::size_t first = line.find('\t');
			const std::size_t second = (first == std::string::npos ? std::string::npos : line.find('\t', first + 1));
			if (second == std::string::npos)
				continue;
			try
			{
				const std::string plus = line.substr(0, first);
				const std::string minus = line.substr(first + 1, second - first - 1);
				card.added += (plus == "-" ? 0 : std::stoi(plus));
				card.removed += (minus == "-" ? 0 : std::stoi(minus));
			}
			catch (const std::exception&)
			{
			}
			card.files.push_back(line.substr(second + 1));
		}
		record.commits.push_back(std::move(card));
		return Succeed();
	}

	AgentBranchFacts AgentReadFacts(const AgentJobRecord& record)
	{
		AgentBranchFacts facts;
		std::error_code error;
		facts.worktreeExists = (!record.worktree.empty() && !record.worktreeRemoved && std::filesystem::exists(FromUtf8(record.worktree), error));
		if (record.branch.empty() || record.repoRoot.empty())
			return facts;
		const std::filesystem::path repo = FromUtf8(record.repoRoot);
		facts.branchExists = AgentGit(repo, { "show-ref", "--verify", "--quiet", "refs/heads/" + record.branch }).ok;
		if (!facts.branchExists || record.baseCommit.empty())
			return facts;
		const AgentGitRun log = AgentGit(repo, { "log", "--reverse", "--format=%H%x1f%s", record.baseCommit + ".." + record.branch });
		for (const std::string& line : Lines(log.output))
		{
			const std::size_t split = line.find('\x1f');
			if (split == std::string::npos)
				continue;
			facts.shas.push_back(line.substr(0, split));
			facts.subjects.push_back(line.substr(split + 1));
		}
		facts.commitsBeyondBase = static_cast<int>(facts.shas.size());
		return facts;
	}

	// ---- review -----------------------------------------------------------------------------------------------------------------

	void AgentAccept(AgentJobRecord& record, std::size_t card)
	{
		if (card < record.commits.size() && record.commits[card].review == AgentReview::Unreviewed)
			record.commits[card].review = AgentReview::Accepted;
	}

	int AgentAcceptAllCount(const AgentJobRecord& record)
	{
		int count = 0;
		for (const AgentCommitRecord& commit : record.commits)
			count += (commit.review == AgentReview::Unreviewed && commit.testsResult != "failed") ? 1 : 0;
		return count;
	}

	int AgentAcceptAll(AgentJobRecord& record)
	{
		int accepted = 0;
		for (AgentCommitRecord& commit : record.commits)
			if (commit.review == AgentReview::Unreviewed && commit.testsResult != "failed")
			{
				commit.review = AgentReview::Accepted;
				++accepted;
			}
		return accepted;
	}

	AgentRewriteOutcome AgentRewriteBranch(AgentJobRecord& record, const AgentRewrite& request)
	{
		AgentRewriteOutcome outcome;
		const auto refuse = [&outcome](std::string problem)
		{
			outcome.ok = false;
			outcome.problem = std::move(problem);
			return outcome;
		};
		std::error_code error;
		if (record.worktree.empty() || record.worktreeRemoved || !std::filesystem::exists(FromUtf8(record.worktree), error))
			return refuse("The agent worktree is gone, so the branch cannot be changed. Nothing was changed.");
		const std::filesystem::path worktree = FromUtf8(record.worktree);
		const std::filesystem::path repo = FromUtf8(record.repoRoot);

		std::vector<std::size_t> live;
		for (std::size_t card = 0; card < record.commits.size(); ++card)
			if (record.commits[card].review != AgentReview::Skipped)
				live.push_back(card);
		for (const std::size_t card : request.skip)
			if (std::find(live.begin(), live.end(), card) == live.end())
				return refuse("That commit is not on the agent branch. Nothing was changed.");
		std::map<std::size_t, std::string> subjects;
		for (const auto& [card, text] : request.subjects)
		{
			if (std::find(live.begin(), live.end(), card) == live.end())
				return refuse("That commit is not on the agent branch. Nothing was changed.");
			std::string subject = text.substr(0, text.find('\n'));
			while (!subject.empty() && std::isspace(static_cast<unsigned char>(subject.back())))
				subject.pop_back();
			while (!subject.empty() && std::isspace(static_cast<unsigned char>(subject.front())))
				subject.erase(subject.begin());
			if (subject.empty())
				return refuse("A commit message cannot be empty. Nothing was changed.");
			if (request.skip.count(card) == 0)
				subjects[card] = subject;
		}

		// The record and the branch must agree before anything is rebuilt.
		const AgentBranchFacts before = AgentReadFacts(record);
		if (!before.branchExists)
			return refuse("The branch " + record.branch + " does not exist any more. Nothing was changed.");
		bool agree = (before.shas.size() == live.size());
		for (std::size_t at = 0; agree && at < live.size(); ++at)
			agree = (before.shas[at] == record.commits[live[at]].sha);
		if (!agree)
			return refuse("The agent branch was changed outside RedSquirrel and no longer matches what you reviewed. Nothing was changed.");
		const AgentGitRun onBranch = AgentGit(worktree, { "symbolic-ref", "--quiet", "--short", "HEAD" });
		if (!onBranch.ok || onBranch.output != record.branch)
			return refuse("The agent worktree is not on " + record.branch + ". Nothing was changed.");
		const AgentGitRun dirty = AgentGit(worktree, { "status", "--porcelain" });
		if (!dirty.ok || !dirty.output.empty())
			return refuse("The agent worktree has changes that are not committed. Nothing was changed.");

		std::size_t first = live.size();
		for (std::size_t at = 0; at < live.size(); ++at)
			if (request.skip.count(live[at]) != 0 || subjects.count(live[at]) != 0)
			{
				first = at;
				break;
			}
		if (first == live.size())
		{
			outcome.ok = true;
			return outcome;   // nothing to rebuild
		}
		const std::string parent = (first == 0 ? record.baseCommit : record.commits[live[first - 1]].sha);
		const std::string tip = before.shas.back();

		// The undo point first: the old tip under a ref of its own.
		AgentGit(worktree, { "update-ref", UndoRef(record), tip });
		const std::string temporary = TempBranch(record);
		AgentGit(worktree, { "branch", "-D", temporary });   // a leftover of a crash; fails quietly when there is none

		const auto restore = [&]()
		{
			AgentGit(worktree, { "cherry-pick", "--abort" });
			AgentGit(worktree, { "checkout", "-q", "-f", record.branch });
			AgentGit(worktree, { "branch", "-D", temporary });
			const AgentGitRun now = AgentGit(worktree, { "rev-parse", "HEAD" });
			if (now.ok && now.output != tip)
				AgentGit(worktree, { "reset", "-q", "--hard", tip });
		};

		const AgentGitRun made = AgentGit(worktree, { "checkout", "-q", "-b", temporary, parent });
		if (!made.ok)
		{
			restore();
			return refuse("git could not start the rebuild: " + made.Text() + " Nothing was changed.");
		}
		for (std::size_t at = first; at < live.size(); ++at)
		{
			const std::size_t card = live[at];
			if (request.skip.count(card) != 0)
				continue;
			const AgentGitRun pick = AgentGit(worktree, { "cherry-pick", record.commits[card].sha }, std::chrono::seconds(120));
			if (!pick.ok)
			{
				const AgentGitRun unmerged = AgentGit(worktree, { "diff", "--name-only", "--diff-filter=U" });
				outcome.conflictFiles = Lines(unmerged.output);
				if (!outcome.conflictFiles.empty())
					outcome.conflictHunk = FirstHunk(worktree / FromUtf8(outcome.conflictFiles.front()));
				restore();
				outcome.ok = false;
				outcome.conflict = !outcome.conflictFiles.empty();
				outcome.conflictCard = card;
				outcome.together = request.skip;
				outcome.together.insert(card);
				outcome.problem = (outcome.conflict ? "Skipping this commit conflicts with #" + std::to_string(card + 1) + ". The branch was left as it was."
					: "git could not apply #" + std::to_string(card + 1) + ": " + pick.Text() + " The branch was left as it was.");
				return outcome;
			}
			if (const auto reword = subjects.find(card); reword != subjects.end())
			{
				const AgentGitRun old = AgentGit(worktree, { "log", "-1", "--format=%B", "HEAD" });
				const std::size_t lineEnd = old.output.find('\n');
				const std::string message = reword->second + (lineEnd == std::string::npos ? std::string() : old.output.substr(lineEnd)) + "\n";
				const AgentGitRun amended = AgentGit(worktree, { "commit", "-q", "--amend", "-F", "-" }, std::chrono::seconds(60), message);
				if (!amended.ok)
				{
					restore();
					return refuse("git could not change the message: " + amended.Text() + " The branch was left as it was.");
				}
			}
		}
		const AgentGitRun back = AgentGit(worktree, { "checkout", "-q", record.branch });
		const AgentGitRun moved = back.ok ? AgentGit(worktree, { "reset", "-q", "--hard", temporary }) : back;
		if (!moved.ok)
		{
			restore();
			return refuse("git could not move the branch: " + moved.Text() + " The branch was left as it was.");
		}
		AgentGit(worktree, { "branch", "-D", temporary });

		// The cards follow the rewrite: new shas, the new subjects, the choices.
		const AgentBranchFacts after = AgentReadFacts(record);
		if (after.shas.size() + request.skip.size() != live.size())
		{
			outcome.ok = false;
			outcome.problem = "The branch was rebuilt but its commits do not match the review record; use the undo point " + UndoRef(record) + " (" + tip.substr(0, 12) + ").";
			return outcome;
		}
		std::size_t next = 0;
		for (const std::size_t card : live)
		{
			AgentCommitRecord& commit = record.commits[card];
			if (request.skip.count(card) != 0)
			{
				commit.review = AgentReview::Skipped;
				continue;
			}
			commit.sha = after.shas[next];
			if (subjects.count(card) != 0)
			{
				commit.subject = after.subjects[next];
				commit.review = AgentReview::Edited;
			}
			++next;
		}
		record.previousTip = tip;
		outcome.ok = true;
		return outcome;
	}

	// ---- end of a job -----------------------------------------------------------------------------------------------------------

	AgentOutcome AgentDiscardWorktree(AgentJobRecord& record)
	{
		if (record.worktree.empty() || record.worktreeRemoved)
			return Fail("This job has no worktree to remove.");
		const std::filesystem::path repo = FromUtf8(record.repoRoot);
		const std::filesystem::path worktree = FromUtf8(record.worktree);
		std::error_code error;
		if (std::filesystem::exists(worktree, error))
		{
			GitReleaseRepository(worktree);
			const AgentGitRun removed = AgentGit(repo, { "worktree", "remove", "--force", ToUtf8(worktree) }, std::chrono::seconds(120));
			if (!removed.ok && std::filesystem::exists(worktree, error))
				return Fail("git could not remove the worktree: " + removed.Text());
		}
		AgentGit(repo, { "worktree", "prune" });
		record.worktreeRemoved = true;
		return Succeed();
	}

	AgentOutcome AgentDeleteBranch(AgentJobRecord& record)
	{
		if (record.branch.empty() || record.branchDeleted)
			return Fail("This job has no branch to delete.");
		const std::filesystem::path repo = FromUtf8(record.repoRoot);
		std::error_code error;
		if (!record.worktree.empty() && !record.worktreeRemoved && std::filesystem::exists(FromUtf8(record.worktree), error))
			return Fail("The worktree is still there: use Discard job first, then delete the branch.");
		const AgentGitRun current = AgentGit(repo, { "symbolic-ref", "--quiet", "--short", "HEAD" });
		if (current.ok && current.output == record.branch)
			return Fail("The branch " + record.branch + " is checked out in your folder, so it was not deleted.");
		if (record.branch.rfind("agent/", 0) != 0)
			return Fail("Only branches named agent/... are deleted here.");
		if (AgentGit(repo, { "show-ref", "--verify", "--quiet", "refs/heads/" + record.branch }).ok)
		{
			const AgentGitRun deleted = AgentGit(repo, { "branch", "-D", record.branch });
			if (!deleted.ok)
				return Fail("git could not delete the branch: " + deleted.Text());
		}
		AgentGit(repo, { "update-ref", "-d", UndoRef(record) });
		record.branchDeleted = true;
		return Succeed();
	}

	std::string AgentMergeCommand(const AgentJobRecord& record)
	{
		return "git merge " + record.branch;
	}

	void AgentPruneRecord(AgentJobRecord& record)
	{
		if (record.worktree.empty() || record.worktreeRemoved || record.repoRoot.empty())
			return;
		std::error_code error;
		if (std::filesystem::exists(FromUtf8(record.worktree), error))
			return;
		AgentGit(FromUtf8(record.repoRoot), { "worktree", "prune" });
		record.worktreeRemoved = true;
	}

	// ---- records on disk --------------------------------------------------------------------------------------------------------

	std::filesystem::path AgentRecordFile(const std::filesystem::path& dataFolder, const AgentJobRecord& record)
	{
		return AgentRepoFolder(dataFolder, FromUtf8(record.repoRoot)) / FromUtf8(record.Name() + ".json");
	}

	bool AgentSaveRecord(const std::filesystem::path& dataFolder, const AgentJobRecord& record, std::string& error)
	{
		const std::filesystem::path file = AgentRecordFile(dataFolder, record);
		std::error_code code;
		std::filesystem::create_directories(file.parent_path(), code);
		const std::filesystem::path temporary = file.parent_path() / FromUtf8(record.Name() + ".json.tmp");
		{
			std::ofstream out(temporary, std::ios::binary | std::ios::trunc);
			if (!out)
			{
				error = "The job record could not be written to " + ToUtf8(temporary);
				return false;
			}
			out << AgentJobToJson(record).dump(1);
		}
		std::filesystem::rename(temporary, file, code);
		if (code)
		{
			error = "The job record could not be saved: " + code.message();
			return false;
		}
		return true;
	}

	std::vector<AgentJobRecord> AgentLoadRecords(const std::filesystem::path& dataFolder, const std::filesystem::path& repoRoot)
	{
		std::vector<AgentJobRecord> records;
		std::error_code code;
		const std::filesystem::path folder = AgentRepoFolder(dataFolder, repoRoot);
		if (!std::filesystem::is_directory(folder, code))
			return records;
		for (const std::filesystem::directory_entry& entry : std::filesystem::directory_iterator(folder, code))
		{
			if (!entry.is_regular_file(code) || entry.path().extension() != ".json")
				continue;
			std::ifstream in(entry.path(), std::ios::binary);
			std::stringstream text;
			text << in.rdbuf();
			const Json json = Json::parse(text.str(), nullptr, false);
			AgentJobRecord record;
			if (!json.is_discarded() && AgentJobFromJson(json, record))
				records.push_back(std::move(record));
		}
		std::sort(records.begin(), records.end(), [](const AgentJobRecord& left, const AgentJobRecord& right)
			{
				return (left.startedAt != right.startedAt ? left.startedAt < right.startedAt : left.Name() < right.Name());
			});
		return records;
	}

	// ---- the Task job -----------------------------------------------------------------------------------------------------------

	std::vector<AgentTaskStep> AgentStubSteps(int commits, const std::string& jobName)
	{
		std::vector<AgentTaskStep> steps;
		for (int number = 1; number <= commits; ++number)
		{
			const std::string n = std::to_string(number);
			AgentTaskStep step;
			step.title = "Stub change " + n;
			step.commit.subject = "feat(stub): change " + n;
			step.commit.body = "Why: scripted step " + n + " changes src/Stub" + n + ".cpp so the review has a real commit to read.";
			step.commit.why = "Scripted step " + n + ": adds src/Stub" + n + ".cpp, the story's change " + n + ".";
			step.commit.testsRun = "StubTests: 1 passed";
			step.commit.testsResult = "passed";
			step.commit.files.push_back({ "src/Stub" + n + ".cpp", "// scripted change " + n + (jobName.empty() ? std::string() : " of job " + jobName) + "\nint Stub" + n + "()\n{\n\treturn " + n + ";\n}\n" });
			steps.push_back(std::move(step));
		}
		return steps;
	}

	AgentPacket AgentMakeTaskPacket(const std::string& repository, const std::string& branch, const std::string& title, const std::string& notes, int steps)
	{
		AgentPacket packet;
		packet.jobKind = AgentJobKind::Task;
		packet.jobMode = "step";
		packet.taskTitle = title;
		packet.taskText = notes;
		packet.origin.repository = repository;
		packet.origin.branch = branch;
		packet.contextMarkdown = "Task on branch `" + branch + "`: " + title;
		packet.limits.maxSteps = steps;
		packet.limits.allowedTools = { "read", "change" };
		FinishAgentPacket(packet);
		return packet;
	}

	AgentOutcome AgentRunStep(AgentJobRecord& record, const std::filesystem::path& dataFolder, const AgentTaskStep& step, JobCore& core, bool finishAtLast)
	{
		if (record.Finished())
			return Fail("The job is over.");
		const auto failed = [&](const AgentOutcome& why)
		{
			record.status = "Failed";
			record.error = why.problem;
			core.Emit({ JobEvent::Kind::Failed, record.step, why.problem, Json::object() });
			return why;
		};
		const int index = record.step + 1;
		if (record.worktree.empty())
		{
			// The first change: the checks, then the branch and its worktree.
			const AgentOutcome made = AgentCreateWorktree(dataFolder, record);
			if (!made.ok)
				return failed(made);
		}
		const AgentOutcome committed = AgentMakeCommit(record, step.commit);
		if (!committed.ok)
			return failed(committed);
		record.step = index;
		const AgentCommitRecord& card = record.commits.back();
		core.Emit({ JobEvent::Kind::Step, index, "Step " + std::to_string(index) + " of " + std::to_string(record.totalSteps) + ": " + step.title, Json::object() });
		core.Emit({ JobEvent::Kind::Commit, index, card.subject, { { "sha", card.sha }, { "subject", card.subject } } });
		core.Emit({ JobEvent::Kind::Journal, index, card.why, { { "attempt", 1 }, { "state", "done" }, { "tokens", 0 },
			{ "note", card.why + (card.testsRun.empty() ? std::string() : " Tests: " + card.testsRun) } } });
		if (index >= record.totalSteps && finishAtLast)
		{
			record.status = "Done";
			core.Emit({ JobEvent::Kind::Done, index, "Done", Json::object() });
		}
		else
			record.status = "Waiting for you";
		return Succeed();
	}

	void AgentFinishJob(AgentJobRecord& record, JobCore& core, const std::string& status, const std::string& error)
	{
		if (record.Finished())
			return;
		record.status = status;
		if (status == "Done")
			core.Emit({ JobEvent::Kind::Done, record.step, "Done", Json::object() });
		else if (status == "Failed")
		{
			record.error = error;
			core.Emit({ JobEvent::Kind::Failed, record.step, error, Json::object() });
		}
		else
		{
			record.status = "Stopped";
			core.Emit({ JobEvent::Kind::Stopped, record.step, "Stopped", Json::object() });
		}
	}

	void AgentStopJob(AgentJobRecord& record, JobCore& core)
	{
		if (record.Finished())
			return;
		record.status = "Stopped";
		core.Emit({ JobEvent::Kind::Stopped, record.step, "Stopped", Json::object() });
	}
}

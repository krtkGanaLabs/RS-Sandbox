#include "RedSquirrelGitStatus.h"

#include <algorithm>
#include <cstdlib>
#include <exception>
#include <limits>
#include <set>
#include <sstream>
#include <string>

#include "RedSquirrelGitRunCache.h"
#include "RedSquirrelLog.h"
#include "RedSquirrelProcess.h"
#include "RedSquirrelTaskHub.h"

namespace redsquirrel
{
	namespace
	{
		struct Output
		{
			bool ok = false;
			std::string text;
		};

		Output Git(const std::filesystem::path& root, const std::vector<std::string>& arguments,
			std::chrono::milliseconds timeout = std::chrono::seconds(20), GitPriority priority = GitPriority::Normal)
		{
			GitRequest request;
			request.args = arguments;
			request.timeout = timeout;
			request.environment = {};   // the service's default (LC_ALL=C), shared with the other readers
			const ProcessResult run = GitServiceFor(root)->ExecuteCached(std::move(request), priority);
			return { run.Succeeded(), run.Succeeded() ? run.output : run.errors };
		}

		bool HasRow(const std::vector<BranchRefRow>& rows, const std::string& reference)
		{
			return std::any_of(rows.begin(), rows.end(), [&](const BranchRefRow& row) { return (row.reference == reference); });
		}

		std::string Trimmed(std::string text)
		{
			while (!text.empty() && (text.back() == '\n' || text.back() == '\r' || text.back() == ' '))
				text.pop_back();
			return text;
		}

		std::vector<std::string> Lines(const std::string& text)
		{
			std::vector<std::string> lines;
			std::istringstream stream(text);
			for (std::string line; std::getline(stream, line);)
			{
				if (!line.empty() && line.back() == '\r')
					line.pop_back();
				lines.push_back(line);
			}
			return lines;
		}

		std::vector<std::string> Fields(const std::string& line)
		{
			std::vector<std::string> fields;
			std::istringstream split(line);
			for (std::string field; std::getline(split, field, '\t');)
				fields.push_back(field);
			return fields;
		}

		// "[ahead 3, behind 1]" -> 3 and 1. A number too big for an int is cut at the biggest one (atoi would be undefined there).
		void Track(const std::string& text, int& ahead, int& behind)
		{
			const auto number = [&](const char* word) {
				const std::size_t at = text.find(word);
				if (at == std::string::npos)
					return 0;
				const long value = std::strtol(text.c_str() + at + std::char_traits<char>::length(word), nullptr, 10);
				return static_cast<int>((std::clamp)(value, 0L, static_cast<long>((std::numeric_limits<int>::max)())));
			};
			ahead = number("ahead ");
			behind = number("behind ");
		}

		std::filesystem::file_time_type Newest(const std::filesystem::path& folder)
		{
			std::error_code error;
			std::filesystem::file_time_type newest{};
			for (const char* name : { "HEAD", "index", "FETCH_HEAD", "ORIG_HEAD", "logs/HEAD" })
			{
				const auto time = std::filesystem::last_write_time(folder / name, error);
				if (!error && time > newest)
					newest = time;
			}
			return newest;
		}
	}

	std::string Ago(std::chrono::system_clock::time_point when, std::chrono::system_clock::time_point now)
	{
		const long long seconds = std::chrono::duration_cast<std::chrono::seconds>(now - when).count();
		if (seconds < 60)
			return "just now";
		if (seconds < 3600)
			return (std::to_string(seconds / 60) + " min ago");
		if (seconds < 86400)
			return (std::to_string(seconds / 3600) + " h ago");
		return (std::to_string(seconds / 86400) + " days ago");
	}

	GitStatus::GitStatus(std::filesystem::path root) : root(std::move(root))
	{
		const Output folder = Git(this->root, { "rev-parse", "--absolute-git-dir" });
		if (folder.ok)
			gitFolder = std::filesystem::path(Trimmed(folder.text));
		else if (folder.text.rfind("Could not start", 0) == 0)
			startProblem = Trimmed(folder.text);   // git is not installed or not on the PATH: not the same as "not a repository"
	}

	bool GitStatus::Busy() const
	{
		if (gitFolder.empty())
			return false;
		std::error_code error;
		for (const char* name : { "index.lock", "HEAD.lock", "MERGE_HEAD", "REBASE_HEAD", "CHERRY_PICK_HEAD", "rebase-merge", "rebase-apply" })
			if (std::filesystem::exists(gitFolder / name, error))
				return true;
		return false;
	}

	static double QuietSecondsOf(const std::filesystem::path& gitFolder)
	{
		const auto newest = Newest(gitFolder);
		const auto now = std::filesystem::file_time_type::clock::now();
		return std::chrono::duration<double>(now - newest).count();
	}

	double GitStatus::QuietSeconds() const
	{
		return (gitFolder.empty() ? 0.0 : QuietSecondsOf(gitFolder));
	}

	std::string PreferRemoteBranch(const std::filesystem::path& root, const std::string& name, GitRunCache* cache)
	{
		if (name.empty() || name.rfind("origin/", 0) == 0 || name.rfind("refs/", 0) == 0 || name.rfind("HEAD", 0) == 0)
			return name;
		const std::string remote = "origin/" + name;
		const std::vector<std::string> arguments = { "rev-parse", "--verify", "--quiet", remote + "^{commit}" };
		const auto exists = [&]
		{
			// One list of the branch names answers every name (the service keeps it until .git changes); git is asked about this
			// one name only when the list cannot be read.
			std::set<std::string> names;
			if (ReadBranchRefNames(root, names))
				return GitAnswer{ names.count("refs/remotes/" + remote) != 0, std::string() };
			return GitAnswer{ Git(root, arguments).ok, std::string() };
		};
		return ((cache != nullptr ? cache->Answer(arguments, exists) : exists()).ok ? remote : name);
	}

	bool ReadBranchRefNames(const std::filesystem::path& root, std::set<std::string>& names)
	{
		names.clear();
		const Output listed = Git(root, { "for-each-ref", "--format=%(refname)", "refs/heads", "refs/remotes" });
		if (!listed.ok)
			return false;
		for (const std::string& line : Lines(listed.text))
			if (!line.empty())
				names.insert(line);
		return true;
	}

	GitRequest BranchRefsRequest()
	{
		GitRequest request;
		request.args = { "for-each-ref", "--sort=-committerdate",
			"--format=%(refname)%1f%(refname:short)%1f%(objectname:short)%1f%(committerdate:relative)%1f%(upstream:short)%1f%(upstream:track)%1f%(HEAD)",
			"refs/heads", "refs/remotes" };
		return request;
	}

	std::vector<BranchRefRow> ParseBranchRefRows(const std::string& text)
	{
		std::vector<BranchRefRow> rows;
		for (const std::string& line : Lines(text))
		{
			std::vector<std::string> fields;
			std::size_t start = 0;
			for (std::size_t at = line.find('\x1f'); at != std::string::npos; at = line.find('\x1f', start))
			{
				fields.push_back(line.substr(start, at - start));
				start = at + 1;
			}
			fields.push_back(line.substr(start));
			if (fields.size() < 7)
				continue;
			BranchRefRow row;
			row.reference = fields[0];
			row.shortName = fields[1];
			row.commit = fields[2];
			row.when = fields[3];
			row.upstream = fields[4];
			row.track = fields[5];
			row.current = (fields[6] == "*");
			rows.push_back(std::move(row));
		}
		return rows;
	}

	std::vector<BranchRefRow> ReadBranchRefRows(const std::filesystem::path& root, GitPriority priority, bool& ok, std::string& text)
	{
		const ProcessResult run = GitServiceFor(root)->ExecuteCached(BranchRefsRequest(), priority);
		ok = run.Succeeded();
		text = ok ? run.output : (run.errors.empty() ? run.output : run.errors);
		return (ok ? ParseBranchRefRows(run.output) : std::vector<BranchRefRow>());
	}

	GitBranchList ParseBranchRefs(const std::string& text)
	{
		GitBranchList branches;
		for (const std::string& line : Lines(text))
		{
			const std::vector<std::string> fields = Fields(line);
			if (fields.size() < 4)
				continue;
			GitBranch branch;
			const std::string& reference = fields[0];
			if (reference.rfind("refs/heads/", 0) == 0)
				branch.name = reference.substr(11);
			else if (reference.rfind("refs/remotes/", 0) == 0)
			{
				branch.name = reference.substr(13);
				branch.remote = true;
				if (branch.name.size() >= 5 && branch.name.compare(branch.name.size() - 5, 5, "/HEAD") == 0)
					continue;
			}
			else
				continue;
			Track(fields[1], branch.ahead, branch.behind);
			branch.when = fields[2];
			branch.current = fields[3] == "*";
			(branch.remote ? branches.remote : branches.local).push_back(std::move(branch));
		}
		return branches;
	}

	PorcelainStatus ParsePorcelainStatus(const std::string& text)
	{
		PorcelainStatus status;
		for (const std::string& line : Lines(text))
		{
			if (line.rfind("## ", 0) == 0)
			{
				std::string branch = line.substr(3);
				const std::string noCommits = "No commits yet on ";
				if (branch.rfind(noCommits, 0) == 0)
					branch = branch.substr(noCommits.size());
				status.branch = branch.substr(0, (std::min)(branch.find("..."), branch.find(' ')));
			}
			else if (line.size() > 3)
			{
				std::string file = line.substr(3);
				const std::size_t arrow = file.find(" -> ");
				status.files.push_back(arrow == std::string::npos ? file : file.substr(arrow + 4));
			}
		}
		return status;
	}

	GitSnapshot GitStatus::Read(GitPriority priority) const
	{
		GitSnapshot snapshot;
		if (gitFolder.empty())
		{
			snapshot.error = (startProblem.empty() ? "Not a git repository" : startProblem);
			return snapshot;
		}
		snapshot.repository = true;
		snapshot.busy = Busy();
		// The branches (one command, shared with the Git place and the focus) and the changed files run together.
		std::vector<GitRequest> first;
		first.push_back(BranchRefsRequest());
		GitRequest changedRequest;
		changedRequest.args = { "status", "--porcelain", "--untracked-files=no" };
		changedRequest.reuseFor = std::chrono::seconds(3);   // the watcher and the status line read this often; a few seconds old is fine there
		first.push_back(std::move(changedRequest));
		const std::vector<ProcessResult> firstResults = GitServiceFor(root)->ExecuteMany(std::move(first), priority);
		const std::vector<BranchRefRow> rows = ParseBranchRefRows(firstResults[0].Succeeded() ? firstResults[0].output : std::string());

		for (const BranchRefRow& row : rows)
			if (row.current && !row.Remote())
				snapshot.branch = row.reference.substr(11);
		if (snapshot.branch.empty())
		{
			// Detached, or nothing committed yet: ask git as before.
			const Output head = Git(root, { "rev-parse", "--abbrev-ref", "HEAD" }, std::chrono::seconds(20), priority);
			snapshot.branch = Trimmed(head.text);
			if (snapshot.branch == "HEAD")
				snapshot.branch = Trimmed(Git(root, { "rev-parse", "--short", "HEAD" }, std::chrono::seconds(20), priority).text);
		}

		const bool rowsOk = firstResults[0].Succeeded();
		for (const char* candidate : { "main", "master", "develop" })
		{
			const std::string name = candidate;
			const bool remoteRow = HasRow(rows, "refs/remotes/origin/" + name);
			const std::string preferred = (rowsOk ? (remoteRow ? "origin/" + name : name) : PreferRemoteBranch(root, name));
			// With the branch list in hand a name is a base when it is a branch; only without the list does git get asked.
			const bool exists = (rowsOk ? (remoteRow || HasRow(rows, "refs/heads/" + name))
				: Git(root, { "rev-parse", "--verify", "--quiet", preferred }, std::chrono::seconds(20), priority).ok);
			if (exists)
			{
				snapshot.base = preferred;
				break;
			}
		}
		if (!snapshot.base.empty() && snapshot.base != snapshot.branch)
		{
			const Output counts = Git(root, { "rev-list", "--left-right", "--count", snapshot.base + "...HEAD" }, std::chrono::seconds(20), priority);
			if (counts.ok)
			{
				std::istringstream numbers(counts.text);
				numbers >> snapshot.behindBase >> snapshot.aheadOfBase;
			}
		}

		for (const std::string& line : Lines(firstResults[1].Succeeded() ? firstResults[1].output : firstResults[1].errors))
			if (!line.empty())
				++snapshot.uncommitted;

		for (const BranchRefRow& row : rows)
		{
			GitBranch branch;
			branch.remote = row.Remote();
			branch.name = row.reference.substr(branch.remote ? 13 : 11);
			if (branch.remote && branch.name.size() >= 5 && branch.name.compare(branch.name.size() - 5, 5, "/HEAD") == 0)
				continue;
			Track(row.track, branch.ahead, branch.behind);
			branch.when = row.when;
			branch.current = row.current;
			(branch.remote ? snapshot.remote : snapshot.local).push_back(std::move(branch));
		}

		std::error_code error;
		const auto fetched = std::filesystem::last_write_time(gitFolder / "FETCH_HEAD", error);
		if (!error)
		{
			const auto now = std::filesystem::file_time_type::clock::now();
			const auto age = std::chrono::duration_cast<std::chrono::seconds>(now - fetched);
			snapshot.lastFetch = Ago(std::chrono::system_clock::now() - age, std::chrono::system_clock::now());
		}
		return snapshot;
	}

	bool GitStatus::Fetch(std::string& error) const
	{
		if (Busy())
		{
			error = "Git is busy in this repository; fetch waits";
			return false;
		}
		// Fetch only updates remote branches: the working tree, the index and the current branch are untouched.
		const Output fetched = Git(root, { "fetch", "--prune", "--quiet", "--no-recurse-submodules" }, std::chrono::seconds(120), GitPriority::Background);
		if (!fetched.ok)
			error = Trimmed(fetched.text);
		return fetched.ok;
	}

	GitWatcher::~GitWatcher()
	{
		Stop();
	}

	void GitWatcher::Start(const std::filesystem::path& root)
	{
		Stop();
		status = std::make_unique<GitStatus>(root);
		{
			std::lock_guard lock(mutex);
			stopping = false;
			refresh = true;
		}
		worker = std::thread([this] { Run(); });
	}

	void GitWatcher::Stop()
	{
		{
			std::lock_guard lock(mutex);
			stopping = true;
		}
		wake.notify_all();
		if (worker.joinable())
			worker.join();
		if (fetchWorker.joinable())
			fetchWorker.join();
	}

	void GitWatcher::StartFetch()
	{
		if (fetchWorker.joinable())
			fetchWorker.join();   // the last one has ended: fetching is false
		fetching = true;
		fetchWorker = std::thread([this]
		{
			std::string error;
			try
			{
				ScopedTask task(TaskHub::Instance(), "Git fetch", TaskKind::Git);   // git itself cannot be stopped half way
				status->Fetch(error);
				if (!error.empty())
					task.End(TaskState::Failed, error);
			}
			catch (const std::exception& problem)
			{
				Log(LogLevel::Warning, std::string("Fetching git failed once: ") + problem.what());
			}
			fetching = false;
			{
				std::lock_guard lock(mutex);
				lastError = error;
				refresh = true;   // read the branches again now that the fetch moved them
			}
			wake.notify_all();
		});
	}

	GitSnapshot GitWatcher::Snapshot() const
	{
		std::lock_guard lock(mutex);
		return snapshot;
	}

	std::string GitWatcher::LastFetch() const
	{
		std::lock_guard lock(mutex);
		return snapshot.lastFetch;
	}

	std::string GitWatcher::LastError() const
	{
		std::lock_guard lock(mutex);
		return lastError;
	}

	void GitWatcher::RefreshSoon()
	{
		{
			std::lock_guard lock(mutex);
			refresh = true;
		}
		wake.notify_all();
	}

	void GitWatcher::FetchNow()
	{
		{
			std::lock_guard lock(mutex);
			fetchRequested = true;
		}
		wake.notify_all();
	}

	void GitWatcher::SetAutoFetch(std::chrono::seconds every)
	{
		autoFetchSeconds = every.count();
		wake.notify_all();
	}

	void GitWatcher::Run()
	{
		constexpr double kQuietBeforeFetch = 30.0;
		auto lastRead = std::chrono::steady_clock::time_point{};
		while (true)
		{
			bool doRead = false;
			bool doFetch = false;
			{
				std::unique_lock lock(mutex);
				wake.wait_for(lock, std::chrono::seconds(5), [&] { return stopping || refresh || fetchRequested; });
				if (stopping)
					return;
				const auto now = std::chrono::steady_clock::now();
				doRead = refresh || now - lastRead > std::chrono::seconds(15);
				const long long every = autoFetchSeconds.load();
				doFetch = fetchRequested || (every > 0 && now - lastFetchTry > std::chrono::seconds(every));
				refresh = false;
			}
			try
			{
				if (doFetch)
				{
					// Automatic fetches wait for a quiet repository; one the person asked for runs now unless git is busy.
					bool asked = false;
					{
						std::lock_guard lock(mutex);
						asked = fetchRequested;
					}
					if (asked || (!status->Busy() && status->QuietSeconds() > kQuietBeforeFetch))
					{
						// The fetch runs on its own thread: the snapshot reads below go on while it runs (a big repository can take
						// many seconds to fetch). The request counts as handled now, so the wait above does not spin on it.
						if (!fetching.load())
							StartFetch();
						std::lock_guard lock(mutex);
						fetchRequested = false;
						lastFetchTry = std::chrono::steady_clock::now();
					}
				}
				if (doRead)
				{
					GitSnapshot fresh = status->Read(GitPriority::Background);
					lastRead = std::chrono::steady_clock::now();
					std::lock_guard lock(mutex);
					snapshot = std::move(fresh);
				}
			}
			catch (const std::exception& problem)
			{
				// A throw here would end the process; the watcher tries again at the next look.
				Log(LogLevel::Warning, std::string("Watching git failed once: ") + problem.what());
				std::lock_guard lock(mutex);
				fetchRequested = false;
				lastFetchTry = std::chrono::steady_clock::now();
			}
		}
	}
}

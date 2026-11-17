#include "RedSquirrelGitPlace.h"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cstdlib>
#include <optional>
#include <sstream>

#include "RedSquirrelBranchReplay.h"
#include "RedSquirrelGitService.h"
#include "RedSquirrelGitStatus.h"
#include "RedSquirrelProcess.h"

namespace redsquirrel
{
	namespace
	{
		struct Output
		{
			bool ok = false;
			std::string text;
		};

		// No pager, no prompts, paths as they are.
		GitRequest PlaceRequest(const std::vector<std::string>& arguments, std::chrono::seconds timeout = std::chrono::seconds(60))
		{
			GitRequest request;
			request.args = { "-c", "core.pager=", "-c", "credential.interactive=never", "-c", "core.quotepath=false" };
			request.args.insert(request.args.end(), arguments.begin(), arguments.end());
			request.timeout = timeout;
			request.environment = { { "LC_ALL", "C" }, { "LANGUAGE", "C" } };
			return request;
		}

		Output ToOutput(const ProcessResult& run)
		{
			return { run.Succeeded(), HideCredentials(run.Succeeded() ? run.output : (run.errors.empty() ? run.output : run.errors)) };
		}

		// Read-only commands are answered from the service's cache while .git has not changed; others (branch -D) run at once.
		Output Git(const std::filesystem::path& root, const std::vector<std::string>& arguments, std::chrono::seconds timeout = std::chrono::seconds(60),
			GitPriority priority = GitPriority::Normal)
		{
			return ToOutput(GitServiceFor(root)->ExecuteCached(PlaceRequest(arguments, timeout), priority));
		}

		// First line of `status -b`: the branch, its upstream and the counts ("## main...origin/main [ahead 2, behind 1]").
		struct BranchLine
		{
			std::string branch;      // empty when detached
			std::string upstream;    // empty when none or gone
			int ahead = 0;
			int behind = 0;
		};

		BranchLine ParseBranchLine(std::string line)
		{
			BranchLine parsed;
			if (line.rfind("## ", 0) != 0)
				return parsed;
			line = line.substr(3);
			for (const char* unborn : { "No commits yet on ", "Initial commit on " })
				if (line.rfind(unborn, 0) == 0)
				{
					parsed.branch = line.substr(std::char_traits<char>::length(unborn));
					return parsed;
				}
			if (line.rfind("HEAD (no branch)", 0) == 0)
				return parsed;
			const std::size_t dots = line.find("...");
			const std::size_t bracket = line.find(" [");
			if (dots == std::string::npos)
			{
				parsed.branch = line.substr(0, line.find(' '));
				return parsed;
			}
			parsed.branch = line.substr(0, dots);
			parsed.upstream = line.substr(dots + 3, bracket == std::string::npos ? std::string::npos : (bracket > dots + 3 ? bracket - dots - 3 : 0));
			if (bracket != std::string::npos)
			{
				const std::string counts = line.substr(bracket);
				if (counts.find("gone") != std::string::npos)
					parsed.upstream.clear();   // the remote branch is deleted: git has no upstream to compare with
				else
				{
					const auto number = [&counts](const char* word)
					{
						const std::size_t at = counts.find(word);
						return (at == std::string::npos ? 0 : std::atoi(counts.c_str() + at + std::char_traits<char>::length(word)));
					};
					parsed.ahead = number("ahead ");
					parsed.behind = number("behind ");
				}
			}
			return parsed;
		}

		std::string Trim(const std::string& text)
		{
			std::size_t start = 0;
			std::size_t end = text.size();
			while (start < end && std::isspace(static_cast<unsigned char>(text[start])))
				++start;
			while (end > start && std::isspace(static_cast<unsigned char>(text[end - 1])))
				--end;
			return text.substr(start, end - start);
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

		std::vector<std::string> Fields(const std::string& line)
		{
			std::vector<std::string> fields;
			std::string field;
			for (const char character : line)
			{
				if (character == '\x1f')
				{
					fields.push_back(field);
					field.clear();
				}
				else
					field += character;
			}
			fields.push_back(field);
			return fields;
		}

		std::string Lower(std::string text)
		{
			std::transform(text.begin(), text.end(), text.begin(), [](unsigned char character) { return static_cast<char>(std::tolower(character)); });
			return text;
		}

		bool SafeRef(const std::string& ref)
		{
			if (ref.empty() || ref.front() == '-' || ref.find("..") != std::string::npos)
				return false;
			for (const char character : ref)
				if (static_cast<unsigned char>(character) <= ' ')
					return false;
			return true;
		}
	}

	GitOverview ReadGitOverview(const std::filesystem::path& root, GitPriority priority)
	{
		GitOverview overview;
		const std::shared_ptr<GitService> service = GitServiceFor(root);
		// One command for the top folder and the git folder; the rest of the data in one round of parallel commands.
		const Output folders = ToOutput(service->ExecuteCached(PlaceRequest({ "rev-parse", "--show-toplevel", "--absolute-git-dir" }), priority));
		if (!folders.ok)
		{
			overview.error = "Not a git repository";
			return overview;
		}
		overview.repository = true;
		const std::vector<std::string> folderLines = Lines(folders.text);
		overview.top = folderLines.empty() ? std::string() : Trim(folderLines[0]);
		const std::string gitFolder = folderLines.size() > 1 ? Trim(folderLines[1]) : std::string();

		std::vector<GitRequest> round;
		round.push_back(PlaceRequest({ "status", "--porcelain=v1", "-b" }));
		round.push_back(BranchRefsRequest());   // the same command as the branch list: it gives the backups and the short head too
		round.push_back(PlaceRequest({ "remote", "-v" }));
		const std::vector<ProcessResult> results = service->ExecuteMany(std::move(round), priority);

		const Output status = ToOutput(results[0]);
		bool first = true;
		for (const std::string& line : Lines(status.text))
		{
			if (first && line.rfind("## ", 0) == 0)
			{
				const BranchLine parsed = ParseBranchLine(line);
				overview.branch = parsed.branch;
				overview.upstream = parsed.upstream;
				overview.ahead = parsed.ahead;
				overview.behind = parsed.behind;
			}
			else
				overview.dirty.push_back(line);
			first = false;
		}
		const std::vector<BranchRefRow> refs = ParseBranchRefRows(results[1].Succeeded() ? results[1].output : std::string());
		bool onBranch = false;
		for (const BranchRefRow& ref : refs)
		{
			if (ref.current && !ref.Remote())
			{
				overview.head = ref.commit;   // the same short id `rev-parse --short HEAD` gives
				onBranch = true;
			}
			if (!ref.Remote() && ref.reference.rfind("refs/heads/backup/", 0) == 0)
				overview.backups.push_back(ref.shortName);
		}
		std::sort(overview.backups.begin(), overview.backups.end());   // git lists refs by name
		if (!onBranch)
			overview.head = Trim(Git(root, { "rev-parse", "--short", "HEAD" }, std::chrono::seconds(60), priority).text);   // detached, or nothing committed
		for (const std::string& line : Lines(ToOutput(results[2]).text))
		{
			// "origin<TAB>https://host/x (fetch)": the fetch address of each remote, in the order git lists them
			const std::size_t tab = line.find('\t');
			const std::size_t suffix = line.rfind(" (fetch)");
			if (tab == std::string::npos || suffix == std::string::npos || suffix != line.size() - 8)
				continue;
			overview.remotes.push_back({ line.substr(0, tab), StripCredentials(Trim(line.substr(tab + 1, suffix - tab - 1))) });
		}
		std::error_code error;
		const auto fetched = std::filesystem::last_write_time(std::filesystem::path(gitFolder) / "FETCH_HEAD", error);
		if (!gitFolder.empty() && !error)
		{
			const auto seconds = std::chrono::duration_cast<std::chrono::seconds>(std::filesystem::file_time_type::clock::now() - fetched).count();
			overview.lastFetch = seconds < 60 ? "just now" : seconds < 3600 ? std::to_string(seconds / 60) + " min ago"
				: seconds < 86400 ? std::to_string(seconds / 3600) + " h ago" : std::to_string(seconds / 86400) + " days ago";
		}
		return overview;
	}

	std::vector<GitLogEntry> ReadGitHistory(const std::filesystem::path& root, const std::string& base, const GitHistoryFilter& filter, std::string& error, GitPriority priority)
	{
		std::vector<GitLogEntry> entries;
		if (!base.empty() && !SafeRef(base))
		{
			error = "Not a branch name: " + base;
			return entries;
		}
		std::vector<std::string> arguments = { "log", "--date=short", "--format=%H%x1f%h%x1f%an%x1f%ad%x1f%P%x1f%at%x1f%s", "--max-count=" + std::to_string((std::clamp)(filter.most, 1, 5000)) };
		if (filter.firstParent)
			arguments.push_back("--first-parent");
		if (filter.noMerges)
			arguments.push_back("--no-merges");
		arguments.push_back(base.empty() ? std::string("HEAD") : base + "..HEAD");
		arguments.push_back("--");
		const Output log = Git(root, arguments, std::chrono::seconds(60), priority);
		if (!log.ok)
		{
			error = "git log: " + Trim(log.text).substr(0, 300);
			return entries;
		}
		const std::string wanted = Lower(Trim(filter.text));
		for (const std::string& line : Lines(log.text))
		{
			const std::vector<std::string> fields = Fields(line);
			if (fields.size() < 7)
				continue;
			GitLogEntry entry{ fields[0], fields[1], fields[2], fields[3], fields[6], fields[4].find(' ') != std::string::npos };
			entry.when = std::atoll(fields[5].c_str());
			if (!wanted.empty() && Lower(entry.subject).find(wanted) == std::string::npos && Lower(entry.author).find(wanted) == std::string::npos
				&& entry.hash.rfind(wanted, 0) != 0)
				continue;
			entries.push_back(entry);
		}
		return entries;
	}

	std::string ShortAge(long long then, long long now)
	{
		if (then <= 0)
			return {};
		const long long seconds = (std::max)(0LL, now - then);
		if (seconds < 60)
			return "just now";
		if (seconds < 3600)
			return (std::to_string(seconds / 60) + " min ago");
		if (seconds < 86400)
			return (std::to_string(seconds / 3600) + " h ago");
		const long long days = seconds / 86400;
		if (days < 14)
			return (std::to_string(days) + " d ago");
		if (days < 60)
			return (std::to_string(days / 7) + " w ago");
		if (days < 730)
			return (std::to_string(days / 30) + " mo ago");
		return (std::to_string(days / 365) + " y ago");
	}

	std::string ReadGitCommit(const std::filesystem::path& root, const std::string& hash, std::string& error, GitPriority priority)
	{
		if (hash.empty() || hash.find_first_not_of("0123456789abcdef") != std::string::npos)
		{
			error = "Not a commit hash: " + hash;
			return std::string();
		}
		const Output shown = Git(root, { "show", "--stat", "--patch", "--no-color", "--no-ext-diff", "--format=commit %H%nAuthor: %an%nDate:   %ad%n%n    %s%n%n%b", hash, "--" }, std::chrono::seconds(60), priority);
		if (!shown.ok)
		{
			error = "git show: " + Trim(shown.text).substr(0, 300);
			return std::string();
		}
		constexpr std::size_t kMost = 400 * 1024;
		return (shown.text.size() > kMost ? shown.text.substr(0, kMost) + "\n... (cut: the commit is larger than 400 KB)\n" : shown.text);
	}

	std::vector<GitBranchRow> ReadGitBranches(const std::filesystem::path& root, std::string& error, GitPriority priority)
	{
		std::vector<GitBranchRow> rows;
		// One command lists every branch with its upstream, counts and the checked-out mark (shared with the status line).
		bool listed = false;
		std::string text;
		const std::vector<BranchRefRow> refs = ReadBranchRefRows(root, priority, listed, text);
		if (!listed)
		{
			error = "git for-each-ref: " + Trim(HideCredentials(text)).substr(0, 300);
			return rows;
		}
		for (const BranchRefRow& ref : refs)
		{
			if (ref.reference.size() >= 5 && ref.reference.compare(ref.reference.size() - 5, 5, "/HEAD") == 0)
				continue;   // origin/HEAD only points at another branch
			GitBranchRow row;
			row.remote = ref.Remote();
			row.name = ref.shortName;
			row.commit = ref.commit;
			row.when = ref.when;
			row.upstream = ref.upstream;
			row.track = ref.track;
			row.current = (!row.remote && ref.current);
			row.backup = (!row.remote && row.name.rfind("backup/", 0) == 0);
			rows.push_back(row);
		}
		// What would only be reachable through the reflog once it is gone: a backup's commits on no other branch.
		// All the counts are asked together (the service runs a few at a time).
		std::vector<GitRequest> counts;
		std::vector<std::size_t> owners;
		for (std::size_t index = 0; index < rows.size(); ++index)
			if (rows[index].backup)
			{
				counts.push_back(PlaceRequest({ "rev-list", "--count", "refs/heads/" + rows[index].name, "--not", "--exclude=refs/heads/" + rows[index].name, "--branches", "--remotes" }));
				owners.push_back(index);
			}
		if (!counts.empty())
		{
			const std::vector<ProcessResult> answers = GitServiceFor(root)->ExecuteMany(std::move(counts), priority);
			for (std::size_t position = 0; position < owners.size(); ++position)
				rows[owners[position]].unique = (answers[position].Succeeded() ? std::atoi(Trim(answers[position].output).c_str()) : -1);
		}
		return rows;
	}

	std::string StripCredentials(const std::string& url)
	{
		if (url.find("://") != std::string::npos)
			return HideCredentials(url);
		const std::size_t scheme = url.find("://");
		if (scheme == std::string::npos)
			return url;
		const std::size_t hostStart = scheme + 3;
		const std::size_t pathStart = url.find('/', hostStart);
		const std::size_t at = url.rfind('@', pathStart == std::string::npos ? std::string::npos : pathStart);
		if (at == std::string::npos || at < hostStart)
			return url;
		return (url.substr(0, hostStart) + url.substr(at + 1));
	}

	std::string FetchProblem(const std::string& output)
	{
		const std::string text = Lower(output);
		for (const char* sign : { "authentication failed", "could not read username", "could not read password", "terminal prompts disabled",
			"invalid username or password", "401", "403", "permission denied (publickey)" })
			if (text.find(sign) != std::string::npos)
				return "authentication needed: run a fetch once in your terminal, so your credential manager signs in";
		for (const char* sign : { "could not resolve host", "unable to access", "connection timed out", "network is unreachable", "failed to connect" })
			if (text.find(sign) != std::string::npos)
				return "the server cannot be reached: check the network or the VPN";
		if (text.find("does not appear to be a git repository") != std::string::npos || text.find("repository not found") != std::string::npos)
			return "the remote's address does not lead to a repository: check it with git remote -v";
		for (const std::string& line : Lines(output))
			if (line.rfind("fatal:", 0) == 0 || line.rfind("error:", 0) == 0)
				return line;
		return "git fetch failed";
	}

	GitFetchResult FetchRemote(const std::filesystem::path& root, const std::string& remote, const std::function<bool()>& cancelled)
	{
		GitFetchResult result;
		if (remote.empty() || remote.front() == '-' || !Git(root, { "remote", "get-url", "--", remote }).ok)
		{
			result.message = "No remote called " + remote;
			return result;
		}
		// A child process, so a Stop in Activity ends it; no terminal prompt, the credential manager signs in as it always does.
		ChildProcess child;
		std::string error;
		const std::vector<std::string> arguments = { "-c", "core.pager=", "-c", "credential.interactive=never", "-c", "core.askPass=",
			"fetch", "--progress", remote };
		if (!child.Start("git", arguments, root, error, true, { { "LC_ALL", "C" }, { "LANGUAGE", "C" }, { "GIT_TERMINAL_PROMPT", "0" } }))
		{
			result.message = "git could not start: " + error;
			return result;
		}
		// The fetch moves remote-tracking refs behind the service's back: whatever it kept is old once this ends.
		struct InvalidateAtEnd
		{
			const std::filesystem::path& folder;
			~InvalidateAtEnd() { GitInvalidateRepository(folder); }
		} invalidateAtEnd{ root };
		const auto started = std::chrono::steady_clock::now();
		while (true)
		{
			if (cancelled && cancelled())
			{
				child.Stop();
				result.output = HideCredentials(result.output);
				result.cancelled = true;
				result.message = "Stopped";
				return result;
			}
			if (std::chrono::steady_clock::now() - started > std::chrono::minutes(5))
			{
				child.Stop();
				result.message = "git fetch took longer than 5 minutes and was stopped";
				return result;
			}
			if (const std::optional<std::string> line = child.ReadLine(std::chrono::milliseconds(200)); line.has_value())
			{
				if (result.output.size() < 20000)
					result.output += *line + "\n";
				continue;
			}
			if (!child.Running())
				break;
		}
		while (const std::optional<std::string> line = child.ReadLine(std::chrono::milliseconds(50)))
			result.output += *line + "\n";
		child.Stop();
		result.output = HideCredentials(result.output);   // an address in an error may carry a token
		result.ok = child.ExitCode() == 0;
		result.message = result.ok ? "Fetched " + remote : FetchProblem(result.output);
		return result;
	}

	std::string DeleteBackupBranch(const std::filesystem::path& root, const std::string& name)
	{
		if (name.rfind("backup/", 0) != 0 || !BranchNameProblem(name).empty())
			return "Only a local backup/ branch can be deleted here: " + name;
		if (!Git(root, { "rev-parse", "--verify", "--quiet", "refs/heads/" + name }).ok)
			return "There is no local branch " + name;
		const Output current = Git(root, { "symbolic-ref", "--quiet", "--short", "HEAD" });
		if (current.ok && Trim(current.text) == name)
			return name + " is checked out";
		const BranchReplay replay(root);
		if (replay.State().Active() && replay.State().backupBranch == name)
			return name + " is the backup of the replay under way: finish or abort it first";
		const Output deleted = Git(root, { "branch", "-D", name });
		return deleted.ok ? std::string() : "git branch -D failed: " + Trim(deleted.text).substr(0, 300);
	}
}

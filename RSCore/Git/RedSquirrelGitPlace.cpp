#include "RedSquirrelGitPlace.h"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cstdlib>
#include <sstream>

#include "RedSquirrelBranchReplay.h"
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

		// Read-only git: no pager, no prompts, paths as they are.
		Output Git(const std::filesystem::path& root, const std::vector<std::string>& arguments, std::chrono::seconds timeout = std::chrono::seconds(60))
		{
			std::vector<std::string> full = { "-c", "core.pager=", "-c", "credential.interactive=never", "-c", "core.quotepath=false" };
			full.insert(full.end(), arguments.begin(), arguments.end());
			const ProcessResult run = RunProcess("git", full, root, std::string(), timeout);
			return { run.Succeeded(), run.Succeeded() ? run.output : (run.errors.empty() ? run.output : run.errors) };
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

	GitOverview ReadGitOverview(const std::filesystem::path& root)
	{
		GitOverview overview;
		const Output top = Git(root, { "rev-parse", "--show-toplevel" });
		if (!top.ok)
		{
			overview.error = "Not a git repository";
			return overview;
		}
		overview.repository = true;
		overview.top = Trim(top.text);
		const Output branch = Git(root, { "symbolic-ref", "--quiet", "--short", "HEAD" });
		overview.branch = branch.ok ? Trim(branch.text) : std::string();
		overview.head = Trim(Git(root, { "rev-parse", "--short", "HEAD" }).text);
		if (!overview.branch.empty())
		{
			const Output upstream = Git(root, { "rev-parse", "--abbrev-ref", "--symbolic-full-name", overview.branch + "@{upstream}" });
			if (upstream.ok)
			{
				overview.upstream = Trim(upstream.text);
				const Output counts = Git(root, { "rev-list", "--left-right", "--count", "HEAD..." + overview.upstream, "--" });
				if (counts.ok)
				{
					std::istringstream numbers(counts.text);
					numbers >> overview.ahead >> overview.behind;
				}
			}
		}
		for (const std::string& line : Lines(Git(root, { "status", "--porcelain=v1" }).text))
			overview.dirty.push_back(line);
		for (const std::string& line : Lines(Git(root, { "for-each-ref", "--format=%(refname:short)", "refs/heads/backup/" }).text))
			overview.backups.push_back(line);
		return overview;
	}

	std::vector<GitLogEntry> ReadGitHistory(const std::filesystem::path& root, const std::string& base, const GitHistoryFilter& filter, std::string& error)
	{
		std::vector<GitLogEntry> entries;
		if (!base.empty() && !SafeRef(base))
		{
			error = "Not a branch name: " + base;
			return entries;
		}
		std::vector<std::string> arguments = { "log", "--date=short", "--format=%H%x1f%h%x1f%an%x1f%ad%x1f%P%x1f%s", "--max-count=" + std::to_string((std::clamp)(filter.most, 1, 5000)) };
		if (filter.firstParent)
			arguments.push_back("--first-parent");
		if (filter.noMerges)
			arguments.push_back("--no-merges");
		arguments.push_back(base.empty() ? std::string("HEAD") : base + "..HEAD");
		arguments.push_back("--");
		const Output log = Git(root, arguments);
		if (!log.ok)
		{
			error = "git log: " + Trim(log.text).substr(0, 300);
			return entries;
		}
		const std::string wanted = Lower(Trim(filter.text));
		for (const std::string& line : Lines(log.text))
		{
			const std::vector<std::string> fields = Fields(line);
			if (fields.size() < 6)
				continue;
			GitLogEntry entry{ fields[0], fields[1], fields[2], fields[3], fields[5], fields[4].find(' ') != std::string::npos };
			if (!wanted.empty() && Lower(entry.subject).find(wanted) == std::string::npos && Lower(entry.author).find(wanted) == std::string::npos
				&& entry.hash.rfind(wanted, 0) != 0)
				continue;
			entries.push_back(entry);
		}
		return entries;
	}

	std::string ReadGitCommit(const std::filesystem::path& root, const std::string& hash, std::string& error)
	{
		if (hash.empty() || hash.find_first_not_of("0123456789abcdef") != std::string::npos)
		{
			error = "Not a commit hash: " + hash;
			return std::string();
		}
		const Output shown = Git(root, { "show", "--stat", "--patch", "--no-color", "--no-ext-diff", "--format=commit %H%nAuthor: %an%nDate:   %ad%n%n    %s%n%n%b", hash, "--" });
		if (!shown.ok)
		{
			error = "git show: " + Trim(shown.text).substr(0, 300);
			return std::string();
		}
		constexpr std::size_t kMost = 400 * 1024;
		return (shown.text.size() > kMost ? shown.text.substr(0, kMost) + "\n... (cut: the commit is larger than 400 KB)\n" : shown.text);
	}

	std::vector<GitBranchRow> ReadGitBranches(const std::filesystem::path& root, std::string& error)
	{
		std::vector<GitBranchRow> rows;
		const Output current = Git(root, { "symbolic-ref", "--quiet", "--short", "HEAD" });
		const Output refs = Git(root, { "for-each-ref", "--sort=-committerdate",
			"--format=%(refname)%1f%(refname:short)%1f%(objectname:short)%1f%(committerdate:relative)%1f%(upstream:short)%1f%(upstream:track)",
			"refs/heads", "refs/remotes" });
		if (!refs.ok)
		{
			error = "git for-each-ref: " + Trim(refs.text).substr(0, 300);
			return rows;
		}
		for (const std::string& line : Lines(refs.text))
		{
			const std::vector<std::string> fields = Fields(line);
			if (fields.size() < 6 || (fields[0].size() >= 5 && fields[0].compare(fields[0].size() - 5, 5, "/HEAD") == 0))
				continue;   // origin/HEAD only points at another branch
			GitBranchRow row;
			row.remote = fields[0].rfind("refs/remotes/", 0) == 0;
			row.name = fields[1];
			row.commit = fields[2];
			row.when = fields[3];
			row.upstream = fields[4];
			row.track = fields[5];
			row.current = !row.remote && current.ok && Trim(current.text) == row.name;
			row.backup = !row.remote && row.name.rfind("backup/", 0) == 0;
			rows.push_back(row);
		}
		return rows;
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

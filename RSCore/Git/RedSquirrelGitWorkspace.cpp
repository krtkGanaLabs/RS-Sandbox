#include "RedSquirrelGitWorkspace.h"

#include <algorithm>
#include <cctype>
#include <regex>
#include <sstream>

#include "RedSquirrelGitService.h"
#include "RedSquirrelPaths.h"
#include "RedSquirrelProcess.h"

namespace redsquirrel
{
	namespace
	{
		std::string Trim(std::string text)
		{
			while (!text.empty() && std::isspace(static_cast<unsigned char>(text.back())))
				text.pop_back();
			std::size_t start = 0;
			while (start < text.size() && std::isspace(static_cast<unsigned char>(text[start])))
				++start;
			return text.substr(start);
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

		// "a/motion/Axis.cpp\t2026-..." -> "motion/Axis.cpp"; empty for /dev/null.
		std::string DiffPath(std::string path)
		{
			if (const std::size_t tab = path.find('\t'); tab != std::string::npos)
				path.resize(tab);
			path = Trim(path);
			if (path == "/dev/null")
				return {};
			if (path.size() > 2 && (path.rfind("a/", 0) == 0 || path.rfind("b/", 0) == 0))
				path = path.substr(2);
			return path;
		}

		std::string Joined(const std::vector<std::string>& items, std::size_t limit)
		{
			std::string text;
			for (std::size_t index = 0; index < items.size() && index < limit; ++index)
				text += (index == 0 ? "" : ", ") + items[index];
			return text;
		}
	}

	ParsedDiff ParseDiff(const std::string& text)
	{
		ParsedDiff parsed;
		bool inDiff = false;
		for (const std::string& line : Lines(text))
		{
			if (line.rfind("```", 0) == 0)
				continue;   // fences around the diff
			if (!inDiff && (line.rfind("--- ", 0) == 0 || line.rfind("diff --git ", 0) == 0))
				inDiff = true;
			if (!inDiff)
			{
				if (parsed.summary.empty() && !Trim(line).empty())
					parsed.summary = Trim(line);
				continue;
			}
			if (line.rfind("--- ", 0) == 0 || line.rfind("+++ ", 0) == 0)
			{
				const std::string path = DiffPath(line.substr(4));
				bool known = path.empty();
				for (const std::string& file : parsed.files)
					known = known || file == path;
				if (!known)
					parsed.files.push_back(path);
			}
			parsed.patch += line + "\n";
		}
		return parsed;
	}

	std::string CommitMessage(const std::string& summary, const std::vector<std::string>& files)
	{
		static const std::regex teamFormat(R"(^(feat|fix|refactor|test|docs|chore)(\([\w./-]+\))?: \S.{0,99}$)");
		const std::string first = Trim(summary.substr(0, summary.find('\n')));
		if (std::regex_match(first, teamFormat))
			return first;
		const std::string target = files.size() == 1 ? files.front() : std::to_string(files.size()) + " files";
		return ("chore: apply reviewed change to " + target);
	}

	std::string Slug(const std::string& text, std::size_t limit)
	{
		std::string slug;
		for (const char character : text)
		{
			const unsigned char letter = static_cast<unsigned char>(character);
			if (std::isalnum(letter) && letter < 128)
				slug += static_cast<char>(std::tolower(letter));
			else if (!slug.empty() && slug.back() != '-')
				slug += '-';
		}
		if (slug.size() > limit)
			slug.resize(limit);
		while (!slug.empty() && slug.back() == '-')
			slug.pop_back();
		return slug.empty() ? "change" : slug;
	}

	GitWorkspace::GitWorkspace(std::filesystem::path rootToUse) : root(std::move(rootToUse)) {}

	GitWorkspace::GitResult GitWorkspace::Git(const std::vector<std::string>& arguments, const std::string& input) const
	{
		// No prompts and no pager: git must never wait for a person here.
		std::vector<std::string> full = { "-c", "core.pager=", "-c", "credential.interactive=never" };
		full.insert(full.end(), arguments.begin(), arguments.end());
		GitRequest request;
		request.args = std::move(full);
		request.input = input;
		request.timeout = std::chrono::seconds(30);
				// What only depends on refs is answered from the service's cache; everything else runs at once (a command that may move a ref clears the cache).
		const ProcessResult run = GitServiceFor(root)->ExecuteCached(std::move(request), GitPriority::Interactive);
		GitResult result;
		result.ok = run.Succeeded();
		result.output = run.output;   // only the end: a status line starts with a space
		while (!result.output.empty() && std::isspace(static_cast<unsigned char>(result.output.back())))
			result.output.pop_back();
		if (!result.ok)
		{
			std::string reason = Trim(run.errors.empty() ? run.output : run.errors);
			if (reason.size() > 300)
				reason.resize(300);
			result.error = run.timedOut ? "git " + arguments.front() + " took too long" : "git " + arguments.front() + ": " + reason;
		}
		return result;
	}

	bool GitWorkspace::IsRepository() const
	{
		// --show-prefix prints the folder's path below the top level, so a subfolder of an enclosing checkout answers "true\nsub/"
		// (not a repository root: its log and hotspots would be the parent's) and only a real root answers a bare "true".
		return (Git({ "rev-parse", "--is-inside-work-tree", "--show-prefix" }).output == "true");
	}

	std::string GitWorkspace::Problem() const
	{
		const ProcessResult run = GitServiceFor(root)->Execute({ "--version" }, GitPriority::Interactive);
		if (run.Succeeded())
			return {};
		std::string reason = Trim(run.errors.empty() ? run.output : run.errors);
		if (reason.size() > 300)
			reason.resize(300);
		return (run.timedOut ? "git took too long to answer" : (reason.empty() ? "git cannot be run" : reason));
	}

	std::string GitWorkspace::CurrentBranch() const
	{
		const GitResult branch = Git({ "rev-parse", "--abbrev-ref", "HEAD" });
		return branch.ok ? branch.output : std::string();
	}

	std::vector<std::string> GitWorkspace::Uncommitted() const
	{
		std::vector<std::string> files;
		for (const std::string& line : Lines(Git({ "status", "--porcelain" }).output))
			if (line.size() > 3 && line.rfind("??", 0) != 0)
				files.push_back(line.substr(3));
		return files;
	}

	AppliedChange GitWorkspace::Apply(const std::string& diffText, const Wording& wording)
	{
		AppliedChange change;
		const ParsedDiff diff = ParseDiff(diffText);
		if (diff.files.empty())
		{
			change.error = "The change has no diff (--- a/path, +++ b/path)";
			return change;
		}
		for (const std::string& file : diff.files)
			if (!InsideRoot(root, file) || file.find(".git/") != std::string::npos || file == ".git")
			{
				change.error = "The diff touches " + file + ", which is outside the repository";
				return change;
			}
		if (!IsRepository())
		{
			const std::string problem = Problem();
			change.error = (problem.empty() ? "The repository is not a git working tree" : problem);
			return change;
		}
		if (const std::vector<std::string> dirty = Uncommitted(); !dirty.empty())
		{
			change.error = "Uncommitted changes in " + Joined(dirty, 5) + "; commit or stash them first, generated changes go on their own branch";
			return change;
		}
		const std::vector<std::string> applyArguments = { "apply", "--recount", "--whitespace=nowarn" };
		std::vector<std::string> check = applyArguments;
		check.push_back("--check");
		check.push_back("-");
		if (const GitResult checked = Git(check, diff.patch); !checked.ok)
		{
			change.error = "The diff does not fit the code: " + checked.error;
			return change;
		}

		change.branch = CurrentBranch();
		if (change.branch.rfind(kBranchPrefix, 0) != 0)
		{
			change.branch = kBranchPrefix + Slug(diff.summary.empty() ? diff.files.front() : diff.summary);
			const bool exists = Git({ "rev-parse", "--verify", "--quiet", "refs/heads/" + change.branch }).ok;
			const GitResult switched = exists ? Git({ "switch", change.branch }) : Git({ "switch", "-c", change.branch });
			if (!switched.ok)
			{
				change.error = switched.error;
				return change;
			}
		}
		std::vector<std::string> apply = applyArguments;
		apply.push_back("-");
		if (const GitResult applied = Git(apply, diff.patch); !applied.ok)
		{
			change.error = applied.error;
			return change;
		}
		change.files = diff.files;
		change.message = wording ? wording(diff.summary, diff.files) : CommitMessage(diff.summary, diff.files);
		std::vector<std::string> add = { "add", "-A", "--" };
		add.insert(add.end(), diff.files.begin(), diff.files.end());
		std::vector<std::string> commit = { "commit", "--no-verify", "-m", change.message, "--" };
		commit.insert(commit.end(), diff.files.begin(), diff.files.end());
		if (const GitResult added = Git(add); !added.ok)
			change.error = added.error;
		else if (const GitResult committed = Git(commit); !committed.ok)
			change.error = committed.error;
		if (!change.error.empty())
		{
			std::vector<std::string> restore = { "checkout", "HEAD", "--" };   // leave the tree as it was
			restore.insert(restore.end(), diff.files.begin(), diff.files.end());
			Git(restore);
			return change;
		}
		change.commit = Git({ "rev-parse", "--short", "HEAD" }).output;
		return change;
	}

	AppliedChange GitWorkspace::ApplyToWorkingTree(const std::string& diffText, const Wording& wording)
	{
		AppliedChange change;
		const ParsedDiff diff = ParseDiff(diffText);
		if (diff.files.empty())
		{
			change.error = "The change has no diff (--- a/path, +++ b/path)";
			return change;
		}
		for (const std::string& file : diff.files)
			if (!InsideRoot(root, file) || file.find(".git/") != std::string::npos || file == ".git")
			{
				change.error = "The diff touches " + file + ", which is outside the repository";
				return change;
			}
		if (!IsRepository())
		{
			change.error = "The repository is not a git working tree";
			return change;
		}
		std::vector<std::string> mine;
		for (const std::string& dirty : Uncommitted())
			if (std::find(diff.files.begin(), diff.files.end(), dirty) != diff.files.end())
				mine.push_back(dirty);
		if (!mine.empty())
		{
			change.error = "You have uncommitted edits in " + Joined(mine, 5) + "; commit or stash them first, so the change does not mix with them";
			return change;
		}
		if (const GitResult checked = Git({ "apply", "--recount", "--whitespace=nowarn", "--check", "-" }, diff.patch); !checked.ok)
		{
			change.error = "The diff does not fit the code: " + checked.error;
			return change;
		}
		if (const GitResult applied = Git({ "apply", "--recount", "--whitespace=nowarn", "-" }, diff.patch); !applied.ok)
		{
			change.error = applied.error;
			return change;
		}
		change.branch = CurrentBranch();
		change.files = diff.files;
		change.message = wording ? wording(diff.summary, diff.files) : CommitMessage(diff.summary, diff.files);   // a suggestion for when the person commits
		return change;
	}

	std::string GitWorkspace::GeneratedBranchProblem(std::string& branch) const
	{
		branch = CurrentBranch();
		if (branch.rfind(kBranchPrefix, 0) != 0)
			return ("Undo and redo only move " + std::string(kBranchPrefix) + " branches; you are on " + (branch.empty() ? "no branch" : branch));
		if (const std::vector<std::string> dirty = Uncommitted(); !dirty.empty())
			return ("Uncommitted changes in " + Joined(dirty, 5) + "; commit or stash them first");
		return {};
	}

	AppliedChange GitWorkspace::Undo()
	{
		AppliedChange change;
		if (change.error = GeneratedBranchProblem(change.branch); !change.error.empty())
			return change;
		const std::string head = Git({ "rev-parse", "HEAD" }).output;
		// Commits only this branch has: the generated ones.
		const std::string own = Git({ "rev-list", "HEAD", "--not", "--exclude=" + change.branch, "--branches" }).output;
		if (head.empty() || own.find(head) == std::string::npos)
		{
			change.error = "Nothing on " + change.branch + " to undo";
			return change;
		}
		change.message = Git({ "log", "-1", "--format=%s", head }).output;
		if (const GitResult reset = Git({ "reset", "--keep", "HEAD~1" }); !reset.ok)
		{
			change.error = reset.error;
			return change;
		}
		change.commit = head;
		return change;
	}

	AppliedChange GitWorkspace::Redo(const std::string& commit)
	{
		AppliedChange change;
		if (change.error = GeneratedBranchProblem(change.branch); !change.error.empty())
			return change;
		const GitResult parent = Git({ "rev-parse", commit + "^" });
		if (!parent.ok || parent.output != Git({ "rev-parse", "HEAD" }).output)
		{
			change.error = change.branch + " changed since the undo, so redo is not safe";
			return change;
		}
		if (const GitResult reset = Git({ "reset", "--keep", commit }); !reset.ok)
		{
			change.error = reset.error;
			return change;
		}
		change.commit = commit;
		change.message = Git({ "log", "-1", "--format=%s", commit }).output;
		return change;
	}
}

#include "RedSquirrelFocus.h"

#include <algorithm>
#include <cctype>
#include <sstream>
#include <utility>

#include "RedSquirrelGitService.h"
#include "RedSquirrelGitStatus.h"
#include "RedSquirrelProcess.h"

namespace redsquirrel
{
	namespace
	{
		struct GitOutput
		{
			bool ok = false;
			std::string text;
		};

		GitRequest FocusRequest(const std::vector<std::string>& arguments)
		{
			GitRequest request;
			request.args = { "-c", "core.quotepath=off" };
			request.args.insert(request.args.end(), arguments.begin(), arguments.end());
			return request;
		}

		GitOutput RunGit(const std::filesystem::path& repoRoot, const std::vector<std::string>& arguments)
		{
			const ProcessResult result = GitServiceFor(repoRoot)->ExecuteCached(FocusRequest(arguments));
			return GitOutput{ result.Succeeded(), result.output };
		}

		// Every local and remote branch from the one command the Git place and the status line share (cached): whether a
		// ref exists, its short sha and which one is checked out come from here instead of a command each.
		struct Refs
		{
			std::vector<BranchRefRow> rows;

			const BranchRefRow* Find(const std::string& reference) const
			{
				const auto found = std::find_if(rows.begin(), rows.end(), [&](const BranchRefRow& row) { return (row.reference == reference); });
				return (found == rows.end() ? nullptr : &*found);
			}
			std::string CheckedOut() const
			{
				for (const BranchRefRow& row : rows)
					if (row.current && !row.Remote())
						return row.reference.substr(11);
				return std::string();
			}
		};

		Refs ReadRefs(const std::filesystem::path& repoRoot)
		{
			Refs refs;
			bool ok = false;
			std::string text;
			refs.rows = ReadBranchRefRows(repoRoot, GitPriority::Normal, ok, text);
			return refs;
		}

		std::vector<std::string> SplitLines(const std::string& text)
		{
			std::vector<std::string> lines;
			std::istringstream stream(text);
			for (std::string line; std::getline(stream, line);)
			{
				if (!line.empty() && line.back() == '\r')
					line.pop_back();
				if (!line.empty())
					lines.push_back(line);
			}
			return lines;
		}

		std::string FirstLine(const std::string& text)
		{
			const std::vector<std::string> lines = SplitLines(text);
			return (lines.empty() ? std::string() : lines.front());
		}

		// The name git understands for a branch the person picked: local first, then the remote-tracking copy.
		std::string ResolveBranchRef(const Refs& refs, const std::string& branch)
		{
			for (const std::string& candidate : { "refs/heads/" + branch, "refs/remotes/" + branch, "refs/remotes/origin/" + branch })
				if (refs.Find(candidate) != nullptr)
					return candidate;
			return std::string();
		}

		std::string ShortShaOf(const std::filesystem::path& repoRoot, const std::string& revision)
		{
			const GitOutput found = RunGit(repoRoot, { "rev-parse", "--short", revision });
			return (found.ok ? FirstLine(found.text) : std::string());
		}

		std::string ResolveBase(const Refs& refs, const std::string& name)
		{
			if (refs.Find("refs/remotes/origin/" + name) != nullptr)
				return ("origin/" + name);
			if (refs.Find("refs/heads/" + name) != nullptr)
				return name;
			return std::string();
		}

		bool SameCommits(const std::vector<FocusCommit>& left, const std::vector<FocusCommit>& right)
		{
			return (left.size() == right.size()
				&& std::equal(left.begin(), left.end(), right.begin(),
					[](const FocusCommit& first, const FocusCommit& second) { return (first.sha == second.sha && first.subject == second.subject); }));
		}

		bool SameData(const FocusData& left, const FocusData& right)
		{
			return (left.kind == right.kind && left.repoRoot == right.repoRoot && left.repoName == right.repoName
				&& left.branch == right.branch && left.branchSha == right.branchSha && left.checkedOut == right.checkedOut
				&& left.base == right.base && left.baseSha == right.baseSha && left.mergeBase == right.mergeBase
				&& SameCommits(left.commits, right.commits) && left.files == right.files
				&& left.workItemId == right.workItemId && left.pullRequest == right.pullRequest);
		}
	}

	std::string ResolveFocusBase(const std::filesystem::path& repoRoot, const std::string& name)
	{
		return ResolveBase(ReadRefs(repoRoot), name);
	}

	int WorkItemFromBranch(const std::string& branch)
	{
		std::size_t start = 0;
		while (start < branch.size())
		{
			std::size_t end = branch.find('/', start);
			if (end == std::string::npos)
				break;   // the last part is never the "<id>-…" part: a prefix needs a slash before it
			start = end + 1;
			std::size_t digits = start;
			while (digits < branch.size() && std::isdigit(static_cast<unsigned char>(branch[digits])) != 0)
				++digits;
			if (digits > start && digits < branch.size() && branch[digits] == '-')
				return std::atoi(branch.substr(start, digits - start).c_str());
		}
		return 0;
	}

	FocusState::FocusState(std::filesystem::path repoRoot)
	{
		data.repoRoot = std::move(repoRoot);
		data.repoName = data.repoRoot.filename().string();
		if (data.repoName.empty())
			data.repoName = data.repoRoot.parent_path().filename().string();   // a trailing separator
		data.version = 1;
	}

	bool FocusState::SelectBranch(const std::string& branch)
	{
		std::string baseName = "master";
		const Refs refs = ReadRefs(data.repoRoot);
		if (ResolveBase(refs, baseName).empty() && !ResolveBase(refs, "main").empty())
			baseName = "main";
		return Load(FocusKind::Branch, branch, baseName, 0);
	}

	bool FocusState::SelectPullRequest(int pullRequest, const std::string& sourceBranch, const std::string& targetBranch)
	{
		return Load(FocusKind::PullRequest, sourceBranch, targetBranch, pullRequest);
	}

	void FocusState::Clear()
	{
		const std::uint64_t next = data.version + 1;
		const std::filesystem::path root = data.repoRoot;
		const std::string name = data.repoName;
		data = FocusData();
		data.repoRoot = root;
		data.repoName = name;
		data.version = next;
	}

	bool FocusState::Refresh()
	{
		if (data.kind == FocusKind::Repo)
			return false;
		const std::uint64_t before = data.version;
		// The base name is not kept: it is "origin/<name>" or "<name>"; strip the remote part so the lookup repeats.
		std::string baseName = data.base;
		if (baseName.rfind("origin/", 0) == 0)
			baseName = baseName.substr(7);
		Load(data.kind, data.branch, baseName, data.pullRequest);
		return (data.version != before);
	}

	bool FocusState::Load(FocusKind kind, const std::string& branch, const std::string& baseName, int pullRequest)
	{
		if (kind == FocusKind::Repo)
			return false;
		const Refs refs = ReadRefs(data.repoRoot);
		const std::string ref = ResolveBranchRef(refs, branch);
		if (ref.empty())
			return false;

		FocusData next;
		next.kind = kind;
		next.repoRoot = data.repoRoot;
		next.repoName = data.repoName;
		next.branch = branch;
		next.branchSha = refs.Find(ref)->commit;
		next.workItemId = WorkItemFromBranch(branch);
		next.pullRequest = (kind == FocusKind::PullRequest ? pullRequest : 0);
		next.checkedOut = (refs.CheckedOut() == branch);

		next.base = ResolveBase(refs, baseName);
		if (!next.base.empty())
		{
			next.baseSha = refs.Find(next.base.rfind("origin/", 0) == 0 ? "refs/remotes/" + next.base : "refs/heads/" + next.base)->commit;
			// The merge base, the commits and the files do not depend on each other: ask together.
			std::vector<GitRequest> together;
			together.push_back(FocusRequest({ "merge-base", next.base, ref }));
			together.push_back(FocusRequest({ "log", next.base + ".." + ref, "--format=%h%x09%s" }));
			together.push_back(FocusRequest({ "diff", "--name-only", next.base + "..." + ref }));
			const std::vector<ProcessResult> answers = GitServiceFor(data.repoRoot)->ExecuteMany(std::move(together));
			if (answers[0].Succeeded())
				next.mergeBase = ShortShaOf(data.repoRoot, FirstLine(answers[0].output));

			for (const std::string& line : SplitLines(answers[1].output))
			{
				const std::size_t tab = line.find('\t');
				if (tab == std::string::npos)
					next.commits.push_back(FocusCommit{ line, std::string() });
				else
					next.commits.push_back(FocusCommit{ line.substr(0, tab), line.substr(tab + 1) });
			}

			next.files = SplitLines(answers[2].output);
			std::sort(next.files.begin(), next.files.end());
		}

		if (SameData(data, next))
			return true;
		next.version = data.version + 1;
		data = std::move(next);
		return true;
	}
}

#include "RedSquirrelFocus.h"

#include <algorithm>
#include <cctype>
#include <sstream>
#include <utility>

#include "RedSquirrelProcess.h"

namespace redsquirrel
{
	namespace
	{
		const ProcessEnvironment kGitEnvironment = { { "LC_ALL", "C" } };

		struct GitOutput
		{
			bool ok = false;
			std::string text;
		};

		GitOutput RunGit(const std::filesystem::path& repoRoot, const std::vector<std::string>& arguments)
		{
			std::vector<std::string> full = { "-c", "core.quotepath=off" };
			full.insert(full.end(), arguments.begin(), arguments.end());
			const ProcessResult result = RunProcess("git", full, repoRoot, {}, std::chrono::seconds(30), kGitEnvironment);
			return GitOutput{ result.Succeeded(), result.output };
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

		bool RefExists(const std::filesystem::path& repoRoot, const std::string& ref)
		{
			if (ref.empty())
				return false;
			const GitOutput found = RunGit(repoRoot, { "rev-parse", "--verify", "--quiet", ref + "^{commit}" });
			return found.ok;
		}

		std::string ShortSha(const std::filesystem::path& repoRoot, const std::string& ref)
		{
			const GitOutput found = RunGit(repoRoot, { "rev-parse", "--short", ref });
			return (found.ok ? FirstLine(found.text) : std::string());
		}

		// The name git understands for a branch the person picked: local first, then the remote-tracking copy.
		std::string ResolveBranchRef(const std::filesystem::path& repoRoot, const std::string& branch)
		{
			if (RefExists(repoRoot, "refs/heads/" + branch))
				return ("refs/heads/" + branch);
			if (RefExists(repoRoot, "refs/remotes/" + branch))
				return ("refs/remotes/" + branch);
			if (RefExists(repoRoot, "refs/remotes/origin/" + branch))
				return ("refs/remotes/origin/" + branch);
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
		if (RefExists(repoRoot, "refs/remotes/origin/" + name))
			return ("origin/" + name);
		if (RefExists(repoRoot, "refs/heads/" + name))
			return name;
		return std::string();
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
		if (ResolveFocusBase(data.repoRoot, baseName).empty() && !ResolveFocusBase(data.repoRoot, "main").empty())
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
		const std::string ref = ResolveBranchRef(data.repoRoot, branch);
		if (ref.empty())
			return false;

		FocusData next;
		next.kind = kind;
		next.repoRoot = data.repoRoot;
		next.repoName = data.repoName;
		next.branch = branch;
		next.branchSha = ShortSha(data.repoRoot, ref);
		next.workItemId = WorkItemFromBranch(branch);
		next.pullRequest = (kind == FocusKind::PullRequest ? pullRequest : 0);

		const GitOutput head = RunGit(data.repoRoot, { "rev-parse", "--abbrev-ref", "HEAD" });
		next.checkedOut = (head.ok && FirstLine(head.text) == branch);

		next.base = ResolveFocusBase(data.repoRoot, baseName);
		if (!next.base.empty())
		{
			next.baseSha = ShortSha(data.repoRoot, next.base);
			const GitOutput mergeBase = RunGit(data.repoRoot, { "merge-base", next.base, ref });
			if (mergeBase.ok)
				next.mergeBase = ShortSha(data.repoRoot, FirstLine(mergeBase.text));

			const GitOutput log = RunGit(data.repoRoot, { "log", next.base + ".." + ref, "--format=%h%x09%s" });
			for (const std::string& line : SplitLines(log.text))
			{
				const std::size_t tab = line.find('\t');
				if (tab == std::string::npos)
					next.commits.push_back(FocusCommit{ line, std::string() });
				else
					next.commits.push_back(FocusCommit{ line.substr(0, tab), line.substr(tab + 1) });
			}

			const GitOutput diff = RunGit(data.repoRoot, { "diff", "--name-only", next.base + "..." + ref });
			next.files = SplitLines(diff.text);
			std::sort(next.files.begin(), next.files.end());
		}

		if (SameData(data, next))
			return true;
		next.version = data.version + 1;
		data = std::move(next);
		return true;
	}
}

#include "RedSquirrelAgentMerge.h"

#include <algorithm>
#include <cctype>
#include <fstream>
#include <iterator>
#include <map>
#include <optional>
#include <set>
#include <sstream>

#include "RedSquirrelPaths.h"

namespace redsquirrel
{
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

		// Lines with their line ends kept ("\n" or "\r\n"); the last one may have none.
		std::vector<std::string> SplitKeep(const std::string& text)
		{
			std::vector<std::string> lines;
			std::size_t start = 0;
			while (start < text.size())
			{
				const std::size_t end = text.find('\n', start);
				if (end == std::string::npos)
				{
					lines.push_back(text.substr(start));
					break;
				}
				lines.push_back(text.substr(start, end - start + 1));
				start = end + 1;
			}
			return lines;
		}

		std::string StripEol(std::string line)
		{
			while (!line.empty() && (line.back() == '\n' || line.back() == '\r'))
				line.pop_back();
			return line;
		}

		std::string Trim(const std::string& text)
		{
			const std::size_t first = text.find_first_not_of(" \t\r\n");
			if (first == std::string::npos)
				return std::string();
			return text.substr(first, text.find_last_not_of(" \t\r\n") - first + 1);
		}

		std::string Collapse(const std::string& text)
		{
			std::string out;
			bool space = false;
			for (const char letter : text)
			{
				if (letter == ' ' || letter == '\t' || letter == '\r' || letter == '\n')
				{
					space = !out.empty();
					continue;
				}
				if (space)
					out += ' ';
				space = false;
				out += letter;
			}
			return out;
		}

		std::vector<std::string> StripAll(const std::vector<std::string>& lines)
		{
			std::vector<std::string> out;
			for (const std::string& line : lines)
				out.push_back(StripEol(line));
			return out;
		}

		std::vector<std::string> Normalized(const std::vector<std::string>& lines)
		{
			std::vector<std::string> out;
			for (const std::string& line : lines)
			{
				const std::string collapsed = Collapse(line);
				if (!collapsed.empty())
					out.push_back(collapsed);
			}
			return out;
		}

		bool StartsWith(const std::string& text, const char* prefix)
		{
			return (text.rfind(prefix, 0) == 0);
		}

		bool IsImportLine(const std::string& trimmed)
		{
			return (StartsWith(trimmed, "#include") || StartsWith(trimmed, "#import") || StartsWith(trimmed, "using ") || StartsWith(trimmed, "import "));
		}

		bool Marker(const std::string& stripped, const char* mark)
		{
			const std::size_t length = std::char_traits<char>::length(mark);
			return (stripped.compare(0, length, mark) == 0 && (stripped.size() == length || stripped[length] == ' '));
		}

		bool Sorted(const std::vector<std::string>& lines, bool ascending)
		{
			for (std::size_t index = 1; index < lines.size(); ++index)
				if (ascending ? lines[index] < lines[index - 1] : lines[index] > lines[index - 1])
					return false;
			return true;
		}

		bool TwoDistinct(const std::vector<std::string>& lines)
		{
			for (std::size_t index = 1; index < lines.size(); ++index)
				if (lines[index] != lines[0])
					return true;
			return false;
		}

		std::vector<std::string> Joined(std::vector<std::string> first, const std::vector<std::string>& middle, const std::vector<std::string>& last)
		{
			first.insert(first.end(), middle.begin(), middle.end());
			first.insert(first.end(), last.begin(), last.end());
			return first;
		}

		// The import lines directly above the hunk (nearest last) or directly below it (nearest first), trimmed.
		std::vector<std::string> ImportsAbove(const std::vector<std::string>& lines)
		{
			std::vector<std::string> out;
			for (auto it = lines.rbegin(); it != lines.rend(); ++it)
			{
				const std::string trimmed = Trim(*it);
				if (!IsImportLine(trimmed))
					break;
				out.insert(out.begin(), trimmed);
			}
			return out;
		}

		std::vector<std::string> ImportsBelow(const std::vector<std::string>& lines)
		{
			std::vector<std::string> out;
			for (const std::string& line : lines)
			{
				const std::string trimmed = Trim(line);
				if (!IsImportLine(trimmed))
					break;
				out.push_back(trimmed);
			}
			return out;
		}

		struct Segment
		{
			bool hunk = false;
			std::vector<std::string> lines;   // plain lines
			AgentMergeHunk content;
			std::string raw;                  // the hunk as git wrote it, markers included
		};

		// The file as plain stretches and hunks; false when the markers do not pair up.
		bool ParseConflicts(const std::string& text, std::vector<Segment>& segments)
		{
			segments.clear();
			Segment plain;
			Segment hunk;
			enum class State { Plain, Ours, Base, Theirs } state = State::Plain;
			for (const std::string& line : SplitKeep(text))
			{
				const std::string stripped = StripEol(line);
				switch (state)
				{
				case State::Plain:
					if (Marker(stripped, "<<<<<<<"))
					{
						segments.push_back(std::move(plain));
						plain = Segment();
						hunk = Segment();
						hunk.hunk = true;
						hunk.raw = line;
						state = State::Ours;
					}
					else
						plain.lines.push_back(line);
					break;
				case State::Ours:
					hunk.raw += line;
					if (Marker(stripped, "<<<<<<<"))
						return false;
					if (Marker(stripped, "|||||||"))
						state = State::Base;
					else if (stripped == "=======")
						state = State::Theirs;
					else
						hunk.content.ours.push_back(line);
					break;
				case State::Base:
					hunk.raw += line;
					if (stripped == "=======")
						state = State::Theirs;
					break;
				case State::Theirs:
					hunk.raw += line;
					if (Marker(stripped, "<<<<<<<"))
						return false;
					if (Marker(stripped, ">>>>>>>"))
					{
						segments.push_back(std::move(hunk));
						hunk = Segment();
						state = State::Plain;
					}
					else
						hunk.content.theirs.push_back(line);
					break;
				}
			}
			if (state != State::Plain)
				return false;
			segments.push_back(std::move(plain));
			// The lines around each hunk, for the order of an include block.
			for (std::size_t index = 0; index < segments.size(); ++index)
			{
				if (!segments[index].hunk)
					continue;
				if (index > 0)
				{
					const std::vector<std::string>& above = segments[index - 1].lines;
					const std::size_t from = above.size() > 8 ? above.size() - 8 : 0;
					segments[index].content.before.assign(above.begin() + static_cast<std::ptrdiff_t>(from), above.end());
				}
				if (index + 1 < segments.size())
				{
					const std::vector<std::string>& below = segments[index + 1].lines;
					segments[index].content.after.assign(below.begin(), below.begin() + static_cast<std::ptrdiff_t>((std::min)(below.size(), static_cast<std::size_t>(8))));
				}
			}
			return true;
		}

		std::string FirstHunkText(const std::vector<Segment>& segments)
		{
			for (const Segment& segment : segments)
				if (segment.hunk)
				{
					std::string text;
					int count = 0;
					for (const std::string& line : SplitKeep(segment.raw))
					{
						if (++count > 40)
						{
							text += "...\n";
							break;
						}
						text += StripEol(line) + "\n";
					}
					while (!text.empty() && text.back() == '\n')
						text.pop_back();
					return text;
				}
			return std::string();
		}

		bool HasNul(const std::string& text)
		{
			return (text.find('\0') != std::string::npos);
		}

		bool ReadFile(const std::filesystem::path& path, std::string& text)
		{
			std::ifstream in(path, std::ios::binary);
			if (!in)
				return false;
			text.assign(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
			return true;
		}

		std::string Lower(std::string text)
		{
			std::transform(text.begin(), text.end(), text.begin(), [](unsigned char letter) { return static_cast<char>(std::tolower(letter)); });
			return text;
		}

		bool IsHex(const std::string& text)
		{
			if (text.size() != 40 && text.size() != 64)
				return false;
			return std::all_of(text.begin(), text.end(), [](unsigned char letter) { return std::isxdigit(letter) != 0; });
		}

		std::vector<std::string> OutputLines(const std::string& output)
		{
			std::vector<std::string> lines;
			std::istringstream stream(output);
			for (std::string line; std::getline(stream, line);)
			{
				if (!line.empty() && line.back() == '\r')
					line.pop_back();
				if (!line.empty())
					lines.push_back(line);
			}
			return lines;
		}

		// The commit a name points to; empty when there is none.
		std::string Rev(const std::filesystem::path& folder, const std::string& rev)
		{
			const AgentGitRun run = AgentGit(folder, { "rev-parse", "--verify", "-q", rev + "^{commit}" });
			return (run.ok ? run.output : std::string());
		}

		bool RefExists(const std::filesystem::path& folder, const std::string& ref)
		{
			return AgentGit(folder, { "show-ref", "--verify", "--quiet", ref }).ok;
		}

		std::string CurrentBranch(const std::filesystem::path& folder)
		{
			const AgentGitRun run = AgentGit(folder, { "symbolic-ref", "--quiet", "--short", "HEAD" });
			return (run.ok ? run.output : std::string());
		}

		bool SafeBranchName(const std::string& name)
		{
			if (name.empty() || name[0] == '-' || name.find("..") != std::string::npos || name.find_first_of(" \t\r\n~^:?*[\\") != std::string::npos || name.back() == '/' || name.back() == '.')
				return false;
			return true;
		}

		// agent/<job>-merge, agent/<job>-merge-2 ...
		bool IsMergeBranchName(const std::string& job, const std::string& name)
		{
			const std::string base = "agent/" + job + "-merge";
			if (name == base)
				return true;
			if (name.rfind(base + "-", 0) != 0)
				return false;
			const std::string number = name.substr(base.size() + 1);
			return (!number.empty() && std::all_of(number.begin(), number.end(), [](unsigned char letter) { return std::isdigit(letter) != 0; }));
		}

		bool ContextOk(const AgentMergeContext& context, std::string& problem)
		{
			if (context.worktree.empty() || context.personRepo.empty() || context.job.empty())
			{
				problem = "The merge needs the agent worktree and the job.";
				return false;
			}
			if (context.agentBranch != "agent/" + context.job)
			{
				problem = "Only this job's own agent branch can be merged.";
				return false;
			}
			return true;
		}

		std::map<std::string, std::set<int>> UnmergedStages(const std::filesystem::path& worktree, const std::string& onlyPath = std::string())
		{
			std::vector<std::string> arguments = { "ls-files", "-u" };
			if (!onlyPath.empty())
			{
				arguments.push_back("--");
				arguments.push_back(onlyPath);
			}
			const AgentGitRun run = AgentGit(worktree, arguments);
			std::map<std::string, std::set<int>> stages;
			for (const std::string& line : OutputLines(run.output))
			{
				const std::size_t tab = line.find('\t');
				if (tab == std::string::npos)
					continue;
				const std::size_t lastSpace = line.rfind(' ', tab);
				if (lastSpace == std::string::npos)
					continue;
				const int stage = line[lastSpace + 1] - '0';
				stages[line.substr(tab + 1)].insert(stage);
			}
			return stages;
		}

		std::string KindOf(const std::set<int>& stages)
		{
			if (stages.count(1) != 0 && stages.count(2) != 0 && stages.count(3) != 0)
				return "content";
			if (stages.count(2) != 0 && stages.count(3) != 0)
				return "both added";
			if (stages.count(1) != 0 && stages.count(3) != 0)
				return "deleted by us";
			if (stages.count(1) != 0 && stages.count(2) != 0)
				return "deleted by the agent";
			return "content";
		}

		bool TextKind(const std::string& kind)
		{
			return (kind == "content" || kind == "both added");
		}

		bool DataFile(const std::string& path)
		{
			const std::string lower = Lower(path);
			return (lower.size() > 3 && (lower.compare(lower.size() - 3, 3, ".rs") == 0 || (lower.size() > 4 && lower.compare(lower.size() - 4, 4, ".xml") == 0)));
		}

		std::string FilteredStatus(const std::string& status, const std::vector<std::string>& ignored)
		{
			std::string kept;
			for (const std::string& line : OutputLines(status))
			{
				bool skip = false;
				for (const std::string& name : ignored)
					skip = skip || (line == "?? " + name);
				if (!skip)
					kept += line + "\n";
			}
			return kept;
		}
	}

	// ---- the rules -----------------------------------------------------------------------------------------------------------

	AgentMergeHunkResult AgentMergeApplyRules(const AgentMergeHunk& hunk)
	{
		AgentMergeHunkResult result;
		const std::vector<std::string> ours = StripAll(hunk.ours);
		const std::vector<std::string> theirs = StripAll(hunk.theirs);
		if (ours == theirs)
		{
			result.covered = true;
			result.rule = "identical-change";
			result.reason = "both sides made the same change";
			result.lines = hunk.ours;
			return result;
		}
		if (Normalized(ours) == Normalized(theirs))
		{
			result.covered = true;
			result.rule = "whitespace";
			result.reason = "only whitespace differs";
			result.lines = hunk.ours;
			return result;
		}
		// import-order: only include / using / import lines on both sides.
		std::vector<std::string> oursTrimmed;
		std::vector<std::string> theirsTrimmed;
		std::map<std::string, std::string> original;   // trimmed -> the line as written (indentation kept)
		for (const std::string& line : ours)
		{
			const std::string trimmed = Trim(line);
			if (trimmed.empty())
				continue;
			oursTrimmed.push_back(trimmed);
			original.emplace(trimmed, line);
		}
		for (const std::string& line : theirs)
		{
			const std::string trimmed = Trim(line);
			if (trimmed.empty())
				continue;
			theirsTrimmed.push_back(trimmed);
			original.emplace(trimmed, line);
		}
		if (oursTrimmed.empty() || theirsTrimmed.empty())
			return result;
		const auto onlyImports = [](const std::vector<std::string>& lines)
		{
			return std::all_of(lines.begin(), lines.end(), [](const std::string& line) { return IsImportLine(line); });
		};
		if (!onlyImports(oursTrimmed) || !onlyImports(theirsTrimmed))
			return result;
		std::vector<std::string> merged;
		for (const std::vector<std::string>* side : { &oursTrimmed, &theirsTrimmed })
			for (const std::string& line : *side)
				if (std::find(merged.begin(), merged.end(), line) == merged.end())
					merged.push_back(line);
		const std::vector<std::string> above = ImportsAbove(hunk.before);
		const std::vector<std::string> below = ImportsBelow(hunk.after);
		const auto clear = [&](bool ascending)
		{
			for (const std::vector<std::string>* side : { &oursTrimmed, &theirsTrimmed })
			{
				const std::vector<std::string> sequence = Joined(above, *side, below);
				if (TwoDistinct(sequence) && Sorted(sequence, ascending) && !Sorted(sequence, !ascending))
					return true;
			}
			return false;
		};
		const bool ascendingClear = clear(true);
		const bool descendingClear = clear(false);
		if (ascendingClear == descendingClear)
			return result;   // no clear order, or two
		const bool ascending = ascendingClear;
		std::sort(merged.begin(), merged.end());
		if (!ascending)
			std::reverse(merged.begin(), merged.end());
		if (!Sorted(Joined(above, merged, below), ascending))
			return result;
		std::string eol = "\n";
		if (!hunk.ours.empty() && hunk.ours.front().size() >= 2 && hunk.ours.front().compare(hunk.ours.front().size() - 2, 2, "\r\n") == 0)
			eol = "\r\n";
		for (const std::string& line : merged)
			result.lines.push_back(original[line] + eol);
		result.covered = true;
		result.rule = "import-order";
		result.reason = (Sorted(oursTrimmed, true) == Sorted(theirsTrimmed, true) && std::set<std::string>(oursTrimmed.begin(), oursTrimmed.end()) == std::set<std::string>(theirsTrimmed.begin(), theirsTrimmed.end()))
			? "the same include lines in a different order; kept the sorted order"
			: "both sides added include lines; kept both, in the order of the block";
		return result;
	}

	AgentMergeTextResult AgentMergeResolveText(const std::string& conflicted)
	{
		AgentMergeTextResult result;
		std::vector<Segment> segments;
		if (!ParseConflicts(conflicted, segments))
		{
			result.unresolved = "the conflict markers could not be read";
			return result;
		}
		std::string text;
		std::vector<std::string> rules;
		std::vector<std::string> reasons;
		for (const Segment& segment : segments)
		{
			if (!segment.hunk)
			{
				for (const std::string& line : segment.lines)
					text += line;
				continue;
			}
			++result.hunks;
			const AgentMergeHunkResult applied = AgentMergeApplyRules(segment.content);
			if (!applied.covered)
			{
				result.unresolved = "a change in conflict that no rule covers";
				result.firstHunk = FirstHunkText(segments);
				return result;
			}
			if (std::find(rules.begin(), rules.end(), applied.rule) == rules.end())
			{
				rules.push_back(applied.rule);
				reasons.push_back(applied.reason);
			}
			for (const std::string& line : applied.lines)
				text += line;
		}
		if (result.hunks == 0)
		{
			result.unresolved = "the file has no conflict markers";
			return result;
		}
		result.resolved = true;
		result.text = std::move(text);
		for (std::size_t index = 0; index < rules.size(); ++index)
		{
			result.rule += (index == 0 ? "" : ", ") + rules[index];
			result.reason += (index == 0 ? "" : "; ") + reasons[index];
		}
		return result;
	}

	// ---- the checks ----------------------------------------------------------------------------------------------------------

	AgentMergeCheck AgentMergeCheckBranches(const AgentMergeContext& context)
	{
		AgentMergeCheck check;
		if (!ContextOk(context, check.problem))
			return check;
		check.agentTip = Rev(context.personRepo, "refs/heads/" + context.agentBranch);
		if (check.agentTip.empty())
		{
			check.problem = "The agent branch " + context.agentBranch + " is missing.";
			return check;
		}
		check.targetName = CurrentBranch(context.personRepo);
		if (check.targetName.empty())
		{
			check.problem = "Your repository is not on a branch";
			return check;
		}
		check.targetTip = Rev(context.personRepo, "HEAD");
		if (check.targetTip.empty())
		{
			check.problem = "Your branch has no commit yet.";
			return check;
		}
		const AgentGitRun count = AgentGit(context.personRepo, { "rev-list", "--count", check.targetTip + ".." + check.agentTip });
		check.agentCommits = (count.ok ? std::atoi(count.output.c_str()) : 0);
		check.nothingToMerge = (check.agentCommits == 0);
		std::string name = "agent/" + context.job + "-merge";
		for (int number = 2; RefExists(context.personRepo, "refs/heads/" + name); ++number)
			name = "agent/" + context.job + "-merge-" + std::to_string(number);
		check.mergeBranch = name;
		check.ok = true;
		return check;
	}

	// ---- begin ---------------------------------------------------------------------------------------------------------------

	bool AgentMergeIsMerging(const std::filesystem::path& worktree)
	{
		return AgentGit(worktree, { "rev-parse", "-q", "--verify", "MERGE_HEAD" }).ok;
	}

	namespace
	{
		void BackOut(const AgentMergeContext& context, const std::string& mergeBranch)
		{
			if (AgentMergeIsMerging(context.worktree))
				AgentGit(context.worktree, { "merge", "--abort" });
			if (CurrentBranch(context.worktree) == mergeBranch)
				AgentGit(context.worktree, { "checkout", "-q", context.agentBranch });
			if (RefExists(context.worktree, "refs/heads/" + mergeBranch))
				AgentGit(context.worktree, { "branch", "-D", mergeBranch });
		}
	}

	AgentMergeBegin AgentMergeBeginMerge(const AgentMergeContext& context, const std::string& mergeBranch, const std::string& targetName, const std::string& targetTip)
	{
		AgentMergeBegin begin;
		begin.mergeBranch = mergeBranch;
		if (!ContextOk(context, begin.problem))
			return begin;
		if (!IsMergeBranchName(context.job, mergeBranch))
		{
			begin.problem = "The merge branch must be named agent/" + context.job + "-merge.";
			return begin;
		}
		if (!SafeBranchName(targetName) || targetName == context.agentBranch || targetName.rfind("agent/" + context.job + "-merge", 0) == 0)
		{
			begin.problem = "That is not a branch to merge into.";
			return begin;
		}
		if (!IsHex(targetTip))
		{
			begin.problem = "The target tip must be a full commit id.";
			return begin;
		}
		if (RefExists(context.worktree, "refs/heads/" + mergeBranch))
		{
			begin.problem = "The merge branch " + mergeBranch + " already exists; a merge branch is never reused.";
			return begin;
		}
		if (Rev(context.personRepo, "refs/heads/" + targetName) != targetTip)
		{
			begin.problem = "Your branch moved on since the merge was prepared. Run the merge again.";
			return begin;
		}
		if (CurrentBranch(context.worktree) != context.agentBranch)
		{
			begin.problem = "The agent worktree is not on the agent branch " + context.agentBranch + ".";
			return begin;
		}
		if (AgentMergeIsMerging(context.worktree))
		{
			begin.problem = "A merge is already in progress in the agent worktree.";
			return begin;
		}
		const AgentGitRun status = AgentGit(context.worktree, { "--no-optional-locks", "status", "--porcelain" });
		if (!status.ok || !status.output.empty())
		{
			begin.problem = "The agent worktree has changes that are not committed.";
			return begin;
		}
		const std::string agentTip = Rev(context.worktree, "refs/heads/" + context.agentBranch);
		const AgentGitRun count = AgentGit(context.worktree, { "rev-list", "--count", targetTip + ".." + agentTip });
		if (count.ok && std::atoi(count.output.c_str()) == 0)
		{
			begin.ok = true;
			begin.nothingToMerge = true;
			return begin;
		}
		const AgentGitRun made = AgentGit(context.worktree, { "checkout", "-q", "-b", mergeBranch, targetTip });
		if (!made.ok)
		{
			begin.problem = "The merge branch could not be made: " + made.Text();
			return begin;
		}
		const AgentGitRun merged = AgentGit(context.worktree, { "merge", "--no-ff", "--no-commit", context.agentBranch }, std::chrono::seconds(120));
		if (merged.ok)
		{
			if (!AgentMergeIsMerging(context.worktree))
			{
				BackOut(context, mergeBranch);
				begin.ok = true;
				begin.nothingToMerge = true;
				return begin;
			}
			begin.ok = true;
			begin.clean = true;
			return begin;
		}
		const std::map<std::string, std::set<int>> stages = UnmergedStages(context.worktree);
		if (stages.empty())
		{
			BackOut(context, mergeBranch);
			begin.problem = "git could not merge: " + merged.Text();
			return begin;
		}
		for (const auto& [path, set] : stages)
		{
			AgentMergeConflict conflict;
			conflict.path = path;
			conflict.kind = KindOf(set);
			std::string text;
			std::vector<Segment> segments;
			if (TextKind(conflict.kind) && ReadFile(context.worktree / FromUtf8(path), text) && !HasNul(text) && ParseConflicts(text, segments))
				conflict.firstHunk = FirstHunkText(segments);
			begin.conflicts.push_back(std::move(conflict));
		}
		begin.ok = true;
		return begin;
	}

	AgentMergeResolve AgentMergeResolveFile(const AgentMergeContext& context, const std::string& relativePath)
	{
		AgentMergeResolve resolve;
		if (!ContextOk(context, resolve.unresolved))
			return resolve;
		const std::optional<std::filesystem::path> target = InsideRoot(context.worktree, relativePath);
		if (!target)
		{
			resolve.unresolved = "The path " + relativePath + " leaves the agent worktree.";
			return resolve;
		}
		for (const std::filesystem::path& part : FromUtf8(relativePath))
			if (Lower(ToUtf8(part)) == ".git")
			{
				resolve.unresolved = "The path " + relativePath + " is not allowed.";
				return resolve;
			}
		const std::map<std::string, std::set<int>> stages = UnmergedStages(context.worktree, relativePath);
		if (stages.empty())
		{
			resolve.unresolved = relativePath + " is not an unmerged file.";
			return resolve;
		}
		const std::string kind = KindOf(stages.begin()->second);
		std::string text;
		if (TextKind(kind) && ReadFile(*target, text) && !HasNul(text))
		{
			std::vector<Segment> segments;
			if (ParseConflicts(text, segments))
				resolve.firstHunk = FirstHunkText(segments);
		}
		if (!TextKind(kind))
		{
			resolve.unresolved = "the file was " + kind + " and changed on the other side; no rule covers that";
			return resolve;
		}
		if (DataFile(relativePath))
		{
			resolve.unresolved = "data files (.rs, .xml) are not resolved by rules";
			return resolve;
		}
		if (text.empty() && !ReadFile(*target, text))
		{
			resolve.unresolved = "the file could not be read";
			return resolve;
		}
		if (HasNul(text))
		{
			resolve.unresolved = "a binary file";
			return resolve;
		}
		const AgentMergeTextResult done = AgentMergeResolveText(text);
		if (!done.resolved)
		{
			resolve.unresolved = done.unresolved;
			if (!done.firstHunk.empty())
				resolve.firstHunk = done.firstHunk;
			return resolve;
		}
		{
			std::ofstream out(*target, std::ios::binary | std::ios::trunc);
			if (!out)
			{
				resolve.unresolved = "the resolved file could not be written";
				return resolve;
			}
			out << done.text;
		}
		const AgentGitRun added = AgentGit(context.worktree, { "add", "--", relativePath });
		if (!added.ok)
		{
			resolve.unresolved = "git add failed: " + added.Text();
			return resolve;
		}
		resolve.resolved = true;
		resolve.rule = done.rule;
		resolve.reason = done.reason;
		resolve.firstHunk.clear();
		return resolve;
	}

	AgentMergeCommitted AgentMergeCommitMerge(const AgentMergeContext& context, const std::string& targetName, const std::vector<AgentMergeResolved>& resolutions)
	{
		AgentMergeCommitted committed;
		if (!ContextOk(context, committed.problem))
			return committed;
		if (!IsMergeBranchName(context.job, CurrentBranch(context.worktree)))
		{
			committed.problem = "The agent worktree is not on this job's merge branch.";
			return committed;
		}
		if (!AgentMergeIsMerging(context.worktree))
		{
			committed.problem = "There is no merge in progress to commit.";
			return committed;
		}
		const std::map<std::string, std::set<int>> stages = UnmergedStages(context.worktree);
		if (!stages.empty())
		{
			committed.problem = std::to_string(stages.size()) + (stages.size() == 1 ? " file is" : " files are") + " still unmerged: " + stages.begin()->first;
			return committed;
		}
		const std::string agentTip = Rev(context.worktree, "refs/heads/" + context.agentBranch);
		if (agentTip.empty() || Rev(context.worktree, "MERGE_HEAD") != agentTip)
		{
			committed.problem = "The merge in progress is not the agent branch's.";
			return committed;
		}
		committed.subject = "merge(" + context.job + "): agent branch into " + targetName;
		const AgentGitRun log = AgentGit(context.worktree, { "log", "--reverse", "--format=%s", "HEAD..MERGE_HEAD" });
		std::string body = "Agent commits:\n";
		for (const std::string& subject : OutputLines(log.output))
			body += "- " + subject + "\n";
		if (!resolutions.empty())
		{
			body += "\nResolved by rules:\n";
			for (const AgentMergeResolved& each : resolutions)
				body += "- " + each.path + ": " + each.rule + " (" + each.reason + ")\n";
		}
		else
			body += "\nNo conflicts.\n";
		while (!body.empty() && body.back() == '\n')
			body.pop_back();
		committed.body = body;
		const std::string message = committed.subject + "\n\n" + body + "\n\nAgent-Job: " + context.job + "\n";
		AgentGitRun commit = AgentGit(context.worktree, { "commit", "-q", "-F", "-" }, std::chrono::seconds(120), message);
		if (!commit.ok)
		{
			const std::string text = commit.Text();
			if (text.find("who you are") != std::string::npos || text.find("empty ident") != std::string::npos || text.find("unable to auto-detect") != std::string::npos
				|| text.find("Author identity unknown") != std::string::npos)
				commit = AgentGit(context.worktree, { "-c", "user.name=RedSquirrel agent", "-c", "user.email=agent@redsquirrel.local", "commit", "-q", "-F", "-" }, std::chrono::seconds(120), message);
		}
		if (!commit.ok)
		{
			committed.problem = "git commit failed: " + commit.Text();
			return committed;
		}
		committed.sha = Rev(context.worktree, "HEAD");
		committed.ok = !committed.sha.empty();
		return committed;
	}

	AgentOutcome AgentMergeAbortMerge(const AgentMergeContext& context, const std::string& mergeBranch)
	{
		std::string problem;
		if (!ContextOk(context, problem))
			return Fail(problem);
		if (!IsMergeBranchName(context.job, mergeBranch))
			return Fail("Only this job's merge branch can be removed.");
		if (AgentMergeIsMerging(context.worktree))
		{
			const AgentGitRun aborted = AgentGit(context.worktree, { "merge", "--abort" });
			if (!aborted.ok)
				return Fail("git merge --abort failed: " + aborted.Text());
		}
		if (CurrentBranch(context.worktree) == mergeBranch)
		{
			const AgentGitRun back = AgentGit(context.worktree, { "checkout", "-q", context.agentBranch });
			if (!back.ok)
				return Fail("The agent worktree could not go back to " + context.agentBranch + ": " + back.Text());
		}
		if (RefExists(context.worktree, "refs/heads/" + mergeBranch))
		{
			const AgentGitRun removed = AgentGit(context.worktree, { "branch", "-D", mergeBranch });
			if (!removed.ok)
				return Fail("The merge branch could not be deleted: " + removed.Text());
		}
		return Succeed();
	}

	// ---- facts ---------------------------------------------------------------------------------------------------------------

	AgentMergeFacts AgentMergeReadFacts(const AgentMergeContext& context, const AgentMergeSnapshot& snapshot, const std::vector<std::string>& ignoredUntracked)
	{
		AgentMergeFacts facts;
		const std::string& branch = snapshot.mergeBranch;
		if (!branch.empty())
		{
			facts.branchExists = RefExists(context.worktree, "refs/heads/" + branch);
			facts.nameOk = (branch == "agent/" + context.job + "-merge");
			if (facts.branchExists)
			{
				facts.mergeTip = Rev(context.worktree, "refs/heads/" + branch);
				const AgentGitRun parents = AgentGit(context.worktree, { "rev-list", "--parents", "-n", "1", facts.mergeTip });
				std::istringstream words(parents.output);
				std::vector<std::string> ids;
				for (std::string word; words >> word;)
					ids.push_back(word);
				const std::string agentNow = Rev(context.worktree, "refs/heads/" + context.agentBranch);
				facts.isMerge = (ids.size() == 3 && ids[1] == snapshot.targetTip && ids[2] == agentNow && agentNow == snapshot.agentTip);
			}
		}
		facts.merging = AgentMergeIsMerging(context.worktree);
		if (!snapshot.targetName.empty())
		{
			const std::string tipNow = Rev(context.personRepo, "refs/heads/" + snapshot.targetName);
			facts.userTipUnchanged = (tipNow == snapshot.targetTip);
			// mid-conflict the merge branch still sits on the target tip, so that alone is not "moved to the merge tip"
			facts.userTipIsMergeTip = (!facts.mergeTip.empty() && facts.mergeTip != snapshot.targetTip && tipNow == facts.mergeTip);
		}
		const AgentUserState now = AgentReadUserState(context.personRepo);
		const std::string nowStatus = FilteredStatus(now.status, ignoredUntracked);
		facts.userStatusClean = nowStatus.empty();
		facts.userCleanUntilConfirm = (!snapshot.user.Valid() || (now.branch == snapshot.user.branch && now.head == snapshot.user.head
			&& nowStatus == FilteredStatus(snapshot.user.status, ignoredUntracked)));
		return facts;
	}

	// ---- the move -----------------------------------------------------------------------------------------------------------

	std::string AgentMoveFirstSentence(const std::string& refusal)
	{
		const std::size_t dot = refusal.find('.');
		return (dot == std::string::npos ? refusal : refusal.substr(0, dot));
	}

	AgentMoveResult AgentMoveBranch(const AgentMoveRequest& request)
	{
		AgentMoveResult result;
		const std::filesystem::path& repo = request.personRepo;
		const auto refuse = [&result](const std::string& text)
		{
			result.refusal = text;
			return result;
		};
		const std::string movedOn = "Your branch moved on since the merge was prepared. Run the merge again.";
		if (repo.empty() || !SafeBranchName(request.targetName) || !IsHex(request.mergeTip))
			return refuse("The merge cannot be moved: the card has no valid branch or tip.");
		const std::string mergeNow = Rev(repo, "refs/heads/" + request.mergeBranch);
		if (mergeNow != request.mergeTip)
			return refuse("The merge branch changed after the merge was prepared. Run the merge again.");
		// 1. The target is still checked out (or not) as when the card was made, and the merge tip descends from its current tip.
		const bool checkedOut = (CurrentBranch(repo) == request.targetName);
		const std::string currentTip = Rev(repo, "refs/heads/" + request.targetName);
		if (currentTip.empty() || checkedOut != request.targetCheckedOut)
			return refuse(movedOn);
		if (!AgentGit(repo, { "merge-base", "--is-ancestor", currentTip, request.mergeTip }).ok)
			return refuse(movedOn);
		// 2. The merge commit's second parent is still the agent branch's tip.
		const std::string secondParent = Rev(repo, request.mergeTip + "^2");
		const std::string agentNow = Rev(repo, "refs/heads/" + request.agentBranch);
		if (secondParent.empty() || secondParent != agentNow || (!request.agentTip.empty() && agentNow != request.agentTip))
			return refuse("The agent branch changed after the merge was prepared. Run the merge again.");
		// 3. The person's tracked files are clean. Untracked files do not block the move: a fast-forward never touches them, and when
		// the merge would overwrite one, git itself refuses and the refusal below says so.
		if (checkedOut)
		{
			const AgentGitRun status = AgentGit(repo, { "--no-optional-locks", "status", "--porcelain", "--untracked-files=no" });
			if (!status.ok || !status.output.empty())
				return refuse("Your working copy has changes. Commit or stash them, then confirm again.");
		}
		if (request.beforeMove)
			request.beforeMove();
		// 4. The move: a fast-forward and nothing else.
		if (checkedOut)
		{
			const AgentGitRun moved = AgentGit(repo, { "merge", "--ff-only", request.mergeTip }, std::chrono::seconds(120));
			if (!moved.ok)
			{
				const std::string text = moved.Text();
				if (text.find("fast-forward") != std::string::npos)
					return refuse("Not a fast-forward. Your branch was not moved.");
				return refuse("git did not move your branch: " + text);
			}
		}
		else
		{
			const AgentGitRun moved = AgentGit(repo, { "update-ref", "refs/heads/" + request.targetName, request.mergeTip, currentTip });
			if (!moved.ok)
				return refuse("git did not move the branch: " + moved.Text());
		}
		result.newTip = Rev(repo, "refs/heads/" + request.targetName);
		result.moved = (result.newTip == request.mergeTip);
		if (!result.moved)
			result.refusal = "The branch is not at the merge tip after the move; check it in the Git place.";
		return result;
	}
}

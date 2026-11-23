#include "RedSquirrelPrCheck.h"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cstdlib>
#include <memory>
#include <regex>
#include <set>
#include <sstream>

#include "RedSquirrelAdo.h"
#include "RedSquirrelFileRules.h"
#include "RedSquirrelGitStatus.h"
#include "RedSquirrelProcess.h"
#include "RedSquirrelReview.h"
#include "RedSquirrelRules.h"
#include "RedSquirrelStoryCheck.h"

namespace redsquirrel
{
	namespace
	{
		constexpr const char* kDefaultSubject = R"(^(feat|fix|refactor|test|docs|chore)\([a-z0-9-]+\): .+)";
		constexpr const char* kDefaultWorkItem = R"((^|[^A-Za-z0-9&])(AB)?#[0-9]+)";
		constexpr const char* kDefaultWorkItemTitle = R"(^[^\s-].* - \S.*$)";
		constexpr int kDefaultSubjectLength = 72;
		constexpr std::size_t kLongestDiffLine = 2000;   // generated and minified lines are not searched
		constexpr std::size_t kLongestText = 2000;       // a subject, body or branch is searched in its first 2000 characters
		constexpr int kMostCommits = 1000;
		constexpr std::size_t kLargestDiff = 8u * 1024u * 1024u;

		// What a diff must not add when the rule lists nothing itself. Named, so a finding never repeats the text it found.
		struct KnownSecret
		{
			const char* label;
			const char* pattern;
		};
		const std::vector<KnownSecret>& KnownSecrets()
		{
			static const std::vector<KnownSecret> secrets = {
				{ "a private key", R"(-----BEGIN [A-Z ]*PRIVATE KEY-----)" },
				{ "a password or key in quotes", R"((password|passwd|pwd|secret|api[_-]?key|token|client[_-]?secret)\s*[:=]\s*["'][^"'\s]{6,}["'])" },
				{ "a cloud access key id", R"(\bAKIA[0-9A-Z]{16}\b)" },
				{ "an absolute path to a user folder", R"([A-Za-z]:\\+Users\\+)" },
				{ "an absolute path to a home folder", R"((^|[\s"'=(])/(home|Users)/[A-Za-z0-9._-]+/)" },
			};
			return secrets;
		}

		std::shared_ptr<const std::regex> Compile(const std::string& pattern, bool ignoreCase = false)
		{
			try
			{
				return std::make_shared<const std::regex>(pattern, ignoreCase ? std::regex::ECMAScript | std::regex::icase : std::regex::ECMAScript);
			}
			catch (const std::regex_error&)
			{
				return nullptr;
			}
		}

		// A regex that fails on its input (too complex) counts as no match; std::regex recurses, so long texts are cut first.
		bool Finds(const std::regex& expression, const std::string& text)
		{
			try
			{
				if (text.size() > kLongestText)
					return std::regex_search(text.substr(0, kLongestText), expression);
				return std::regex_search(text, expression);
			}
			catch (const std::regex_error&)
			{
				return false;
			}
			catch (const std::exception&)
			{
				return false;
			}
		}

		// The label of the first known secret the text has, or empty.
		std::string SecretIn(const std::string& text)
		{
			static const std::vector<std::pair<std::string, std::shared_ptr<const std::regex>>> compiled = []
			{
				std::vector<std::pair<std::string, std::shared_ptr<const std::regex>>> made;
				for (const KnownSecret& secret : KnownSecrets())
					made.emplace_back(secret.label, Compile(secret.pattern, true));
				return made;
			}();
			for (const auto& [label, expression] : compiled)
				if (expression && Finds(*expression, text))
					return label;
			return std::string();
		}

		// A subject as a finding shows it: hidden when it looks like it holds a secret.
		std::string ShownSubject(const std::string& subject)
		{
			const std::string secret = SecretIn(subject);
			return (secret.empty() ? "\"" + subject.substr(0, 200) + "\"" : "(hidden: it looks like it has " + secret + ")");
		}

		// A path as git writes it: "a/x y.cpp" or quoted with C escapes, "\"a/caf\\303\\251.cpp\"", maybe with a tab after it.
		std::string GitPath(std::string text)
		{
			const std::size_t tab = text.find('\t');
			if (tab != std::string::npos && (text.empty() || text[0] != '"'))
				text.erase(tab);
			if (text.size() >= 2 && text.front() == '"')
			{
				std::string out;
				for (std::size_t index = 1; index < text.size() && text[index] != '"'; ++index)
				{
					if (text[index] != '\\' || index + 1 >= text.size())
					{
						out += text[index];
						continue;
					}
					const char code = text[++index];
					if (code >= '0' && code <= '7' && index + 2 < text.size())
					{
						out += static_cast<char>(((code - '0') << 6) | ((text[index + 1] - '0') << 3) | (text[index + 2] - '0'));
						index += 2;
					}
					else
						out += code == 't' ? '\t' : code == 'n' ? '\n' : code;
				}
				text = out;
			}
			if (text.rfind("a/", 0) == 0 || text.rfind("b/", 0) == 0)
				text.erase(0, 2);
			return (text == "/dev/null" || text == "dev/null" ? std::string() : text);
		}

		int CodePoints(const std::string& text)
		{
			return static_cast<int>(std::count_if(text.begin(), text.end(), [](char letter) { return (static_cast<unsigned char>(letter) & 0xC0) != 0x80; }));
		}

		std::string Trimmed(const std::string& text)
		{
			const std::size_t first = text.find_first_not_of(" \t\r\n");
			if (first == std::string::npos)
				return std::string();
			const std::size_t last = text.find_last_not_of(" \t\r\n");
			return text.substr(first, last - first + 1);
		}

		std::string Lower(std::string text)
		{
			std::transform(text.begin(), text.end(), text.begin(), [](unsigned char letter) { return static_cast<char>(std::tolower(letter)); });
			return text;
		}

		bool IsWordLetter(char letter)
		{
			return (std::isalnum(static_cast<unsigned char>(letter)) != 0 || letter == '_' || (static_cast<unsigned char>(letter) & 0x80) != 0);
		}

		// A whole word, in any case: "Example" is found in "an example." but not in "examples".
		bool HasWord(const std::string& lowerLine, const std::string& lowerWord)
		{
			if (lowerWord.empty())
				return false;
			for (std::size_t at = lowerLine.find(lowerWord); at != std::string::npos; at = lowerLine.find(lowerWord, at + 1))
			{
				const bool startsWord = at == 0 || !IsWordLetter(lowerLine[at - 1]);
				const std::size_t end = at + lowerWord.size();
				const bool endsWord = end >= lowerLine.size() || !IsWordLetter(lowerLine[end]);
				if (startsWord && endsWord)
					return true;
			}
			return false;
		}

		bool MatchesAny(const std::string& path, const std::vector<std::string>& globs)
		{
			return std::any_of(globs.begin(), globs.end(), [&](const std::string& glob) { return FileRules::Matches(path, glob); });
		}

		std::string ShortHash(const std::string& hash)
		{
			return hash.substr(0, 7);
		}

		std::string Ordinal(std::size_t index)
		{
			return std::to_string(index + 1);
		}

		struct AddedLine
		{
			std::string path;
			int line = 0;
			std::string text;
		};

		// "@@ -12,3 +14,5 @@": the start and count of one side ('-' or '+'); a count left out is 1.
		void HunkSide(const std::string& header, char side, int& start, int& count)
		{
			start = 0;
			count = 0;
			const std::size_t at = header.find(std::string(" ") + side);
			if (at == std::string::npos)
				return;
			const char* text = header.c_str() + at + 2;
			char* end = nullptr;
			start = static_cast<int>(std::strtol(text, &end, 10));
			count = (end != nullptr && *end == ',') ? static_cast<int>(std::strtol(end + 1, nullptr, 10)) : 1;
		}

		// The added lines of a unified diff with their line numbers on the new side. Inside a hunk its counts decide, so
		// an added line that starts with "++" is not taken for a file header.
		std::vector<AddedLine> AddedLines(const std::string& diff)
		{
			std::vector<AddedLine> lines;
			std::istringstream stream(diff);
			std::string path;
			int next = 0;
			int oldLeft = 0;
			int newLeft = 0;
			for (std::string text; std::getline(stream, text);)
			{
				if (!text.empty() && text.back() == '\r')
					text.pop_back();
				if (oldLeft > 0 || newLeft > 0)
				{
					const char kind = text.empty() ? ' ' : text[0];
					if (kind == '+')
					{
						if (!path.empty())
							lines.push_back({ path, next, text.substr(1) });
						++next;
						--newLeft;
					}
					else if (kind == '-')
						--oldLeft;
					else if (kind != '\\')
					{
						++next;
						--oldLeft;
						--newLeft;
					}
					continue;
				}
				if (text.rfind("+++ ", 0) == 0)
					path = GitPath(text.substr(4));
				else if (text.rfind("@@ ", 0) == 0)
				{
					int start = 0;
					HunkSide(text, '-', start, oldLeft);
					HunkSide(text, '+', next, newLeft);
				}
			}
			return lines;
		}
	}

	PrData PrDataFromMergeView(const ado::MergeView& view)
	{
		PrData data;
		data.known = view.pullRequest.id > 0;
		data.id = view.pullRequest.id;
		data.title = view.pullRequest.title;
		data.description = view.pullRequest.description;
		data.sourceBranch = view.pullRequest.sourceBranch;
		data.targetBranch = view.pullRequest.targetBranch;
		for (const ado::WorkItem& item : view.workItems)
		{
			data.workItems.push_back(item.id);
			if ((item.type.empty() || item.type == "User Story" || item.type == "Bug") && !item.title.empty())
				data.workItemTitles.push_back(item.title);
		}
		return data;
	}

	std::vector<std::string> DiffPaths(const std::string& diff)
	{
		std::vector<std::string> paths;
		std::istringstream stream(diff);
		std::string fromHeader;   // diff --git a/<old> b/<new>, for a file without ---/+++ lines (binary, mode only)
		std::string oldPath;
		std::string newPath;
		const auto finish = [&]
		{
			const std::string path = !newPath.empty() ? newPath : !oldPath.empty() ? oldPath : fromHeader;
			if (!path.empty())
				paths.push_back(path);
			fromHeader.clear();
			oldPath.clear();
			newPath.clear();
		};
		bool inFile = false;
		int oldLeft = 0;
		int newLeft = 0;
		for (std::string text; std::getline(stream, text);)
		{
			if (!text.empty() && text.back() == '\r')
				text.pop_back();
			if (oldLeft > 0 || newLeft > 0)
			{
				const char kind = text.empty() ? ' ' : text[0];
				oldLeft -= kind == '+' || kind == '\\' ? 0 : 1;
				newLeft -= kind == '-' || kind == '\\' ? 0 : 1;
				continue;
			}
			if (text.rfind("diff --git ", 0) == 0)
			{
				if (inFile)
					finish();
				inFile = true;
				const std::size_t newSide = text.rfind(" b/");
				fromHeader = text.find('"') == std::string::npos && newSide != std::string::npos ? text.substr(newSide + 3) : std::string();
				if (text.find('"') != std::string::npos)
				{
					const std::size_t quote = text.rfind(" \"b/");
					fromHeader = quote != std::string::npos ? GitPath(text.substr(quote + 1)) : std::string();
				}
			}
			else if (text.rfind("--- ", 0) == 0)
				oldPath = GitPath(text.substr(4));
			else if (text.rfind("+++ ", 0) == 0)
				newPath = GitPath(text.substr(4));
			else if (text.rfind("@@ ", 0) == 0)
			{
				int start = 0;
				HunkSide(text, '-', start, oldLeft);
				HunkSide(text, '+', start, newLeft);
			}
		}
		if (inFile)
			finish();
		std::sort(paths.begin(), paths.end());
		paths.erase(std::unique(paths.begin(), paths.end()), paths.end());
		return paths;
	}

	std::vector<std::string> PrChecksUpTo(const RuleSet& rules, int level)
	{
		std::vector<std::string> ids;
		for (const Rule& rule : rules.rules)
			if (rule.kind == RuleKind::Pr && rule.enabled && rule.level <= level)
				ids.push_back(rule.id);
		return ids;
	}

	std::vector<StaticFinding> CheckPullRequest(const PrData& prData, const std::vector<PrCommit>& commits, const std::string& diff, const RuleSet& rules,
		const std::string& branch, int level, std::vector<std::string>* notes, const std::vector<std::string>* changedPaths)
	{
		std::vector<StaticFinding> findings;
		const std::string branchName = !prData.sourceBranch.empty() ? prData.sourceBranch : branch;
		const auto note = [&](const std::string& text)
		{
			if (notes != nullptr)
				notes->push_back(text);
		};
		std::vector<AddedLine> added;
		bool addedRead = false;
		for (const std::string& id : PrChecksUpTo(rules, level))
		{
			const Rule& rule = *rules.Find(id);
			const std::string check = rule.check.empty() ? rule.id : rule.check;
			const auto add = [&](const std::string& path, int line, const std::string& where, const std::string& text)
			{
				StaticFinding finding(rule.id, path, line, line, where, rule.message.empty() ? text : rule.message + " (" + text + ")", rule.severity);
				finding.citation = rule.citation;
				findings.push_back(std::move(finding));
			};
			if (check == "commit-subject")
			{
				const std::shared_ptr<const std::regex> expression = Compile(rule.pattern.empty() ? kDefaultSubject : rule.pattern);
				for (const PrCommit& commit : commits)
					if (expression && !Finds(*expression, commit.subject))
						add("", 0, "commit " + ShortHash(commit.hash), "The subject " + ShownSubject(commit.subject) + " does not follow the commit format.");
			}
			else if (check == "subject-length")
			{
				const int limit = rule.limit > 0 ? rule.limit : kDefaultSubjectLength;
				for (const PrCommit& commit : commits)
					if (CodePoints(commit.subject) > limit)
						add("", 0, "commit " + ShortHash(commit.hash), "The subject is " + std::to_string(CodePoints(commit.subject)) + " characters long (limit " +
							std::to_string(limit) + ").");
			}
			else if (check == "work-item")
			{
				const std::shared_ptr<const std::regex> expression = Compile(rule.pattern.empty() ? kDefaultWorkItem : rule.pattern);
				bool linked = !prData.workItems.empty() || StoryFromBranch(branchName) > 0;
				for (std::size_t index = 0; !linked && expression && index < commits.size(); ++index)
					linked = Finds(*expression, commits[index].subject) || Finds(*expression, commits[index].body);
				if (!linked)
					add("", 0, prData.known ? "pull request " + std::to_string(prData.id) : "branch " + branchName,
						"No linked work item: the pull request links none, the branch name has no number and no commit names one (#123).");
			}
			else if (check == "work-item-title")
			{
				const std::shared_ptr<const std::regex> expression = Compile(rule.pattern.empty() ? kDefaultWorkItemTitle : rule.pattern);
				if (prData.workItemTitles.empty())
				{
					note("\"" + rule.id + "\" was not checked: no work item titles are available for this pull request.");
					continue;
				}
				for (const std::string& title : prData.workItemTitles)
					if (expression && !Finds(*expression, title))
						add("", 0, "work item " + ShownSubject(title), "The work item title should follow \"<Component> - <Short description>\".");
			}
			else if (check == "pr-description")
			{
				if (!prData.known)
				{
					note("\"" + rule.id + "\" was not checked: no pull request for this branch in the Azure DevOps copy.");
					continue;
				}
				const int wanted = (std::max)(rule.limit, 1);
				const int length = CodePoints(Trimmed(prData.description));
				if (length == 0)
					add("", 0, "pull request " + std::to_string(prData.id), "The pull request has no description.");
				else if (length < wanted)
					add("", 0, "pull request " + std::to_string(prData.id), "The description has " + std::to_string(length) + " characters; at least " +
						std::to_string(wanted) + " are asked for.");
			}
			else if (check == "tests-touched")
			{
				const std::vector<std::string> sources = rule.sources.empty() ? std::vector<std::string>{ "**/*.cpp", "**/*.cc", "**/*.cxx", "**/*.h", "**/*.hpp" }
					: rule.sources;
				const std::vector<std::string> tests = rule.tests.empty() ? std::vector<std::string>{ "**/tests/**", "**/test/**", "**/*Tests.cpp", "**/*Test.cpp",
					"**/*_test.cpp", "**/test_*.cpp" } : rule.tests;
				std::vector<std::string> changedSources;
				bool testsChanged = false;
				for (const std::string& path : changedPaths != nullptr ? *changedPaths : DiffPaths(diff))
				{
					if (MatchesAny(path, tests))
						testsChanged = true;
					else if (MatchesAny(path, sources))
						changedSources.push_back(path);
				}
				if (!changedSources.empty() && !testsChanged)
					add(changedSources.front(), 0, "diff", std::to_string(changedSources.size()) + " source files changed and no test file did (first: " +
						changedSources.front() + ").");
			}
			else if (check == "branch-name")
			{
				const std::shared_ptr<const std::regex> expression = Compile(rule.pattern);
				if (branchName.empty())
					note("\"" + rule.id + "\" was not checked: the branch is not known.");
				else if (expression && !Finds(*expression, branchName))
					add("", 0, "branch " + branchName, "The branch name \"" + branchName + "\" does not follow the branch naming.");
			}
			else if (check == "target-branch")
			{
				const std::shared_ptr<const std::regex> expression = Compile(rule.pattern);
				if (!prData.known || prData.targetBranch.empty())
					note("\"" + rule.id + "\" was not checked: no pull request for this branch in the Azure DevOps copy.");
				else if (expression && !Finds(*expression, prData.targetBranch))
					add("", 0, "pull request " + std::to_string(prData.id), "The pull request targets \"" + prData.targetBranch + "\", not the branch the team merges into.");
			}
			else if (check == "diff-content")
			{
				if (!addedRead)
				{
					added = AddedLines(diff);
					addedRead = true;
				}
				std::vector<std::pair<std::string, std::shared_ptr<const std::regex>>> patterns;
				if (rule.forbidden.empty() && rule.names.empty())
					for (const KnownSecret& secret : KnownSecrets())
						patterns.emplace_back(secret.label, Compile(secret.pattern, true));
				for (std::size_t index = 0; index < rule.forbidden.size(); ++index)
					patterns.emplace_back("text matching pattern " + Ordinal(index) + " of the rule", Compile(rule.forbidden[index]));
				std::vector<std::string> names;
				for (const std::string& name : rule.names)
					names.push_back(Lower(Trimmed(name)));
				for (const AddedLine& line : added)
				{
					if (line.text.size() > kLongestDiffLine)
						continue;
					std::string found;
					for (const auto& [label, expression] : patterns)
						if (expression && Finds(*expression, line.text))
						{
							found = label;
							break;
						}
					if (found.empty() && !names.empty())
					{
						const std::string lower = Lower(line.text);
						for (std::size_t index = 0; index < names.size() && found.empty(); ++index)
							if (HasWord(lower, names[index]))
								found = "name " + Ordinal(index) + " of the rule's list";
					}
					// The text itself is never repeated: it may be the secret.
					if (!found.empty())
						add(line.path, line.line, "diff", "The line adds " + found + ".");
				}
			}
		}
		return findings;
	}

	StaticRun PrCheckRun(const std::string& scope, const std::vector<StaticFinding>& findings, const RuleSet& rules, int level)
	{
		StaticRun run;
		run.scope = scope;
		run.checks = PrChecksUpTo(rules, level);
		std::vector<StaticCheck> announced;
		for (const std::string& id : run.checks)
		{
			const Rule& rule = *rules.Find(id);
			const std::string check = rule.check.empty() ? rule.id : rule.check;
			announced.push_back({ rule.id, rule.title, "Pull request", rule.level, rule.severity, rule.message.empty() ? "Pull request check " + check + "." : rule.message });
			if (!rule.citation.Empty())
				run.citations[id] = rule.citation;
		}
		RegisterRuleChecks(announced);
		run.checkInfo = announced;
		run.findings = findings;
		return run;
	}

	std::vector<PrCommit> ParseGitLog(const std::string& text)
	{
		std::vector<PrCommit> commits;
		std::size_t start = 0;
		while (start < text.size())
		{
			std::size_t end = text.find('\x1e', start);
			if (end == std::string::npos)
				end = text.size();
			const std::string record = Trimmed(text.substr(start, end - start));
			start = end + 1;
			if (record.empty())
				continue;
			const std::size_t first = record.find('\x1f');
			const std::size_t second = first == std::string::npos ? std::string::npos : record.find('\x1f', first + 1);
			PrCommit commit;
			commit.hash = record.substr(0, first);
			if (first != std::string::npos)
				commit.subject = record.substr(first + 1, second == std::string::npos ? std::string::npos : second - first - 1);
			if (second != std::string::npos)
				commit.body = Trimmed(record.substr(second + 1));
			commits.push_back(std::move(commit));
		}
		return commits;
	}

	namespace
	{
		std::string Git(const std::filesystem::path& root, std::vector<std::string> arguments, bool& ok)
		{
			arguments.insert(arguments.begin(), { "-c", "core.pager=", "-c", "core.quotePath=false" });
			const ProcessResult run = RunProcess("git", arguments, root, {}, std::chrono::seconds(60));
			ok = run.Succeeded();
			return run.output;
		}

		bool RefExists(const std::filesystem::path& root, const std::string& ref)
		{
			bool ok = false;
			Git(root, { "rev-parse", "--verify", "--quiet", ref + "^{commit}" }, ok);
			return ok;
		}
	}

	std::vector<BaseCandidate> FindBaseCandidates(const std::filesystem::path& root, const std::string& head)
	{
		std::vector<BaseCandidate> candidates;
		if (!IsSafeRef(head))
			return candidates;
		bool ok = false;
		const std::string branch = Trimmed(Git(root, { "rev-parse", "--abbrev-ref", head }, ok));
		const std::string headCommit = Trimmed(Git(root, { "rev-parse", "--verify", "--quiet", head + "^{commit}" }, ok));
		if (!ok)
			return candidates;
		const std::vector<std::string> mainNames = { "main", "master", "develop" };
		std::vector<std::string> remotes;
		{
			std::istringstream lines(Git(root, { "remote" }, ok));
			for (std::string remote; std::getline(lines, remote);)
				if (!Trimmed(remote).empty())
					remotes.push_back(Trimmed(remote));
			// A remote-tracking branch can outlive its remote (or be made by hand): its prefix counts as a remote name, so origin/master still beats a stale local master.
			std::istringstream refs(Git(root, { "for-each-ref", "--format=%(refname:short)", "refs/remotes" }, ok));
			for (std::string ref; std::getline(refs, ref);)
			{
				ref = Trimmed(ref);
				const std::size_t slash = ref.find('/');
				if (slash == std::string::npos || slash == 0)
					continue;
				const std::string remote = ref.substr(0, slash);
				if (std::find(remotes.begin(), remotes.end(), remote) == remotes.end())
					remotes.push_back(remote);
			}
		}
		std::vector<std::pair<std::string, std::string>> names;   // name, why
		std::vector<std::string> remoteHeads;
		for (const std::string& remote : remotes)
		{
			// Each remote's HEAD names its main branch, whatever the remote is called.
			const std::string remoteHead = Trimmed(Git(root, { "symbolic-ref", "--quiet", "--short", "refs/remotes/" + remote + "/HEAD" }, ok));
			if (ok && !remoteHead.empty())
				remoteHeads.push_back(remoteHead);
		}
		if (!branch.empty() && branch != "HEAD")
		{
			const std::string upstream = Trimmed(Git(root, { "rev-parse", "--abbrev-ref", "--symbolic-full-name", branch + "@{upstream}" }, ok));
			const std::size_t slash = upstream.find('/');
			const std::string shortName = slash == std::string::npos ? upstream : upstream.substr(slash + 1);
			// Only an upstream that is a main branch is a base; a feature-style upstream is where the branch was pushed.
			const bool mainLike = std::find(mainNames.begin(), mainNames.end(), shortName) != mainNames.end()
				|| std::find(remoteHeads.begin(), remoteHeads.end(), upstream) != remoteHeads.end();
			if (ok && !upstream.empty() && shortName != branch && mainLike)
				names.push_back({ upstream, "upstream" });
		}
		for (const std::string& remoteHead : remoteHeads)
			names.push_back({ remoteHead, remoteHead.substr(0, remoteHead.find('/')) + "/HEAD" });
		for (const std::string& main : mainNames)
		{
			for (const std::string& remote : remotes)
				names.push_back({ remote + "/" + main, "main branch" });
			names.push_back({ main, "main branch" });
		}
		// One list of the branches answers every candidate; git is asked name by name only when the list cannot be read.
		std::set<std::string> branchRefs;
		const bool listed = ReadBranchRefNames(root, branchRefs);
		for (const auto& [name, why] : names)
		{
			if (name == branch || !IsSafeRef(name) || std::any_of(candidates.begin(), candidates.end(), [&name](const BaseCandidate& known) { return known.name == name; }))
				continue;
			if (listed ? (branchRefs.count("refs/heads/" + name) == 0 && branchRefs.count("refs/remotes/" + name) == 0) : !RefExists(root, name))
				continue;
			const std::string mergeBase = Trimmed(Git(root, { "merge-base", name, headCommit }, ok));
			if (!ok || mergeBase.empty())
				continue;
			const std::string count = Trimmed(Git(root, { "rev-list", "--count", mergeBase + ".." + headCommit, "--" }, ok));
			BaseCandidate candidate;
			candidate.name = name;
			candidate.mergeBase = mergeBase;
			candidate.commits = ok ? std::atoi(count.c_str()) : 0;
			candidate.why = why;
			candidates.push_back(candidate);
		}
		return candidates;
	}

	std::string PickBase(const std::vector<BaseCandidate>& candidates)
	{
		// The nearest main branch: the fewest own commits on top of it (ties: the earlier in the list).
		const BaseCandidate* best = nullptr;
		for (const BaseCandidate& candidate : candidates)
			if (candidate.commits > 0 && (best == nullptr || candidate.commits < best->commits))
				best = &candidate;
		if (best != nullptr)
			return best->name;
		return (candidates.empty() ? std::string() : candidates.front().name);
	}

	PrGitRange ReadGitRange(const std::filesystem::path& root, const std::string& range)
	{
		PrGitRange result;
		const std::string text = Trimmed(range);
		const std::size_t dots = text.find("..");
		if (dots == std::string::npos)
		{
			result.base = text;
			result.head = "HEAD";
		}
		else
		{
			result.base = text.substr(0, dots);
			const std::size_t headStart = text.compare(dots, 3, "...") == 0 ? dots + 3 : dots + 2;
			result.head = text.substr(headStart);
			if (result.head.empty())
				result.head = "HEAD";
		}
		if (result.base.empty() && IsSafeRef(result.head))
			result.base = PickBase(FindBaseCandidates(root, result.head));
		if (result.base.empty())
		{
			result.error = "No main branch to compare with (tried the upstream, origin/HEAD, main, master and develop): pick a base branch";
			return result;
		}
		if (!IsSafeRef(result.base) || !IsSafeRef(result.head))
		{
			result.error = "Not a branch or commit name: " + text;
			return result;
		}
		if (!RefExists(root, result.base) || !RefExists(root, result.head))
		{
			result.error = "git does not know " + (RefExists(root, result.base) ? result.head : result.base);
			return result;
		}
		bool ok = false;
		// "--" ends the revisions: nothing after it is read as an option or a ref.
		result.commits = ParseGitLog(Git(root, { "log", "--no-merges", "--max-count=" + std::to_string(kMostCommits), "--format=%H%x1f%s%x1f%b%x1e",
			result.base + ".." + result.head, "--" }, ok));
		if (!ok)
		{
			result.error = "git log failed for " + result.base + ".." + result.head;
			return result;
		}
		std::reverse(result.commits.begin(), result.commits.end());   // oldest first; the newest are the ones kept when there are too many
		if (static_cast<int>(result.commits.size()) >= kMostCommits)
			result.notes.push_back("Only the newest " + std::to_string(kMostCommits) + " commits of " + result.base + ".." + result.head + " were checked.");
		// Fixed prefixes and no converters: diff.noprefix, diff.mnemonicPrefix or a textconv in the person's config must not
		// change what is parsed.
		const std::vector<std::string> plain = { "--no-color", "--no-ext-diff", "--no-textconv", "--src-prefix=a/", "--dst-prefix=b/" };
		std::vector<std::string> arguments = { "diff" };
		arguments.insert(arguments.end(), plain.begin(), plain.end());
		arguments.insert(arguments.end(), { "-U0", result.base + "..." + result.head, "--" });
		result.diff = Git(root, arguments, ok);
		if (!ok)
		{
			result.error = "git diff failed for " + result.base + "..." + result.head;
			return result;
		}
		if (result.diff.size() > kLargestDiff)
		{
			const std::size_t cut = result.diff.rfind('\n', kLargestDiff);
			result.diff.resize(cut == std::string::npos ? kLargestDiff : cut + 1);
			result.notes.push_back("The diff is larger than " + std::to_string(kLargestDiff / (1024 * 1024)) + " MB; only its start was checked for content.");
		}
		const std::string names = Git(root, { "diff", "--no-color", "--name-only", "-z", "--no-renames", result.base + "..." + result.head, "--" }, ok);
		for (std::size_t start = 0; ok && start < names.size();)
		{
			const std::size_t end = names.find('\0', start);
			const std::string path = names.substr(start, end == std::string::npos ? std::string::npos : end - start);
			if (!path.empty())
				result.paths.push_back(path);
			start = end == std::string::npos ? names.size() : end + 1;
		}
		std::sort(result.paths.begin(), result.paths.end());
		// The branch name only for a local branch: a remote ref or a commit has none to check.
		const std::string full = Trimmed(Git(root, { "rev-parse", "--symbolic-full-name", result.head }, ok));
		result.branch = ok && full.rfind("refs/heads/", 0) == 0 ? full.substr(11) : std::string();
		return result;
	}
}

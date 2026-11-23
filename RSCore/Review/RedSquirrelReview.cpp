#include "RedSquirrelReview.h"

#include <algorithm>
#include <fstream>
#include <map>
#include <set>
#include <sstream>

#include "RedSquirrelCppParser.h"
#include "RedSquirrelFileRules.h"
#include "RedSquirrelGitRunCache.h"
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

		GitOutput Git(const std::filesystem::path& root, std::vector<std::string> arguments, GitRunCache* cache = nullptr)
		{
			arguments.insert(arguments.begin(), { "-c", "core.pager=", "-c", "core.quotePath=false" });
			const auto run = [&]
			{
				const ProcessResult result = RunProcess("git", arguments, root);
				return GitAnswer{ result.Succeeded(), result.Succeeded() ? result.output : result.errors };
			};
			// With a run cache the question is a read-only one: an identical one that another run has going is joined, not started twice.
			const GitAnswer answer = (cache != nullptr ? cache->Answer(arguments, [&] { return JoinRunning(root.generic_string(), arguments, run); }) : run());
			return { answer.ok, answer.text };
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

		bool IsCode(const std::string& relPath)
		{
			const std::size_t dot = relPath.rfind('.');
			static const std::set<std::string> extensions = { ".c", ".cc", ".cpp", ".cxx", ".h", ".hh", ".hpp", ".hxx", ".inl", ".ipp" };
			return dot != std::string::npos && extensions.count(relPath.substr(dot)) > 0;
		}
	}

	std::map<std::string, ShownFile> ShowFilesAt(const std::filesystem::path& root, const std::vector<std::pair<std::string, std::string>>& revisionAndPath,
		GitRunCache* gitCache)
	{
		std::map<std::string, ShownFile> shown;
		std::vector<std::string> specs;
		std::set<std::string> seen;
		for (const auto& [revision, relPath] : revisionAndPath)
		{
			if (revision.empty() || relPath.empty())
				continue;
			const std::string spec = revision + ":" + relPath;
			if (!seen.insert(spec).second)
				continue;
			if (gitCache != nullptr && gitCache->Has({ "-c", "core.pager=", "-c", "core.quotePath=false", "show", spec }))
				continue;
			specs.push_back(spec);
		}
		if (specs.size() < 2)
			return shown;
		const std::vector<GitObject> objects = GitServiceFor(root)->ReadObjectsOnce(specs);
		for (std::size_t position = 0; position < objects.size() && position < specs.size(); ++position)
		{
			const GitObject& object = objects[position];
			ShownFile file;
			if (object.found && object.type == "blob")
				file = { true, object.content };
			else if (!object.found && !object.failed)
				file = { false, "fatal: path does not exist: " + specs[position] };
			else
				continue;   // a tree, or git could not be asked: its own `git show` answers
			if (gitCache != nullptr)
				gitCache->Put({ "-c", "core.pager=", "-c", "core.quotePath=false", "show", specs[position] }, GitAnswer{ file.ok, file.text });
			shown.emplace(specs[position], std::move(file));
		}
		return shown;
	}

	std::vector<std::pair<int, int>> ChangedLines(const std::string& unifiedDiff, const std::string& relPath)
	{
		std::vector<std::pair<int, int>> ranges;
		bool inFile = false;
		for (const std::string& line : Lines(unifiedDiff))
		{
			if (line.rfind("+++ ", 0) == 0)
				inFile = line == "+++ b/" + relPath;
			else if (inFile && line.rfind("@@ ", 0) == 0)
			{
				const std::size_t plus = line.find(" +");
				if (plus == std::string::npos)
					continue;
				const int first = std::atoi(line.c_str() + plus + 2);
				const std::size_t comma = line.find(',', plus);
				const std::size_t space = line.find(' ', plus + 2);
				const int count = comma != std::string::npos && comma < space ? std::atoi(line.c_str() + comma + 1) : 1;
				// A pure removal (count 0) still touches the function around the line it left.
				ranges.push_back({ first, first + std::max(count, 1) - 1 });
			}
		}
		return ranges;
	}

	bool IsSafeRef(const std::string& ref)
	{
		if (ref.empty() || ref.front() == '-' || ref.find("..") != std::string::npos)
			return false;
		for (const char character : ref)
			if (static_cast<unsigned char>(character) <= ' ')
				return false;
		return true;
	}

	bool IsFunctionFinding(const std::string& check)
	{
		return (check == "long-function" || check == "complexity" || check == "many-parameters");
	}

	std::string FunctionFindingKey(const StaticFinding& finding)
	{
		return (finding.check + "|" + finding.path + "|" + finding.symbol);
	}

	std::set<std::string> FunctionFindingsAtBase(const std::filesystem::path& root, const std::string& base, const std::string& relPath,
		const std::vector<std::string>& checks, const RuleSet* rules, GitRunCache* gitCache)
	{
		std::set<std::string> keys;
		if (base.empty() || !IsSafeRef(base) || relPath.empty())
			return keys;
		const GitOutput content = Git(root, { "show", PreferRemoteBranch(root, base, gitCache) + ":" + relPath }, gitCache);
		if (!content.ok)
			return keys;
		for (const StaticFinding& finding : CheckSource(relPath, content.text, checks, rules))
			if (IsFunctionFinding(finding.check))
				keys.insert(FunctionFindingKey(finding));
		return keys;
	}

	ReviewTips CurrentReviewTips(const std::filesystem::path& root, const std::string& base, const std::string& head)
	{
		ReviewTips tips;
		if ((!base.empty() && !IsSafeRef(base)) || !IsSafeRef(head))
			return tips;
		std::string baseName = PreferRemoteBranch(root, base);
		if (baseName.empty())
			for (const char* candidate : { "main", "master", "HEAD~1" })
			{
				const std::string preferred = PreferRemoteBranch(root, candidate);
				if (Git(root, { "rev-parse", "--verify", "--quiet", preferred }).ok)
				{
					baseName = preferred;
					break;
				}
			}
		tips.baseTip = Trimmed(Git(root, { "rev-parse", baseName + "^{commit}" }).text);
		tips.headTip = Trimmed(Git(root, { "rev-parse", head + "^{commit}" }).text);
		return tips;
	}

	ReviewReport BuildReview(GraphQueries& graph, const std::string& repositoryId, const std::filesystem::path& root,
		const std::string& base, int callersPerFunction, const std::string& head, GitRunCache* gitCache, bool checkMergeCleanliness)
	{
		const auto git = [&](std::vector<std::string> arguments) { return redsquirrel::Git(root, std::move(arguments), gitCache); };
		ReviewReport report;
		if ((!base.empty() && !IsSafeRef(base)) || !IsSafeRef(head))
		{
			report.error = "Not a branch or commit name: " + (IsSafeRef(head) ? base : head);
			return report;
		}
		if (!git({ "rev-parse", "--is-inside-work-tree" }).ok)
		{
			report.error = "The repository is not a git working tree";
			return report;
		}
		report.base = PreferRemoteBranch(root, base, gitCache);
		if (report.base.empty())
			for (const char* candidate : { "main", "master", "HEAD~1" })
			{
				const std::string preferred = PreferRemoteBranch(root, candidate, gitCache);
				if (git({ "rev-parse", "--verify", "--quiet", preferred }).ok)
				{
					report.base = preferred;
					break;
				}
			}
		report.baseSha = Trimmed(git({ "rev-parse", "--short", report.base + "^{commit}" }).text);
		report.baseTip = Trimmed(git({ "rev-parse", report.base + "^{commit}" }).text);
		report.headTip = Trimmed(git({ "rev-parse", head + "^{commit}" }).text);
		const GitOutput mergeBase = git({ "merge-base", report.base, head });
		if (!mergeBase.ok)
		{
			report.error = "No common commit with " + report.base + ": " + Trimmed(mergeBase.text);
			return report;
		}
		const std::string from = Trimmed(mergeBase.text);
		report.head = Trimmed(git({ "rev-parse", "--short", head }).text);
		report.branch = head == "HEAD" ? Trimmed(git({ "rev-parse", "--abbrev-ref", "HEAD" }).text) : head;

		const GitOutput status = git({ "diff", "--name-status", "-M", from, head });
		const GitOutput counts = git({ "diff", "--numstat", "-M", from, head });
		const GitOutput diff = git({ "diff", "--unified=0", "--no-color", "-M", from, head });
		const GitOutput readable = git({ "diff", "--unified=3", "--no-color", "-M", from, head });
		std::map<std::string, std::string> patches;   // path -> its part of the readable diff
		{
			std::string current;
			for (const std::string& line : Lines(readable.text))
			{
				if (line.rfind("diff --git ", 0) == 0)
				{
					const std::size_t to = line.rfind(" b/");
					current = to == std::string::npos ? std::string() : line.substr(to + 3);
				}
				if (!current.empty() && patches[current].size() < kPatchLimit)
					patches[current] += line + "\n";
			}
		}
		for (const std::string& subject : Lines(git({ "log", "--reverse", "--format=%s", from + ".." + head }).text))
			if (!subject.empty())
				report.commits.push_back(subject);
		if (checkMergeCleanliness)   // only the review pages show it; the packet does not, so it skips this slow, object-writing call
		{
			const ProcessResult merged = RunProcess("git", { "merge-tree", "--write-tree", "--quiet", report.base, head }, root);
			report.mergesCleanly = merged.exitCode == 0 ? 1 : merged.exitCode == 1 ? 0 : -1;
		}
		if (!status.ok || !diff.ok)
		{
			report.error = "git diff failed: " + Trimmed(status.ok ? diff.text : status.text);
			return report;
		}
		CppParser parser;
		std::map<std::string, std::pair<int, int>> lineCounts;
		for (const std::string& line : Lines(counts.text))
		{
			std::istringstream fields(line);
			std::string added, removed, path;
			fields >> added >> removed;
			std::getline(fields >> std::ws, path);
			if (const std::size_t arrow = path.find(" => "); arrow != std::string::npos)
				path = path.substr(arrow + 4);
			lineCounts[path] = { added == "-" ? 0 : std::atoi(added.c_str()), removed == "-" ? 0 : std::atoi(removed.c_str()) };
		}

		// The head versions of every changed code file, read together: one git process, not one per file.
		std::map<std::string, ShownFile> headFiles;
		{
			std::vector<std::pair<std::string, std::string>> wanted;
			for (const std::string& line : Lines(status.text))
				if (!line.empty() && line[0] != 'D' && line.find('\t') != std::string::npos && IsCode(line.substr(line.rfind('\t') + 1)))
					wanted.emplace_back(head, line.substr(line.rfind('\t') + 1));
			headFiles = ShowFilesAt(root, wanted, gitCache);   // also kept in the run cache when there is one
		}

		for (const std::string& line : Lines(status.text))
		{
			if (line.empty())
				continue;
			std::vector<std::string> fields;
			std::istringstream split(line);
			for (std::string field; std::getline(split, field, '\t');)
				fields.push_back(field);
			if (fields.size() < 2)
				continue;
			ReviewFile file;
			const char code = fields[0][0];
			file.status = code == 'A' ? "added" : code == 'D' ? "deleted" : code == 'R' ? "renamed" : "modified";
			file.relPath = fields.back();
			std::tie(file.added, file.removed) = lineCounts[file.relPath];
			file.patch = patches[file.relPath];
			if (code != 'D' && IsCode(file.relPath))
			{
				// The file as it is on head, parsed here: right even when head is not checked out.
				const auto readTogether = headFiles.find(head + ":" + file.relPath);
				const GitOutput content = (readTogether != headFiles.end() ? GitOutput{ readTogether->second.ok, readTogether->second.text } : git({ "show", head + ":" + file.relPath }));
				const ParsedFile parsed = content.ok ? parser.Parse(file.relPath, content.text, LanguageFor(file.relPath)) : ParsedFile{};
				const std::vector<std::pair<int, int>> changed = ChangedLines(diff.text, file.relPath);
				std::set<std::string> inChange;
				for (const SymbolInfo& symbol : parsed.symbols)
				{
					if ((symbol.kind != SymbolKind::Function && symbol.kind != SymbolKind::Method) || !symbol.isDefinition)
						continue;
					const bool touched = std::any_of(changed.begin(), changed.end(), [&](const std::pair<int, int>& range) {
						return range.first <= symbol.span.endLine && range.second >= symbol.span.startLine;
					});
					if (touched && inChange.insert(symbol.qualifiedName).second)
					{
						ReviewFunction function{ symbol.qualifiedName, SymbolKindName(symbol.kind), symbol.span.startLine, symbol.span.endLine, {} };
						function.isNew = std::any_of(changed.begin(), changed.end(), [&](const std::pair<int, int>& range) {
							return range.first <= symbol.span.startLine && range.second >= symbol.span.endLine;
						});
						function.signatureChanged = !function.isNew && std::any_of(changed.begin(), changed.end(), [&](const std::pair<int, int>& range) {
							return range.first <= symbol.span.startLine && range.second >= symbol.span.startLine;
						});
						const std::vector<std::string> body = Lines(content.text);
						for (int line = symbol.span.startLine; line <= symbol.span.endLine && line <= static_cast<int>(body.size()); ++line)
						{
							const std::string& text = body[static_cast<std::size_t>(line - 1)];
							for (const char* word : { "lock_guard", "unique_lock", "scoped_lock", "shared_lock", ".lock()", "EnterCriticalSection" })
								if (text.find(word) != std::string::npos)
									function.lockSeen = true;
							const bool added = std::any_of(changed.begin(), changed.end(), [&](const std::pair<int, int>& range) {
								return range.first <= line && range.second >= line;
							});
							if (added)
								for (const char* word : { "std::thread", "std::jthread", "std::async", "CreateThread", "_beginthreadex", ".detach()" })
									if (text.find(word) != std::string::npos)
										function.startsThread = true;
						}
						file.functions.push_back(std::move(function));
					}
				}
			}
			report.files.push_back(std::move(file));
		}

		std::set<std::string> touchedNames;   // a caller that is itself in the change is reviewed anyway
		for (const ReviewFile& file : report.files)
			for (const ReviewFunction& function : file.functions)
				touchedNames.insert(function.name);
		for (ReviewFile& file : report.files)
			for (ReviewFunction& function : file.functions)
				for (const GraphRow& caller : graph.CallersOf(repositoryId, function.name, callersPerFunction * 2))
					if (!touchedNames.count(caller.name) && static_cast<int>(function.callers.size()) < callersPerFunction)
						function.callers.push_back({ caller.name, caller.relPath, caller.line });

		// The checks: what a reviewer looks at first, found without a model.
		std::set<std::string> changedPaths;
		bool testTouched = false;
		for (const ReviewFile& file : report.files)
		{
			changedPaths.insert(file.relPath);
			std::string lower = file.relPath;
			std::transform(lower.begin(), lower.end(), lower.begin(), [](unsigned char letter) { return static_cast<char>(std::tolower(letter)); });
			if (lower.find("test") != std::string::npos)
				testTouched = true;
		}
		for (const ReviewFile& file : report.files)
			for (const ReviewFunction& function : file.functions)
			{
				if (function.signatureChanged)
				{
					std::vector<const ReviewCaller*> untouched;
					for (const ReviewCaller& caller : function.callers)
						if (!changedPaths.count(caller.relPath))
							untouched.push_back(&caller);
					if (!untouched.empty())
					{
						std::string places;
						for (std::size_t index = 0; index < untouched.size() && index < 4; ++index)
							places += (index > 0 ? ", " : "") + untouched[index]->relPath + ":" + std::to_string(untouched[index]->line);
						report.checks.push_back({ "watch", "Signature of `" + function.name + "` changed; " + std::to_string(untouched.size()) +
							(untouched.size() == 1 ? " caller in a file" : " callers in files") + " this change does not touch: " + places,
							file.relPath, function.startLine });
					}
				}
				if (function.startsThread)
					report.checks.push_back({ "thread", "New thread in `" + function.name + "`" + (function.lockSeen ? "." : "; check: no lock seen in it."),
						file.relPath, function.startLine });
			}
		if (!report.files.empty() && !testTouched)
			report.checks.push_back({ "info", "No test touched.", "", 0 });
		if (report.mergesCleanly == 0)
			report.checks.push_back({ "watch", "Does not merge cleanly into " + report.base + ".", "", 0 });

		std::ifstream rules(root / ".redsquirrel" / "review.md", std::ios::binary);
		std::ostringstream text;
		text << rules.rdbuf();
		report.instructions = text.str();
		return report;
	}

	std::string ReviewToMarkdown(const ReviewReport& report)
	{
		if (!report.error.empty())
			return report.error;
		int functions = 0;
		int callers = 0;
		for (const ReviewFile& file : report.files)
			for (const ReviewFunction& function : file.functions)
			{
				++functions;
				callers += static_cast<int>(function.callers.size());
			}
		std::string text = "---\nkind: rsreview\nbranch: " + report.branch + "\nhead: " + report.head + "\nbase: " + report.base + "\n---\n\n";
		text += "# Review of " + report.branch + "\n\n";
		const auto count = [](std::size_t number, const char* one, const char* many) { return std::to_string(number) + " " + (number == 1 ? one : many); };
		text += count(report.files.size(), "file", "files") + " changed, " + count(static_cast<std::size_t>(functions), "function", "functions") + " touched, " +
			count(static_cast<std::size_t>(callers), "caller", "callers") + " outside the change to check.\n\n";
		text += "## Files\n\n| File | Change | + | - |\n|---|---|---|---|\n";
		for (const ReviewFile& file : report.files)
			text += "| `" + file.relPath + "` | " + file.status + " | " + std::to_string(file.added) + " | " + std::to_string(file.removed) + " |\n";
		text += "\n## Checklist\n\n";
		for (const ReviewFile& file : report.files)
			for (const ReviewFunction& function : file.functions)
			{
				text += "- [ ] `" + function.name + "` (" + file.relPath + ":" + std::to_string(function.startLine) + ")\n";
				for (const ReviewCaller& caller : function.callers)
					text += "  - [ ] still right for `" + caller.name + "` (" + caller.relPath + ":" + std::to_string(caller.line) + ")\n";
			}
		if (functions == 0)
			text += "No indexed functions are touched (only other files, or the index is behind).\n";
		if (!report.changeSet.empty())
			text += "\n" + report.changeSet;
		if (!report.pullRequest.empty())
			text += "\n" + report.pullRequest;
		if (!report.instructions.empty())
			text += "\n## Team review rules\n\n" + report.instructions + (report.instructions.back() == '\n' ? "" : "\n");
		text += "\n```rs-report\n" + ReviewToJson(report).dump(-1, ' ', false, nlohmann::json::error_handler_t::replace) + "\n```\n";
		return text;
	}

	Json ReviewToJson(const ReviewReport& report)
	{
		Json files = Json::array();
		for (const ReviewFile& file : report.files)
		{
			Json functions = Json::array();
			for (const ReviewFunction& function : file.functions)
			{
				Json callers = Json::array();
				for (const ReviewCaller& caller : function.callers)
					callers.push_back({ { "name", caller.name }, { "path", caller.relPath }, { "line", caller.line } });
				functions.push_back({ { "name", function.name }, { "kind", function.kind }, { "start", function.startLine },
					{ "end", function.endLine }, { "callers", callers } });
			}
			files.push_back({ { "path", file.relPath }, { "status", file.status }, { "added", file.added }, { "removed", file.removed },
				{ "functions", functions } });
		}
		return { { "kind", "rsreview" }, { "branch", report.branch }, { "head", report.head }, { "base", report.base }, { "base_sha", report.baseSha },
			{ "base_tip", report.baseTip }, { "head_tip", report.headTip }, { "files", files } };
	}
}

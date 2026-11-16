#include "RedSquirrelReviewJob.h"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <charconv>
#include <cstdlib>
#include <fstream>
#include <map>
#include <memory>
#include <mutex>
#include <set>
#include <sstream>
#include <thread>
#include <utility>

#include "RedSquirrelAgentBranch.h"
#include "RedSquirrelAnswerEval.h"
#include "RedSquirrelCppParser.h"
#include "RedSquirrelIds.h"
#include "RedSquirrelPaths.h"
#include "RedSquirrelPrCheck.h"
#include "RedSquirrelReviewHeuristics.h"
#include "RedSquirrelRules.h"
#include "RedSquirrelStaticChecks.h"

namespace redsquirrel
{
	namespace
	{
		const char* const kTeamRulesPath = ".redsquirrel/rules.json";
		const char* const kCutMarker = "more characters left out";

		std::vector<std::string> SplitLines(const std::string& text)
		{
			std::vector<std::string> lines;
			std::istringstream stream(text);
			for (std::string line; std::getline(stream, line);)
			{
				if (!line.empty() && line.back() == '\r')
					line.pop_back();
				lines.push_back(std::move(line));
			}
			return lines;
		}

		std::string Trim(const std::string& text)
		{
			std::size_t first = 0;
			std::size_t last = text.size();
			while (first < last && std::isspace(static_cast<unsigned char>(text[first])) != 0)
				++first;
			while (last > first && std::isspace(static_cast<unsigned char>(text[last - 1])) != 0)
				--last;
			return text.substr(first, last - first);
		}

		bool IsSourcePath(const std::string& path)
		{
			const Language language = LanguageFor(path);
			return (language == Language::Cpp || language == Language::C || language == Language::Header);
		}

		std::string ShortName(const std::string& qualified)
		{
			const std::size_t at = qualified.rfind("::");
			return (at == std::string::npos ? qualified : qualified.substr(at + 2));
		}

		bool IsTestName(const std::string& name)
		{
			return (name.rfind("TEST", 0) == 0 || name.rfind("TYPED_TEST", 0) == 0);
		}

		std::string Plural(std::size_t count, const char* one, const char* many)
		{
			return std::to_string(count) + " " + (count == 1 ? one : many);
		}

		std::string GitOut(const std::filesystem::path& folder, const std::vector<std::string>& arguments)
		{
			const AgentGitRun run = AgentGit(folder, arguments, std::chrono::seconds(30));
			return (run.ok ? Trim(run.output) : std::string());
		}

		int ToInt(const std::string& text, int fallback)
		{
			int value = fallback;
			const auto result = std::from_chars(text.data(), text.data() + text.size(), value);
			return (result.ec == std::errc() ? value : fallback);
		}

		// "12: text" lines of file.read.
		std::map<int, std::string> ParseNumbered(const std::string& text)
		{
			std::map<int, std::string> lines;
			std::istringstream stream(text);
			for (std::string line; std::getline(stream, line);)
			{
				const std::size_t colon = line.find(": ");
				if (colon == std::string::npos || colon == 0 || colon > 9)
					continue;
				const std::string number = line.substr(0, colon);
				if (!std::all_of(number.begin(), number.end(), [](unsigned char letter) { return std::isdigit(letter) != 0; }))
					continue;
				lines[ToInt(number, 0)] = line.substr(colon + 2);
			}
			return lines;
		}

		// The functions of a parsed file that have a body here, in order.
		std::vector<ReviewFunctionSpan> FunctionsOf(const ParsedFile& parsed)
		{
			std::vector<ReviewFunctionSpan> functions;
			for (const SymbolInfo& symbol : parsed.symbols)
			{
				if ((symbol.kind != SymbolKind::Function && symbol.kind != SymbolKind::Method) || !symbol.isDefinition)
					continue;
				ReviewFunctionSpan span;
				span.name = symbol.name.empty() ? ShortName(symbol.qualifiedName) : symbol.name;
				span.qualifiedName = symbol.qualifiedName;
				span.startLine = symbol.span.startLine;
				span.endLine = symbol.span.endLine;
				functions.push_back(std::move(span));
			}
			return functions;
		}

		struct CallRef
		{
			std::string caller;   // qualified name of the calling function
			std::string path;
			int line = 0;
		};

		// ---- the tree of a branch, read from git objects (no checkout) -----------------------------------------------------------------

		struct TreeEntry
		{
			std::string path;
			std::string sha;
		};

		struct TreeSource
		{
			std::string path;
			std::string sha;
			std::shared_ptr<const std::string> text;   // empty: unreadable or over 2 MB
		};

		// What earlier reviews in this process already read: blob texts and parsed files by blob hash (content never changes under a hash).
		class BlobCache
		{
		public:
			static BlobCache& Shared()
			{
				static BlobCache cache;
				return cache;
			}

			bool Text(const std::string& sha, std::shared_ptr<const std::string>& text)
			{
				const std::scoped_lock guard(lock);
				const auto found = texts.find(sha);
				if (found == texts.end())
					return false;
				text = found->second;
				return true;
			}

			void PutText(const std::string& sha, std::shared_ptr<const std::string> text)
			{
				const std::scoped_lock guard(lock);
				if (textBytes > kMaxBytes)
				{
					texts.clear();
					textBytes = 0;
				}
				textBytes += (text ? text->size() : 0);
				texts[sha] = std::move(text);
			}

			std::shared_ptr<const ParsedFile> Parsed(const std::string& key)
			{
				const std::scoped_lock guard(lock);
				const auto found = parsedFiles.find(key);
				return (found == parsedFiles.end() ? nullptr : found->second);
			}

			void PutParsed(const std::string& key, std::shared_ptr<const ParsedFile> file)
			{
				const std::scoped_lock guard(lock);
				if (parsedFiles.size() > kMaxParsed)
					parsedFiles.clear();
				parsedFiles[key] = std::move(file);
			}

		private:
			static constexpr std::size_t kMaxBytes = 256u << 20;
			static constexpr std::size_t kMaxParsed = 8000;
			std::mutex lock;
			std::map<std::string, std::shared_ptr<const std::string>> texts;
			std::size_t textBytes = 0;
			std::map<std::string, std::shared_ptr<const ParsedFile>> parsedFiles;
		};

		ParsedFile ParsedOf(const std::string& sha, const std::string& path, const std::string& text, Language language, CppParser& parser)
		{
			if (sha.empty())
				return parser.Parse(path, text, language);
			const std::string key = sha + " " + path;
			if (const std::shared_ptr<const ParsedFile> known = BlobCache::Shared().Parsed(key))
				return *known;
			ParsedFile file = parser.Parse(path, text, language);
			BlobCache::Shared().PutParsed(key, std::make_shared<const ParsedFile>(file));
			return file;
		}

		// git ls-tree -r: the files of a commit with their blob hashes (links and submodules left out).
		std::vector<TreeEntry> ListTree(const std::filesystem::path& repo, const std::string& commit)
		{
			std::vector<TreeEntry> entries;
			const AgentGitRun run = AgentGit(repo, { "ls-tree", "-r", "-z", "--full-tree", commit }, std::chrono::seconds(60));
			if (!run.ok)
				return entries;
			std::size_t start = 0;
			while (start < run.output.size())
			{
				std::size_t end = run.output.find('\0', start);
				if (end == std::string::npos)
					end = run.output.size();
				const std::string record = run.output.substr(start, end - start);
				start = end + 1;
				// "<mode> blob <sha>\t<path>"
				const std::size_t tab = record.find('\t');
				if (tab == std::string::npos || (record.compare(0, 7, "100644 ") != 0 && record.compare(0, 7, "100755 ") != 0))
					continue;
				const std::size_t shaAt = record.find(' ', 7);
				if (shaAt == std::string::npos || shaAt >= tab)
					continue;
				entries.push_back({ record.substr(tab + 1), record.substr(shaAt + 1, tab - shaAt - 1) });
			}
			std::sort(entries.begin(), entries.end(), [](const TreeEntry& a, const TreeEntry& b) { return a.path < b.path; });
			return entries;
		}

		// The texts of these blobs, all in one git cat-file --batch (hashes already in the cache are not asked for again). A blob over the size limit has no text.
		void FetchBlobs(const std::filesystem::path& repo, const std::vector<std::string>& shas, std::size_t limit = (1u << 21))
		{
			BlobCache& cache = BlobCache::Shared();
			std::string request;
			std::set<std::string> asked;
			for (const std::string& sha : shas)
			{
				std::shared_ptr<const std::string> known;
				if (!sha.empty() && !cache.Text(sha, known) && asked.insert(sha).second)
					request += sha + "\n";
			}
			if (asked.empty())
				return;
			request += "end:end\n";   // a last, missing object: the answer to it is not whitespace, so nothing of the last blob is trimmed
			const AgentGitRun run = AgentGit(repo, { "cat-file", "--batch" }, std::chrono::seconds(120), request);
			if (!run.ok)
				return;
			std::size_t at = 0;
			while (at < run.output.size())
			{
				const std::size_t lineEnd = run.output.find('\n', at);
				if (lineEnd == std::string::npos)
					break;
				const std::string header = run.output.substr(at, lineEnd - at);   // "<sha> blob <size>" or "<name> missing"
				at = lineEnd + 1;
				const std::size_t first = header.find(' ');
				const std::size_t second = (first == std::string::npos ? first : header.find(' ', first + 1));
				if (second == std::string::npos)
					continue;
				const std::string sha = header.substr(0, first);
				const std::size_t size = static_cast<std::size_t>(std::strtoull(header.c_str() + second + 1, nullptr, 10));
				if (at + size > run.output.size())
					break;
				cache.PutText(sha, size <= limit ? std::make_shared<const std::string>(run.output.substr(at, size)) : std::shared_ptr<const std::string>());
				at += size + 1;
			}
		}

		// The tree of the tip as the tree-sitter parser sees it: the job's own small index. No database, no compile commands.
		struct TreeFacts
		{
			std::map<std::string, ParsedFile> files;
			std::map<std::string, std::vector<CallRef>> callersByCallee;   // short callee name -> its call sites
			std::map<std::string, std::vector<std::string>> includedBy;    // file name -> files that include it
			std::set<std::string> symbolNames;                             // short and qualified
			std::set<std::string> fileNames;                               // names and relative paths
			bool cut = false;

			// The scanned source files of a tree read from git objects, in path order; a file already parsed in an earlier review is not parsed again.
			void Build(const std::vector<TreeSource>& sources, int maxFiles, const std::function<bool()>& stopped)
			{
				CppParser parser;
				const auto began = std::chrono::steady_clock::now();
				int parsed = 0;
				for (const TreeSource& source : sources)
				{
					const std::string& rel = source.path;
					if ((stopped && stopped()) || parsed >= maxFiles || std::chrono::steady_clock::now() - began > std::chrono::seconds(40))
					{
						cut = true;
						break;
					}
					const Language language = LanguageFor(rel);
					if (!CppParser::Supports(language))
						continue;
					if (!source.text)
						continue;
					const std::string& text = *source.text;
					ParsedFile file = ParsedOf(source.sha, rel, text, language, parser);
					++parsed;
					fileNames.insert(rel);
					fileNames.insert(std::filesystem::path(rel).filename().string());
					for (const CallSite& call : file.callSites)
						callersByCallee[ShortName(call.calleeName)].push_back({ call.enclosingQualifiedName, rel, call.line });
					for (const IncludeInfo& include : file.includes)
						includedBy[std::filesystem::path(include.target).filename().string()].push_back(rel);
					for (const SymbolInfo& symbol : file.symbols)
					{
						symbolNames.insert(symbol.qualifiedName);
						symbolNames.insert(symbol.name.empty() ? ShortName(symbol.qualifiedName) : symbol.name);
					}
					files[rel] = std::move(file);
				}
			}

			bool IsTestCaller(const CallRef& call) const
			{
				return (AgentLooksLikeTestFile(call.path) || IsTestName(call.caller));
			}
		};

		ReviewFinding FromStatic(const StaticFinding& hit)
		{
			ReviewFinding finding;
			finding.path = hit.path;
			finding.line = hit.line;
			finding.rule = hit.check;
			finding.severity = FindingSeverity(hit);
			finding.reason = hit.message;
			finding.symbol = hit.symbol;
			finding.source = "rules";
			finding.confidence = "high";
			finding.id = ReviewFindingId(finding.rule, finding.path, finding.line);
			return finding;
		}

		void Announce(const RuleSet& rules, const std::vector<std::string>& ids)
		{
			std::vector<StaticCheck> announced;
			for (const std::string& id : ids)
			{
				const Rule* rule = rules.Find(id);
				if (rule == nullptr || rule->kind == RuleKind::Static || FindStaticCheck(id) != nullptr)
					continue;
				announced.push_back({ rule->id, rule->title.empty() ? rule->id : rule->title, "Rules", rule->level, rule->severity, rule->message });
			}
			if (!announced.empty())
				RegisterRuleChecks(announced);
		}
	}

	std::vector<std::string> ReviewStepTitles(bool withModel)
	{
		std::vector<std::string> titles = { "Changed functions", "Callers", "PR checks", "Analysers", "Heuristics", "Targeted tests" };
		if (withModel)
			titles.push_back("Explain and rank");
		return titles;
	}

	std::string ReviewExplainPrompt(const ReviewFinding& finding)
	{
		return "Review finding. Explain it in one plain sentence for the author, and say how urgent it is from 1 (look first) to 3 (look last). "
			"Use only the names in the text below. Answer exactly as: <number> | <sentence>\n"
			"Rule: " + finding.rule + "\nSeverity: " + finding.severity + "\nFile: " + finding.path + ":" + std::to_string(finding.line) + "\n"
			"Rule text: " + finding.reason + "\nCode: " + finding.evidence + "\n";
	}

	ReviewExplanation ReviewParseExplanation(const std::string& answer)
	{
		ReviewExplanation explanation;
		const std::string text = Trim(answer);
		const std::size_t bar = text.find('|');
		if (bar != std::string::npos && bar > 0 && bar <= 3)
		{
			explanation.priority = ToInt(Trim(text.substr(0, bar)), 0);
			explanation.reason = Trim(text.substr(bar + 1));
		}
		else
			explanation.reason = text;
		if (explanation.priority < 1 || explanation.priority > 3)
			explanation.priority = 0;
		const std::size_t line = explanation.reason.find('\n');
		if (line != std::string::npos)
			explanation.reason = Trim(explanation.reason.substr(0, line));
		if (explanation.reason.empty())
			explanation.error = "The model gave no sentence";
		return explanation;
	}

	// ---- the engine --------------------------------------------------------------------------------------------------------------

	struct ReviewJobEngine::State
	{
		std::string tip;
		std::string mergeBase;
		std::string baseName;
		bool prepared = false;
		bool nothing = false;
		std::string stepTitle;
		std::string diff;
		std::map<std::string, std::set<int>> added;
		std::map<std::string, std::vector<std::string>> removed;
		std::vector<std::string> changedPaths;
		std::vector<std::string> sourcePaths;
		std::map<std::string, std::string> shaOfPath;   // every file of the tip with its blob hash
		std::map<std::string, std::shared_ptr<const std::string>> textOfPath;   // the texts read so far (changed sources, the team's rules)
		TreeFacts facts;
		bool factsBuilt = false;
		std::map<std::string, std::vector<std::string>> fileLines;
		std::map<std::string, std::vector<ReviewFunctionSpan>> changedFunctions;
		std::vector<ReviewFunctionUse> uses;
		std::vector<ReviewFinding> ruleHits;
		std::vector<ReviewFinding> heuristics;
		std::vector<ReviewFinding> finals;
		RuleSet rules;
		bool rulesLoaded = false;
		std::vector<std::string> staticIds;
		std::vector<std::string> otherIds;
		int branchLevelHits = 0;
		bool explained = false;
		std::function<void(int)> tokenSink;
		std::function<bool()> stopped;
		int pickedTests = 0;
		std::filesystem::path repo;
		std::vector<ReviewStepTime> times;

		// Notes a part of the running step: the time since the last lap (or the step's start) and the git processes of it.
		void Lap(const char* part)
		{
			const auto now = std::chrono::steady_clock::now();
			const AgentGitStats git = AgentGitThreadStats();
			ReviewStepTime time;
			time.name = stepTitle + ": " + part;
			time.seconds = std::chrono::duration<double>(now - lapAt).count();
			time.gitCalls = git.calls - lapGit.calls;
			time.gitSeconds = git.seconds - lapGit.seconds;
			times.push_back(std::move(time));
			lapAt = now;
			lapGit = git;
		}
		void StartLaps()
		{
			lapAt = std::chrono::steady_clock::now();
			lapGit = AgentGitThreadStats();
		}
		std::chrono::steady_clock::time_point lapAt = std::chrono::steady_clock::now();
		AgentGitStats lapGit;

		// The text of a file of the tip: from what step 1 read, else from the git objects (false: no such file, or over 2 MB).
		bool TextOf(const std::string& path, std::string& text)
		{
			auto found = textOfPath.find(path);
			if (found == textOfPath.end())
			{
				const auto sha = shaOfPath.find(path);
				if (sha == shaOfPath.end())
					return false;
				FetchBlobs(repo, { sha->second });
				std::shared_ptr<const std::string> read;
				BlobCache::Shared().Text(sha->second, read);
				found = textOfPath.emplace(path, read).first;
			}
			if (!found->second)
				return false;
			text = *found->second;
			return true;
		}
	};

	ReviewJobEngine::ReviewJobEngine(ReviewJobConfig initial) : config(std::move(initial)), state(std::make_unique<State>())
	{
		state->repo = config.repoRoot;
	}

	ReviewJobEngine::~ReviewJobEngine()
	{
		Cleanup();
	}

	void ReviewJobEngine::SetTokenSink(std::function<void(int)> sink)
	{
		state->tokenSink = std::move(sink);
	}

	void ReviewJobEngine::SetStopCheck(std::function<bool()> stopped)
	{
		state->stopped = std::move(stopped);
	}

	std::string ReviewJobEngine::StepTitle() const
	{
		return state->stepTitle;
	}

	std::vector<ReviewFinding> ReviewJobEngine::Findings() const
	{
		return state->finals;
	}

	bool ReviewJobEngine::NothingToReview() const
	{
		return state->nothing;
	}

	AgentSandbox ReviewJobEngine::Sandbox() const
	{
		AgentSandbox box;
		box.root = config.repoRoot;   // git runs here, read-only commands only; the files are git objects (Backend().readFile)
		box.personRepo = config.repoRoot;
		box.task = false;
		box.baseRev = state->mergeBase;
		return box;
	}

	std::string ReviewJobEngine::Prepare()
	{
		if (state->prepared)
			return std::string();
		const AgentGitStats gitBefore = AgentGitThreadStats();
		const auto began = std::chrono::steady_clock::now();
		struct Timed
		{
			State& work;
			AgentGitStats gitBefore;
			std::chrono::steady_clock::time_point began;
			~Timed()
			{
				const AgentGitStats gitAfter = AgentGitThreadStats();
				work.times.push_back({ "Find the branch and its base", std::chrono::duration<double>(std::chrono::steady_clock::now() - began).count(), gitAfter.calls - gitBefore.calls,
					gitAfter.seconds - gitBefore.seconds });
			}
		} timed{ *state, gitBefore, began };
		const std::string branch = config.branch;
		if (branch.empty() || branch[0] == '-' || branch.find_first_of(" \t\r\n") != std::string::npos)
			return "The branch to review is not a branch name";
		state->tip = GitOut(config.repoRoot, { "rev-parse", "--verify", "--quiet", branch + "^{commit}" });
		if (state->tip.empty())
			return "The branch " + branch + " was not found in this repository";
		std::string base = config.base;
		if (base.empty())
		{
			std::vector<BaseCandidate> candidates = FindBaseCandidates(config.repoRoot, state->tip);
			base = PickBase(candidates);
		}
		if (base.empty())
			return "No base branch was found to compare " + branch + " with (origin/HEAD, main, master or develop)";
		if (base[0] == '-' || base.find_first_of(" \t\r\n") != std::string::npos)
			return "The base is not a branch name";
		state->baseName = base;
		state->mergeBase = GitOut(config.repoRoot, { "merge-base", base, state->tip });
		if (state->mergeBase.empty())
			state->mergeBase = GitOut(config.repoRoot, { "rev-parse", "--verify", "--quiet", base + "^{commit}" });
		if (state->mergeBase.empty())
			return "The base " + base + " was not found in this repository";
		// No checkout: the review reads the diff and the files of the tip from git objects, so the person's folder, branch and index are not touched
		// and nothing is written to disk.
		state->prepared = true;
		return std::string();
	}

	void ReviewJobEngine::Cleanup()
	{
		if (!state)
			return;
		state->textOfPath.clear();
		state->shaOfPath.clear();
		state->prepared = false;
	}

	namespace
	{
		void LoadRulesOnce(const std::string* teamRules, const std::filesystem::path& userData, RuleSet& rules, std::vector<std::string>& staticIds, std::vector<std::string>& otherIds)
		{
			rules = LoadRulesFromText(teamRules, userData);
			staticIds.clear();
			otherIds.clear();
			for (const std::string& id : rules.ChecksUpTo(1))
			{
				const Rule* rule = rules.Find(id);
				if (rule != nullptr && rule->kind != RuleKind::Static)
					otherIds.push_back(id);
				else
					staticIds.push_back(id);
			}
			Announce(rules, otherIds);
		}
	}

	AgentToolBackend ReviewJobEngine::Backend()
	{
		AgentToolBackend backend;
		State* self = state.get();
		backend.readFile = [self](const std::string& relative, std::string& text) -> bool
		{
			std::string path = relative;
			std::replace(path.begin(), path.end(), '\\', '/');
			if (path.empty() || path.front() == '/' || path.find(':') != std::string::npos || path.find('\0') != std::string::npos)
				return false;
			for (std::size_t start = 0; start <= path.size();)
			{
				std::size_t end = path.find('/', start);
				if (end == std::string::npos)
					end = path.size();
				if (path.compare(start, end - start, "..") == 0)
					return false;
				start = end + 1;
			}
			return self->TextOf(path, text);
		};
		backend.changedFiles = [self]() -> std::vector<std::string>
		{
			// Every file the branch changed (deleted ones too), as `git diff --name-only <base> <tip>` lists them.
			const AgentGitRun names = AgentGit(self->repo, { "diff", "--name-only", self->mergeBase, self->tip }, std::chrono::seconds(30));
			return (names.ok ? SplitLines(names.output) : std::vector<std::string>());
		};
		const ReviewJobConfig* cfg = &config;
		// symbol.callers: the call sites of a name in the checked-out tree.
		backend.bodies["symbol.callers"] = [self](const AgentToolCall& call) -> ToolResult
		{
			std::string symbol;
			if (call.arguments.contains("symbol") && call.arguments["symbol"].is_string())
				symbol = call.arguments["symbol"].get<std::string>();
			const auto found = self->facts.callersByCallee.find(ShortName(symbol));
			std::string text;
			int shown = 0;
			if (found != self->facts.callersByCallee.end())
				for (const CallRef& caller : found->second)
				{
					if (++shown > 60)
						break;
					text += caller.path + ":" + std::to_string(caller.line) + "  " + (caller.caller.empty() ? std::string("(file scope)") : caller.caller) + "\n";
				}
			if (text.empty())
				text = "(no caller of " + symbol + " found by name in the tree)\n";
			return { text, false };
		};
		// pr.checks: the team's own rules (patterns, names, banned calls, includes, file headers) and the pull request rules of the diff.
		backend.bodies["pr.checks"] = [self, cfg](const AgentToolCall&) -> ToolResult
		{
			std::string text;
			int hits = 0;
			for (const std::string& path : self->sourcePaths)
			{
				std::string source;
				if (!self->TextOf(path, source) || self->otherIds.empty())
					continue;
				for (const StaticFinding& hit : CheckSource(path, source, self->otherIds, &self->rules))
				{
					ReviewFinding finding = FromStatic(hit);
					text += finding.path + ":" + std::to_string(finding.line) + "  " + finding.rule + "  " + finding.severity + "  " + finding.reason + "\n";
					self->ruleHits.push_back(std::move(finding));
					++hits;
				}
			}
			std::vector<PrCommit> commits = ParseGitLog(GitOut(self->repo, { "log", "--no-merges", "--reverse", "--format=%H%x1f%s%x1f%b%x1e", self->mergeBase + ".." + self->tip }));
			PrData data;
			std::vector<std::string> notes;
			int withoutLine = 0;
			for (const StaticFinding& hit : CheckPullRequest(data, commits, self->diff, self->rules, cfg->branch, 1, &notes, &self->changedPaths))
			{
				if (hit.line > 0 && !hit.path.empty())
				{
					ReviewFinding finding = FromStatic(hit);
					text += finding.path + ":" + std::to_string(finding.line) + "  " + finding.rule + "  " + finding.severity + "  " + finding.reason + "\n";
					self->ruleHits.push_back(std::move(finding));
					++hits;
				}
				else
					++withoutLine;
			}
			self->branchLevelHits = withoutLine;
			text += Plural(static_cast<std::size_t>(hits), "hit", "hits") + " with a line; " + std::to_string(withoutLine) + " pull request rule hit" + (withoutLine == 1 ? "" : "s")
				+ " without a line (commit messages, branch name: not listed as findings)\n";
			return { text, false };
		};
		// static.run: the built-in checks on the changed files.
		backend.bodies["static.run"] = [self](const AgentToolCall& call) -> ToolResult
		{
			std::vector<std::string> files;
			if (call.arguments.contains("files") && call.arguments["files"].is_array())
				for (const Json& item : call.arguments["files"])
					if (item.is_string())
						files.push_back(item.get<std::string>());
			std::string text;
			int hits = 0;
			for (const std::string& path : files)
			{
				std::string source;
				if (!self->TextOf(path, source))
					continue;
				for (const StaticFinding& hit : CheckSource(path, source, self->staticIds, &self->rules))
				{
					ReviewFinding finding = FromStatic(hit);
					text += finding.path + ":" + std::to_string(finding.line) + "  " + finding.rule + "  " + finding.severity + "  " + finding.reason + "\n";
					self->ruleHits.push_back(std::move(finding));
					++hits;
				}
			}
			text += Plural(static_cast<std::size_t>(hits), "finding", "findings") + " in " + Plural(files.size(), "file", "files")
				+ "; MSVC Code Analysis and clang-tidy: not run here\n";
			return { text, false };
		};
		backend.bodies["index.search"] = [self](const AgentToolCall& call) -> ToolResult
		{
			std::string query;
			if (call.arguments.contains("query") && call.arguments["query"].is_string())
				query = call.arguments["query"].get<std::string>();
			std::string text;
			int shown = 0;
			for (const auto& [path, file] : self->facts.files)
				for (const SymbolInfo& symbol : file.symbols)
					if (!query.empty() && symbol.qualifiedName.find(query) != std::string::npos && ++shown <= 20)
						text += path + ":" + std::to_string(symbol.span.startLine) + "  " + symbol.qualifiedName + "\n";
			return { text.empty() ? "(nothing found)\n" : text, false };
		};
		backend.tests.functionsIn = [self](const std::string& file) -> std::vector<std::string>
		{
			std::vector<std::string> names;
			const auto found = self->facts.files.find(file);
			if (found != self->facts.files.end())
				for (const ReviewFunctionSpan& function : FunctionsOf(found->second))
					names.push_back(function.qualifiedName);
			return names;
		};
		backend.tests.callersOf = [self](const std::string& function) -> std::vector<TestCaller>
		{
			std::vector<TestCaller> callers;
			const auto found = self->facts.callersByCallee.find(ShortName(function));
			if (found != self->facts.callersByCallee.end())
				for (const CallRef& caller : found->second)
					callers.push_back({ caller.caller, caller.path });
			return callers;
		};
		backend.tests.includedBy = [self](const std::string& file) -> std::vector<std::string>
		{
			const auto found = self->facts.includedBy.find(std::filesystem::path(file).filename().string());
			return (found == self->facts.includedBy.end() ? std::vector<std::string>() : found->second);
		};
		return backend;
	}

	namespace
	{
		bool Failed(const AgentToolResult& result)
		{
			return (result.outcome != AgentToolOutcome::Allowed || result.result.isError);
		}
	}

	std::string ReviewJobEngine::RunStep(int index, AgentToolSession& session, std::string& summary)
	{
		State& work = *state;
		const AgentGitStats gitBefore = AgentGitThreadStats();
		const auto began = std::chrono::steady_clock::now();
		const std::size_t firstPart = work.times.size();
		const std::string problem = RunStepInner(index, session, summary);
		const AgentGitStats gitAfter = AgentGitThreadStats();
		ReviewStepTime whole;
		whole.name = work.stepTitle;
		whole.seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - began).count();
		whole.gitCalls = gitAfter.calls - gitBefore.calls;
		whole.gitSeconds = gitAfter.seconds - gitBefore.seconds;
		work.times.insert(work.times.begin() + static_cast<std::ptrdiff_t>(firstPart), whole);   // the parts the step noted follow their step
		return problem;
	}

	std::vector<ReviewStepTime> ReviewJobEngine::StepTimes() const
	{
		return state->times;
	}

	std::string ReviewJobEngine::RunStepInner(int index, AgentToolSession& session, std::string& summary)
	{
		State& work = *state;
		const auto teamRules = [&work]() -> const std::string*
		{
			const auto found = work.textOfPath.find(kTeamRulesPath);
			return ((found == work.textOfPath.end() || !found->second) ? nullptr : found->second.get());
		};
		const std::vector<std::string> titles = ReviewStepTitles(config.source == "local");
		work.stepTitle = (index >= 0 && static_cast<std::size_t>(index) < titles.size() ? titles[static_cast<std::size_t>(index)] : std::string("Step"));
		if (config.stepMillisNow)
			std::this_thread::sleep_for(std::chrono::milliseconds((std::max)(config.stepMillisNow(), 0)));
		if (work.stopped && work.stopped())
			return std::string();
		if (index > 0 && work.nothing)
		{
			summary = "nothing to review";
			return std::string();
		}

		// ---- 1. Changed functions ------------------------------------------------------------------------------------------------
		if (index == 0)
		{
			work.StartLaps();
			const std::string problem = Prepare();
			if (!problem.empty())
				return problem;
			if (work.mergeBase == work.tip)
			{
				work.nothing = true;
				const AgentToolResult none = session.Call("git.diff", { { "base", work.mergeBase }, { "head", work.tip } });
				(void)none;
				summary = "nothing to review: the branch has no commit of its own";
				return std::string();
			}
			AgentToolResult diff = session.Call("git.diff", { { "base", work.mergeBase }, { "head", work.tip } });
			if (Failed(diff))
				return "git.diff failed: " + diff.result.content;
			work.diff = diff.result.content;
			if (work.diff.find(kCutMarker) != std::string::npos)
			{
				// The tool cuts its answer at 8 KB: ask file by file.
				const std::string names = GitOut(config.repoRoot, { "diff", "--name-only", work.mergeBase, work.tip });
				work.diff.clear();
				for (const std::string& path : SplitLines(names))
				{
					const AgentToolResult part = session.Call("git.diff", { { "base", work.mergeBase }, { "head", work.tip }, { "path", path } });
					if (!Failed(part))
						work.diff += part.result.content + "\n";
				}
			}
			work.Lap("diff");
			work.added = DiffAddedLines(work.diff);
			work.removed = DiffRemovedLines(work.diff);
			work.changedPaths = DiffNewPaths(work.diff);
			if (work.changedPaths.empty())
			{
				work.nothing = true;
				summary = "nothing to review: the branch changes no file";
				return std::string();
			}
			for (const std::string& path : work.changedPaths)
				if (IsSourcePath(path))
					work.sourcePaths.push_back(path);
			// The files of the tip, read from git objects: one ls-tree and one cat-file for the whole tree (what an earlier review read is kept).
			{
				const std::vector<TreeEntry> tree = ListTree(config.repoRoot, work.tip);
				const std::set<std::string> changedSources(work.sourcePaths.begin(), work.sourcePaths.end());
				std::vector<TreeSource> sources;
				std::vector<std::string> wanted;
				const std::size_t scanLimit = static_cast<std::size_t>((std::max)(config.maxFilesParsed, 0)) + 200;
				for (const TreeEntry& entry : tree)
				{
					work.shaOfPath[entry.path] = entry.sha;
					const bool scanned = (sources.size() < scanLimit && StaticPathScanned(entry.path) && CppParser::Supports(LanguageFor(entry.path)));
					if (scanned)
						sources.push_back({ entry.path, entry.sha, nullptr });
					if (scanned || changedSources.count(entry.path) != 0 || entry.path == kTeamRulesPath)
						wanted.push_back(entry.sha);
				}
				work.Lap("list the tree");
				FetchBlobs(config.repoRoot, wanted);
				work.Lap("read the files");
				for (TreeSource& source : sources)
					BlobCache::Shared().Text(source.sha, source.text);
				std::string loaded;   // the texts the later steps ask for are taken into textOfPath now
				for (const std::string& path : work.sourcePaths)
					work.TextOf(path, loaded);
				work.TextOf(kTeamRulesPath, loaded);
				work.facts.Build(sources, config.maxFilesParsed, work.stopped);
				work.Lap("parse the tree");
			}
			work.factsBuilt = true;
			std::size_t functions = 0;
			for (const std::string& path : work.sourcePaths)
			{
				std::string source;
				if (work.TextOf(path, source))
					work.fileLines[path] = SplitLines(source);
				const auto parsed = work.facts.files.find(path);
				if (parsed == work.facts.files.end())
					continue;
				std::map<int, std::string> signatureLines;
				const std::vector<std::string>& lines = work.fileLines[path];
				const std::vector<ReviewFunctionSpan> all = FunctionsOf(parsed->second);
				for (const ReviewFunctionSpan& function : all)
					if (function.startLine >= 1 && static_cast<std::size_t>(function.startLine) <= lines.size())
						signatureLines[function.startLine] = lines[static_cast<std::size_t>(function.startLine) - 1];
				const auto removed = work.removed.find(path);
				std::vector<ReviewFunctionSpan> changed = ReviewChangedFunctions(all, work.added[path], removed == work.removed.end() ? std::vector<std::string>() : removed->second, signatureLines);
				functions += changed.size();
				work.changedFunctions[path] = std::move(changed);
			}
			std::size_t addedLines = 0;
			for (const auto& entry : work.added)
				addedLines += entry.second.size();
			summary = Plural(work.changedPaths.size(), "file", "files") + ", " + Plural(addedLines, "line", "lines") + " added, " + Plural(functions, "changed function", "changed functions");
			return std::string();
		}

		// ---- 2. Callers ------------------------------------------------------------------------------------------------------------
		if (index == 1)
		{
			int withoutTest = 0;
			for (const std::string& path : work.sourcePaths)
				for (const ReviewFunctionSpan& function : work.changedFunctions[path])
				{
					session.Call("symbol.callers", { { "symbol", function.qualifiedName } });
					ReviewFunctionUse use;
					use.path = path;
					use.function = function;
					use.inTestFile = AgentLooksLikeTestFile(path);
					const auto found = work.facts.callersByCallee.find(ShortName(function.qualifiedName));
					std::set<std::string> reaching;
					if (found != work.facts.callersByCallee.end())
						for (const CallRef& call : found->second)
						{
							ReviewUseCaller caller;
							caller.name = call.caller;
							caller.path = call.path;
							caller.line = call.line;
							caller.isTest = work.facts.IsTestCaller(call);
							const auto addedOfCaller = work.added.find(call.path);
							caller.changedToo = (addedOfCaller != work.added.end() && addedOfCaller->second.count(call.line) != 0);
							use.callers.push_back(caller);
							if (!caller.isTest && !call.caller.empty())
							{
								const auto outer = work.facts.callersByCallee.find(ShortName(call.caller));
								if (outer != work.facts.callersByCallee.end())
									for (const CallRef& next : outer->second)
										if (work.facts.IsTestCaller(next))
											reaching.insert(next.caller + "@" + next.path);
							}
						}
					use.testsReaching = static_cast<int>(reaching.size());
					const bool tested = (use.testsReaching > 0 || std::any_of(use.callers.begin(), use.callers.end(), [](const ReviewUseCaller& caller) { return caller.isTest; }));
					withoutTest += ((tested || use.inTestFile) ? 0 : 1);
					work.uses.push_back(std::move(use));
				}
			summary = Plural(work.uses.size(), "changed function", "changed functions") + ", " + std::to_string(withoutTest) + " without a test caller";
			return std::string();
		}

		// ---- 3. PR checks -----------------------------------------------------------------------------------------------------------
		if (index == 2)
		{
			if (!work.rulesLoaded)
			{
				LoadRulesOnce(teamRules(), config.userDataFolder, work.rules, work.staticIds, work.otherIds);
				work.rulesLoaded = true;
			}
			const AgentToolResult checks = session.Call("pr.checks", Json::object());
			if (Failed(checks))
				return "pr.checks failed: " + checks.result.content;
			summary = Trim(checks.result.content.substr(checks.result.content.rfind('\n', checks.result.content.size() > 2 ? checks.result.content.size() - 2 : 0) + 1));
			return std::string();
		}

		// ---- 4. Analysers -----------------------------------------------------------------------------------------------------------
		if (index == 3)
		{
			if (!work.rulesLoaded)
			{
				LoadRulesOnce(teamRules(), config.userDataFolder, work.rules, work.staticIds, work.otherIds);
				work.rulesLoaded = true;
			}
			Json files = Json::array();
			for (const std::string& path : work.sourcePaths)
				files.push_back(path);
			const AgentToolResult run = session.Call("static.run", { { "files", files } });
			if (Failed(run))
				return "static.run failed: " + run.result.content;
			summary = Trim(run.result.content.substr(run.result.content.rfind('\n', run.result.content.size() > 2 ? run.result.content.size() - 2 : 0) + 1));
			return std::string();
		}

		// ---- 5. Heuristics ----------------------------------------------------------------------------------------------------------
		if (index == 4)
		{
			int read = 0;
			std::set<std::string> flagged;
			for (const std::string& path : work.sourcePaths)
			{
				ReviewFileInput input;
				input.path = path;
				input.changedLines = work.added[path];
				input.functions = work.changedFunctions[path];
				for (const ReviewFunctionSpan& function : input.functions)
				{
					if (read >= 40)
						break;
					const int to = (std::min)(function.endLine, function.startLine + 299);
					const AgentToolResult part = session.Call("file.read", { { "path", path }, { "from", function.startLine }, { "to", to } });
					++read;
					if (Failed(part))
						continue;
					for (const auto& [number, text] : ParseNumbered(part.result.content))
						input.lines[number] = text;
				}
				for (ReviewFinding& finding : HeuristicNamingLocal(input))
					work.heuristics.push_back(std::move(finding));
				for (ReviewFinding& finding : HeuristicRawNew(input))
					work.heuristics.push_back(std::move(finding));
			}
			// A function that already has a finding gets no "no test" note.
			const auto functionOf = [&work](const std::string& path, int line) -> const ReviewFunctionSpan*
			{
				const auto found = work.changedFunctions.find(path);
				if (found == work.changedFunctions.end())
					return nullptr;
				for (const ReviewFunctionSpan& function : found->second)
					if (line >= function.startLine && line <= function.endLine)
						return &function;
				return nullptr;
			};
			for (const std::vector<ReviewFinding>* list : { &work.ruleHits, &work.heuristics })
				for (const ReviewFinding& finding : *list)
					if (const ReviewFunctionSpan* function = functionOf(finding.path, finding.line))
						flagged.insert(ReviewFunctionKey(finding.path, function->qualifiedName));
			for (ReviewFinding& finding : HeuristicNoTest(work.uses, flagged))
				work.heuristics.push_back(std::move(finding));
			for (ReviewFinding& finding : HeuristicChangedSignature(work.uses))
				work.heuristics.push_back(std::move(finding));
			summary = Plural(work.heuristics.size(), "heuristic finding", "heuristic findings") + " in " + Plural(static_cast<std::size_t>(read), "function read", "functions read");
			return std::string();
		}

		// ---- 6. Targeted tests ------------------------------------------------------------------------------------------------------
		if (index == 5)
		{
			const AgentToolResult picked = session.Call("tests.targeted", Json::object());
			if (Failed(picked))
			{
				summary = "tests could not be picked: " + picked.result.content.substr(0, 120);
				return std::string();   // not a reason to fail the review
			}
			work.pickedTests = static_cast<int>(session.LastPicked().size());
			summary = Plural(static_cast<std::size_t>(work.pickedTests), "test picked", "tests picked") + ", results not run here";
			return std::string();
		}

		// ---- 7. Explain and rank (the local model; it never adds a finding) ---------------------------------------------------------
		if (index == 6)
		{
			// The findings as they will be, so the model explains what the card shows.
			std::string note;
			std::vector<AgentJobFinding> unused;
			Collect(unused, note);
			if (!config.explain || work.finals.empty())
			{
				summary = "nothing to explain";
				return std::string();
			}
			int explained = 0;
			for (ReviewFinding& finding : work.finals)
			{
				if (work.stopped && work.stopped())
					break;
				const ReviewExplanation answer = config.explain(finding);
				if (work.tokenSink && answer.tokens > 0)
					work.tokenSink(answer.tokens);
				if (!answer.error.empty() || answer.reason.empty())
					continue;
				// A sentence that names a symbol or file the tree does not know is cut: the rule text stays.
				bool madeUp = false;
				const std::string known = finding.path + " " + finding.rule + " " + finding.reason + " " + finding.evidence + " " + finding.symbol;
				for (const std::string& name : AnswerNamedThings(answer.reason))
					if (known.find(name) == std::string::npos && work.facts.symbolNames.count(name) == 0 && work.facts.fileNames.count(name) == 0)
						madeUp = true;
				if (madeUp)
					continue;
				finding.reason = answer.reason;
				finding.explainedBy = "local";
				finding.modelPriority = answer.priority;
				++explained;
			}
			work.explained = true;
			summary = std::to_string(explained) + " of " + Plural(work.finals.size(), "finding", "findings") + " explained by the local model";
			return std::string();
		}
		return std::string();
	}

	std::string ReviewJobEngine::Collect(std::vector<AgentJobFinding>& out, std::string& note)
	{
		State& work = *state;
		const auto began = std::chrono::steady_clock::now();
		struct Timed
		{
			State& work;
			std::chrono::steady_clock::time_point began;
			~Timed()
			{
				// Collect runs once before the explain step and once for the card: the times of both are added to one row.
				const double seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - began).count();
				for (ReviewStepTime& time : work.times)
					if (time.name == "Collect findings")
					{
						time.seconds += seconds;
						return;
					}
				ReviewStepTime time;
				time.name = "Collect findings";
				time.seconds = seconds;
				work.times.push_back(std::move(time));
			}
		} timed{ work, began };
		out.clear();
		if (work.nothing)
		{
			note = (work.mergeBase.empty() ? "nothing to review" : "nothing to review: " + config.branch + " has no commit of its own against " + work.baseName);
			work.finals.clear();
			return "nothing to review (0 findings)";
		}
		// Keep what the branch changed: a line it added, or a defect in a function it changed.
		std::vector<ReviewFinding> candidates;
		const auto inChangedFunction = [&work](const std::string& path, int line) -> const ReviewFunctionSpan*
		{
			const auto found = work.changedFunctions.find(path);
			if (found == work.changedFunctions.end())
				return nullptr;
			for (const ReviewFunctionSpan& function : found->second)
				if (line >= function.startLine && line <= function.endLine)
					return &function;
			return nullptr;
		};
		for (ReviewFinding hit : work.ruleHits)
		{
			const auto added = work.added.find(hit.path);
			const bool onChangedLine = (added != work.added.end() && added->second.count(hit.line) != 0);
			const ReviewFunctionSpan* function = inChangedFunction(hit.path, hit.line);
			if (!onChangedLine && function == nullptr)
				continue;   // older code the branch did not touch
			hit.confidence = (onChangedLine ? "high" : "medium");
			if (hit.symbol.empty() && function != nullptr)
				hit.symbol = function->qualifiedName;
			const auto lines = work.fileLines.find(hit.path);
			if (lines != work.fileLines.end() && hit.line >= 1 && static_cast<std::size_t>(hit.line) <= lines->second.size())
				hit.evidence = Trim(lines->second[static_cast<std::size_t>(hit.line) - 1]);
			if (hit.evidence.empty())
				hit.evidence = hit.rule + " at " + hit.path + ":" + std::to_string(hit.line);
			if (function != nullptr)
			{
				const auto use = std::find_if(work.uses.begin(), work.uses.end(), [&](const ReviewFunctionUse& item) { return item.path == hit.path && item.function.qualifiedName == function->qualifiedName; });
				if (use != work.uses.end())
				{
					const bool tested = (use->testsReaching > 0 || std::any_of(use->callers.begin(), use->callers.end(), [](const ReviewUseCaller& caller) { return caller.isTest; }));
					hit.evidence += (use->callers.empty() ? std::string("\nno caller found") : "\ncalled from " + use->callers.front().name) + (tested ? "" : ", no test");
				}
			}
			candidates.push_back(std::move(hit));
		}
		for (const ReviewFinding& finding : work.heuristics)
			candidates.push_back(finding);
		for (ReviewFinding& finding : candidates)
			if (finding.evidence.empty())
				finding.evidence = finding.rule + " at " + finding.path + ":" + std::to_string(finding.line);
		std::stable_sort(candidates.begin(), candidates.end(), [](const ReviewFinding& left, const ReviewFinding& right)
			{
				if (left.path != right.path)
					return (left.path < right.path);
				if (left.line != right.line)
					return (left.line < right.line);
				return (left.rule < right.rule);
			});
		std::vector<ReviewFinding> merged = DedupeFindings(candidates);
		// The reasons the model wrote on an earlier pass stay (Collect runs once for the card and once before the explain step).
		if (work.explained)
			for (ReviewFinding& finding : merged)
				for (const ReviewFinding& before : work.finals)
					if (before.id == finding.id && before.explainedBy == "local")
					{
						finding.reason = before.reason;
						finding.explainedBy = before.explainedBy;
						finding.modelPriority = before.modelPriority;
					}
		RankFindings(merged);
		work.finals = merged;
		for (const ReviewFinding& finding : merged)
			out.push_back(ReviewToJobFinding(finding));
		std::size_t errors = 0;
		std::size_t warnings = 0;
		std::size_t notes = 0;
		for (const ReviewFinding& finding : merged)
		{
			errors += (finding.severity == "error" ? 1 : 0);
			warnings += (finding.severity == "warning" ? 1 : 0);
			notes += (finding.severity == "note" ? 1 : 0);
		}
		note = Plural(merged.size(), "finding", "findings") + " on " + config.branch + " against " + work.baseName + " (" + std::to_string(errors) + " error, " + std::to_string(warnings)
			+ " warning, " + std::to_string(notes) + " note)";
		if (work.branchLevelHits > 0)
			note += "; " + std::to_string(work.branchLevelHits) + " pull request rule hit" + (work.branchLevelHits == 1 ? "" : "s") + " without a line are not listed";
		return Plural(merged.size(), "finding", "findings");
	}

	// ---- conversions and the Fix packet ----------------------------------------------------------------------------------------

	AgentJobFinding ReviewToJobFinding(const ReviewFinding& finding)
	{
		AgentJobFinding out{ finding.rule, finding.path, finding.line, finding.severity, finding.reason };
		out.id = finding.id;
		out.evidence = finding.evidence;
		out.source = finding.source;
		out.explainedBy = finding.explainedBy;
		out.confidence = finding.confidence;
		out.rank = finding.rank;
		out.symbol = finding.symbol;
		out.alsoSeenBy = finding.alsoSeenBy;
		return out;
	}

	ReviewFinding ReviewFromJobFinding(const AgentJobFinding& finding)
	{
		ReviewFinding out;
		out.rule = finding.check;
		out.path = finding.path;
		out.line = finding.line;
		out.severity = finding.severity;
		out.reason = finding.text;
		out.id = finding.id.empty() ? ReviewFindingId(finding.check, finding.path, finding.line) : finding.id;
		out.evidence = finding.evidence;
		out.source = finding.source.empty() ? "rules" : finding.source;
		out.explainedBy = finding.explainedBy.empty() ? "rules" : finding.explainedBy;
		out.confidence = finding.confidence;
		out.rank = finding.rank;
		out.symbol = finding.symbol;
		out.alsoSeenBy = finding.alsoSeenBy;
		return out;
	}

	std::string ReviewFixTitle(const AgentJobFinding& finding)
	{
		return "Fix: " + finding.check + " in " + finding.path + ":" + std::to_string(finding.line);
	}

	AgentPacket ReviewFixPacket(const std::string& repositoryName, const std::string& branch, const AgentJobFinding& finding)
	{
		AgentPacket packet = AgentMakeTaskPacket(repositoryName, branch, ReviewFixTitle(finding), "Fix this finding of the review: " + finding.text, 2);
		AgentPacketFinding one;
		one.id = finding.id.empty() ? ReviewFindingId(finding.check, finding.path, finding.line) : finding.id;
		one.check = finding.check;
		one.path = finding.path;
		one.line = finding.line;
		one.severity = finding.severity;
		one.text = finding.text;
		one.source = "review";
		packet.findings = { one };
		FinishAgentPacket(packet);
		return packet;
	}

	// ---- the job -----------------------------------------------------------------------------------------------------------------

	std::vector<PickedTest> ReviewJobHandle::LastPicked() const
	{
		if (!shared)
			return {};
		std::lock_guard<std::mutex> guard(shared->lock);
		return (shared->session ? shared->session->LastPicked() : std::vector<PickedTest>());
	}

	ReviewJobHandle MakeReviewJob(const ReviewJobConfig& config)
	{
		ReviewJobHandle handle;
		if (config.repoRoot.empty())
		{
			handle.error = "Open a repository first";
			return handle;
		}
		if (config.branch.empty())
		{
			handle.error = "Name the branch to review";
			return handle;
		}
		const std::string title = config.title.empty() ? "Review " + config.branch : config.title;
		AgentPacket packet;
		packet.jobKind = AgentJobKind::Review;
		packet.taskTitle = title;
		packet.origin.repository = config.repositoryName;
		packet.origin.branch = config.branch;
		packet.origin.base = config.base;
		packet.contextMarkdown = "Review of branch `" + config.branch + "`: " + title;
		packet.limits.maxSteps = 8;
		packet.limits.tokenBudget = 20000;
		FinishAgentPacket(packet);
		handle.packetId = packet.contentId;
		handle.id = AgentSlug(title) + "-" + AgentNewId(packet.contentId + config.branch + title);

		const bool withModel = (config.source == "local");
		AgentJobRunSetup setup;
		setup.meta.id = handle.id;
		setup.meta.title = title;
		setup.meta.kind = "review";
		setup.meta.preset = "agent-review-pr";
		setup.meta.packetId = packet.contentId;
		setup.meta.executor = "local";
		setup.meta.repo = AgentRepoKey(config.repoRoot);
		setup.meta.started = NowUtc();
		setup.meta.budget = AgentJobBudget::ForKind("review");
		setup.dataFolder = config.dataFolder;
		setup.script.kind = "review";
		setup.script.toolsJob = true;
		setup.script.collectNode = true;
		setup.script.noTokens = true;   // the loop's own stub costs nothing; the model step counts its real tokens through AddTokens
		setup.script.stepMillis = 0;
		setup.script.model = (withModel ? "local" : "rules");
		for (const std::string& title : ReviewStepTitles(withModel))
			setup.script.steps.push_back({ title, "", "" });
		setup.stepMillisNow = config.stepMillisNow;
		setup.saveOnlyAtEnd = config.saveOnlyAtEnd;

		handle.engine = std::make_shared<ReviewJobEngine>(config);
		handle.shared = std::make_shared<ReviewJobShared>();
		const std::shared_ptr<ReviewJobEngine> engine = handle.engine;
		const std::shared_ptr<ReviewJobShared> shared = handle.shared;
		const auto holder = std::make_shared<std::weak_ptr<AgentJobRun>>();
		setup.doStep = [engine, shared, holder](int index, std::string& summary) -> std::string
		{
			const std::shared_ptr<AgentJobRun> run = holder->lock();
			if (!run)
				return "The job is gone";
			std::shared_ptr<AgentToolSession> session;
			{
				std::lock_guard<std::mutex> guard(shared->lock);
				session = shared->session;
			}
			if (!session)
			{
				const std::string problem = engine->Prepare();
				if (!problem.empty())
					return problem;
				const std::weak_ptr<AgentJobRun> weak = *holder;
				engine->SetStopCheck([weak] { const std::shared_ptr<AgentJobRun> inner = weak.lock(); return (!inner || inner->StopRequested()); });
				engine->SetTokenSink([weak](int tokens) { if (const std::shared_ptr<AgentJobRun> inner = weak.lock()) inner->AddTokens(tokens); });
				session = std::make_shared<AgentToolSession>(engine->Sandbox(), engine->Backend());
				session->SetJournal([weak, engine](const AgentToolRecord& record)
					{
						if (const std::shared_ptr<AgentJobRun> inner = weak.lock())
							inner->AddToolEntry(engine->StepTitle(), record.tool, record.cls, record.outcome, record.reason, record.inputs, record.result, record.durationMs);
					});
				std::lock_guard<std::mutex> guard(shared->lock);
				shared->session = session;
			}
			return engine->RunStep(index, *session, summary);
		};
		setup.collect = [engine](std::vector<AgentJobFinding>& findings, std::string& note) { return engine->Collect(findings, note); };
		const std::function<void(const AgentJobMeta&)> after = config.onEnd;
		setup.onEnd = [engine, after](const AgentJobMeta& meta)
		{
			engine->Cleanup();
			if (after)
				after(meta);
		};
		handle.run = std::make_shared<AgentJobRun>(std::move(setup));
		*holder = handle.run;
		return handle;
	}
}

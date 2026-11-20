#pragma once

#include <functional>
#include <optional>
#include <set>
#include <string>
#include <vector>

#include "RedSquirrelAnswerCard.h"
#include "RedSquirrelPrContext.h"
#include "RedSquirrelStaticChecks.h"

namespace redsquirrel
{
	// Copy to agent: only the context that matters for one thing, as Markdown to paste into an external agent (Copilot,
	// Claude) while RedSquirrel is offline. One entry point for every button and for MCP; it reuses the pull request
	// context items (GatherContext, the same budget and cut order) and the answer card. The data comes through small
	// functions, so the unit tests need no database. Never a key, a token or anything from UserData.
	enum class AgentKind { Symbol, Selection, Finding, TestsReport, Conflict, Pr, Commit };
	enum class AgentDepth { Small, Large };
	enum class AgentGoal { Review, Test };   // Test: the pull request packet asks for tests, not for a review

	const char* AgentKindName(AgentKind kind);     // symbol, selection, finding, tests_report, conflict, pr, commit
	bool AgentKindFromName(const std::string& name, AgentKind& kind);
	const char* AgentDepthName(AgentDepth depth);  // small, large

	struct AgentOrigin
	{
		std::string repository;
		std::string branch;
		std::string commit;   // short
		std::string base;     // the branch it is compared with or merged into; empty when none applies
		std::string baseSha;  // short commit of that base, when known
	};

	// The text of a rule and where it comes from, for a finding.
	struct AgentRule
	{
		std::string name;        // "Detached thread"
		std::string source;      // "Style guide §3.2"
		std::string guideline;   // the guideline's text, when the team has one
	};

	struct AgentConflictHunk
	{
		int line = 0;
		std::string base;
		std::string master;
		std::string mine;
	};

	// One file of the Update branch conflict.
	struct AgentConflict
	{
		std::string path;
		std::vector<AgentConflictHunk> hunks;
		std::string masterMessage;   // subject of master's last commit on the file, or several lines
		std::string mineMessage;     // subject of the commit being picked
		std::string masterSide;      // the whole file as master has it (Large)
		std::string mineSide;        // the whole file as mine has it (Large)
		std::string masterChanges;   // the diff of what master changed in the file since my commit's parent (Large)
	};

	// What the pull request prompt is made of, as the app has it: the story from the synced Azure DevOps copy, the pull
	// request, the changed files with their functions and diffs, the commits, the rules and checks, the person's notes.
	struct AgentPrStory
	{
		int id = 0;                // from the linked work item, else from the branch name (story/<id>-...); 0: none
		bool synced = false;       // the work item is in the Azure DevOps copy
		std::string title;
		std::string state;
		std::string description;   // Markdown
		std::string acceptance;    // Markdown
		bool fromBranchName = false;   // the id was read from the branch name (story/1145-...), not from a linked pull request
	};

	struct AgentPrInput
	{
		AgentPrStory story;
		bool hasPullRequest = false;
		std::string title;         // pull request
		std::string source;
		std::string target;
		std::string description;
		std::string branch;        // the branch the prompt is about
		std::string base;
		std::string baseSha;       // short commit of the base the branch is compared with
		std::vector<ContextChangedFile> files;   // patch, +/- and changed functions of each
		std::vector<std::string> commits;        // "abc1234 subject", oldest first
		std::string rules;         // the team's review rules and guidelines, Markdown
		std::string checks;        // what the checks found on the changed lines, Markdown
		std::string analysers;     // the last Tests › Static run's analyser findings on the changed files, Markdown; empty: none
		std::string notes;         // the person's own notes on this branch
		std::function<std::string(const std::string& relPath)> readFile;   // a file of the branch's own tree; empty: the sources' index
	};

	// One commit as the Git place has it: its message and the patch of each file.
	struct AgentCommitFile
	{
		std::string path;
		std::string patch;   // the unified diff of this file, from its "diff --git" line
		int added = 0;
		int removed = 0;
	};

	struct AgentCommit
	{
		std::string hash;      // full
		std::string author;
		std::string date;
		std::string subject;
		std::string body;
		std::vector<AgentCommitFile> files;
	};

	// Reads the output of `git show --format=%H%x1f%an%x1f%aI%x1f%s%x1f%b%x1e --patch <hash>` (the header, a 0x1e, then the patch).
	// Empty hash in the result: nothing could be read.
	AgentCommit ParseGitShow(const std::string& output);

	// Where a file lives in the project: the module (a folder of the repository), the project file that lists it and the
	// build target of that project. Each part is empty when it is not known.
	struct AgentPlace
	{
		std::string module;    // "motion"
		std::string project;   // "Motion.vcxproj"
		std::string target;    // "Motion"
	};

	struct AgentSources
	{
		AgentOrigin origin;
		std::string rootPath;   // the repository's folder on this PC; it never appears in a packet (see ScrubLocalPaths)
		ContextIndex index;   // readFile, callers, callees, locate, testsReaching, recentCommits
		std::function<std::optional<AgentCommit>(const std::string& hash)> commit;                                  // a commit with its patches
		std::function<std::optional<ContextFunction>(const std::string& name)> findFunction;                       // by symbol name, with its lines
		std::function<std::optional<ContextFunction>(const std::string& relPath, int line)> enclosing;             // the function a line is in
		std::function<AnswerCard(const std::string& key)> card;                                                    // "symbol:x", "file:y"
		std::function<AgentRule(const std::string& checkId)> rule;
		std::function<std::vector<AgentConflict>(const std::string& path)> conflicts;                              // empty path: every file in conflict
		std::function<std::optional<AgentPrInput>(const std::string& branch, const std::string& notes)> prInput;                 // the pull request prompt's parts; branch empty: the checked-out one
		std::function<AgentPlace(const std::string& relPath)> placeOf;                                             // project and target of a file, from the project index; may be empty
		std::function<std::string(AgentDepth depth)> prPacket;                                                     // the pull request packet's Markdown
	};

	struct AgentTarget
	{
		AgentGoal goal = AgentGoal::Review;   // pr only
		std::string notes;         // pr: the person's own notes on the branch
		std::string key;           // symbol: "symbol:Axis::Home" or "file:motion/Axis.cpp"; commit: the hash
		std::string relPath;       // selection and finding
		int firstLine = 0;
		int lastLine = 0;
		std::vector<StaticFinding> findings;   // finding: the first is the one, the rest are similar ones of the same run
		StaticRun run;                         // tests report
		bool hasBaseline = false;              // tests report: newFindings is the answer of a baseline compare (it may be empty)
		std::set<std::string> newFindings;     // tests report: AgentFindingKey of the findings new since the baseline
	};

	struct AgentContext
	{
		std::string title;
		std::string markdown;
		int tokens = 0;                        // of the Markdown, as copied
		int budgetTokens = 0;
		std::vector<std::string> notIncluded;  // what the budget or the depth left out, one line each
		std::string error;                     // nothing to copy: why
	};

	// The short context header line ("Where: ...") for the files a packet is about: their modules, projects and build targets.
	// Empty when there are no files. A module falls back to the file's top folder; the project and target are named only when known.
	std::string AgentPlaceLine(const AgentSources& sources, const std::vector<std::string>& files);

	std::string AgentFindingKey(const StaticFinding& finding);   // "check|path|line"

	// Small: 6000 tokens, Large: 24000 (the pull request context's budgets), unless budgetTokens is set.
	AgentContext BuildAgentContext(const AgentSources& sources, AgentKind kind, const AgentTarget& target, AgentDepth depth, int budgetTokens = 0);

	// Cuts what looks like a secret from text: values after password, secret, token, key and the like, private key
	// blocks, and well-known token shapes.
	std::string RedactSecrets(const std::string& text);
	// Keeps this PC out of a packet: the repository's folder (rootPath, in either slash form, any case) becomes <repo>, and the
	// user folder of any other absolute path (C:\\Users\\name, /Users/name, /home/name) becomes <user>.
	std::string ScrubLocalPaths(const std::string& text, const std::string& rootPath);
	// The index with callers and callees in one fixed order (most confident first, then name, file, line), so two runs over the
	// same repository give the same packet whatever order the database answered in.
	ContextIndex StableOrder(const ContextIndex& index);

	// A hand-off that is not built from the index (the Ask "In context" list, one function's row, the Atlas home page): the same
	// shape as every other packet, so it has a task, a contents list, a "Not included (budget)" list and no secrets.
	struct AgentHandoffItem
	{
		std::string title;
		std::string text;
	};

	struct AgentHandoffInput
	{
		std::string heading;                 // "Context from RedSquirrel"
		std::string task;                    // what the agent is asked to do with the items
		std::string session;                 // shown when not empty
		std::vector<AgentHandoffItem> items;
		std::vector<std::string> notIncluded;   // one line each; empty: "Nothing was cut."
		std::string rootPath;
	};

	std::string AgentHandoffMarkdown(const AgentHandoffInput& input);
	// A file that is secrets by its name (.env, *.pem, *.pfx, id_rsa, secrets.*): its content is never read.
	bool LooksLikeSecretFile(const std::string& relPath);
	// At most `most` bytes, cut on a character boundary (never inside a UTF-8 sequence), with a marker when something was cut.
	std::string CapText(const std::string& text, std::size_t most);
}

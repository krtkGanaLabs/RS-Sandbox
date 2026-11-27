#pragma once

// Agent tools (Phase 3, step 3): the one registry of what a job may do, its three classes, the sandbox that every path and every git
// call goes through before a tool body runs, and the session that checks, runs and journals each call. Every executor (the scripted
// stub, a local model, an API, an MCP client) gets the same tools with the same checks. There is no "run a command" tool.
// The classes are the existing tiers: read is Navigate, change is Change (inside the job's worktree only), approve is Approve (always a
// Confirm card). Pure RSCore: no UI, no network. A session's Call blocks while a body works or a Confirm card waits: call it from the
// Background lane of the task hub, never from a frame. Plan: docs/plans/agenttools.md.

#include <atomic>
#include <chrono>
#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

#include "RedSquirrelCommand.h"
#include "RedSquirrelTools.h"

namespace redsquirrel
{
	struct AgentBuildSettings;   // RedSquirrelAgentBuildTools.h

	enum class AgentToolClass { Read, Run, Change, Approve };   // Read changes nothing; Run starts programs (build, tests, checks) and writes build output
	const char* AgentToolClassName(AgentToolClass kind);   // "read", "run", "change", "approve"
	CommandTier AgentToolTier(AgentToolClass kind);        // Navigate, Change (Run too), Approve: the same scale as commands and MCP hosts

	// One entry of the registry.
	struct AgentToolSpec
	{
		std::string name;                                  // "index.search"
		AgentToolClass cls = AgentToolClass::Read;
		std::string summary;                               // one line, starts with a verb
		std::vector<CommandParameter> parameters;
		std::string output;                                // what comes back (at most 8 KB, cut with a note)
		int timeLimitMs = 5000;
		bool review = true;                                // Review jobs may call it (a change tool is refused there by its own reason)
		bool task = true;
		std::vector<std::string> pathArguments;            // arguments that name files: every one goes through the sandbox
		std::string uses;                                  // the existing code it is mapped to
		std::string approveQuestion;                       // approve tools: the Confirm card's question
		std::string approveButton;                         // ... and its accept button
	};
	const std::vector<AgentToolSpec>& AgentToolSpecs();
	const AgentToolSpec* AgentToolFind(const std::string& name);
	constexpr std::size_t kAgentToolOutputBytes = 8192;

	// ---- the sandbox --------------------------------------------------------------------------------------------------------

	struct AgentSandbox
	{
		std::filesystem::path root;         // the worktree of a Task job; a read-only checkout of the PR (or the person's folder) for a Review job
		std::filesystem::path personRepo;   // the person's repository folder: never written
		bool task = true;                   // false: a Review job, read tools only
		std::string baseRev;                // Task: the commit the worktree started from (the change is what differs from it)
		std::string agentBranch;            // Task: the job's own agent branch (agent/<job>); the merge tools merge this branch and no other
	};
	struct AgentPathCheck
	{
		bool ok = false;
		std::filesystem::path path;   // resolved: absolute, symlinks followed, "." and ".." folded
		std::string relative;         // "/" separated, from the root
		std::string reason;           // "outside the job's worktree" ... when not ok
	};
	// A path an executor named (relative to the root, or absolute) made absolute, symlinks and junctions followed, case-blind on Windows, and
	// required to be inside the root. forChange also refuses the person's repository folder and git's own folder.
	AgentPathCheck AgentCheckPath(const AgentSandbox& sandbox, const std::string& path, bool forChange);
	// "" when git may run with these arguments, else the denial ("push is never allowed"). Only read subcommands pass; -C, --git-dir,
	// --work-tree and -c are refused, so the working folder and the remotes cannot be changed by an argument.
	std::string AgentCheckGit(const std::vector<std::string>& arguments);

	// ---- targeted tests -----------------------------------------------------------------------------------------------------

	struct TestCaller
	{
		std::string name;      // qualified name of the calling function
		std::string relPath;
	};
	// What the selection reads from the index; the graph fills it in the app (RedSquirrelAgentToolsIndex.h), a fixture in the tests.
	struct TestImpactIndex
	{
		std::function<std::vector<std::string>(const std::string& file)> functionsIn;       // functions and methods a file defines
		std::function<std::vector<TestCaller>(const std::string& function)> callersOf;
		std::function<std::vector<std::string>(const std::string& file)> includedBy;
		std::function<bool(const std::string& relPath)> isTestFile;                          // empty: AgentLooksLikeTestFile
		bool Valid() const { return static_cast<bool>(functionsIn) && static_cast<bool>(callersOf); }
	};
	struct PickedTest
	{
		std::string test;     // the test function, or the test file
		std::string file;
		std::string reason;   // "covers Foo.cpp", "calls changed Bar()"
	};
	bool AgentLooksLikeTestFile(const std::string& relPath);
	// Changed files -> the functions they define -> their callers -> the callers that are tests (also through one more caller) and the
	// test files that include a changed header or are named after a changed file. Each pick has a reason; a test is listed once.
	std::vector<PickedTest> AgentSelectTests(const std::vector<std::string>& changedFiles, const TestImpactIndex& index, std::size_t maxTests = 40);
	std::string AgentRenderPicked(const std::vector<PickedTest>& picked);   // "<test> - <reason>" per line

	// ---- the session ----------------------------------------------------------------------------------------------------------

	enum class AgentToolOutcome { Allowed, Refused, Declined };
	const char* AgentToolOutcomeName(AgentToolOutcome outcome);   // "allowed", "refused", "declined"

	// One call as the journal keeps it.
	struct AgentToolRecord
	{
		std::string tool;
		std::string cls;       // read, change, approve
		std::string outcome;   // allowed, refused, declined
		std::string reason;    // the denial sentence; empty when allowed
		std::string inputs;    // as the executor sent them (the journal cuts and redacts)
		std::string result;
		long long durationMs = 0;   // the body's time; time on a Confirm card is not in it
	};
	struct AgentToolResult
	{
		ToolResult result;
		AgentToolOutcome outcome = AgentToolOutcome::Allowed;
		std::string reason;
		AgentToolClass cls = AgentToolClass::Read;
		long long durationMs = 0;
	};

	struct AgentToolCall
	{
		const AgentSandbox& sandbox;
		const Json& arguments;
		std::chrono::steady_clock::time_point deadline;   // a body that can stop early looks at it
		std::chrono::seconds Seconds() const;             // what is left, at least 1 s, for a git call
	};
	using AgentToolBody = std::function<ToolResult(const AgentToolCall& call)>;

	struct AgentToolBackend
	{
		// By tool name. A body here replaces the built-in one (file.*, git.log/diff/show, tests.targeted); the tools with no built-in body
		// (index.search, symbol.callers, pr.checks, static.run, tests.run, build, git.commit, ado.*) answer "not connected here" until one is set.
		std::map<std::string, AgentToolBody> bodies;
		TestImpactIndex tests;
		// Optional: names the symbol that holds a line, for code.grep ("  in Axis::Home"). Called from pool threads; the Ask / agent wiring backs it with the index.
		std::function<std::string(const std::string& path, int line)> enclosingSymbol;
		// Optional, for a job whose files are git objects and not a checkout (the Review job): file.read takes its text from here (false: the file
		// could not be read), and tests.targeted takes the changed files from here and does not ask git for the status of the folder.
		std::function<bool(const std::string& relative, std::string& text)> readFile;
		std::function<std::vector<std::string>()> changedFiles;
		// The settings of the `build` and `tests.run` tools (RedSquirrelAgentBuildTools.h). Null: they answer "not connected here". Set without a build
		// command: they refuse with "No build command for <repo>: set it in Settings > Nightly".
		std::shared_ptr<AgentBuildSettings> build;
		AgentToolBody runTests;   // optional: runs the picked tests; tests.targeted then adds their results
	};

	class AgentToolSession
	{
	public:
		AgentToolSession(AgentSandbox sandbox, AgentToolBackend backend);

		// Every call, allowed or not, once, after it ended. May be called from any thread that calls Call.
		void SetJournal(std::function<void(const AgentToolRecord&)> journal);
		// A Confirm card for an approve tool: tool, the question, the accept button. Blocks until the person answers; false is Decline. Not set (an
		// MCP host without the app): the call is refused with "needs your OK: ...".
		void SetApproval(std::function<bool(const std::string& tool, const std::string& question, const std::string& accept)> approval);

		AgentToolResult Call(const std::string& name, const Json& arguments);

		const AgentSandbox& Sandbox() const { return sandbox; }
		std::vector<std::string> ChangedPaths() const;       // written by file.write / file.patch since the last commit, relative to the root
		void ClearChanged();
		std::vector<PickedTest> LastPicked() const;          // the last tests.targeted
		int Calls() const { return calls.load(); }

	private:
		AgentToolResult Run(const AgentToolSpec& spec, const Json& arguments);
		ToolResult Builtin(const AgentToolSpec& spec, const AgentToolCall& call);

		AgentSandbox sandbox;
		AgentToolBackend backend;
		std::function<void(const AgentToolRecord&)> journal;
		std::function<bool(const std::string&, const std::string&, const std::string&)> approval;
		mutable std::mutex lock;
		std::vector<std::string> changed;
		std::vector<PickedTest> picked;
		std::atomic<int> calls{ 0 };
	};

	// ---- the scripted calls (agent.stub_tools) --------------------------------------------------------------------------------

	struct AgentPlannedCall
	{
		std::string tool;
		Json arguments;
	};
	struct AgentPlannedStep
	{
		std::string title;
		std::vector<AgentPlannedCall> calls;
	};
	// Task: index.search, file.write inside the worktree, file.write at the person's repo path, file.write "../escape.txt", git.push, ado.comment,
	// tests.targeted, git.commit, in three planned steps. Review: file.write (refused), index.search. Deterministic.
	std::vector<AgentPlannedStep> AgentStubToolSteps(bool task, const std::filesystem::path& personRepo);
	// The answers the scripted job's tools give: canned search hits and a small fixture index, no repository index and no network.
	AgentToolBackend AgentStubToolBackend();

	// ---- the MCP door ---------------------------------------------------------------------------------------------------------------

	// MCP tool names allow no ".": index.search is offered as index_search.
	std::string AgentToolMcpName(const std::string& tool);
	const AgentToolSpec* AgentToolFromMcpName(const std::string& name);
	// The tools an MCP client in a job sees: read tools; change tools only for a Task job; approve tools as a request that becomes a Confirm card.
	Json AgentToolsMcpList(bool task);
	// Runs one through the session: the same sandbox, the same journal. {content:[{type:text,text}], isError}.
	Json AgentToolsMcpCall(AgentToolSession& session, const AgentToolSpec& spec, const Json& arguments);
}

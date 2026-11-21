#pragma once

// The "Merge agent branch" flow (Phase 3, step 5b): the steps of the nested flow that a Task job calls through its Run flow node, their host, and
// the facts the job view shows. The flow is a normal flow file (preset "Merge agent branch", section Agent); each of its nodes is a NodeMergeStep
// whose `step` names one of: check, branch, merge, resolve, commit, build, tests, move. The work is done by the merge tools of the registry
// (RedSquirrelAgentTools.h) in the agent worktree, one journal row per node (the row is the tool call: class, outcome, reason), and the last
// node's Confirm card, which is the only place that touches the person's repository (AgentMoveBranch, a fast-forward). Nothing is pushed.
// A step blocks while git works or the Confirm card waits: it runs on the job's Background thread, never in a frame. Plan: docs/plans/mergeflow.md.

#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <string_view>
#include <vector>

#include "RedSquirrelAgentJobs.h"
#include "RedSquirrelAgentMerge.h"
#include "RedSquirrelAgentNodes.h"
#include "RedSquirrelAgentTools.h"

namespace redsquirrel
{
	// What the Confirm card shows.
	struct AgentMergeCard
	{
		std::string question;   // "Move story/1114-mine to 3fa21c9 (fast-forward)"
		std::string detail;     // "Merge branch agent/x-merge: 1 merge commit, 2 agent commits, 0 conflicts. Build ok. StubTests: 1 passed."
		std::string accept = "Confirm move";
		std::string decline = "Not now";
	};
	enum class AgentMergeAnswer { Moved, Declined, Stopped };

	// A file the rules could not resolve (the Needs you card).
	struct AgentMergeOpen
	{
		std::string path;
		std::string why;
		std::string firstHunk;
	};

	// Everything the job view and the state keys read; copied out under a lock.
	struct AgentMergeInfo
	{
		bool started = false;
		std::string flow;                  // "Merge agent branch"
		std::string status;                // merged, needs you, stopped, declined; empty while it runs
		std::string reason;
		std::string targetName;
		std::string targetTip;
		std::string agentTip;
		std::string mergeBranch;
		std::string mergeTip;
		int agentCommits = 0;
		int conflicts = 0;
		int resolvedByRules = 0;
		int unresolved = 0;
		std::vector<AgentMergeResolved> resolutions;
		std::vector<AgentMergeOpen> open;
		std::string build = "not run";     // ok, failed, not run
		std::string tests = "not run";     // passed, failed, not run
		std::string testsLine;             // "StubTests: 1 passed"
		bool committed = false;
		std::string commitSubject;
		std::string commitBody;
		std::string commitWhy;
		std::vector<std::string> commitFiles;
		int commitAdded = 0;
		int commitRemoved = 0;
		std::string confirm = "none";      // none, pending, refused, moved, declined
		std::string refusedReason;         // the first sentence of the last refusal
		std::string refusedFull;
		std::string movedText;             // "Moved story/1114-mine to 3fa21c9"
		int nestedSteps = 0;
		int nestedCap = 0;
		bool aborted = false;
		AgentMergeSnapshot snapshot;
		bool hasSnapshot = false;
		AgentMergeFacts facts;
		bool hasFacts = false;
	};

	struct AgentMergeRunSetup
	{
		AgentMergeContext context;
		AgentToolBackend backend;          // bodies for build and tests.run, the index for tests.targeted (the app's, or AgentMergeStubBackend)
		// The journal: a row of the nested flow. save false: the host writes the file once, at stepEnded.
		std::function<void(const AgentNestedRow& row, bool save)> addRow;
		// The Confirm card: blocks; runs `action` on a click (it returns the refusal, "" when the move worked).
		std::function<AgentMergeAnswer(const AgentMergeCard& card, const std::function<std::string()>& action)> confirm;
		std::function<void()> stepEnded;   // after each node, on the same thread (the host refreshes the facts and writes the journal)
		std::function<bool()> stopRequested;
		std::vector<std::string> ignoredUntracked;   // files the facts do not count (the scripted dirty file of the click walk)
		std::string model = "rules";
	};

	class AgentMergeRun
	{
	public:
		explicit AgentMergeRun(AgentMergeRunSetup setup);

		// One node of the flow. Pin 1 goes on; pin 2 ends the flow (nothing to merge, needs you, stopped, declined). Blocks.
		NodeResult RunStep(const std::string& step, FlowContext& context);

		AgentMergeInfo Info() const;
		void NoteNested(int stepsDone, int stepCap);   // "Nested 8 of 12"
		AgentMergeFacts RefreshFacts();                // runs git: Background lane only
		// Abort merge (the Needs you card): merge --abort in the worktree, the merge branch goes. Runs git.
		AgentOutcome Abort();
		const AgentMergeContext& Context() const { return setup.context; }

	private:
		AgentToolSession Session(const std::string& baseRev) const;
		NodeResult Stop(FlowContext& context, const std::string& status, const std::string& endReason, const std::string& mergeReason);
		NodeResult Check(FlowContext& context);
		NodeResult Branch(FlowContext& context);
		NodeResult Merge(FlowContext& context);
		NodeResult Resolve(FlowContext& context);
		NodeResult Commit(FlowContext& context);
		NodeResult Build(FlowContext& context);
		NodeResult Tests(FlowContext& context);
		NodeResult Move(FlowContext& context);
		void Row(const AgentNestedRow& row, bool save = true);

		AgentMergeRunSetup setup;
		mutable std::mutex lock;
		AgentMergeInfo info;
		std::string beginJson;   // the answer of merge.begin, read again by the Merge node
	};

	// The scripted build and tests of the click walk and the tests: build answers "ok (scripted)", the index maps src/Stub*.cpp to one test, which passes
	// ("StubTests: 1 passed"). Nothing is built or run.
	AgentToolBackend AgentMergeStubBackend();

	// The node type of the Merge agent branch flow ("Agent/MergeStep"): one step of the flow, run by the AgentMergeRun of the job's services.
	class NodeMergeStep : public FlowNode
	{
	public:
		static constexpr std::string_view typeDescription =
			"A step of the Merge agent branch playbook: check the branches, make the merge branch, merge, resolve with rules, commit the merge, build, run the targeted tests, "
			"and move your branch after you confirm. Works in the agent worktree; your branch moves only at the last step, by a fast-forward. Runs only inside a Task job.";
		static constexpr std::string_view typeSummary = "A step of the Merge agent branch playbook";
		NodeMergeStep();
		NodeResult Execute(FlowContext& context) override;
		std::vector<PinInfo> OutputPins() const override;
		std::vector<std::string> Problems() const override;
	};
	void RegisterMergeNodes(FlowRegistry& registry);
}

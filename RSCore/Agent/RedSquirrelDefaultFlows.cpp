#include "RedSquirrelDefaultFlows.h"

#include <utility>
#include <vector>

#include "RedSquirrelFlowIds.h"
#include "RedSquirrelFlowRegistry.h"
#include "RedSquirrelLog.h"

namespace redsquirrel
{
	namespace
	{
		void Link(FlowGraph& flow, NodeId source, PinId outputPin, NodeId target)
		{
			const std::string problem = flow.Connect(source, outputPin, target, kPin1);
			if (!problem.empty())
				Log(LogLevel::Error, "Default chain '" + flow.name + "': " + problem);
		}

		FlowNode* AddAgent(FlowGraph& flow, const std::string& name, Position position, const std::string& instructions,
			const std::string& inputs, const std::string& output)
		{
			FlowNode* agent = flow.Add("NodeAgent", name, position);
			agent->Property("instructions")->value = instructions;
			agent->Property("inputs")->value = inputs;
			agent->Property("output")->value = output;
			return agent;
		}

		FlowNode* AddApproval(FlowGraph& flow, const std::string& name, Position position, const std::string& value, const std::string& noteTo)
		{
			FlowNode* approval = flow.Add("NodeApproval", name, position);
			approval->Property("value")->value = value;
			approval->Property("noteTo")->value = noteTo;
			return approval;
		}
	}

	std::unique_ptr<FlowGraph> MakeAskFlow(const FlowRegistry& registry)
	{
		auto flow = std::make_unique<FlowGraph>(registry);
		flow->name = "Ask";
		flow->description = "Answers a question about the code, checking facts with the code tools.";
		const FlowNode* answer = AddAgent(*flow, "Answer", { 200, 0 },
			"You answer questions about this C++ code base. The context holds search results that may help; check facts "
			"with the tools before you state them. Name files and lines, keep the answer short, and say what is uncertain.",
			"history\nquestion\ncontext", "answer");
		Link(*flow, kStartNodeId, kPin1, answer->id);
		Link(*flow, answer->id, kPin1, kEndNodeId);
		return flow;
	}

	std::unique_ptr<FlowGraph> MakeBuildFlow(const FlowRegistry& registry)
	{
		auto flow = std::make_unique<FlowGraph>(registry);
		flow->name = "Build";
		flow->description = "Plans a change, waits for approval, writes it as a diff, waits for approval again and commits it on an llmgen/ branch.";
		FlowNode* plan = AddAgent(*flow, "Plan", { 200, 0 },
			"You plan a change to this C++ code base. Read the code the change touches with the tools first. Then write a short "
			"numbered plan: which files and functions change, how, and what could break. Do not write the code yet. "
			"If there is feedback on an earlier plan, write the plan again with it.",
			"history\nquestion\ncontext\nplan\nplanFeedback", "plan");
		plan->Property("provider")->value = "strong";   // planning is the hard part; falls back to the standard model
		const FlowNode* approvePlan = AddApproval(*flow, "Approve plan", { 400, 0 }, "plan", "planFeedback");
		const FlowNode* change = AddAgent(*flow, "Change", { 600, 0 },
			"You make the approved change to this C++ code base. Read every place you change with the tools first, then reply "
			"with one line that sums up the change and a unified diff (--- a/path, +++ b/path, @@ hunks) with three lines of "
			"context. Follow the style of the surrounding code. If there is feedback on an earlier diff, write it again with it.",
			"question\nplan\ndiff\nchangeFeedback", "diff");
		const FlowNode* approveChange = AddApproval(*flow, "Approve change", { 800, 0 }, "diff", "changeFeedback");
		FlowNode* apply = flow->Add("NodeTool", "Apply", { 1000, 0 });
		apply->Property("tool")->value = "apply_diff";
		apply->Property("arguments")->value = R"({ "diff": "{{diff}}" })";
		apply->Property("output")->value = "applied";

		Link(*flow, kStartNodeId, kPin1, plan->id);
		Link(*flow, plan->id, kPin1, approvePlan->id);
		Link(*flow, approvePlan->id, kPin1, change->id);   // Approved
		Link(*flow, approvePlan->id, kPin2, plan->id);     // Rejected: plan again with the note
		Link(*flow, change->id, kPin1, approveChange->id);
		Link(*flow, approveChange->id, kPin1, apply->id);
		Link(*flow, apply->id, kPin1, kEndNodeId);
		Link(*flow, approveChange->id, kPin2, change->id);
		return flow;
	}

	std::unique_ptr<FlowGraph> MakeReviewFlow(const FlowRegistry& registry)
	{
		auto flow = std::make_unique<FlowGraph>(registry);
		flow->name = "Review";
		flow->description = "Reads a branch without a model (diff, checks, callers), then a strong model writes the review as an Atlas page.";
		FlowNode* read = flow->Add("NodeTool", "Read the branch", { 200, 0 });
		read->Property("tool")->value = "review_changes";
		read->Property("arguments")->value = R"({ "head": "{{question}}", "format": "brief_full" })";
		read->Property("output")->value = "brief";
		FlowNode* write = AddAgent(*flow, "Write the review", { 400, 0 },
			"You review a branch of this C++ code base. The brief holds the diff, the changed functions with their callers and what "
			"RedSquirrel's checks found; read code with the tools where the brief is not enough. Answer with the page the brief asks for.",
			"question\nbrief", "answer");
		write->Property("provider")->value = "strong";
		Link(*flow, kStartNodeId, kPin1, read->id);
		Link(*flow, read->id, kPin1, write->id);
		Link(*flow, write->id, kPin1, kEndNodeId);
		return flow;
	}

	std::unique_ptr<FlowGraph> MakeReviewPageFlow(const FlowRegistry& registry)
	{
		auto flow = std::make_unique<FlowGraph>(registry);
		flow->name = kReviewPageFlowName;
		flow->description = "Reads a branch and writes its review page without a model: the diff, the checks, who the changes reach.";
		FlowNode* read = flow->Add("NodeTool", "Write the page", { 200, 0 });
		read->Property("tool")->value = "review_changes";
		read->Property("arguments")->value = R"({ "head": "{{question}}", "format": "page" })";
		read->Property("output")->value = "answer";
		Link(*flow, kStartNodeId, kPin1, read->id);
		Link(*flow, read->id, kPin1, kEndNodeId);
		return flow;
	}

	namespace
	{
		// One step of a ready-made flow: its node type, name, and settings.
		struct Step
		{
			std::string type;
			std::string name;
			std::vector<std::pair<std::string, std::string>> settings;
		};

		Step Tool(const std::string& name, const std::string& tool, const std::string& arguments, const std::string& output)
		{
			return { "NodeTool", name, { { "tool", tool }, { "arguments", arguments }, { "output", output } } };
		}

		Step Value(const std::string& name, const std::string& output, const std::string& text)
		{
			return { "NodeValue", name, { { "output", output }, { "text", text } } };
		}

		// A value as a block of plain text in the answer, so a tool's lines stay lines.
		std::string Block(const std::string& value)
		{
			return ("```text\n{{" + value + "}}\n```");
		}

		// The answer: a tool's plain text as a block.
		Step Show(const std::string& value)
		{
			return Value("Show it", "answer", Block(value));
		}

		Step Approve(const std::string& name, const std::string& value)
		{
			return { "NodeApproval", name, { { "value", value }, { "noteTo", "feedback" } } };
		}

		Step Subflow(const std::string& flowName, const std::string& outputs = {})
		{
			return { "NodeSubflow", flowName, { { "flow", flowName }, { "outputs", outputs } } };
		}

		// The steps one after another from Start to End; an approval's Rejected goes to End.
		std::unique_ptr<FlowGraph> Chain(const FlowRegistry& registry, const std::string& section, const std::string& name,
			const std::string& description, const std::string& asks, const std::vector<Step>& steps)
		{
			auto flow = std::make_unique<FlowGraph>(registry);
			flow->name = name;
			flow->description = description;
			flow->section = section;
			if (FlowNode* start = flow->Find(kStartNodeId))
				if (NodeProperty* property = start->Property("asks"))
					property->value = asks;
			NodeId previous = kStartNodeId;
			for (const Step& step : steps)
			{
				FlowNode* node = flow->Add(step.type, step.name);
				if (node == nullptr)
				{
					Log(LogLevel::Error, "Built-in chain '" + name + "': no node type " + step.type);
					continue;
				}
				for (const auto& [key, value] : step.settings)
					if (NodeProperty* property = node->Property(key))
						property->value = value;
				Link(*flow, previous, kPin1, node->id);
				if (step.type == "NodeApproval")
					Link(*flow, node->id, kPin2, kEndNodeId);
				previous = node->id;
			}
			Link(*flow, previous, kPin1, kEndNodeId);
			return flow;   // not placed: the flow editor lays it out side by side when it opens
		}

		constexpr const char* kGitRead = "Git, reads and fetch";
		constexpr const char* kGitChange = "Git, changes";
		constexpr const char* kSearch = "Search";
		constexpr const char* kAtlas = "Atlas and wiki";
		constexpr const char* kMemory = "Memory";
		constexpr const char* kSetUp = "Set up";
		constexpr const char* kChecks = "Checks";
		constexpr const char* kModel = "With a model";

		// Replay branch: the steps of the Update branch page as a flow. Plain Tool steps; a person at the two judgment points
		// (what to skip, how each conflict is resolved) and an approval before anything writes. withSetup reads the repository's
		// replay setup, applies its conflict rules, runs its build and tests, and leaves a step a connected model may take over
		// to propose the skips; the person still answers and approves.
		std::unique_ptr<FlowGraph> MakeReplayFlow(const FlowRegistry& registry, const std::string& section, bool withSetup)
		{
			auto flow = std::make_unique<FlowGraph>(registry);
			flow->name = withSetup ? kReplayWithSetupFlowName : kReplayGuidedFlowName;
			flow->description = withSetup
				? "Replays your branch onto the latest master with this repository's setup: its names, conflict rules, build and tests. Never pushes."
				: "Replays your branch onto the latest master: backup, your commits picked onto a new branch, you decide what to skip and each conflict. Never pushes.";
			flow->section = section;
			NodeId previous = kStartNodeId;
			const auto add = [&](const std::string& type, const std::string& name, const std::vector<std::pair<std::string, std::string>>& settings, bool link = true)
			{
				FlowNode* node = flow->Add(type, name);
				for (const auto& [key, value] : settings)
					if (NodeProperty* property = node->Property(key))
						property->value = value;
				if (link)
				{
					Link(*flow, previous, kPin1, node->id);
					previous = node->id;
				}
				return node;
			};
			const auto tool = [&](const std::string& name, const std::string& command, const std::string& arguments, const std::string& output)
			{
				return add("NodeTool", name, { { "tool", command }, { "arguments", arguments }, { "output", output } });
			};
			const auto approve = [&](const std::string& name, const std::string& value)
			{
				FlowNode* node = add("NodeApproval", name, { { "value", value }, { "noteTo", "feedback" } });
				Link(*flow, node->id, kPin2, kEndNodeId);   // rejected: nothing more is done
				return node;
			};

			if (withSetup)
				tool("Read the setup", "replay_setup", "{}", "setup");
			tool("Check the repository", "replay_check", "{}", "checked");
			add("NodeValue", "Say what will happen", { { "output", "plan" }, { "text", std::string(withSetup ? "Setup: {{setup}}\n\n" : "") +
				"{{checked}}\n\nFetch the server, then make a backup branch of the branch you are on and compare its hash. Nothing else changes yet." } });
			approve("Approve fetch and backup", "plan");
			tool("Fetch", "replay_fetch", "{}", "fetched");
			tool("Back up the branch", "replay_backup", "{}", "backup");
			tool("List my commits", "replay_plan", "{}", "commits");
			std::string question = "{{commits}}\n\nWhich commits should be left out? Type their hashes separated by spaces, \"suggested\" for the "
				"suggestion above, or \"none\".";
			if (withSetup)
			{
				// The hook: offline this writes the suggestion; with a model connected, a Prompt step can take its place and write
				// its own proposal into the same value. Either way the person answers below and approves.
				add("NodeValue", "Proposal", { { "output", "proposal" }, { "text", "suggested" } });
				add("NodeNote", "A model may propose here", { { "text", "With a model connected, put a Prompt step in place of Proposal: it reads "
					"{{commits}} and writes the hashes to skip into proposal. The person still answers the question and approves." } }, false);
				question += "\n\nProposed: {{proposal}}";
			}
			// A question skipped instead of answered puts everything back (the backup stays).
			FlowNode* putBack = add("NodeTool", "Put it back", { { "tool", "replay_abort" }, { "arguments", "{}" }, { "output", "answer" } }, false);
			Link(*flow, putBack->id, kPin1, kEndNodeId);
			const FlowNode* skips = add("NodeAsk", "Which commits to skip", { { "question", question }, { "output", "skips" } });
			Link(*flow, skips->id, kPin2, putBack->id);
			add("NodeValue", "Say what will be picked", { { "output", "plan" }, { "text",
				"Make a new branch at the server's master and cherry-pick your commits onto it in groups, oldest first, leaving out: {{skips}}." } });
			approve("Approve the new branch and the picks", "plan");
			tool("Start the new branch", "replay_start", R"({ "skip": "{{skips}}" })", "started");
			tool("Pick the commits", "replay_pick", "{}", "picked");

			// Until no pick waits for a conflict: show the files, a person resolves them and says continue or abort.
			FlowNode* loop = add("NodeWhile", "While a conflict waits", { { "condition", "picked contains \"Conflict in\"" }, { "most", "50" }, { "roundTo", "round" } });
			if (withSetup)
				tool("Apply the conflict rules", "replay_apply_rules", "{}", "ruled");
			tool("Show the conflicts", "replay_conflicts", "{}", "conflicts");
			const FlowNode* resolve = add("NodeAsk", "Resolve the conflicts", { { "question", "{{picked}}\n\n{{conflicts}}\n\nResolve each file (in the Update branch page, or in your "
				"editor), then answer continue. Answer abort to put everything back as it was; the backup stays." }, { "output", "conflictAnswer" } });
			Link(*flow, resolve->id, kPin2, putBack->id);
			FlowNode* resume = tool("Continue or abort", "replay_resume", R"({ "choice": "{{conflictAnswer}}" })", "picked");
			Link(*flow, resume->id, kPin1, loop->id);
			previous = loop->id;
			const PinId done = kPin2;
			FlowNode* verify = flow->Add("NodeTool", "Verify");
			verify->Property("tool")->value = "replay_verify";
			verify->Property("arguments")->value = "{}";
			verify->Property("output")->value = "verified";
			Link(*flow, loop->id, done, verify->id);
			previous = verify->id;
			std::string answer = "## Picks\n\n```text\n{{picked}}\n```\n\n## Verify\n\n```text\n{{verified}}\n```\n\n";
			if (withSetup)
			{
				approve("Approve the build and the tests", "verified");
				tool("Build", "replay_run", R"({ "which": "build" })", "built");
				tool("Test", "replay_run", R"({ "which": "test" })", "tested");
				answer += "## Build\n\n```text\n{{built}}\n```\n\n## Tests\n\n```text\n{{tested}}\n```\n\n";
			}
			tool("The push command", "replay_push_command", "{}", "push");
			answer += "## Push it yourself when everything passes\n\n```text\n{{push}}\n```\n";
			if (withSetup)
				answer += "\nThe setup's checklist is in Setup above.\n";
			add("NodeValue", "Put it together", { { "output", "answer" }, { "text", answer } });
			Link(*flow, previous, kPin1, kEndNodeId);
			return flow;
		}

	}

	std::vector<std::unique_ptr<FlowGraph>> MakeBuiltInFlows(const FlowRegistry& registry)
	{
		std::vector<std::unique_ptr<FlowGraph>> flows;
		const auto add = [&](std::unique_ptr<FlowGraph> flow, const char* section)
		{
			if (flow->section.empty())
				flow->section = section;
			flows.push_back(std::move(flow));
		};
		add(MakeAskFlow(registry), kModel);
		add(MakeBuildFlow(registry), kModel);
		add(MakeReviewFlow(registry), kModel);
		add(MakeReviewPageFlow(registry), kGitRead);

		// Git, reads and fetch: nothing here changes your branches or files (fetch only updates the remote branches over the network). Plain tool text is shown as a block, so its lines stay lines.
		add(Chain(registry, kGitRead, "Get up to date", "Fetches the server's branches and lists them, newest first.", "question",
			{ Tool("Fetch", "fetch", "{}", "fetched"), Tool("List the branches", "list_branches", "{}", "branches"), Show("branches") }), kGitRead);
		add(Chain(registry, kGitRead, "Pull request review", "Gets up to date, then writes the review page of the chosen branch without a model.",
			"branch", { Subflow("Get up to date", "fetched"),
				Tool("Write the review page", "review_changes", R"({ "head": "{{question}}", "format": "page" })", "answer") }), kGitRead);
		add(Chain(registry, kGitRead, "What a branch changed", "The files the chosen branch changed against the one you are on, with the counts of lines.",
			"branch", { Tool("Count the changes", "branch_diff", R"({ "base": "HEAD", "head": "{{question}}", "stat": true })", "changes"), Show("changes") }), kGitRead);
		add(Chain(registry, kGitRead, "Working copy", "The branch you are on and the files with uncommitted changes.", "question",
			{ Tool("Read the status", "git_status", "{}", "status"), Show("status") }), kGitRead);

		// Git, changes: a person approves before anything is made.
		add(Chain(registry, kGitChange, "Review branch for a pull request",
			"Makes a local review/ branch at the chosen branch after you approve, then writes its review page. Nothing is switched or pushed.",
			"branch", { Subflow("Get up to date", "fetched"), Value("Name the branch", "branch", "review/{{question}}"),
				Value("Say what will happen", "plan", "Make the local branch {{branch}} at {{question}}; nothing is switched or pushed."),
				Approve("Approve the branch", "plan"),
				Tool("Make the branch", "create_branch", R"({ "name": "{{branch}}", "from": "{{question}}" })", "made"),
				Tool("Write the review page", "review_changes", R"({ "head": "{{branch}}", "format": "page" })", "answer") }), kGitChange);
		add(MakeReplayFlow(registry, kGitChange, false), kGitChange);
		add(MakeReplayFlow(registry, kGitChange, true), kGitChange);

		// Search: by text only, by names, by meaning only, and all together.
		add(Chain(registry, kSearch, "Text search", "Lines whose text matches; the question is a regular expression.", "question",
			{ Tool("Search the text", "find_text", R"({ "pattern": "{{question}}" })", "lines"), Show("lines") }), kSearch);
		add(Chain(registry, kSearch, "Name search", "Functions, classes and variables by name or words.", "question",
			{ Tool("Search the names", "search_symbols", R"({ "query": "{{question}}" })", "names"), Show("names") }), kSearch);
		add(Chain(registry, kSearch, "Meaning search", "Answers from the index by meaning: who calls, where is, what breaks.", "question",
			{ Tool("Answer by meaning", "ask", R"({ "question": "{{question}}" })", "meaning"), Show("meaning") }), kSearch);
		add(Chain(registry, kSearch, "Search everything", "By meaning, by name, by text and in the documents, side by side.", "question",
			{ Tool("By meaning", "ask", R"({ "question": "{{question}}" })", "meaning"),
				Tool("By name", "search_symbols", R"({ "query": "{{question}}" })", "names"),
				Tool("By text", "find_text", R"({ "pattern": "{{question}}" })", "lines"),
				Tool("In the documents", "search_docs", R"({ "query": "{{question}}" })", "documents"),
				Value("Put it together", "answer", "## By meaning\n\n" + Block("meaning") + "\n\n## By name\n\n" + Block("names") + "\n\n## By text\n\n"
					+ Block("lines") + "\n\n## In the documents\n\n" + Block("documents")) }), kSearch);

		// Atlas and wiki.
		add(Chain(registry, kAtlas, "Explain a file", "What a file defines, what it includes and who includes it.", "file",
			{ Tool("Read the file's outline", "file_overview", R"({ "path": "{{question}}" })", "outline"), Show("outline") }), kAtlas);
		add(Chain(registry, kAtlas, "Import a page", "Puts a Markdown file into the Atlas as your note, after you approve.", "file",
			{ Value("Say what will happen", "plan", "Import {{question}} into the Atlas as your own note."), Approve("Approve the import", "plan"),
				Tool("Import", "import_page", R"({ "file": "{{question}}" })", "answer") }), kAtlas);

		// Memory.
		add(Chain(registry, kMemory, "Pick up where I left off", "The work left for this session: what was done, what is open, which files changed since.",
			"question", { Tool("Read the handoffs", "handoffs", "{}", "handoffs"), Show("handoffs") }), kMemory);
		add(Chain(registry, kMemory, "Remember a fact", "Keeps the question's text as a fact about this repository, after you approve.", "question",
			{ Value("Say what will happen", "plan", "Remember: {{question}}"), Approve("Approve", "plan"),
				Tool("Remember", "remember", R"({ "text": "{{question}}" })", "answer") }), kMemory);

		// Set up: flows made of other flows, each one step here.
		add(Chain(registry, kSetUp, "Start of the day", "Gets up to date, reads the working copy and the work left from last time, in one page.",
			"question", { Subflow("Get up to date", "branches"), Subflow("Working copy", "status"), Subflow("Pick up where I left off", "handoffs"),
				Value("Put it together", "answer", "## Branches\n\n" + Block("branches") + "\n\n## Working copy\n\n" + Block("status")
					+ "\n\n## Left from last time\n\n" + Block("handoffs")) }), kSetUp);

		// Checks.
		add(Chain(registry, kChecks, "Check the playbooks", "Checks every playbook: steps that exist, links that lead somewhere, approvals before changes.",
			"question", { Tool("Check", "flow_check", "{}", "checked"), Show("checked") }), kChecks);
		return flows;
	}
}

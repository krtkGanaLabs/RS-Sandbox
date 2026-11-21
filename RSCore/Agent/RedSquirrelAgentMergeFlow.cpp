#include "RedSquirrelAgentMergeFlow.h"

#include <algorithm>
#include <chrono>
#include <sstream>

namespace redsquirrel
{
	namespace
	{
		long long Since(std::chrono::steady_clock::time_point began)
		{
			return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - began).count();
		}

		std::string Short(const std::string& sha)
		{
			return sha.substr(0, 7);
		}

		std::string Plural(int count, const char* one, const char* many)
		{
			return std::to_string(count) + " " + (count == 1 ? one : many);
		}

		std::string FirstLine(const std::string& text)
		{
			std::istringstream stream(text);
			for (std::string line; std::getline(stream, line);)
			{
				if (!line.empty() && line.back() == '\r')
					line.pop_back();
				if (!line.empty())
					return line;
			}
			return std::string();
		}

		std::string Str(const nlohmann::json& json, const char* key)
		{
			return (json.is_object() && json.contains(key) && json[key].is_string() ? json[key].get<std::string>() : std::string());
		}

		const char* const kFlowName = "Merge agent branch";
	}

	AgentToolBackend AgentMergeStubBackend()
	{
		AgentToolBackend backend;
		backend.bodies["build"] = [](const AgentToolCall&) -> ToolResult { return { "ok (scripted: nothing was built)", false }; };
		backend.tests.functionsIn = [](const std::string& file) -> std::vector<std::string>
		{
			return (file.rfind("src/Stub", 0) == 0 ? std::vector<std::string>{ "Stub::Change" } : std::vector<std::string>{});
		};
		backend.tests.callersOf = [](const std::string& function) -> std::vector<TestCaller>
		{
			return (function == "Stub::Change" ? std::vector<TestCaller>{ { "StubTests.Change", "tests/StubTests.cpp" } } : std::vector<TestCaller>{});
		};
		backend.runTests = [](const AgentToolCall& call) -> ToolResult
		{
			const std::size_t count = (call.arguments.is_object() && call.arguments.contains("tests") && call.arguments["tests"].is_array() ? call.arguments["tests"].size() : 0);
			return { "StubTests: " + std::to_string(count) + " passed", false };
		};
		return backend;
	}

	AgentMergeRun::AgentMergeRun(AgentMergeRunSetup initial) : setup(std::move(initial))
	{
	}

	AgentMergeInfo AgentMergeRun::Info() const
	{
		std::lock_guard<std::mutex> guard(lock);
		return info;
	}

	void AgentMergeRun::NoteNested(int stepsDone, int stepCap)
	{
		std::lock_guard<std::mutex> guard(lock);
		info.nestedSteps = stepsDone;
		info.nestedCap = stepCap;
	}

	AgentMergeFacts AgentMergeRun::RefreshFacts()
	{
		AgentMergeSnapshot snapshot;
		{
			std::lock_guard<std::mutex> guard(lock);
			if (!info.hasSnapshot)
				return AgentMergeFacts();
			snapshot = info.snapshot;
			snapshot.mergeBranch = info.mergeBranch;
		}
		const AgentMergeFacts facts = AgentMergeReadFacts(setup.context, snapshot, setup.ignoredUntracked);
		std::lock_guard<std::mutex> guard(lock);
		info.facts = facts;
		info.hasFacts = true;
		return facts;
	}

	AgentOutcome AgentMergeRun::Abort()
	{
		std::string branch;
		{
			std::lock_guard<std::mutex> guard(lock);
			branch = info.mergeBranch;
		}
		AgentOutcome outcome;
		if (branch.empty())
		{
			outcome.problem = "There is no merge branch to abort.";
			return outcome;
		}
		outcome = AgentMergeAbortMerge(setup.context, branch);
		if (outcome.ok)
		{
			std::lock_guard<std::mutex> guard(lock);
			info.aborted = true;
			info.open.clear();
		}
		RefreshFacts();
		return outcome;
	}

	AgentToolSession AgentMergeRun::Session(const std::string& baseRev) const
	{
		AgentSandbox sandbox;
		sandbox.root = setup.context.worktree;
		sandbox.personRepo = setup.context.personRepo;
		sandbox.task = true;
		sandbox.baseRev = baseRev;
		sandbox.agentBranch = setup.context.agentBranch;
		return AgentToolSession(sandbox, setup.backend);
	}

	void AgentMergeRun::Row(const AgentNestedRow& row, bool save)
	{
		if (!setup.addRow)
			return;
		AgentNestedRow copy = row;
		copy.model = setup.model;
		setup.addRow(copy, save);
	}

	NodeResult AgentMergeRun::Stop(FlowContext& context, const std::string& status, const std::string& endReason, const std::string& mergeReason)
	{
		std::string branch;
		std::string tip;
		{
			std::lock_guard<std::mutex> guard(lock);
			info.status = status;
			info.reason = mergeReason;
			branch = info.mergeBranch;
			tip = info.mergeTip;
		}
		context.values["merge_status"] = status;
		context.values["merge_reason"] = mergeReason;
		context.values["merge_branch"] = branch;
		context.values["merge_tip"] = tip;
		if (!endReason.empty())
			context.values["end_reason"] = endReason;
		return NodeResult(NodeState::DoneAlt, kPin2, endReason.empty() ? mergeReason : endReason);
	}

	NodeResult AgentMergeRun::RunStep(const std::string& step, FlowContext& context)
	{
		NodeResult result = NodeResult("The Merge agent branch playbook has no step called " + step);
		NoteNested(context.stepsDone + 1, context.stepCap);   // "Nested 8 of 12" while the eighth step works or waits
		if (step == "check")
			result = Check(context);
		else if (step == "branch")
			result = Branch(context);
		else if (step == "merge")
			result = Merge(context);
		else if (step == "resolve")
			result = Resolve(context);
		else if (step == "commit")
			result = Commit(context);
		else if (step == "build")
			result = Build(context);
		else if (step == "tests")
			result = Tests(context);
		else if (step == "move")
			result = Move(context);
		if (setup.stepEnded)
			setup.stepEnded();
		return result;
	}

	// ---- 1. Check the branches -----------------------------------------------------------------------------------------------

	NodeResult AgentMergeRun::Check(FlowContext& context)
	{
		const auto began = std::chrono::steady_clock::now();
		AgentNestedRow row;
		row.step = "Check the branches";
		row.tool = "git.log";
		row.cls = "read";
		row.outcome = "allowed";
		row.inputs = "agent_branch " + setup.context.agentBranch;
		{
			std::lock_guard<std::mutex> guard(lock);
			const int steps = info.nestedSteps;
			const int cap = info.nestedCap;
			info = AgentMergeInfo();
			info.started = true;
			info.flow = kFlowName;
			info.nestedSteps = steps;
			info.nestedCap = cap;
		}
		const std::string wanted = context.values["agent_branch"];
		if (wanted != setup.context.agentBranch)
		{
			row.outcome = "refused";
			row.reason = "Only this job's own branch can be merged";
			row.result = row.reason;
			row.durationMs = Since(began);
			Row(row, false);
			return Stop(context, "stopped", "Merge stopped: " + row.reason, row.reason);
		}
		// The person's folder as it is when the merge starts: the state keys compare with this.
		const AgentUserState user = AgentReadUserState(setup.context.personRepo);
		const AgentMergeCheck check = AgentMergeCheckBranches(setup.context);
		row.durationMs = Since(began);
		if (!check.ok)
		{
			row.outcome = "refused";
			row.reason = check.problem;
			row.result = check.problem;
			Row(row, false);
			return Stop(context, "stopped", check.problem, check.problem);
		}
		{
			std::lock_guard<std::mutex> guard(lock);
			info.targetName = check.targetName;
			info.targetTip = check.targetTip;
			info.agentTip = check.agentTip;
			info.mergeBranch = check.mergeBranch;
			info.agentCommits = check.agentCommits;
			info.snapshot.user = user;
			info.snapshot.targetName = check.targetName;
			info.snapshot.targetTip = check.targetTip;
			info.snapshot.agentTip = check.agentTip;
			info.snapshot.mergeBranch = check.mergeBranch;
			info.hasSnapshot = true;
		}
		if (check.nothingToMerge)
		{
			row.result = "Nothing to merge: " + check.targetName + " already has the agent branch";
			Row(row, false);
			return Stop(context, "merged", std::string(), "Nothing to merge");
		}
		row.result = setup.context.agentBranch + " has " + Plural(check.agentCommits, "commit", "commits") + " beyond " + check.targetName + " (" + Short(check.targetTip) + ")";
		Row(row, false);
		return NodeResult(NodeState::Done, kPin1, row.result);
	}

	// ---- 2. Make merge branch / 3. Merge --------------------------------------------------------------------------------------

	NodeResult AgentMergeRun::Branch(FlowContext& context)
	{
		const auto began = std::chrono::steady_clock::now();
		AgentMergeInfo now = Info();
		AgentNestedRow row;
		row.step = "Make merge branch";
		row.tool = "merge.begin";
		row.cls = "change";
		AgentToolSession session = Session(std::string());
		const Json arguments = { { "branch", setup.context.agentBranch }, { "target", now.targetName }, { "target_tip", now.targetTip }, { "merge_branch", now.mergeBranch } };
		row.inputs = arguments.dump();
		const AgentToolResult done = session.Call("merge.begin", arguments);
		row.outcome = AgentToolOutcomeName(done.outcome);
		row.reason = done.reason;
		row.durationMs = Since(began);
		if (done.outcome != AgentToolOutcome::Allowed || done.result.isError)
		{
			row.result = done.result.content;
			Row(row, false);
			return Stop(context, "stopped", "Merge stopped: " + done.result.content, done.result.content);
		}
		beginJson = done.result.content;
		const Json parsed = Json::parse(beginJson, nullptr, false);
		if (parsed.is_object() && parsed.value("nothing_to_merge", false))
		{
			row.result = "Nothing to merge";
			Row(row, false);
			return Stop(context, "merged", std::string(), "Nothing to merge");
		}
		row.result = "made " + now.mergeBranch + " at " + Short(now.targetTip);
		Row(row, false);
		return NodeResult(NodeState::Done, kPin1, row.result);
	}

	NodeResult AgentMergeRun::Merge(FlowContext&)
	{
		AgentNestedRow row;
		row.step = "Merge";
		row.tool = "merge.begin";
		row.cls = "change";
		row.outcome = "allowed";
		row.inputs = "merge --no-ff --no-commit " + setup.context.agentBranch;
		const Json parsed = Json::parse(beginJson, nullptr, false);
		int conflicts = 0;
		std::string names;
		if (parsed.is_object() && parsed.contains("conflicts") && parsed["conflicts"].is_array())
			for (const Json& item : parsed["conflicts"])
			{
				++conflicts;
				names += (names.empty() ? "" : ", ") + Str(item, "path");
			}
		{
			std::lock_guard<std::mutex> guard(lock);
			info.conflicts = conflicts;
		}
		row.result = (conflicts == 0 ? std::string("clean: no conflicts") : Plural(conflicts, "conflict", "conflicts") + ": " + names);
		Row(row, false);
		return NodeResult(NodeState::Done, kPin1, row.result);
	}

	// ---- 4. Resolve with rules ------------------------------------------------------------------------------------------------

	NodeResult AgentMergeRun::Resolve(FlowContext& context)
	{
		const auto began = std::chrono::steady_clock::now();
		AgentNestedRow row;
		row.step = "Resolve with rules";
		row.tool = "merge.resolve";
		row.cls = "change";
		row.outcome = "allowed";
		const Json parsed = Json::parse(beginJson, nullptr, false);
		std::vector<Json> conflicts;
		if (parsed.is_object() && parsed.contains("conflicts") && parsed["conflicts"].is_array())
			for (const Json& item : parsed["conflicts"])
				conflicts.push_back(item);
		if (conflicts.empty())
		{
			row.result = "no conflicts to resolve";
			Row(row, false);
			return NodeResult(NodeState::Done, kPin1, row.result);
		}
		AgentToolSession session = Session(std::string());
		std::vector<AgentMergeResolved> resolved;
		std::vector<AgentMergeOpen> open;
		std::vector<AgentNestedRow> extra;
		for (const Json& conflict : conflicts)
		{
			const std::string path = Str(conflict, "path");
			const AgentToolResult done = session.Call("merge.resolve", { { "path", path } });
			const Json answer = Json::parse(done.result.content, nullptr, false);
			if (done.outcome == AgentToolOutcome::Allowed && !done.result.isError && answer.is_object() && answer.value("resolved", false))
			{
				resolved.push_back({ path, Str(answer, "rule"), Str(answer, "reason") });
				AgentNestedRow each;
				each.step = "Resolved " + path + ": " + Str(answer, "rule");
				each.tool = "merge.resolve";
				each.cls = "change";
				each.outcome = "allowed";
				each.reason = Str(answer, "reason");
				each.inputs = path;
				each.result = Str(answer, "reason");
				extra.push_back(std::move(each));
				continue;
			}
			AgentMergeOpen entry;
			entry.path = path;
			entry.why = (answer.is_object() && !Str(answer, "unresolved").empty()) ? Str(answer, "unresolved") : done.result.content;
			entry.firstHunk = (answer.is_object() && !Str(answer, "first_hunk").empty()) ? Str(answer, "first_hunk") : Str(conflict, "first_hunk");
			if (entry.firstHunk.empty())
				entry.firstHunk = Str(conflict, "first_hunk");
			open.push_back(std::move(entry));
		}
		{
			std::lock_guard<std::mutex> guard(lock);
			info.resolutions = resolved;
			info.resolvedByRules = static_cast<int>(resolved.size());
			info.unresolved = static_cast<int>(open.size());
			info.open = open;
		}
		row.durationMs = Since(began);
		row.result = std::to_string(resolved.size()) + " of " + std::to_string(conflicts.size()) + " resolved by rules"
			+ (open.empty() ? std::string() : "; needs you: " + open.front().path + " (" + open.front().why + ")");
		Row(row, false);
		for (const AgentNestedRow& each : extra)
			Row(each, false);
		if (!open.empty())
		{
			const std::string reason = "Needs you: conflict in " + open.front().path;
			return Stop(context, "needs you", reason, reason);
		}
		return NodeResult(NodeState::Done, kPin1, row.result);
	}

	// ---- 5. Commit the merge -------------------------------------------------------------------------------------------------

	NodeResult AgentMergeRun::Commit(FlowContext& context)
	{
		const auto began = std::chrono::steady_clock::now();
		const AgentMergeInfo now = Info();
		AgentNestedRow row;
		row.step = "Commit the merge";
		row.tool = "merge.commit";
		row.cls = "change";
		Json resolutions = Json::array();
		for (const AgentMergeResolved& each : now.resolutions)
			resolutions.push_back(each.path + "|" + each.rule + "|" + each.reason);
		AgentToolSession session = Session(std::string());
		const Json arguments = { { "target", now.targetName }, { "resolutions", resolutions } };
		row.inputs = arguments.dump();
		const AgentToolResult done = session.Call("merge.commit", arguments);
		row.outcome = AgentToolOutcomeName(done.outcome);
		row.reason = done.reason;
		row.durationMs = Since(began);
		if (done.outcome != AgentToolOutcome::Allowed || done.result.isError)
		{
			row.result = done.result.content;
			Row(row, false);
			return Stop(context, "stopped", "Merge stopped: " + done.result.content, done.result.content);
		}
		const Json answer = Json::parse(done.result.content, nullptr, false);
		const std::string sha = Str(answer, "sha");
		AgentMergeInfo committed;
		committed.commitSubject = Str(answer, "subject");
		committed.commitBody = Str(answer, "body");
		const AgentGitRun numbers = AgentGit(setup.context.worktree, { "diff", "--numstat", now.targetTip, sha });
		std::istringstream stream(numbers.output);
		for (std::string line; std::getline(stream, line);)
		{
			const std::size_t first = line.find('\t');
			const std::size_t second = (first == std::string::npos ? std::string::npos : line.find('\t', first + 1));
			if (second == std::string::npos)
				continue;
			const std::string plus = line.substr(0, first);
			const std::string minus = line.substr(first + 1, second - first - 1);
			committed.commitAdded += (plus == "-" ? 0 : std::atoi(plus.c_str()));
			committed.commitRemoved += (minus == "-" ? 0 : std::atoi(minus.c_str()));
			committed.commitFiles.push_back(line.substr(second + 1));
		}
		{
			std::lock_guard<std::mutex> guard(lock);
			info.committed = true;
			info.mergeTip = sha;
			info.commitSubject = committed.commitSubject;
			info.commitBody = committed.commitBody;
			info.commitFiles = committed.commitFiles;
			info.commitAdded = committed.commitAdded;
			info.commitRemoved = committed.commitRemoved;
			info.commitWhy = "Brings " + Plural(now.agentCommits, "agent commit", "agent commits") + " into " + now.targetName + " as one merge commit; "
				+ (now.resolutions.empty() ? std::string("no conflicts") : Plural(static_cast<int>(now.resolutions.size()), "conflict", "conflicts") + " resolved by rules (each with its reason in the commit)")
				+ ". Your branch moves only when you confirm.";
		}
		row.result = "merge commit " + Short(sha);
		Row(row, false);
		return NodeResult(NodeState::Done, kPin1, row.result);
	}

	// ---- 6. Build / 7. Targeted tests -----------------------------------------------------------------------------------------

	NodeResult AgentMergeRun::Build(FlowContext& context)
	{
		const auto began = std::chrono::steady_clock::now();
		AgentNestedRow row;
		row.step = "Build";
		row.tool = "build";
		row.cls = "read";
		AgentToolSession session = Session(std::string());
		const AgentToolResult done = session.Call("build", Json::object());
		row.outcome = AgentToolOutcomeName(done.outcome);
		row.reason = done.reason;
		row.durationMs = Since(began);
		const std::string line = FirstLine(done.result.content);
		if (done.outcome == AgentToolOutcome::Allowed && done.result.isError && done.result.content.find("not connected here") != std::string::npos)
		{
			{
				std::lock_guard<std::mutex> guard(lock);
				info.build = "not run";
			}
			row.result = "not run: no build is connected here";
			Row(row, false);
			return NodeResult(NodeState::Done, kPin1, row.result);
		}
		if (done.outcome != AgentToolOutcome::Allowed || done.result.isError)
		{
			{
				std::lock_guard<std::mutex> guard(lock);
				info.build = "failed";
			}
			row.result = line;
			Row(row, false);
			return Stop(context, "stopped", "Merge stopped: build failed", line);
		}
		{
			std::lock_guard<std::mutex> guard(lock);
			info.build = "ok";
		}
		row.result = line.empty() ? std::string("ok") : line;
		Row(row, false);
		return NodeResult(NodeState::Done, kPin1, row.result);
	}

	NodeResult AgentMergeRun::Tests(FlowContext& context)
	{
		const auto began = std::chrono::steady_clock::now();
		const AgentMergeInfo now = Info();
		AgentNestedRow row;
		row.step = "Targeted tests";
		row.tool = "tests.targeted";
		row.cls = "read";
		AgentToolSession session = Session(now.targetTip);   // the change is what differs from the target's tip
		const AgentToolResult done = session.Call("tests.targeted", Json::object());
		row.outcome = AgentToolOutcomeName(done.outcome);
		row.reason = done.reason;
		row.durationMs = Since(began);
		const std::string& content = done.result.content;
		std::string resultsLine;
		const std::size_t results = content.find("Results:\n");
		if (results != std::string::npos)
			resultsLine = FirstLine(content.substr(results + 9));
		const bool notRun = (done.outcome == AgentToolOutcome::Allowed && (content.find("not connected here") != std::string::npos || content.find("index is not connected") != std::string::npos
			|| content.find("No changed files") != std::string::npos || content.find("Results: not run here") != std::string::npos));
		if (notRun)
		{
			{
				std::lock_guard<std::mutex> guard(lock);
				info.tests = "not run";
			}
			row.result = "not run: " + FirstLine(content);
			Row(row, false);
			return NodeResult(NodeState::Done, kPin1, row.result);
		}
		if (done.outcome != AgentToolOutcome::Allowed || done.result.isError)
		{
			int failed = 0;
			for (std::size_t at = content.find("failed"); at != std::string::npos; at = content.find("failed", at + 6))
				++failed;
			failed = (std::max)(failed, 1);
			{
				std::lock_guard<std::mutex> guard(lock);
				info.tests = "failed";
				info.testsLine = resultsLine;
			}
			row.result = resultsLine.empty() ? FirstLine(content) : resultsLine;
			Row(row, false);
			return Stop(context, "stopped", "Merge stopped: tests failed (" + std::to_string(failed) + ")", row.result);
		}
		{
			std::lock_guard<std::mutex> guard(lock);
			info.tests = "passed";
			info.testsLine = resultsLine;
		}
		row.result = resultsLine.empty() ? FirstLine(content) : resultsLine;
		Row(row, false);
		return NodeResult(NodeState::Done, kPin1, row.result);
	}

	// ---- 8. Move your branch ----------------------------------------------------------------------------------------------------

	NodeResult AgentMergeRun::Move(FlowContext& context)
	{
		AgentMergeInfo now = Info();
		AgentMergeCard card;
		card.question = "Move " + now.targetName + " to " + Short(now.mergeTip) + " (fast-forward)";
		card.detail = "Merge branch " + now.mergeBranch + ": 1 merge commit, " + Plural(now.agentCommits, "agent commit", "agent commits") + ", " + Plural(now.conflicts, "conflict", "conflicts")
			+ ". Build " + (now.build == "ok" ? std::string("ok") : now.build) + ". " + (now.testsLine.empty() ? std::string("Tests ") + now.tests : now.testsLine) + ".";
		{
			std::lock_guard<std::mutex> guard(lock);
			info.confirm = "pending";
		}
		{
			AgentNestedRow waiting;
			waiting.step = "Move your branch";
			waiting.tool = "confirm";
			waiting.cls = "approve";
			waiting.outcome = "allowed";
			waiting.reason = "waits for your OK; nothing moves before";
			waiting.inputs = card.question;
			waiting.result = "waiting for you";
			Row(waiting, false);
		}
		if (setup.stepEnded)
			setup.stepEnded();   // the facts and the journal are current while the card waits
		AgentMoveRequest request;
		request.personRepo = setup.context.personRepo;
		request.targetName = now.targetName;
		request.targetCheckedOut = true;
		request.mergeBranch = now.mergeBranch;
		request.mergeTip = now.mergeTip;
		request.agentBranch = setup.context.agentBranch;
		request.agentTip = now.agentTip;
		const auto action = [this, request]() -> std::string
		{
			const auto began = std::chrono::steady_clock::now();
			const AgentMoveResult moved = AgentMoveBranch(request);
			AgentNestedRow row;
			row.step = "Confirm move";
			row.tool = "confirm";
			row.cls = "approve";
			row.inputs = "Move " + request.targetName + " to " + Short(request.mergeTip);
			row.durationMs = Since(began);
			if (moved.moved)
			{
				row.outcome = "confirmed";
				row.result = "Moved " + request.targetName + " to " + Short(moved.newTip);
				std::lock_guard<std::mutex> guard(lock);
				info.confirm = "moved";
				info.movedText = row.result;
				info.refusedFull.clear();
			}
			else
			{
				row.outcome = "refused";
				row.reason = moved.refusal;
				row.result = moved.refusal;
				std::lock_guard<std::mutex> guard(lock);
				info.confirm = "refused";
				info.refusedFull = moved.refusal;
				info.refusedReason = AgentMoveFirstSentence(moved.refusal);
			}
			Row(row, true);
			if (setup.stepEnded)
				setup.stepEnded();
			return moved.moved ? std::string() : moved.refusal;
		};
		const AgentMergeAnswer answer = setup.confirm ? setup.confirm(card, action) : AgentMergeAnswer::Stopped;
		if (answer == AgentMergeAnswer::Stopped)
		{
			const std::string reason = "Stopped by you";
			return Stop(context, "stopped", reason, reason);
		}
		if (answer == AgentMergeAnswer::Declined)
		{
			AgentNestedRow row;
			row.step = "Confirm move";
			row.tool = "confirm";
			row.cls = "approve";
			row.outcome = "declined";
			row.result = "Not now: nothing was moved";
			Row(row, false);
			{
				std::lock_guard<std::mutex> guard(lock);
				info.confirm = "declined";
			}
			return Stop(context, "declined", std::string(), "Not now");
		}
		{
			std::lock_guard<std::mutex> guard(lock);
			info.status = "merged";
			info.reason.clear();
			now = info;
		}
		context.values["merge_status"] = "merged";
		context.values["merge_reason"] = std::string();
		context.values["merge_branch"] = now.mergeBranch;
		context.values["merge_tip"] = now.mergeTip;
		return NodeResult(NodeState::Done, kPin1, now.movedText);
	}

	// ---- the node ------------------------------------------------------------------------------------------------------------------

	NodeMergeStep::NodeMergeStep()
	{
		AddProperty({ "step", "Step", PropertyKind::Choice, "check", { "check", "branch", "merge", "resolve", "commit", "build", "tests", "move" },
			"Which part of the merge this step does" });
	}

	NodeResult NodeMergeStep::Execute(FlowContext& context)
	{
		if (context.services == nullptr || !context.services->merge)
			return "The Merge agent branch playbook runs inside a Task job (Run playbook); there is no job here";
		return context.services->merge->RunStep(Text("step"), context);
	}

	std::vector<PinInfo> NodeMergeStep::OutputPins() const
	{
		return { { kPin1, "Next" }, { kPin2, "Stop here" } };
	}

	std::vector<std::string> NodeMergeStep::Problems() const
	{
		const std::string step = Text("step");
		for (const char* known : { "check", "branch", "merge", "resolve", "commit", "build", "tests", "move" })
			if (step == known)
				return {};
		return { name + ": no such step '" + step + "'" };
	}

	void RegisterMergeNodes(FlowRegistry& registry)
	{
		registry.Register<NodeMergeStep>("Agent/MergeStep");
	}
}

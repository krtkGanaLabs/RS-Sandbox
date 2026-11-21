#include "RedSquirrelBenchNodes.h"

#include <algorithm>
#include <iterator>

#ifdef REDSQUIRREL_WITH_TESTBENCH

#include <filesystem>

#include "RSGuard/RSGuard.h"
#include "RedSquirrelAgentNodes.h"
#include "RedSquirrelLogicNodes.h"
#include "RedSquirrelTestCommands.h"
#include "TestBench/ApaceLink.h"
#include "TestBench/AppControl.h"
#include "TestBench/Support.h"
#include "TestBench/TestRunner.h"
#include "TestBench/TestSuite.h"

namespace redsquirrel
{
	// The link and the programs of one run, kept in AgentServices so every node of the run shares them. Destroyed with
	// the services: what the run started is stopped then (AppControl).
	struct BenchSession
	{
		testbench::BenchSettings settings;
		std::unique_ptr<testbench::ApaceLink> link;
		std::unique_ptr<testbench::AppControl> apps;
		std::filesystem::path runFolder;
		std::map<std::string, std::string> variables;
	};

	namespace
	{
		namespace fs = std::filesystem;
		using namespace testbench;

		std::string Trimmed(const std::string& text)
		{
			const std::size_t first = text.find_first_not_of(" \t\r\n");
			if (first == std::string::npos)
				return {};
			return text.substr(first, text.find_last_not_of(" \t\r\n") - first + 1);
		}

		// Why the machine may not be reached from here; empty when it may. needsApproval: a person's Approval earlier in the run.
		std::string RefuseMachine(const FlowContext& context, bool needsApproval)
		{
			const AgentServices* services = context.services;
			if (services == nullptr || services->testData.empty())
				return "This playbook needs the test bench; start it from the app or rs";
			if (CallerIsAi(services->caller))
				return ("The machine is a person's to reach; this run was started by " + services->caller.client);
			if (services->caller.maxTier < CommandTier::Approve)
				return ("Reaching the machine is above what this run may do (" + services->caller.client + ")");
			if (needsApproval)
			{
				const auto approved = context.values.find(kApprovedValue);
				if (approved == context.values.end() || approved->second != "yes")
					return "This step needs a person's approval earlier in the run; put an Approval before it";
			}
			return {};
		}

		// The run's session, made on first use from bench.json (read only: a flow never changes it).
		BenchSession* Session(FlowContext& context, std::string& why)
		{
			AgentServices& services = *context.services;
			if (services.bench)
				return services.bench.get();
			auto session = std::make_shared<BenchSession>();
			std::string problem;
			session->settings = LoadBenchSettings(services.testData / "bench.json", problem);
			if (!problem.empty())
			{
				why = problem;
				return nullptr;
			}
			session->runFolder = services.testData / "runs" / ("flow-" + FileStamp());
			session->link = std::make_unique<ApaceLink>(session->settings);
			session->link->AddFileFolder(session->runFolder);
			session->apps = std::make_unique<AppControl>(session->link->Settings(), session->link.get(), session->runFolder);
			session->variables = { { "repo", services.root.string() }, { "run", session->runFolder.string() }, { "stamp", FileStamp() },
				{ "environment", session->link->Environment() } };
			services.bench = std::move(session);
			return services.bench.get();
		}

		// A step on its own through TestBench's RunStep; what it measured goes to values under `prefix`.
		NodeResult RunStepNode(FlowNode& node, FlowContext& context, const Step& step, bool approved, const std::string& prefix)
		{
			std::string why;
			BenchSession* session = Session(context, why);
			if (session == nullptr)
				return ("bench.json: " + why);
			SingleStep single;
			single.link = session->link.get();
			single.apps = session->apps.get();
			single.approved = approved;
			single.repositoryRoot = context.services->root;
			single.runFolder = session->runFolder;
			single.variables = session->variables;
			const StepRecord record = RunSingleStep(step, single);
			session->variables = single.variables;
			if (!prefix.empty())
			{
				context.values[prefix] = record.status;
				context.values[prefix + ".detail"] = record.detail;
				context.values[prefix + ".output"] = record.output;
				context.values[prefix + ".artifact"] = record.artifact.empty() ? std::string() : (session->runFolder / record.artifact).string();
			}
			if (single.aborted)
				return NodeResult(node.name + ": " + single.abortReason);   // not simulated any more: the run stops, a person looks
			if (record.status == "passed")
				return { NodeState::Done, kPin1, record.detail };
			return { NodeState::DoneAlt, kPin2, record.detail.empty() ? record.status : record.detail, true };
		}

		// Classes that move, edit a process or change the configuration: a person's approval first.
		bool NeedsApproval(const std::string& line)
		{
			switch (guard::Evaluate("testbench", line, guard::MachineState{}).verbClass)
			{
			case guard::VerbClass::Motion:
			case guard::VerbClass::SimElseAsk:
			case guard::VerbClass::ProcessEdit:
			case guard::VerbClass::Ask:
				return true;
			default:
				return false;
			}
		}
	}

	void RegisterBenchNodes(FlowRegistry& registry)
	{
		registry.Register<NodeRunSuite>("Test/RunSuite");
		registry.Register<NodeAssert>("Test/Assert");
		registry.Register<NodeReadback>("Test/Readback");
		registry.Register<NodeAppStart>("APACE/AppStart");
		registry.Register<NodeAppStop>("APACE/AppStop");
		registry.Register<NodeProcess>("APACE/Process");
		registry.Register<NodeHookLine>("APACE/HookLine");
		registry.Register<NodeProbe>("APACE/Probe");
	}

	namespace
	{
		// A simulated step hands on the values its "sim" setting lists (key=value per line), as a real one would read them back.
		std::optional<NodeResult> SimulatedValues(const FlowNode& node, FlowContext& context)
		{
			for (const std::string& line : node.List("sim"))
				if (const std::size_t equals = line.find('='); equals != std::string::npos && equals > 0)
					context.values[line.substr(0, equals)] = FillValues(line.substr(equals + 1), context.values);
			return NodeResult(NodeState::Done, kPin1, "Simulated: no machine was touched");
		}
	}

	std::optional<NodeResult> NodeAssert::Simulate(FlowContext& context) { return Execute(context); }
	std::optional<NodeResult> NodeAppStart::Simulate(FlowContext& context) { return SimulatedValues(*this, context); }
	std::optional<NodeResult> NodeAppStop::Simulate(FlowContext& context) { (void)context; return NodeResult(NodeState::Done, kPin1, "Simulated: no machine was touched"); }
	std::optional<NodeResult> NodeProcess::Simulate(FlowContext& context) { return SimulatedValues(*this, context); }
	std::optional<NodeResult> NodeHookLine::Simulate(FlowContext& context) { return SimulatedValues(*this, context); }
	std::optional<NodeResult> NodeReadback::Simulate(FlowContext& context)
	{
		const std::optional<NodeResult> result = SimulatedValues(*this, context);
		if (context.values.count(Text("output")) == 0)
			context.values[Text("output")] = "simulated";
		return result;
	}

	// ---- Test ----------------------------------------------------------------------------------------------

	NodeRunSuite::NodeRunSuite()
	{
		AddProperty({ "suite", "Suite", PropertyKind::Text, "", {}, "The suite's name as the Tests panel lists it; {{name}} is replaced by that value" });
		AddProperty({ "tag", "Only tests tagged", PropertyKind::Text, "", {}, "Optional" });
		AddProperty({ "output", "Writes", PropertyKind::Text, "testRun", {}, "Gets the status; <name>.report, .folder and .reason get the report, the run folder and why it was refused or stopped" });
	}

	NodeResult NodeRunSuite::Execute(FlowContext& context)
	{
		if (const std::string refused = RefuseMachine(context, false); !refused.empty())
			return refused;
		const AgentServices& services = *context.services;
		const std::string name = FillValues(Text("suite"), context.values);
		const std::shared_ptr<TestSuite> suite = FindTestSuite({ services.root, services.testData, {} }, name);
		if (!suite)
			return ("No test suite called '" + name + "'");
		std::string why;
		BenchSession* session = suite->usesApace ? Session(context, why) : nullptr;
		if (suite->usesApace && session == nullptr)
			return ("bench.json: " + why);
		const Approvals approvals(services.testData / "approvals.json");
		RunOptions options;
		options.repositoryRoot = services.root;
		options.runsFolder = services.testData / "runs";
		options.trigger = "flow";
		if (!Text("tag").empty())
			options.tags.push_back(Text("tag"));
		const RunRecord run = RunSuite(*suite, approvals, session != nullptr ? session->link.get() : nullptr, options);
		AppendHistory(services.testData / "history.jsonl", run);
		const std::string output = Text("output");
		if (!output.empty())
		{
			context.values[output] = run.status;
			context.values[output + ".report"] = RunToMarkdown(run);
			context.values[output + ".folder"] = run.folder.string();
			context.values[output + ".reason"] = run.reason;
		}
		if (run.status == "refused" || run.status == "aborted")
			return NodeResult(name + " " + run.status + ": " + run.reason);   // a person fixes it (approve the suite, set up the bench)
		if (run.status == "passed")
			return { NodeState::Done, kPin1, name + " passed" };
		return { NodeState::DoneAlt, kPin2, name + " " + run.status + ": " + std::to_string(run.Count("failed")) + " failed", true };
	}

	std::vector<std::string> NodeRunSuite::Problems() const
	{
		return (Text("suite").empty() ? std::vector<std::string>{ name + ": no suite chosen" } : std::vector<std::string>{});
	}

	NodeAssert::NodeAssert()
	{
		AddProperty({ "value", "Value", PropertyKind::Text, "result", {}, "The value to check" });
		AddProperty({ "op", "Is", PropertyKind::Choice, "==", ConditionOperators(), "Numbers compare as numbers when both sides are numbers" });
		AddProperty({ "expected", "Expected", PropertyKind::Text, "", {}, "{{name}} is replaced by that value" });
		AddProperty({ "tolerance", "Tolerance", PropertyKind::Text, "0", {}, "For numbers: how far apart still counts as equal" });
		AddProperty({ "message", "Message", PropertyKind::Text, "", {}, "Optional: what the check is about, for the log" });
		AddProperty({ "writes", "Writes", PropertyKind::Text, "", {}, "Optional: a value that gets passed or failed" });
	}

	NodeResult NodeAssert::Execute(FlowContext& context)
	{
		double tolerance = 0.0;
		if (const std::string text = Trimmed(Text("tolerance")); !text.empty())
		{
			char* end = nullptr;
			tolerance = std::strtod(text.c_str(), &end);
			if (end == nullptr || *end != '\0')
				return "The tolerance is not a number";
		}
		const auto found = context.values.find(Text("value"));
		const std::string* actual = found == context.values.end() ? nullptr : &found->second;
		const std::string expected = FillValues(Text("expected"), context.values);
		std::string why;
		const bool holds = CompareValues(actual, Text("op"), expected, tolerance, why);
		if (!why.empty())
			return ("Assert " + Text("value") + ": " + why);
		if (!Text("writes").empty())
			context.values[Text("writes")] = holds ? "passed" : "failed";
		const std::string subject = Text("message").empty() ? Text("value") : Text("message");
		if (holds)
			return { NodeState::Done, kPin1, subject + ": passed" };
		return { NodeState::DoneAlt, kPin2, subject + ": failed, " + Text("value") + " is " + (actual == nullptr ? std::string("not set") : "'" + *actual + "'") +
			", expected " + Text("op") + " '" + expected + "'", true };
	}

	std::vector<std::string> NodeAssert::Problems() const
	{
		std::vector<std::string> problems;
		if (Text("value").empty())
			problems.push_back(name + ": no value to check");
		return problems;
	}

	NodeReadback::NodeReadback()
	{
		AddProperty({ "sim", "Simulated values", PropertyKind::List, "", {}, "In a simulation (the Tests editor's Sim): key=value lines this step hands on instead of talking to the machine" });
		AddProperty({ "line", "Read line", PropertyKind::Text, "get \"Axis X/Position\"", {}, "A read-only hook line; {{name}} is replaced by that value" });
		AddProperty({ "output", "Writes", PropertyKind::Text, "reading", {}, "The reply (without the leading ok); <name>.class gets RS Guard's class" });
	}

	NodeResult NodeReadback::Execute(FlowContext& context)
	{
		if (context.services == nullptr || context.services->testData.empty())
			return "This playbook needs the test bench; start it from the app or rs";
		const std::string line = FillValues(Text("line"), context.values);
		const guard::VerbClass verbClass = guard::Evaluate("testbench", line, guard::MachineState{}).verbClass;
		if (verbClass != guard::VerbClass::Read)
			return NodeResult("Readback sends read lines only; '" + line + "' is class " + std::string(guard::ClassName(verbClass)));
		std::string why;
		BenchSession* session = Session(context, why);
		if (session == nullptr)
			return ("bench.json: " + why);
		const ApaceOutcome outcome = session->link->Send(line, false, session->runFolder);
		if (outcome.failed)
			return { NodeState::DoneAlt, kPin2, outcome.why, true };
		std::string reply = Trimmed(outcome.reply);
		if (reply.rfind("ok ", 0) == 0)
			reply = Trimmed(reply.substr(3));
		context.values[Text("output")] = reply;
		context.values[Text("output") + ".class"] = outcome.verbClass;
		return NodeResult(NodeState::Done, kPin1);
	}

	std::vector<std::string> NodeReadback::Problems() const
	{
		std::vector<std::string> problems;
		if (Text("line").empty())
			problems.push_back(name + ": no line");
		if (Text("output").empty())
			problems.push_back(name + ": no value to write the reply to");
		return problems;
	}

	// ---- APACE ---------------------------------------------------------------------------------------------

	NodeAppStart::NodeAppStart()
	{
		AddProperty({ "sim", "Simulated values", PropertyKind::List, "", {}, "In a simulation (the Tests editor's Sim): key=value lines this step hands on instead of talking to the machine" });
		AddProperty({ "program", "Program", PropertyKind::Text, "apace", {}, "A program bench.json names (never a path)" });
		AddProperty({ "output", "Writes", PropertyKind::Text, "appStart", {}, "Gets the status; <name>.detail says what happened" });
	}

	NodeResult NodeAppStart::Execute(FlowContext& context)
	{
		if (const std::string refused = RefuseMachine(context, true); !refused.empty())
			return refused;
		Step step;
		step.kind = StepKind::AppStart;
		step.name = Text("program");
		return RunStepNode(*this, context, step, true, Text("output"));
	}

	std::vector<std::string> NodeAppStart::Problems() const
	{
		return (Text("program").empty() ? std::vector<std::string>{ name + ": no program" } : std::vector<std::string>{});
	}

	NodeAppStop::NodeAppStop()
	{
		AddProperty({ "program", "Program", PropertyKind::Text, "apace", {}, "A program this run started" });
		AddProperty({ "output", "Writes", PropertyKind::Text, "appStop", {}, "Gets the status; <name>.detail says what happened" });
	}

	NodeResult NodeAppStop::Execute(FlowContext& context)
	{
		if (const std::string refused = RefuseMachine(context, false); !refused.empty())
			return refused;   // closing what the run started needs no new approval
		Step step;
		step.kind = StepKind::AppStop;
		step.name = Text("program");
		return RunStepNode(*this, context, step, true, Text("output"));
	}

	std::vector<std::string> NodeAppStop::Problems() const
	{
		return (Text("program").empty() ? std::vector<std::string>{ name + ": no program" } : std::vector<std::string>{});
	}

	NodeProcess::NodeProcess()
	{
		AddProperty({ "sim", "Simulated values", PropertyKind::List, "", {}, "In a simulation (the Tests editor's Sim): key=value lines this step hands on instead of talking to the machine" });
		AddProperty({ "process", "Process", PropertyKind::Text, "", {}, "The name of an existing APACE process; {{name}} is replaced by that value" });
		AddProperty({ "seconds", "Seconds at most", PropertyKind::Number, "600", {}, "Then it is paused and reset, and this step fails" });
		AddProperty({ "output", "Writes", PropertyKind::Text, "processResult", {}, "Gets the status; <name>.detail, .output (steps and log) and .artifact (the trace or log file)" });
	}

	NodeResult NodeProcess::Execute(FlowContext& context)
	{
		if (const std::string refused = RefuseMachine(context, true); !refused.empty())
			return refused;
		Step step;
		step.kind = StepKind::ApaceProcess;
		step.text = FillValues(Text("process"), context.values);
		step.timeoutSeconds = std::max(1, Number("seconds", 600));
		return RunStepNode(*this, context, step, true, Text("output"));
	}

	std::vector<std::string> NodeProcess::Problems() const
	{
		return (Text("process").empty() ? std::vector<std::string>{ name + ": no process" } : std::vector<std::string>{});
	}

	NodeHookLine::NodeHookLine()
	{
		AddProperty({ "sim", "Simulated values", PropertyKind::List, "", {}, "In a simulation (the Tests editor's Sim): key=value lines this step hands on instead of talking to the machine" });
		AddProperty({ "line", "Line", PropertyKind::Text, "get \"Axis X/Position\"", {}, "One hook line. A {{name}} is replaced by that value, but then it never counts as written as is" });
		AddProperty({ "output", "Writes", PropertyKind::Text, "hookReply", {}, "Gets the reply; <name>.class gets RS Guard's class" });
	}

	NodeResult NodeHookLine::Execute(FlowContext& context)
	{
		const std::string line = FillValues(Text("line"), context.values);
		if (line.empty())
			return "No line to send";
		const bool literal = Text("line").find("{{") == std::string::npos;
		if (const std::string refused = RefuseMachine(context, NeedsApproval(line)); !refused.empty())
			return refused;
		Step step;
		step.kind = StepKind::Apace;
		step.text = line;
		const bool approved = literal && context.values.count(kApprovedValue) > 0 && context.values[kApprovedValue] == "yes";
		const NodeResult result = RunStepNode(*this, context, step, approved, Text("output") + ".step");
		if (result.state == NodeState::Done || result.state == NodeState::DoneAlt)
		{
			// The step's output is the reply; its detail the class.
			context.values[Text("output")] = Trimmed(context.values[Text("output") + ".step.output"]);
			context.values[Text("output") + ".class"] = context.values[Text("output") + ".step.detail"];
		}
		return result;
	}

	std::vector<std::string> NodeHookLine::Problems() const
	{
		return (Text("line").empty() ? std::vector<std::string>{ name + ": no line" } : std::vector<std::string>{});
	}

	NodeProbe::NodeProbe()
	{
		AddProperty({ "expect", "Expected", PropertyKind::Choice, "any", { "any", "simulation", "testbench" }, "Where APACE should run; any only reports it" });
		AddProperty({ "output", "Writes", PropertyKind::Text, "environment", {}, "Gets simulation or testbench when confirmed, otherwise why not" });
	}

	NodeResult NodeProbe::Execute(FlowContext& context)
	{
		if (context.services == nullptr || context.services->testData.empty())
			return "This playbook needs the test bench; start it from the app or rs";
		std::string why;
		BenchSession* session = Session(context, why);
		if (session == nullptr)
			return ("bench.json: " + why);
		const bool confirmed = session->link->CheckEnvironment(why);
		const std::string environment = session->link->Environment();
		context.values[Text("output")] = confirmed ? environment : "not confirmed: " + why;
		if (confirmed && (Text("expect") == "any" || Text("expect") == environment))
			return { NodeState::Done, kPin1, "APACE runs in " + environment };
		return { NodeState::DoneAlt, kPin2, confirmed ? "APACE runs in " + environment + ", not " + Text("expect") : why, true };
	}
}

#else

namespace redsquirrel
{
	void RegisterBenchNodes(FlowRegistry&) {}
}

#endif

namespace redsquirrel
{
	bool IsTestBenchNodeType(const std::string& type)
	{
		static const char* const kTypes[] = { "NodeRunSuite", "NodeAssert", "NodeReadback", "NodeAppStart", "NodeAppStop", "NodeProcess", "NodeHookLine", "NodeProbe" };
		return (std::find(std::begin(kTypes), std::end(kTypes), type) != std::end(kTypes));
	}
}

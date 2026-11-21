#include "RedSquirrelNightlyNode.h"

#include <algorithm>
#include <chrono>
#include <future>
#include <memory>
#include <mutex>

#include "RedSquirrelAgentNodes.h"

namespace redsquirrel
{
	namespace
	{
		const char* const kSteps[] = { "build", "suites", "static", "scale", "report" };

		int StepIndex(const std::string& id)
		{
			for (int index = 0; index < 5; ++index)
				if (id == kSteps[index])
					return index;
			return -1;
		}

		struct Host
		{
			std::mutex mutex;
			NightlyFlowHost host;
		};

		Host& TheHost()
		{
			static Host instance;
			return instance;
		}

		// The check the nodes of one flow run share. It keeps its own cancel flag (the nodes copy the flow's into it while a step runs),
		// so it never holds a reference into a flow run that has gone.
		struct Live
		{
			Live(NightlyPlan plan, const NightlyReport* previous) : runner(std::move(plan), previous, cancel, {}) {}
			std::atomic<bool> cancel{ false };
			NightlyRunner runner;
			std::atomic<bool> working{ false };
			std::chrono::steady_clock::time_point idleSince = std::chrono::steady_clock::now();
			bool kept = false;
		};

		std::mutex liveMutex;
		std::shared_ptr<Live> live;

		NightlyFlowHost CurrentHost()
		{
			std::lock_guard<std::mutex> lock(TheHost().mutex);
			return TheHost().host;
		}

		void Keep(Live& check, const NightlyFlowHost& host)
		{
			if (check.kept)
				return;
			check.kept = true;
			NightlyReport report = check.runner.Finish();
			if (host.keep)
				host.keep(report);
		}
	}

	void SetNightlyFlowHost(NightlyFlowHost host)
	{
		std::lock_guard<std::mutex> lock(TheHost().mutex);
		TheHost().host = std::move(host);
	}

	void ClearNightlyFlowHost()
	{
		std::lock_guard<std::mutex> lock(TheHost().mutex);
		TheHost().host = NightlyFlowHost();
	}

	NodeNightlyStep::NodeNightlyStep()
	{
		AddProperty({ "step", "Step", PropertyKind::Choice, "build", { "build", "suites", "static", "scale", "report" }, "Which step of the Nightly check this node runs" });
		AddProperty({ "output", "Writes", PropertyKind::Text, "nightly", {}, "The report step writes the Morning report (Markdown) to this value" });
	}

	std::vector<std::string> NodeNightlyStep::Problems() const
	{
		return (StepIndex(Text("step")) < 0 ? std::vector<std::string>{ name + ": unknown step '" + Text("step") + "'" } : std::vector<std::string>{});
	}

	std::optional<NodeResult> NodeNightlyStep::Simulate(FlowContext& context)
	{
		(void)context;
		return NodeResult(NodeState::Done, kPin1, "Simulated: no check was run");
	}

	void NightlyFlowTick()
	{
		const NightlyFlowHost host = CurrentHost();
		std::lock_guard<std::mutex> lock(liveMutex);
		// A flow stopped between two nodes leaves its check behind: after a few quiet seconds it ends as "Stopped by you".
		if (live && !live->kept && !live->working.load() && std::chrono::steady_clock::now() - live->idleSince > std::chrono::seconds(10))
		{
			live->cancel = true;
			Keep(*live, host);
			live.reset();
		}
	}

	bool NightlyFlowIsLive()
	{
		std::lock_guard<std::mutex> lock(liveMutex);
		return live != nullptr && !live->kept;
	}

	NodeResult NodeNightlyStep::Execute(FlowContext& context)
	{
		if (context.dryRun)
			return *Simulate(context);
		const int index = StepIndex(Text("step"));
		if (index < 0)
			return ("Unknown step '" + Text("step") + "'");
		if (context.services != nullptr && CallerIsAi(context.services->caller))
			return ("The Nightly check is a person's to start; this run was started by " + context.services->caller.client);
		const NightlyFlowHost host = CurrentHost();
		if (!host.makePlan)
			return "The Nightly check runs inside the app (Tests > Nightly); start this playbook from there";

		std::shared_ptr<Live> check;
		bool create = false;
		{
			std::lock_guard<std::mutex> lock(liveMutex);
			// A new flow run starts with Build: what an earlier run left behind unfinished ends as stopped.
			if (live && index == 0 && !live->working.load())
			{
				live->cancel = true;
				Keep(*live, host);
				live.reset();
			}
			if (live && live->kept)
				live.reset();
			if (live)
			{
				check = live;
				check->working = true;
			}
			else
				create = true;
		}
		if (create)
		{
			// Outside the lock: finding the test programs walks the build folder.
			if (const std::string busy = host.begin ? host.begin() : std::string(); !busy.empty())
				return busy;
			try
			{
				const std::optional<NightlyReport> previous = host.previous ? host.previous() : std::nullopt;
				check = std::make_shared<Live>(host.makePlan(), previous ? &*previous : nullptr);
			}
			catch (...)
			{
				if (host.release)
					host.release();
				return "The Nightly check could not be set up";
			}
			check->working = true;
			std::lock_guard<std::mutex> lock(liveMutex);
			live = check;
		}
		if (context.Cancelled())
			check->cancel = true;
		// The step runs on its own thread so Cancel of the flow reaches the check at once (its children are killed).
		auto done = std::async(std::launch::async, [check, index] { if (index < 4) check->runner.RunStep(index); });
		while (done.wait_for(std::chrono::milliseconds(50)) != std::future_status::ready)
			if (context.Cancelled())
				check->cancel = true;
		done.get();
		if (context.Cancelled())
			check->cancel = true;

		NodeResult result(NodeState::Done);
		if (index == 4 || check->cancel.load())
			Keep(*check, host);   // the Morning report always runs, also after Cancel
		if (index == 4)
		{
			const NightlyReport report = check->runner.Report();
			if (!Text("output").empty())
			{
				context.values[Text("output")] = NightlyReportToMarkdown(report);
				context.values[Text("output") + ".overall"] = report.overall;
			}
			result = NodeResult(NodeState::Done, kPin1, "Morning report: " + report.overall);
		}
		else
		{
			const NightlyStepReport& step = check->runner.Report().steps.back();
			const bool bad = step.state == "failed" || step.state == "stopped";
			result = NodeResult(bad ? NodeState::DoneAlt : NodeState::Done, bad ? kPin2 : kPin1,
				step.title + ": " + step.state + (step.note.empty() ? "" : " (" + step.note + ")"), bad);
		}
		{
			std::lock_guard<std::mutex> lock(liveMutex);
			check->working = false;
			check->idleSince = std::chrono::steady_clock::now();
			if (check->kept && live == check)
				live.reset();
		}
		return result;
	}

	void RegisterNightlyNodes(FlowRegistry& registry)
	{
		registry.Register<NodeNightlyStep>("Test/NightlyStep");
	}

	void RegisterNightlySpecs(NodeSpecRegistry& specs)
	{
		NodeSpec spec;
		spec.category = "Tests";
		spec.type = "NodeNightlyStep";
		spec.title = "NightlyStep";
		spec.id = "test.nightly_step";
		spec.summary = std::string(NodeNightlyStep::typeSummary);
		spec.docs = std::string(NodeNightlyStep::typeDescription);
		DataPortSpec out;
		out.name = "report";
		out.label = "Report";
		out.type = PortType::Text;
		out.settingKey = "output";
		out.tooltip = "The Morning report, written by the report step";
		spec.outputs.push_back(out);
		specs.Register(std::move(spec));
	}
}

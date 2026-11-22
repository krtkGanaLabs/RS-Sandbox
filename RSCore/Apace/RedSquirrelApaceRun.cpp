#include "RedSquirrelApaceRun.h"

#include <algorithm>
#include <cctype>

namespace redsquirrel
{
	namespace
	{
		std::string Lowered(std::string text)
		{
			std::transform(text.begin(), text.end(), text.begin(), [](unsigned char letter) { return static_cast<char>(std::tolower(letter)); });
			return text;
		}

		const ApaceProcessRow* RowOf(const ApaceLinkSnapshot& snapshot, const std::string& name)
		{
			for (const ApaceProcessRow& row : snapshot.processes)
				if (row.name == name)
					return &row;
			return nullptr;
		}

		std::string Joined(const std::vector<std::string>& names)
		{
			std::string text;
			for (const std::string& name : names)
				text += (text.empty() ? "" : ", ") + name;
			return text;
		}

		// Marks the step and tells the listener; false when it failed, so the caller stops there.
		bool Finish(ApaceRunReport& report, std::size_t step, const std::string& failure, const std::string& detail, const ApaceRunHooks& hooks)
		{
			report.steps[step].state = failure.empty() ? ApaceRunStep::State::Done : ApaceRunStep::State::Failed;
			report.steps[step].detail = failure.empty() ? detail : failure;
			if (!failure.empty())
				report.failure = failure;
			if (hooks.progress)
				hooks.progress(report);
			return failure.empty();
		}
	}

	std::string ResolveApaceProcess(const std::string& asked, const std::vector<ApaceProcessRow>& processes, std::vector<std::string>& choices)
	{
		choices.clear();
		const std::string wanted = Lowered(asked);
		for (const ApaceProcessRow& row : processes)
		{
			const std::string name = Lowered(row.name);
			if (name == wanted)
			{
				choices.clear();
				return row.name;
			}
			if (!wanted.empty() && name.rfind(wanted, 0) == 0)
				choices.push_back(row.name);
		}
		if (choices.size() == 1)
		{
			const std::string only = choices.front();
			choices.clear();
			return only;
		}
		if (choices.empty())
			for (const ApaceProcessRow& row : processes)
				choices.push_back(row.name);
		return {};
	}

	ApaceRunReport RunApaceProcess(ApaceLinkClient& client, const std::string& asked, const ApaceRunHooks& hooks)
	{
		enum Step : std::size_t { Running, Found, Checked, Simulation, Started };
		ApaceRunReport report;
		report.asked = asked;
		report.steps = { { "APACE is running" }, { "Find the process" }, { "Check APACE's state" }, { "Simulation is on" }, { "Start the process" } };

		if (client.Ping())
		{
			Finish(report, Running, "", "already running", hooks);
		}
		else
		{
			std::string error = "APACE is not running and cannot be started from here";
			const bool launched = hooks.launch && hooks.launch(error) && client.Ping();
			if (!Finish(report, Running, launched ? "" : (error.empty() ? "APACE did not answer after it was started" : error), "started", hooks))
				return report;
		}

		std::shared_ptr<const ApaceLinkSnapshot> snapshot = client.Poll();
		if (!snapshot->reachable)
		{
			Finish(report, Found, "APACE does not answer: " + snapshot->problem, "", hooks);
			return report;
		}
		if (snapshot->stalled)
		{
			Finish(report, Found, std::string(kApaceStalledText), "", hooks);
			return report;
		}
		report.process = ResolveApaceProcess(asked, snapshot->processes, report.choices);
		if (report.process.empty())
		{
			Finish(report, Found, snapshot->processes.empty() ? "APACE lists no process" : "no single process is called '" + asked + "'", "", hooks);
			return report;
		}
		Finish(report, Found, "", report.process, hooks);
		client.Watch(report.process);

		const ApaceAppState& app = snapshot->app;
		const ApaceProcessRow* row = RowOf(*snapshot, report.process);
		const std::string stateProblem = !app.known ? "reading the state is " + std::string(kApaceUnsupportedText) + ", so simulation cannot be confirmed"
			: !app.loggedIn ? "nobody is logged in to APACE"
			: !app.licenceValid ? "APACE's licence does not allow running" + (app.licence.empty() ? std::string() : " (" + app.licence + ")")
			: (row != nullptr && ApaceProcessIsRunning(row->state, row->active)) ? report.process + " is already running"
			: std::string();
		if (!Finish(report, Checked, stateProblem, "logged in, licence " + app.licence, hooks))
			return report;

		// With global simulation off APACE counts every resource as on hardware; what is still on hardware once it is
		// on is what stops the run.
		const auto hardwareProblem = [](const ApaceAppState& state)
		{
			return (state.resourcesOnHardware > 0) ? std::to_string(state.resourcesOnHardware) + " resource(s) on hardware"
				+ (state.hardware.empty() ? "" : " (" + state.hardware + ")") : std::string();
		};
		if (app.simulation)
		{
			if (!Finish(report, Simulation, hardwareProblem(app), "already on", hooks))
				return report;
		}
		else
		{
			const ApaceCommandRecord simulationOn = client.Send("sim.on", [](const ApaceLinkSnapshot& after) { return after.app.simulation; });
			const std::string problem = (simulationOn.outcome == ApaceCommandOutcome::Confirmed) ? std::string()
				: "simulation could not be switched on (" + std::string(ApaceCommandOutcomeName(simulationOn.outcome)) + ": " + simulationOn.detail + ")";
			if (!Finish(report, Simulation, problem.empty() ? hardwareProblem(client.Snapshot()->app) : problem, "switched on; homing is invalidated", hooks))
				return report;
		}

		const std::string name = report.process;
		const ApaceCommandRecord run = client.Send("process.run " + name, [&name](const ApaceLinkSnapshot& after)
		{
			const ApaceProcessRow* started = RowOf(after, name);
			return (started != nullptr && (started->active || ApaceStateIsOver(started->state)));   // "accepted" only means queued
		});
		const std::string problem = (run.outcome == ApaceCommandOutcome::Confirmed) ? std::string()
			: (run.outcome == ApaceCommandOutcome::Refused) ? "APACE refused: " + run.detail
			: (run.outcome == ApaceCommandOutcome::Requested) ? "APACE accepted the start, but the process does not show as running"
			: "no reply, and the process does not show as running: it may or may not have started";
		report.started = Finish(report, Started, problem, "running", hooks);
		return report;
	}

	Json ApaceRunReportToJson(const ApaceRunReport& report)
	{
		Json steps = Json::array();
		for (const ApaceRunStep& step : report.steps)
			steps.push_back({ { "title", step.title }, { "detail", step.detail },
				{ "state", step.state == ApaceRunStep::State::Done ? "done" : step.state == ApaceRunStep::State::Failed ? "failed" : "pending" } });
		return Json{ { "asked", report.asked }, { "process", report.process }, { "started", report.started }, { "failure", report.failure },
			{ "choices", report.choices }, { "steps", steps } };
	}

	Command MakeApaceRunCommand(ApaceLinkClient& client, ApaceRunHooks hooks)
	{
		Command command;
		command.area = "apace";
		command.name = "apace.run";
		command.summary = "Start a process in APACE, in simulation only, after checking APACE's state";
		CommandParameter process;
		process.name = "process";
		process.description = "The process as APACE lists it, or the start of its name";
		command.parameters = { process };
		command.tier = CommandTier::Approve;
		command.run = [&client, hooks = std::move(hooks)](const Json& arguments)
		{
			const ApaceRunReport report = RunApaceProcess(client, arguments.value("process", std::string()), hooks);
			CommandResult result;
			result.data = ApaceRunReportToJson(report);
			if (report.started)
				result.text = report.process + " is running in simulation.";
			else if (!report.choices.empty() && report.process.empty())
				result.error = report.failure + ". APACE lists: " + Joined(report.choices);
			else
				result.error = report.failure;
			return result;
		};
		return command;
	}
}

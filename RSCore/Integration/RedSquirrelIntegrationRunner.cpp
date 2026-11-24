#include "RedSquirrelIntegrationRunner.h"

#include <algorithm>
#include <chrono>

namespace redsquirrel
{
	namespace
	{
		// What the Setup remembers, and the Teardown gives back.
		struct RememberedState
		{
			bool simulationKnown = false;
			bool simulationWasOn = false;
			bool selectionKnown = false;
			std::string selectedProcess;
			struct Parameter
			{
				std::string module;
				std::string name;
				std::string oldValue;
				bool known = false;     // the old value could be read
				bool written = false;   // the run wrote it, so the Teardown must give it back
			};
			std::vector<Parameter> parameters;
		};

		struct RunContext
		{
			const TestSetSpec& set;
			const TestCaseSpec& test;
			const RowValues& row;
			IntegrationBackend& backend;
			RememberedState memory;
			TestRunResult& result;
		};

		void Note(RunContext& context, const std::string& phase, const std::string& step, StepOutcome outcome, const std::string& detail = {})
		{
			context.result.log.push_back({ phase, step, outcome, detail });
		}

		// A reply as a log entry; true when it was done.
		bool Record(RunContext& context, const std::string& phase, const std::string& step, const BackendReply& reply)
		{
			Note(context, phase, step, reply.ok ? StepOutcome::Done : (reply.unavailable ? StepOutcome::Skipped : StepOutcome::Failed), reply.detail);
			return reply.ok;
		}

		RememberedState::Parameter* ParameterOf(RememberedState& memory, const TestInput& input)
		{
			for (RememberedState::Parameter& parameter : memory.parameters)
				if (parameter.module == input.module && parameter.name == input.name)
					return &parameter;
			return nullptr;
		}

		// A Setup step. False when the run cannot go on.
		bool RunSetupStep(RunContext& context, const PlanStep& step)
		{
			IntegrationBackend& backend = context.backend;
			const std::string title = PlanStepTitle(step.kind);
			switch (step.kind)
			{
			case PlanStepKind::RememberState:
			{
				bool on = false;
				const BackendReply simulation = backend.ReadSimulation(on);
				context.memory.simulationKnown = simulation.ok;
				context.memory.simulationWasOn = on;
				Record(context, "setup", "Remember the simulation state", simulation);
				std::string selected;
				const BackendReply selection = backend.ReadSelection(selected);
				context.memory.selectionKnown = selection.ok;
				context.memory.selectedProcess = selected;
				Record(context, "setup", "Remember the selected process", selection);
				for (const TestInput& input : context.test.inputs)
				{
					RememberedState::Parameter parameter;
					parameter.module = input.module;
					parameter.name = input.name;
					const BackendReply read = backend.ReadParam(input.module, input.name, parameter.oldValue);
					parameter.known = read.ok;
					Record(context, "setup", "Remember " + input.module + "/" + input.name, read);
					context.memory.parameters.push_back(parameter);
				}
				return true;
			}
			case PlanStepKind::SimOn:
				return Record(context, "setup", title, backend.SetSimulation(true));
			case PlanStepKind::ResetAll:
				return Record(context, "setup", title, backend.ResetAll());
			case PlanStepKind::HomeAxes:
			{
				const std::vector<std::string>& axes = step.axes.empty() ? context.test.precondition.homedAxes : step.axes;
				if (axes.empty())
				{
					Note(context, "setup", title, StepOutcome::Skipped, "the precondition names no axis");
					return true;
				}
				return Record(context, "setup", title, backend.HomeAxes(axes));
			}
			default:
				Note(context, "setup", title, StepOutcome::Skipped, "this step belongs in the Teardown");
				return true;
			}
		}

		void AddDirty(RunContext& context, const std::string& item)
		{
			context.result.dirtyItems.push_back(item);
		}

		// A Teardown step: it never stops the Teardown, what it cannot give back is listed as dirty.
		void RunTeardownStep(RunContext& context, const PlanStep& step)
		{
			IntegrationBackend& backend = context.backend;
			const std::string title = PlanStepTitle(step.kind);
			switch (step.kind)
			{
			case PlanStepKind::RestoreParams:
				for (RememberedState::Parameter& parameter : context.memory.parameters)
				{
					if (!parameter.written)
						continue;
					const std::string name = parameter.module + "/" + parameter.name;
					if (!parameter.known)
					{
						Note(context, "teardown", "Restore " + name, StepOutcome::Failed, "its old value was not read, so it cannot be put back");
						AddDirty(context, "parameter " + name + " was changed and could not be put back");
						continue;
					}
					const BackendReply write = backend.WriteParam(parameter.module, parameter.name, parameter.oldValue);
					if (!Record(context, "teardown", "Restore " + name, write))
					{
						AddDirty(context, "parameter " + name + " was not put back: " + write.detail);
						continue;
					}
					std::string value;
					const BackendReply read = backend.ReadParam(parameter.module, parameter.name, value);
					if (read.ok && value != parameter.oldValue)
					{
						Note(context, "teardown", "Check " + name, StepOutcome::Failed, "reads " + value + ", was " + parameter.oldValue);
						AddDirty(context, "parameter " + name + " reads " + value + " instead of " + parameter.oldValue);
					}
				}
				break;
			case PlanStepKind::RestoreSimAndSelection:
			{
				if (context.memory.simulationKnown)
				{
					bool on = false;
					const BackendReply read = backend.ReadSimulation(on);
					if (read.ok && on != context.memory.simulationWasOn)
					{
						const BackendReply set = backend.SetSimulation(context.memory.simulationWasOn);
						if (!Record(context, "teardown", "Put back the simulation state", set))
							AddDirty(context, std::string("simulation is ") + (on ? "on" : "off") + ", it was " + (context.memory.simulationWasOn ? "on" : "off") + ": " + set.detail);
					}
					else
						Note(context, "teardown", "Put back the simulation state", read.ok ? StepOutcome::Done : StepOutcome::Skipped, read.ok ? std::string("already as it was") : read.detail);
				}
				else
					Note(context, "teardown", "Put back the simulation state", StepOutcome::Skipped, "it was not read in the Setup");
				if (context.memory.selectionKnown)
				{
					std::string selected;
					const BackendReply read = backend.ReadSelection(selected);
					if (read.ok && selected != context.memory.selectedProcess)
					{
						const BackendReply select = backend.SelectProcess(context.memory.selectedProcess);
						if (!Record(context, "teardown", "Put back the selection", select))
							AddDirty(context, "the selection was not put back: " + select.detail);
					}
				}
				break;
			}
			case PlanStepKind::ResetAll:
			{
				const BackendReply reset = backend.ResetAll();
				if (!Record(context, "teardown", title, reset))
					AddDirty(context, "processes were not reset: " + reset.detail);
				break;
			}
			case PlanStepKind::DirtyCheck:
			{
				std::vector<std::string> items;
				const BackendReply dirty = backend.ReadDirty(items);
				if (dirty.unavailable)
				{
					context.result.dirtyUnverified = true;
					Note(context, "teardown", title, StepOutcome::Skipped, dirty.detail + ", so a clean state was not proved");
				}
				else if (!dirty.ok)
				{
					AddDirty(context, "app.dirty did not answer: " + dirty.detail);
					Note(context, "teardown", title, StepOutcome::Failed, dirty.detail);
				}
				else if (!items.empty())
				{
					for (const std::string& item : items)
						AddDirty(context, item);
					Note(context, "teardown", title, StepOutcome::Failed, std::to_string(items.size()) + " item(s) left");
				}
				else
					Note(context, "teardown", title, StepOutcome::Done, "clean");
				break;
			}
			default:
				Note(context, "teardown", title, StepOutcome::Skipped, "this step belongs in the Setup");
				break;
			}
		}

		// The precondition, after the Setup has made it true. Empty when it holds.
		std::string CheckPrecondition(RunContext& context)
		{
			const TestPrecondition& precondition = context.test.precondition;
			IntegrationBackend& backend = context.backend;
			if (precondition.simulationOn)
			{
				bool on = false;
				const BackendReply read = backend.ReadSimulation(on);
				if (read.ok && !on)
					return "simulation is off";
				Note(context, "precondition", "Simulation is on", read.ok ? StepOutcome::Done : StepOutcome::Skipped, read.detail);
			}
			if (!precondition.homedAxes.empty())
			{
				std::map<std::string, AxisReading> axes;
				const BackendReply read = backend.ReadAxes(axes);
				if (!read.ok)
					Note(context, "precondition", "Axes are homed", StepOutcome::Skipped, read.detail + ", so homing was not checked");
				else
				{
					for (const std::string& axis : precondition.homedAxes)
					{
						const auto found = axes.find(axis);
						if (found == axes.end())
							return "there is no axis " + axis;
						if (!found->second.homed)
							return "axis " + axis + " is not homed";
					}
					Note(context, "precondition", "Axes are homed", StepOutcome::Done);
				}
			}
			if (!precondition.config.empty() || !precondition.user.empty())
				Note(context, "precondition", "Config and user", StepOutcome::Skipped, "they cannot be read from APACE yet, so they were not checked");
			return {};
		}

		RowValues RowOfUnit(const TestSetSpec& set, const RunUnit& unit)
		{
			return ((unit.row >= 0) ? set.table.Row(static_cast<std::size_t>(unit.row)) : RowValues());
		}

		RunState StateOfEvaluation(const CaseEvaluation& evaluation)
		{
			if (evaluation.overall == CheckVerdict::Pass)
				return RunState::Passed;
			return ((evaluation.overall == CheckVerdict::Fail) ? RunState::Failed : RunState::Incomplete);
		}
	}

	const char* RunStateName(RunState state)
	{
		switch (state)
		{
		case RunState::Passed: return "passed";
		case RunState::Failed: return "failed";
		case RunState::Incomplete: return "incomplete";
		case RunState::NotRunPrecondition: return "not run: precondition";
		case RunState::NotRunUnavailable: return "not run: unavailable";
		case RunState::SetupFailed: return "setup failed";
		case RunState::LeftDirty: return "left APACE dirty";
		case RunState::Cancelled: break;
		}
		return "cancelled";
	}

	const char* StepOutcomeName(StepOutcome outcome)
	{
		switch (outcome)
		{
		case StepOutcome::Done: return "done";
		case StepOutcome::Skipped: return "skipped";
		case StepOutcome::Failed: break;
		}
		return "failed";
	}

	TestRunResult RunTestUnit(const TestSetSpec& set, const RunUnit& unit, IntegrationBackend& backend, const RunOptions& options)
	{
		TestRunResult result;
		result.unit = unit;
		result.backend = backend.Name();
		if (unit.test >= set.tests.size())
		{
			result.state = RunState::SetupFailed;
			result.detail = "the set has no such test";
			return result;
		}
		if (unit.row >= 0 && static_cast<std::size_t>(unit.row) >= set.table.rows.size())
		{
			result.testName = set.tests[unit.test].name;
			result.state = RunState::SetupFailed;
			result.detail = "the data table has no such row";
			return result;
		}
		// With a row, the test as it runs for that row: its bound columns become inputs and expected values.
		const TestCaseSpec test = (unit.row >= 0) ? ApplyRowToTest(set.tests[unit.test], set.table) : set.tests[unit.test];
		const RowValues row = RowOfUnit(set, unit);
		result.testName = test.name;
		if (unit.row >= 0)
			result.rowLabel = set.table.RowLabel(static_cast<std::size_t>(unit.row));
		RunContext context{ set, test, row, backend, {}, result };

		// A playbook as the target must be Verified, in the version that exists now. Checked before anything is touched.
		if (test.targetKind == TestTargetKind::Playbook)
		{
			result.playbook = test.target;
			result.playbookVersion = options.playbookVersion ? options.playbookVersion(test.target) : std::string();
			if (result.playbookVersion.empty())
			{
				result.state = RunState::NotRunPrecondition;
				result.detail = "the playbook " + test.target + " does not exist";
				return result;
			}
			const VerifiedStatus status = (options.verified != nullptr) ? options.verified->Status(test.target, result.playbookVersion) : VerifiedStatus();
			if (!status.verified)
			{
				result.state = RunState::NotRunPrecondition;
				result.detail = "the playbook " + test.target + " is not Verified" + (status.reason.empty() ? std::string() : " (" + status.reason + ")");
				return result;
			}
			if (!options.runPlaybook)
			{
				result.state = RunState::NotRunUnavailable;
				result.detail = "there is no playbook runner here";
				return result;
			}
		}

		// Setup, then the precondition, the inputs and the run; whatever happens, the Teardown follows.
		bool going = true;
		for (const PlanStep& step : set.setup)
			if (going && !RunSetupStep(context, step))
			{
				going = false;
				result.state = RunState::SetupFailed;
				result.detail = "setup step failed: " + (result.log.empty() ? std::string() : result.log.back().step + ": " + result.log.back().detail);
			}
		if (going)
		{
			const std::string problem = CheckPrecondition(context);
			if (!problem.empty())
			{
				going = false;
				result.state = RunState::NotRunPrecondition;
				result.detail = problem;
			}
		}
		if (going && test.target.empty())
		{
			going = false;
			result.state = RunState::NotRunPrecondition;
			result.detail = "the test names no process to run";
		}
		if (going)
			for (const TestInput& input : test.inputs)
			{
				const std::string value = ResolveRowText(input.value, row);
				const std::string name = input.module + "/" + input.name;
				if (RememberedState::Parameter* parameter = ParameterOf(context.memory, input))
					parameter->written = true;   // tried: the Teardown puts it back
				const BackendReply write = backend.WriteParam(input.module, input.name, value);
				if (write.unavailable)
					if (RememberedState::Parameter* parameter = ParameterOf(context.memory, input))
						parameter->written = false;   // nothing was sent: nothing to put back
				Note(context, "inputs", "Write " + name + " = " + value, write.ok ? StepOutcome::Done : (write.unavailable ? StepOutcome::Skipped : StepOutcome::Failed), write.detail);
				if (!write.ok)
				{
					going = false;
					result.state = write.unavailable ? RunState::NotRunUnavailable : RunState::SetupFailed;
					result.detail = write.unavailable ? write.detail + ", so the inputs cannot reach APACE" : "could not write " + name + ": " + write.detail;
					break;
				}
				std::string readBack;
				const BackendReply read = backend.ReadParam(input.module, input.name, readBack);
				if (read.ok && TrimTestText(readBack) != TrimTestText(value))
				{
					Note(context, "inputs", "Read back " + name, StepOutcome::Failed, "reads " + readBack + ", wrote " + value);
					going = false;
					result.state = RunState::SetupFailed;
					result.detail = name + " did not take the value: it reads " + readBack + ", " + value + " was written";
					break;
				}
				if (!read.ok)
					Note(context, "inputs", "Read back " + name, StepOutcome::Skipped, read.detail + ", so the value was not proved");
			}
		if (going)
		{
			const BackendReply run = (test.targetKind == TestTargetKind::Playbook)
				? options.runPlaybook(test.target, row, options.processTimeoutMilliseconds, result.observation)
				: backend.RunProcess(test.target, options.processTimeoutMilliseconds, options.cancel, result.observation);
			Note(context, "run", "Run " + test.target, run.ok ? StepOutcome::Done : StepOutcome::Failed, run.detail);
			result.evaluation = EvaluateCase(test, result.observation, row);
			result.state = StateOfEvaluation(result.evaluation);
			if (!run.ok)
			{
				result.state = RunState::Failed;
				result.detail = "the process could not be run: " + run.detail;
			}
			else if (options.cancel != nullptr && options.cancel->load(std::memory_order_acquire))
				result.state = RunState::Cancelled;
		}

		for (const PlanStep& step : set.teardown)
			RunTeardownStep(context, step);
		if (!result.dirtyItems.empty())
		{
			result.state = RunState::LeftDirty;
			result.detail = std::to_string(result.dirtyItems.size()) + " thing(s) left changed in APACE: " + result.dirtyItems.front();
		}
		return result;
	}

	SetRunResult RunTestSet(const TestSetSpec& set, IntegrationBackend& backend, const RunOptions& options, const SetRunResult* resumeFrom)
	{
		SetRunResult run;
		if (resumeFrom != nullptr)
		{
			run = *resumeFrom;
			run.blocked = false;
			run.blockedBecause.clear();
			run.cancelled = false;
		}
		else
		{
			run.shuffled = (options.shuffle || set.shuffle);
			run.seed = (options.seed != 0) ? options.seed : ((set.shuffleSeed != 0) ? set.shuffleSeed : 1u);
			run.order = BuildRunUnits(set);
			if (run.shuffled)
				run.order = ShuffleRunUnits(run.order, run.seed);
		}
		for (std::size_t position = run.nextPosition; position < run.order.size(); ++position)
		{
			if (options.cancel != nullptr && options.cancel->load(std::memory_order_acquire))
			{
				run.cancelled = true;
				break;
			}
			TestRunResult result = RunTestUnit(set, run.order[position], backend, options);
			run.nextPosition = (position + 1);
			if (options.onResult)
				options.onResult(result);
			const bool dirty = (result.state == RunState::LeftDirty);
			const std::string because = dirty ? (result.testName + " left APACE dirty: " + result.detail) : std::string();
			run.results.push_back(std::move(result));
			if (dirty)
			{
				run.blocked = true;
				run.blockedBecause = because;
				break;
			}
		}
		run.finished = (!run.blocked && !run.cancelled && run.nextPosition >= run.order.size());
		return run;
	}
}

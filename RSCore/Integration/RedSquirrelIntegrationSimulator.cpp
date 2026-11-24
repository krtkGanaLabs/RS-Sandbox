#include "RedSquirrelIntegrationSimulator.h"

#include <cstdlib>

namespace redsquirrel
{
	SimulatorBackend::SimulatorBackend()
	{
		MarkClean();
	}

	void SimulatorBackend::AddProcess(const SimulatedProcess& process)
	{
		processes[process.name] = process;
	}

	void SimulatorBackend::AddAxis(const std::string& name, double position, bool homed)
	{
		axes[name] = { position, homed, "Idle" };
	}

	void SimulatorBackend::DefineParam(const std::string& module, const std::string& name, const std::string& value)
	{
		params[Key(module, name)] = value;
		cleanParams[Key(module, name)] = value;
	}

	void SimulatorBackend::MarkClean()
	{
		cleanParams = params;
		cleanSimulation = simulation;
		cleanSelected = selected;
	}

	void SimulatorBackend::SetAvailable(BackendFeature feature, bool available)
	{
		if (available)
			unavailable.erase(feature);
		else
			unavailable.insert(feature);
	}

	void SimulatorBackend::LockParamAfterWrite(const std::string& module, const std::string& name)
	{
		lockedAfterWrite.insert(Key(module, name));
	}

	void SimulatorBackend::RefuseHoming(const std::string& axis)
	{
		homingRefused.insert(axis);
	}

	void SimulatorBackend::ForceParam(const std::string& module, const std::string& name, const std::string& value)
	{
		params[Key(module, name)] = value;
	}

	void SimulatorBackend::UnlockParams()
	{
		lockedAfterWrite.clear();
	}

	std::string SimulatorBackend::ParamValue(const std::string& module, const std::string& name) const
	{
		const auto found = params.find(Key(module, name));
		return ((found != params.end()) ? found->second : std::string());
	}

	BackendReply SimulatorBackend::ReadSimulation(bool& on)
	{
		if (!Available(BackendFeature::SimState))
			return BackendReply::NotAvailable(BackendFeature::SimState);
		calls.push_back("sim.state");
		on = simulation;
		return BackendReply::Done();
	}

	BackendReply SimulatorBackend::SetSimulation(bool on)
	{
		if (!on && !Available(BackendFeature::SimOff))
			return BackendReply::NotAvailable(BackendFeature::SimOff);
		calls.push_back(on ? "sim.on" : "sim.off");
		simulation = on;
		return BackendReply::Done();
	}

	BackendReply SimulatorBackend::ReadSelection(std::string& process)
	{
		calls.push_back("selection.get");
		process = selected;
		return BackendReply::Done();
	}

	BackendReply SimulatorBackend::SelectProcess(const std::string& process)
	{
		calls.push_back("selection.set " + process);
		selected = process;
		return BackendReply::Done();
	}

	BackendReply SimulatorBackend::ResetAll()
	{
		calls.push_back("process.resetall");
		active.clear();
		return BackendReply::Done();
	}

	BackendReply SimulatorBackend::HomeAxes(const std::vector<std::string>& axesToHome)
	{
		for (const std::string& axis : axesToHome)
		{
			calls.push_back("home " + axis);
			const auto found = axes.find(axis);
			if (found == axes.end())
				return BackendReply::Failed("no axis called " + axis);
			if (homingRefused.count(axis) != 0)
				return BackendReply::Failed("homing of " + axis + " was refused");
			found->second = { 0.0, true, "Idle" };
		}
		return BackendReply::Done();
	}

	BackendReply SimulatorBackend::ReadAxes(std::map<std::string, AxisReading>& readings)
	{
		if (!Available(BackendFeature::AxesState))
			return BackendReply::NotAvailable(BackendFeature::AxesState);
		calls.push_back("axes.state");
		readings = axes;
		return BackendReply::Done();
	}

	BackendReply SimulatorBackend::ReadParam(const std::string& module, const std::string& name, std::string& value)
	{
		if (!Available(BackendFeature::ParamGet))
			return BackendReply::NotAvailable(BackendFeature::ParamGet);
		calls.push_back("param.get " + module + " " + name);
		const auto found = params.find(Key(module, name));
		if (found == params.end())
			return BackendReply::Failed("no parameter " + module + "/" + name);
		value = found->second;
		return BackendReply::Done();
	}

	BackendReply SimulatorBackend::WriteParam(const std::string& module, const std::string& name, const std::string& value)
	{
		if (!Available(BackendFeature::ParamSet))
			return BackendReply::NotAvailable(BackendFeature::ParamSet);
		calls.push_back("param.set " + module + " " + name + " " + value);
		const std::string key = Key(module, name);
		const auto found = params.find(key);
		if (found == params.end())
			return BackendReply::Failed("no parameter " + module + "/" + name);
		if (lockedAfterWrite.count(key) != 0 && writtenOnce.count(key) != 0)
			return BackendReply::Failed(module + "/" + name + " is locked");
		writtenOnce.insert(key);
		found->second = value;
		return BackendReply::Done();
	}

	BackendReply SimulatorBackend::ReadDirty(std::vector<std::string>& items)
	{
		if (!Available(BackendFeature::AppDirty))
			return BackendReply::NotAvailable(BackendFeature::AppDirty);
		calls.push_back("app.dirty");
		items.clear();
		for (const auto& [key, value] : params)
		{
			const auto clean = cleanParams.find(key);
			if (clean == cleanParams.end() || clean->second != value)
				items.push_back("parameter " + key + " changed");
		}
		if (simulation != cleanSimulation)
			items.push_back(simulation ? "simulation was switched on" : "simulation was switched off");
		if (selected != cleanSelected)
			items.push_back("another process is selected");
		for (const std::string& process : active)
			items.push_back("process " + process + " still has an active execution");
		return BackendReply::Done();
	}

	BackendReply SimulatorBackend::RunProcess(const std::string& process, int timeoutMilliseconds, const std::atomic<bool>* cancel, TestObservation& observation)
	{
		calls.push_back("process.run " + process);
		const auto found = processes.find(process);
		if (found == processes.end())
			return BackendReply::Failed("no process called " + process);
		if (!simulation)
			return BackendReply::Failed("simulation is off: the simulator never runs outside simulation");
		observation.ran = true;
		observation.endState = "Done";
		active.insert(process);
		int elapsed = 0;
		for (const SimulatedStep& step : found->second.steps)
		{
			if (cancel != nullptr && cancel->load(std::memory_order_acquire))
			{
				observation.endState = "Error";
				observation.endDetail = "cancelled";
				break;
			}
			const std::string path = process + "/" + step.name;
			elapsed += step.milliseconds;
			if (timeoutMilliseconds > 0 && elapsed > timeoutMilliseconds)
			{
				observation.endState = "Error";
				observation.endDetail = "timeout after " + std::to_string(timeoutMilliseconds) + " ms";
				observation.log.push_back({ "ERROR", observation.endDetail });
				break;
			}
			std::string problem = step.failText;
			if (problem.empty() && !step.axis.empty())
			{
				const auto axis = axes.find(step.axis);
				double target = step.target;
				if (axis == axes.end())
					problem = "no axis called " + step.axis;
				else if (!axis->second.homed)
					problem = "axis " + step.axis + " is not homed";
				else if (!step.targetParam.empty())
				{
					const auto parameter = params.find(step.targetParam);
					char* end = nullptr;
					if (parameter == params.end())
						problem = "no parameter " + step.targetParam;
					else
					{
						target = std::strtod(parameter->second.c_str(), &end);
						if (end == parameter->second.c_str())
							problem = "parameter " + step.targetParam + " is not a number";
					}
				}
				if (problem.empty() && step.hasLimits && (target < step.minimum || target > step.maximum))
					problem = "target " + FormatNumber(target) + " is outside the limits " + FormatNumber(step.minimum) + " to " + FormatNumber(step.maximum);
				if (problem.empty())
					axis->second.position = target;
			}
			if (!problem.empty())
			{
				observation.endState = "Error";
				observation.endDetail = problem;
				observation.log.push_back({ "ERROR", problem });
				observation.nodePath.push_back({ path, step.milliseconds });
				observation.stepMilliseconds[step.name] = step.milliseconds;
				break;
			}
			for (const auto& [field, value] : step.data)
				data[field] = value;
			for (const ObservedLogLine& line : step.log)
				observation.log.push_back(line);
			observation.nodePath.push_back({ path, step.milliseconds });
			observation.stepMilliseconds[step.name] = step.milliseconds;
			for (const auto& [axisName, reading] : axes)
				observation.axesAtStep[step.name][axisName] = reading;
		}
		observation.totalMilliseconds = elapsed;
		observation.axesAtEnd = axes;
		observation.data = data;
		if (!Available(BackendFeature::AxesState))
		{
			observation.axesAtEnd.clear();
			observation.axesAtStep.clear();
			observation.unavailable.insert("axes.state");
		}
		if (!Available(BackendFeature::DataGet))
		{
			observation.data.clear();
			observation.unavailable.insert("data.get");
		}
		if (!Available(BackendFeature::ProcessTrace))
		{
			observation.nodePath.clear();
			observation.axesAtStep.clear();
			observation.stepMilliseconds.clear();
			observation.unavailable.insert("process.trace");
		}
		if (!Available(BackendFeature::LogTail))
		{
			observation.log.clear();
			observation.unavailable.insert("log.tail");
		}
		return BackendReply::Done();
	}
}

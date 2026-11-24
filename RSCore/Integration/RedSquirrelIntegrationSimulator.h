#pragma once

#include <set>
#include <string>
#include <utility>
#include <vector>

#include "RedSquirrelIntegrationBackend.h"

namespace redsquirrel
{
	// RedSquirrel's own simulator as a backend: a small machine in memory (axes, parameters, data objects, processes made of
	// steps). It never touches a machine and needs no APACE, so the whole test flow runs in unit tests and in CI. It keeps the
	// same state the real thing has to give back: parameters, the simulation switch, the selection and the processes' active
	// executions. What differs from the clean state is what ReadDirty reports.

	// One step of a simulated process: it moves an axis, sets data and writes log lines, or fails.
	struct SimulatedStep
	{
		std::string name;
		std::string axis;                 // empty: no motion
		std::string targetParam;          // "Module/Name": the axis goes to this parameter's value; empty: target
		bool hasLimits = false;           // the target must lie between minimum and maximum, else the step ends in an error
		double minimum = 0.0;
		double maximum = 0.0;
		double target = 0.0;
		int milliseconds = 10;
		std::vector<std::pair<std::string, std::string>> data;   // "object.field" -> value, set when the step ends
		std::vector<ObservedLogLine> log;
		std::string failText;             // not empty: the step ends in an error and the process stops
	};

	struct SimulatedProcess
	{
		std::string name;
		std::vector<SimulatedStep> steps;
	};

	class SimulatorBackend : public IntegrationBackend
	{
	public:
		SimulatorBackend();

		// ---- Setting the machine up (the clean state is taken by MarkClean, which the constructor calls)
		void AddProcess(const SimulatedProcess& process);
		void AddAxis(const std::string& name, double position = 0.0, bool homed = false);
		void DefineParam(const std::string& module, const std::string& name, const std::string& value);
		void MarkClean();

		// ---- Knobs for tests: what can go wrong
		void SetAvailable(BackendFeature feature, bool available);
		// The first write of this parameter is accepted, later ones are refused: its restore fails and APACE stays dirty.
		void LockParamAfterWrite(const std::string& module, const std::string& name);
		void RefuseHoming(const std::string& axis);
		// What a person does by hand to clean up: sets a parameter whatever its lock says, and lifts all locks.
		void ForceParam(const std::string& module, const std::string& name, const std::string& value);
		void UnlockParams();

		// ---- What a test can look at
		bool SimulationOn() const { return simulation; }
		const std::string& Selected() const { return selected; }
		std::string ParamValue(const std::string& module, const std::string& name) const;
		// Every call the engine made, in order: "sim.on", "param.set Motion Speed 50", "process.run MoveX", ...
		const std::vector<std::string>& Calls() const { return calls; }
		const std::map<std::string, AxisReading>& Axes() const { return axes; }

		// ---- IntegrationBackend
		std::string Name() const override { return "RedSquirrel simulator"; }
		bool Available(BackendFeature feature) const override { return (unavailable.count(feature) == 0); }
		BackendReply ReadSimulation(bool& on) override;
		BackendReply SetSimulation(bool on) override;
		BackendReply ReadSelection(std::string& process) override;
		BackendReply SelectProcess(const std::string& process) override;
		BackendReply ResetAll() override;
		BackendReply HomeAxes(const std::vector<std::string>& axesToHome) override;
		BackendReply ReadAxes(std::map<std::string, AxisReading>& readings) override;
		BackendReply ReadParam(const std::string& module, const std::string& name, std::string& value) override;
		BackendReply WriteParam(const std::string& module, const std::string& name, const std::string& value) override;
		BackendReply ReadDirty(std::vector<std::string>& items) override;
		BackendReply RunProcess(const std::string& process, int timeoutMilliseconds, const std::atomic<bool>* cancel, TestObservation& observation) override;

	private:
		static std::string Key(const std::string& module, const std::string& name) { return (module + "/" + name); }

		std::map<std::string, SimulatedProcess> processes;
		std::map<std::string, AxisReading> axes;
		std::map<std::string, std::string> params;
		std::map<std::string, std::string> data;
		std::set<std::string> active;          // processes with an execution that a reset has not cleared
		std::set<BackendFeature> unavailable;
		std::set<std::string> lockedAfterWrite;
		std::set<std::string> writtenOnce;
		std::set<std::string> homingRefused;
		bool simulation = true;
		std::string selected;
		std::vector<std::string> calls;

		std::map<std::string, std::string> cleanParams;
		bool cleanSimulation = true;
		std::string cleanSelected;
	};
}

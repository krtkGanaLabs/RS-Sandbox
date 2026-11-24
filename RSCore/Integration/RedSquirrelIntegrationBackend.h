#pragma once

#include <atomic>
#include <map>
#include <string>
#include <vector>

#include "RedSquirrelIntegrationModel.h"

namespace redsquirrel
{
	// What the test runner needs from a machine to run in, simulation only. Two backends exist: RedSquirrel's own simulator
	// (RedSquirrelIntegrationSimulator.h) and the APACE link (Apace/RedSquirrelApaceIntegrationBackend.h). Every call
	// blocks: run a test set in a task (TaskHub), never on the UI thread.

	// The APACE-side messages the engine would like to use. A backend says which of them it has (one capability check:
	// IntegrationBackend::Available), and the engine skips a step, with the reason, when one is missing.
	enum class BackendFeature { SimState, SimOff, AppDirty, ParamGet, ParamSet, AxesState, DataGet, ProcessTrace, LogTail };
	const char* BackendFeatureMessage(BackendFeature feature);   // "sim.state", "sim.off", "app.dirty", "param.get", "param.set", "axes.state", "data.get", "process.trace", "log.tail"
	const std::vector<BackendFeature>& AllBackendFeatures();
	// "param.set is not available yet"
	std::string NotAvailableText(BackendFeature feature);

	struct BackendReply
	{
		bool ok = false;
		bool unavailable = false;   // the message does not exist yet in this backend; nothing was sent
		std::string detail;

		static BackendReply Done(const std::string& detail = {}) { BackendReply reply; reply.ok = true; reply.detail = detail; return reply; }
		static BackendReply Failed(const std::string& detail) { BackendReply reply; reply.detail = detail; return reply; }
		static BackendReply NotAvailable(BackendFeature feature) { BackendReply reply; reply.unavailable = true; reply.detail = NotAvailableText(feature); return reply; }
	};

	class IntegrationBackend
	{
	public:
		virtual ~IntegrationBackend() = default;
		virtual std::string Name() const = 0;
		virtual bool Available(BackendFeature feature) const = 0;

		virtual BackendReply ReadSimulation(bool& on) = 0;                    // sim.state
		virtual BackendReply SetSimulation(bool on) = 0;                      // sim.on, or sim.off
		virtual BackendReply ReadSelection(std::string& process) = 0;         // the process the APACE page watches
		virtual BackendReply SelectProcess(const std::string& process) = 0;
		virtual BackendReply ResetAll() = 0;                                  // process.resetall
		virtual BackendReply HomeAxes(const std::vector<std::string>& axes) = 0;
		virtual BackendReply ReadAxes(std::map<std::string, AxisReading>& axes) = 0;   // axes.state
		virtual BackendReply ReadParam(const std::string& module, const std::string& name, std::string& value) = 0;   // param.get
		virtual BackendReply WriteParam(const std::string& module, const std::string& name, const std::string& value) = 0;   // param.set
		virtual BackendReply ReadDirty(std::vector<std::string>& items) = 0;  // app.dirty: what is unsaved or left changed
		// Runs the process to its end (or the timeout) and fills what it can of the observation; what it cannot read is
		// put in observation.unavailable. ok is false when the run could not be started.
		virtual BackendReply RunProcess(const std::string& process, int timeoutMilliseconds, const std::atomic<bool>* cancel, TestObservation& observation) = 0;
	};
}

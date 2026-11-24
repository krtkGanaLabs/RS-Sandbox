#pragma once

#include <chrono>
#include <functional>
#include <set>
#include <string>

#include "RedSquirrelApaceLinkClient.h"
#include "RedSquirrelIntegrationBackend.h"

namespace redsquirrel
{
	// Which of the APACE-side messages the engine would like exist in the APACE the link talks to. This is the one place that
	// says so: today none of the new ones do (they are made on the APACE side by the owner), so every step that needs one is
	// skipped with its name. When a message is built on the APACE side, Enable() it here (or in the link service's setup) and
	// write its parsing in the marked place of ApaceIntegrationBackend; nothing else changes.
	class ApaceMessageCapabilities
	{
	public:
		bool Has(BackendFeature feature) const { return (enabled.count(feature) != 0); }
		void Enable(BackendFeature feature) { enabled.insert(feature); }
		void Disable(BackendFeature feature) { enabled.erase(feature); }
		// The messages that exist today and are not in the list: app.state, process.list/state/run/pause/resetall, axes.list, sim.on.
		static std::vector<BackendFeature> NotAvailableYet() { return AllBackendFeatures(); }

	private:
		std::set<BackendFeature> enabled;
	};

	// The APACE link as an integration backend, simulation only. It sends nothing the link's verb table does not allow, and
	// it never switches simulation off. Every call blocks (the link's own rule): use it from a task.
	class ApaceIntegrationBackend : public IntegrationBackend
	{
	public:
		struct Options
		{
			// The APACE process that homes an axis; "Home" + axis when empty. A guess until the APACE side names them.
			std::function<std::string(const std::string& axis)> homingProcessFor;
			std::chrono::milliseconds pollInterval{ 200 };   // between two reads while a process runs
		};

		explicit ApaceIntegrationBackend(ApaceLinkClient& linkClient);
		ApaceIntegrationBackend(ApaceLinkClient& linkClient, const Options& optionsToUse);

		ApaceMessageCapabilities& Capabilities() { return capabilities; }
		const ApaceMessageCapabilities& Capabilities() const { return capabilities; }

		std::string Name() const override { return "APACE (simulation)"; }
		bool Available(BackendFeature feature) const override { return capabilities.Has(feature); }
		BackendReply ReadSimulation(bool& on) override;
		BackendReply SetSimulation(bool on) override;
		BackendReply ReadSelection(std::string& process) override;
		BackendReply SelectProcess(const std::string& process) override;
		BackendReply ResetAll() override;
		BackendReply HomeAxes(const std::vector<std::string>& axes) override;
		BackendReply ReadAxes(std::map<std::string, AxisReading>& axes) override;
		BackendReply ReadParam(const std::string& module, const std::string& name, std::string& value) override;
		BackendReply WriteParam(const std::string& module, const std::string& name, const std::string& value) override;
		BackendReply ReadDirty(std::vector<std::string>& items) override;
		BackendReply RunProcess(const std::string& process, int timeoutMilliseconds, const std::atomic<bool>* cancel, TestObservation& observation) override;

	private:
		// Starts the process through the link's own checked chain and waits until it is over.
		BackendReply RunToEnd(const std::string& process, int timeoutMilliseconds, const std::atomic<bool>* cancel, TestObservation* observation);
		static BackendReply NotWired(BackendFeature feature);

		ApaceLinkClient& client;
		Options options;
		ApaceMessageCapabilities capabilities;
	};
}

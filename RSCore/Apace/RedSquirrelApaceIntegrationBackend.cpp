#include "RedSquirrelApaceIntegrationBackend.h"

#include <algorithm>
#include <thread>

#include "RedSquirrelApaceRun.h"

namespace redsquirrel
{
	namespace
	{
		const ApaceProcessRow* RowNamed(const ApaceLinkSnapshot& snapshot, const std::string& name)
		{
			for (const ApaceProcessRow& row : snapshot.processes)
				if (row.name == name)
					return &row;
			return nullptr;
		}

		bool NothingActive(const ApaceLinkSnapshot& snapshot)
		{
			return (snapshot.stillActive.empty() && std::none_of(snapshot.processes.begin(), snapshot.processes.end(), [](const ApaceProcessRow& row) { return row.active; }));
		}

		// The word of the outcome for a log line.
		std::string Describe(const ApaceCommandRecord& record)
		{
			return (std::string(ApaceCommandOutcomeName(record.outcome)) + (record.detail.empty() ? std::string() : (": " + record.detail)));
		}
	}

	ApaceIntegrationBackend::ApaceIntegrationBackend(ApaceLinkClient& linkClient) : ApaceIntegrationBackend(linkClient, Options())
	{
	}

	ApaceIntegrationBackend::ApaceIntegrationBackend(ApaceLinkClient& linkClient, const Options& optionsToUse) : client(linkClient), options(optionsToUse)
	{
		if (!options.homingProcessFor)
			options.homingProcessFor = [](const std::string& axis) { return ("Home" + axis); };
	}

	BackendReply ApaceIntegrationBackend::NotWired(BackendFeature feature)
	{
		return BackendReply::Failed(std::string(BackendFeatureMessage(feature)) + " is switched on, but its reply is not parsed yet (ApaceIntegrationBackend)");
	}

	BackendReply ApaceIntegrationBackend::ReadSimulation(bool& on)
	{
		(void)on;
		if (!Available(BackendFeature::SimState))
			return BackendReply::NotAvailable(BackendFeature::SimState);
		return NotWired(BackendFeature::SimState);   // WIRE: send "sim.state", set on from the reply
	}

	BackendReply ApaceIntegrationBackend::SetSimulation(bool on)
	{
		if (!on)
		{
			// The link never switches simulation off; with sim.off built on the APACE side it may, here.
			if (!Available(BackendFeature::SimOff))
				return BackendReply::NotAvailable(BackendFeature::SimOff);
			return NotWired(BackendFeature::SimOff);   // WIRE: Send("sim.off", confirmed by !app.simulation)
		}
		const std::shared_ptr<const ApaceLinkSnapshot> snapshot = client.Poll();
		if (!snapshot->reachable)
			return BackendReply::Failed("APACE does not answer: " + snapshot->problem);
		if (snapshot->app.known && snapshot->app.simulation)
			return BackendReply::Done("already on");   // sim.on again would invalidate the homing
		const ApaceCommandRecord record = client.Send("sim.on", [](const ApaceLinkSnapshot& after) { return after.app.simulation; });
		if (record.outcome != ApaceCommandOutcome::Confirmed)
			return BackendReply::Failed("simulation could not be switched on (" + Describe(record) + ")");
		return BackendReply::Done("switched on; homing is invalidated");
	}

	BackendReply ApaceIntegrationBackend::ReadSelection(std::string& process)
	{
		process = client.Snapshot()->watched.name;
		return BackendReply::Done();
	}

	BackendReply ApaceIntegrationBackend::SelectProcess(const std::string& process)
	{
		client.Watch(process);   // the selection is which process the link reads in detail; APACE's own is not touched
		return BackendReply::Done();
	}

	BackendReply ApaceIntegrationBackend::ResetAll()
	{
		const ApaceCommandRecord record = client.Send("process.resetall", [](const ApaceLinkSnapshot& after) { return NothingActive(after); });
		if (record.outcome != ApaceCommandOutcome::Confirmed)
			return BackendReply::Failed("process.resetall: " + Describe(record));
		return BackendReply::Done();
	}

	BackendReply ApaceIntegrationBackend::HomeAxes(const std::vector<std::string>& axes)
	{
		for (const std::string& axis : axes)
		{
			const std::string process = options.homingProcessFor(axis);
			const BackendReply homed = RunToEnd(process, 600000, nullptr, nullptr);
			if (!homed.ok)
				return BackendReply::Failed("homing " + axis + " (" + process + "): " + homed.detail);
		}
		return BackendReply::Done();
	}

	BackendReply ApaceIntegrationBackend::ReadAxes(std::map<std::string, AxisReading>& axes)
	{
		(void)axes;
		if (!Available(BackendFeature::AxesState))
			return BackendReply::NotAvailable(BackendFeature::AxesState);
		return NotWired(BackendFeature::AxesState);   // WIRE: send "axes.state", fill position, homed and state per axis
	}

	BackendReply ApaceIntegrationBackend::ReadParam(const std::string& module, const std::string& name, std::string& value)
	{
		(void)module;
		(void)name;
		(void)value;
		if (!Available(BackendFeature::ParamGet))
			return BackendReply::NotAvailable(BackendFeature::ParamGet);
		return NotWired(BackendFeature::ParamGet);   // WIRE: "param.get <module> <name>"
	}

	BackendReply ApaceIntegrationBackend::WriteParam(const std::string& module, const std::string& name, const std::string& value)
	{
		(void)module;
		(void)name;
		(void)value;
		if (!Available(BackendFeature::ParamSet))
			return BackendReply::NotAvailable(BackendFeature::ParamSet);
		return NotWired(BackendFeature::ParamSet);   // WIRE: "param.set <module> <name> <value>"; it answers the old value
	}

	BackendReply ApaceIntegrationBackend::ReadDirty(std::vector<std::string>& items)
	{
		(void)items;
		if (!Available(BackendFeature::AppDirty))
			return BackendReply::NotAvailable(BackendFeature::AppDirty);
		return NotWired(BackendFeature::AppDirty);   // WIRE: "app.dirty", one item per line
	}

	BackendReply ApaceIntegrationBackend::RunToEnd(const std::string& process, int timeoutMilliseconds, const std::atomic<bool>* cancel, TestObservation* observation)
	{
		const auto started = std::chrono::steady_clock::now();
		const ApaceRunReport report = RunApaceProcess(client, process);
		if (!report.started)
			return BackendReply::Failed(report.failure);
		const std::chrono::milliseconds limit(timeoutMilliseconds > 0 ? timeoutMilliseconds : 600000);
		std::string endState;
		std::string endDetail;
		while (true)
		{
			const std::shared_ptr<const ApaceLinkSnapshot> snapshot = client.Poll();
			if (!snapshot->reachable)
				return BackendReply::Failed("APACE stopped answering: " + snapshot->problem);
			const ApaceProcessRow* row = RowNamed(*snapshot, report.process);
			if (row != nullptr && ApaceStateIsOver(row->state))
			{
				endState = ApaceStateLabel(row->state);
				for (const ApaceNodeRow& node : snapshot->watched.nodes)
					if (!node.error.empty() && endDetail.empty())
						endDetail = node.path + ": " + node.error;
				break;
			}
			const bool cancelled = (cancel != nullptr && cancel->load(std::memory_order_acquire));
			if (cancelled || std::chrono::steady_clock::now() - started > limit)
			{
				client.Send("process.pause " + report.process);
				endState = "Error";
				endDetail = cancelled ? "cancelled" : ("timeout after " + std::to_string(timeoutMilliseconds) + " ms");
				break;
			}
			if (options.pollInterval.count() > 0)
				std::this_thread::sleep_for(options.pollInterval);
		}
		const int elapsed = static_cast<int>(std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - started).count());
		if (observation != nullptr)
		{
			observation->ran = true;
			observation->endState = endState;
			observation->endDetail = endDetail;
			observation->totalMilliseconds = elapsed;
			// What APACE cannot answer yet: the expectations that need it are skipped, with the message's name.
			for (const BackendFeature feature : { BackendFeature::AxesState, BackendFeature::DataGet, BackendFeature::ProcessTrace, BackendFeature::LogTail })
				observation->unavailable.insert(BackendFeatureMessage(feature));
		}
		if (endState != "Done")
			return BackendReply::Failed(process + " ended " + endState + (endDetail.empty() ? std::string() : (": " + endDetail)));
		return BackendReply::Done();
	}

	BackendReply ApaceIntegrationBackend::RunProcess(const std::string& process, int timeoutMilliseconds, const std::atomic<bool>* cancel, TestObservation& observation)
	{
		const BackendReply reply = RunToEnd(process, timeoutMilliseconds, cancel, &observation);
		// A process that ran and ended in an error is a finding for its expectations, not a failure to run.
		if (observation.ran)
			return BackendReply::Done(reply.detail);
		return reply;
	}
}

#include "RedSquirrelApaceLinkClient.h"

#include <algorithm>
#include <thread>

#include "RedSquirrelLog.h"

namespace redsquirrel
{
	namespace
	{
		double SecondsNow()
		{
			return std::chrono::duration<double>(std::chrono::system_clock::now().time_since_epoch()).count();
		}
	}

	const char* ApaceCommandOutcomeName(ApaceCommandOutcome outcome)
	{
		switch (outcome)
		{
		case ApaceCommandOutcome::Requested: return "requested";
		case ApaceCommandOutcome::Confirmed: return "confirmed";
		case ApaceCommandOutcome::Refused: return "refused";
		case ApaceCommandOutcome::Unknown: break;
		}
		return "unknown";
	}

	const VerbTable& ApaceLinkVerbTable()
	{
		static const VerbTable table = []
		{
			VerbTable verbs;
			for (const char* verb : { "ping", "help", "app.state", "process.list", "process.state", "axes.list" })
				verbs.verbs[verb] = "read";
			for (const char* verb : { "sim.on", "process.run", "process.continue", "process.step", "process.reset", "process.resetall" })
				verbs.verbs[verb] = "simulation";
			verbs.verbs["process.pause"] = "stop";
			verbs.verbs["quit"] = "config";
			verbs.axisCommands = { { "Stop", "stop" }, { "Abort", "stop" }, { "Atop", "stop" }, { "PwrOn", "simulation" } };
			return verbs;
		}();
		return table;
	}

	std::string ApaceWireLine(const std::string& line)
	{
		const std::string verb = ApaceLinkVerbTable().axisVerb + " ";
		if (line.rfind(verb, 0) != 0)
			return line;
		const std::size_t command = line.find(' ', verb.size());   // after the axis name
		if (command == std::string::npos)
			return line;
		const std::size_t end = line.find(' ', command + 1);
		const std::string word = line.substr(command + 1, end == std::string::npos ? std::string::npos : end - command - 1);
		if (word != "Abort" && word != "Atop")
			return line;
		return (line.substr(0, command + 1) + std::string(kApaceAbortOnWire) + (end == std::string::npos ? std::string() : line.substr(end)));
	}

	std::string ApaceLinkRefusal(const std::string& line, const ApaceAppState& app)
	{
		const std::string problem = CheckApaceLine(line);
		if (!problem.empty())
			return problem;
		const std::string verbClass = ApaceLinkVerbTable().ClassOf(line);
		if (verbClass == "read" || verbClass == "stop")
			return {};
		if (verbClass != "simulation" && verbClass != "config")
			return "the link does not send this command";
		if (!app.known)
			return "APACE's state is not known, so simulation cannot be confirmed";
		// With global simulation off APACE counts every resource as on hardware, so sim.on is judged first.
		if (line == "sim.on")
			return (app.executionActive ? "a process is running" : "");
		if (!app.simulation)
			return "global simulation is off";
		if (app.resourcesOnHardware > 0)
			return std::to_string(app.resourcesOnHardware) + " resource(s) on hardware" + (app.hardware.empty() ? "" : " (" + app.hardware + ")");
		return {};
	}

	ApaceLinkClient::ApaceLinkClient(std::unique_ptr<ApaceTransport> transportToUse) : ApaceLinkClient(std::move(transportToUse), Timing())
	{
	}

	ApaceLinkClient::ApaceLinkClient(std::unique_ptr<ApaceTransport> transportToUse, const Timing& timingToUse)
		: transport(std::move(transportToUse)), timing(timingToUse), published(std::make_shared<const ApaceLinkSnapshot>())
	{
	}

	std::shared_ptr<const ApaceLinkSnapshot> ApaceLinkClient::Snapshot() const
	{
		std::lock_guard<std::mutex> lock(state);
		return published;
	}

	void ApaceLinkClient::Watch(const std::string& process)
	{
		std::lock_guard<std::mutex> lock(state);
		watchedProcess = process;
	}

	bool ApaceLinkClient::Ping()
	{
		std::lock_guard<std::mutex> lock(connection);
		return transport->Exchange("ping", timing.reply).arrived;   // "pong" or "ok": any reply means alive
	}

	std::shared_ptr<const ApaceLinkSnapshot> ApaceLinkClient::Poll()
	{
		std::lock_guard<std::mutex> lock(connection);
		return PollLocked();
	}

	std::shared_ptr<const ApaceLinkSnapshot> ApaceLinkClient::PollLocked()
	{
		std::string watchedName;
		{
			std::lock_guard<std::mutex> lock(state);
			watchedName = watchedProcess;
		}
		auto snapshot = std::make_shared<ApaceLinkSnapshot>();
		const ApaceReply list = transport->Exchange("process.list", timing.reply);
		if (!list.arrived)
		{
			snapshot->problem = list.error;
		}
		else if (ApaceReplySaysStalled(list))
		{
			// APACE is there but its window is held: keep what was last known, so nothing on screen is cleared.
			const std::shared_ptr<const ApaceLinkSnapshot> last = Snapshot();
			*snapshot = *last;
			snapshot->reachable = true;
			snapshot->stalled = true;
			snapshot->problem = std::string(kApaceStalledText);
		}
		else
		{
			snapshot->reachable = true;
			std::vector<std::string> unexpected;
			ParseApaceProcessList(list.text, snapshot->processes, &unexpected, &snapshot->stillActive);
			NoteUnexpected("process.list", unexpected);
			const ApaceReply app = transport->Exchange("app.state", timing.reply);
			unexpected.clear();
			if (ApaceReplySaysStalled(app) || !app.arrived)
				snapshot->app = Snapshot()->app;   // stalled, or this one reply lost: the last known state stays (the chips must not blink to "unsupported")
			else if (KindOfApaceReply(app) == ApaceReplyKind::Ok)
				ParseApaceAppState(app.text, snapshot->app, &unexpected);
			NoteUnexpected("app.state", unexpected);
			if (!watchedName.empty() && CheckApaceLine(watchedName).empty())
			{
				const ApaceReply detail = transport->Exchange("process.state " + watchedName, timing.reply);
				unexpected.clear();
				if (ApaceReplySaysStalled(detail) || !detail.arrived)
					snapshot->watched = Snapshot()->watched;   // a lost reply keeps the rows of the last poll
				else if (KindOfApaceReply(detail) == ApaceReplyKind::Ok)
					ParseApaceProcessState(detail.text, snapshot->watched, &unexpected);
				NoteUnexpected("process.state", unexpected);
			}
		}
		std::lock_guard<std::mutex> lock(state);
		snapshot->log = log;
		snapshot->revision = ++revision;
		published = snapshot;
		return published;
	}

	void ApaceLinkClient::NoteUnexpected(const std::string& verb, const std::vector<std::string>& lines)
	{
		for (const std::string& line : lines)
		{
			const std::string entry = verb + ": " + line;
			{
				std::lock_guard<std::mutex> lock(state);
				if (unexpectedSeen.size() >= 200 || std::find(unexpectedSeen.begin(), unexpectedSeen.end(), entry) != unexpectedSeen.end())
					continue;   // each distinct line once: the state is polled several times a second
				unexpectedSeen.push_back(entry);
			}
			Log(LogLevel::Warning, "APACE link: unexpected line in the reply to " + entry);
		}
	}

	std::vector<std::string> ApaceLinkClient::UnexpectedLines() const
	{
		std::lock_guard<std::mutex> lock(state);
		return unexpectedSeen;
	}

	void ApaceLinkClient::Record(const ApaceCommandRecord& record)
	{
		std::lock_guard<std::mutex> lock(state);
		log.push_back(record);
		if (log.size() > kLogKept)
			log.erase(log.begin());
	}

	ApaceCommandRecord ApaceLinkClient::Send(const std::string& line, const Confirmed& confirmed)
	{
		std::lock_guard<std::mutex> lock(connection);
		ApaceCommandRecord record;
		record.sent = line;
		record.at = SecondsNow();

		// The checks run on a state read now, not on what a card last showed.
		const std::string verbClass = ApaceLinkVerbTable().ClassOf(line);
		const std::shared_ptr<const ApaceLinkSnapshot> before = (verbClass == "simulation" || verbClass == "config") ? PollLocked() : Snapshot();
		record.detail = ApaceLinkRefusal(line, before->app);
		if (!record.detail.empty())
		{
			record.outcome = ApaceCommandOutcome::Refused;
			Record(record);
			PollLocked();
			return record;
		}

		const ApaceReply reply = transport->Exchange(ApaceWireLine(line), timing.reply);
		const ApaceReplyKind kind = KindOfApaceReply(reply);
		if (reply.arrived && reply.text.rfind("ok", 0) != 0 && reply.text.rfind("err", 0) != 0 && reply.text.rfind("pong", 0) != 0)
			NoteUnexpected(line.substr(0, line.find(' ')), { reply.text.substr(0, reply.text.find('\n')) });   // neither ok nor err
		if (kind == ApaceReplyKind::Refused || kind == ApaceReplyKind::Unsupported)
		{
			record.outcome = ApaceCommandOutcome::Refused;
			record.detail = ApaceReplySaysStalled(reply) ? std::string(kApaceStalledText) : ApaceReplyReason(reply);
			Record(record);
			PollLocked();
			return record;
		}

		// "ok" means accepted, and no reply means nothing: the state decides.
		record.outcome = (kind == ApaceReplyKind::Ok) ? ApaceCommandOutcome::Requested : ApaceCommandOutcome::Unknown;
		record.detail = (kind == ApaceReplyKind::Ok) ? reply.text.substr(0, reply.text.find('\n')) : ApaceReplyReason(reply);
		if (!confirmed)
		{
			if (kind == ApaceReplyKind::Ok)
				record.outcome = ApaceCommandOutcome::Confirmed;
			Record(record);
			PollLocked();
			return record;
		}
		for (int read = 0; read < timing.confirmReads; ++read)
		{
			const std::shared_ptr<const ApaceLinkSnapshot> after = PollLocked();
			if (after->reachable && confirmed(*after))
			{
				record.outcome = ApaceCommandOutcome::Confirmed;
				break;
			}
			if (read + 1 < timing.confirmReads)
				std::this_thread::sleep_for(timing.betweenReads);
		}
		Record(record);
		PollLocked();
		return record;
	}

	void ApaceLinkClient::Close()
	{
		std::lock_guard<std::mutex> lock(connection);
		transport->Close();
	}
}

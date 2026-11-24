#pragma once

#include <chrono>
#include <atomic>
#include <functional>
#include <map>
#include <set>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

#include "RedSquirrelApaceReplies.h"
#include "RedSquirrelApaceTransport.h"
#include "RedSquirrelVerbTable.h"

namespace redsquirrel
{
	// How a command ended, as far as the link can tell. APACE's "ok" only means it was accepted, and a lost reply
	// says nothing, so every command is followed by reading the state again.
	enum class ApaceCommandOutcome
	{
		Requested,   // APACE accepted it; the state did not show it yet
		Confirmed,   // the state read afterwards shows it
		Refused,     // APACE or the link's own checks said no; detail says why
		Unknown,     // no reply and the state does not show it: it may or may not have run
	};
	const char* ApaceCommandOutcomeName(ApaceCommandOutcome outcome);   // "requested", "confirmed", "refused", "unknown"

	struct ApaceCommandRecord
	{
		std::string sent;
		ApaceCommandOutcome outcome = ApaceCommandOutcome::Unknown;
		std::string detail;       // the refusal, or APACE's reply text
		double at = 0.0;          // seconds since 1970
	};

	// What the link knows about APACE at one moment. Immutable once published: the UI only reads it.
	struct ApaceLinkSnapshot
	{
		bool reachable = false;
		std::string problem;                  // why not reachable
		bool stalled = false;                 // APACE answers but its window does not draw; the rest is what was last known
		std::vector<std::string> stillActive; // processes APACE says still have an active execution: a reset clears it
		ApaceAppState app;
		std::vector<ApaceProcessRow> processes;
		ApaceProcessDetail watched;           // the nodes of the process a card or the page shows
		std::vector<ApaceCommandRecord> log;  // the last commands, oldest first
		unsigned long long revision = 0;
		// What the APACE page adds, read only while the page shows. A part whose message this APACE does not have is
		// marked not supported and hidden by the page ("needs a newer APACE remote control"); it is no error.
		ApaceAppInfo info;                    // info.known false: app.info is not there
		bool infoSupported = true;
		std::vector<ApaceAxisRow> axes;
		std::vector<ApaceLogLine> apaceLog;   // the last lines of APACE's log, oldest first
		bool logSupported = true;
		std::map<std::string, std::vector<ApaceGraphProblem>> checks;   // per process checked so far; empty list: fine
		bool checkSupported = true;
		// Without process.check: what the older graph.problems says, as free-text lines for all graphs together.
		std::vector<std::string> graphLines;
		bool graphLinesKnown = false;
	};

	// The verbs the link sends and their classes, as a verb table: "read", "simulation", "stop", "config".
	// Anything else is "refuse".
	const VerbTable& ApaceLinkVerbTable();

	// The abort command of an axis. People read and type "Abort"; "Atop" is accepted as well. On the wire goes the word
	// APACE accepts: a review of APACE's command list found it spelled "Atop" there, with "Abort" rejected. That has NOT
	// been verified against a running APACE; if APACE expects "Abort", this one constant is the change.
	inline constexpr std::string_view kApaceAbortShown = "Abort";
	inline constexpr std::string_view kApaceAbortOnWire = "Atop";
	// The line as it is sent: "axes.cmd <axis> Abort" (or Atop) carries the wire word; every other line is unchanged.
	std::string ApaceWireLine(const std::string& line);

	// Why a line may not be sent in this state, empty when it may. Reads always; "stop" always; "simulation" and
	// "config" only when APACE reports global simulation on and no resource on hardware. "sim.on" itself needs only
	// that nothing runs: with simulation off APACE counts every resource as on hardware. The link never switches simulation off.
	std::string ApaceLinkRefusal(const std::string& line, const ApaceAppState& app);

	// The state client. Every call that talks to APACE blocks and takes the client's one connection in turn, so
	// call them from a task (TaskHub), never from the UI thread. Snapshot() is a cheap pointer copy from any thread.
	class ApaceLinkClient
	{
	public:
		using Confirmed = std::function<bool(const ApaceLinkSnapshot&)>;
		struct Timing
		{
			std::chrono::milliseconds reply{ 3000 };
			int confirmReads = 12;                             // how often the state is read again after a command
			std::chrono::milliseconds betweenReads{ 150 };
		};
		static constexpr std::size_t kLogKept = 100;

		explicit ApaceLinkClient(std::unique_ptr<ApaceTransport> transportToUse);
		ApaceLinkClient(std::unique_ptr<ApaceTransport> transportToUse, const Timing& timingToUse);

		std::shared_ptr<const ApaceLinkSnapshot> Snapshot() const;
		void Watch(const std::string& process);   // whose nodes Poll reads; "" for none
		// The APACE page is on screen: Poll also reads app.info, axes.list, the log's new lines and one graph check.
		void ShowPage(bool shown);
		void CheckProcesses(const std::vector<std::string>& names);   // whose graphs to check, one per Poll
		// One read message, sent as it is and answered as APACE answers. Anything that is not a read is not sent.
		ApaceReply Read(const std::string& line);
		// How many commands (everything that is not a read) went through Send so far, whoever asked: the link's task or
		// an integration run on the same connection.
		unsigned long long CommandsSent() const { return commandsSent.load(); }
		static constexpr std::size_t kApaceLogKept = 400;
		bool Ping();
		// Reads the state and publishes a new snapshot.
		std::shared_ptr<const ApaceLinkSnapshot> Poll();
		// Checks the line, sends it, reads the state again and judges by confirmed (may be empty: then "ok" confirms).
		ApaceCommandRecord Send(const std::string& line, const Confirmed& confirmed = {});
		void Close();
		// Every distinct reply line the parser had no use for, as "<verb>: <line>". Each is also written to the log once.
		std::vector<std::string> UnexpectedLines() const;

	private:
		void NoteUnexpected(const std::string& verb, const std::vector<std::string>& lines);
		std::vector<std::string> unexpectedSeen;   // under state
		std::shared_ptr<const ApaceLinkSnapshot> PollLocked();
		void Record(const ApaceCommandRecord& record);

		std::mutex connection;      // one exchange at a time
		mutable std::mutex state;   // the published snapshot, the watched name, the log
		std::unique_ptr<ApaceTransport> transport;
		Timing timing;
		std::string watchedProcess;
		std::vector<std::string> toCheck;      // under state
		std::atomic<bool> pageShown{ false };
		std::atomic<unsigned long long> commandsSent{ 0 };
		// Under connection: what the page's reads gave, carried from poll to poll.
		struct PageData
		{
			bool reachable = false;
			ApaceAppInfo info;
			bool infoSupported = true;
			int untilInfo = 0;
			std::vector<ApaceAxisRow> axes;
			int untilAxes = 0;
			std::vector<ApaceLogLine> apaceLog;
			unsigned long long lastLogId = 0;
			bool logSupported = true;
			std::map<std::string, std::vector<ApaceGraphProblem>> checks;
			bool checkSupported = true;
			std::set<std::string> checkAsked;   // asked, and APACE gave an error instead of a check
			int untilRecheck = 20;
			std::size_t recheckAt = 0;
			bool axisStateSupported = true;
			std::map<std::string, std::string> groups;   // process -> group, from process.groups
			bool groupsSupported = true;
			int untilGroups = 0;
			std::vector<std::string> graphLines;
			bool graphLinesKnown = false;
			int untilGraph = 0;
		};
		PageData page;
		void ReadPageLocked();
		std::vector<ApaceCommandRecord> log;
		std::shared_ptr<const ApaceLinkSnapshot> published;
		unsigned long long revision = 0;
	};
}

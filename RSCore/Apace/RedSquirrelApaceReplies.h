#pragma once

#include <map>
#include <string>
#include <string_view>
#include <vector>

#include "RedSquirrelApaceTransport.h"

namespace redsquirrel
{
	// What APACE's replies mean. All parsing of the link lives here, so a changed reply shape is one small fix.
	// Every parser tolerates missing fields, unknown keys and extra columns.
	enum class ApaceReplyKind
	{
		Ok,            // starts "ok" (or is "pong")
		Refused,       // starts "err": APACE said no ("err refused <reason>") or could not ("err <problem>")
		Unsupported,   // "err unknown ...": this APACE build does not have the verb
		Nothing,       // no reply arrived: nothing is known about what APACE did
	};
	ApaceReplyKind KindOfApaceReply(const ApaceReply& reply);
	// The reason of a refusal without "err refused " or "err ", or why nothing arrived.
	std::string ApaceReplyReason(const ApaceReply& reply);
	inline constexpr std::string_view kApaceUnsupportedText = "not supported by this APACE build";
	// APACE answers, but its window is not drawing (a dialog of the system or a debugger holds it): it says so instead of
	// doing what was asked. A known reply, not an unexpected one.
	bool ApaceReplySaysStalled(const ApaceReply& reply);
	inline constexpr std::string_view kApaceStalledText = "APACE isn't responding: a dialog may be open in APACE";

	struct ApaceAppState
	{
		bool known = false;              // false: app.state was not read (older APACE, or not reachable)
		bool loggedIn = false;
		std::string user;
		bool simulation = false;
		int resourcesSimulated = 0;
		int resourcesOnHardware = 0;
		std::string hardware;            // the names of what is not simulated, comma separated
		int axes = 0;                    // how many axes APACE lists
		std::vector<std::string> axisNames;
		std::string licence;             // "licensed", "demo" or "expired"
		bool licenceValid = false;       // licensed or demo
		bool executionActive = false;    // some process has an active execution
		std::vector<std::string> executing;   // the processes with an active execution
		std::vector<std::string> running;     // the processes with a running node
	};

	struct ApaceProcessRow
	{
		std::string name;
		std::string state;     // "State_Running"
		std::string flags;     // the text after exec=: "active,running", "active,paused", "paused", "-"
		bool active = false;   // exec holds "active": started and not over. "paused" alone may stay behind after Done
		bool paused = false;
		int errors = 0;
		bool open = false;
		std::string group;     // "Global", "Definition": from process.groups, empty when APACE does not have it
	};

	// app.info: what the APACE page shows in its header. known is false when this APACE does not have the message.
	struct ApaceAppInfo
	{
		bool known = false;
		std::string version;
		std::string user;
		std::string licence;
		std::string machine;   // Powerup, Init, InitWithAlarm, Idle, IdleWithAlarm, Setup, Ready, Executing, Stopping, Checking, Pausing, Paused, AlarmPaused, Abort
	};

	// One axis, from axes.state when APACE has it (power, position, homed, state), else from axes.list (type, sim or
	// hw, state, encoder and target position). A field the message does not carry stays empty.
	struct ApaceAxisRow
	{
		std::string name;
		std::string type;       // axes.list only
		std::string mode;       // "sim" or "hw"; axes.list only
		std::string target;     // the target position; axes.list only
		std::string position;   // as APACE writes it (axes.list: the encoder position)
		std::string homed;      // "yes", "no" or empty
		std::string state;
		std::string power;      // "on", "off" or empty
	};

	// process.check: one problem of a process graph.
	struct ApaceGraphProblem
	{
		std::string kind;   // "dead end", "dangling", "cycle", "other" (then node holds the whole problem text)
		std::string node;
	};

	// log.tail: one line of APACE's log.
	struct ApaceLogLine
	{
		unsigned long long id = 0;
		std::string time;    // as APACE writes it: "[2026:11:24 22:14:58.788]"
		std::string level;   // INFO, WARN, ERROR
		std::string text;
	};

	struct ApaceNodeRow
	{
		std::string path;
		std::string id;
		std::string name;
		std::string type;
		std::string state;
		bool breakpoint = false;
		std::string error;
	};

	struct ApaceProcessDetail
	{
		bool known = false;
		std::string name;
		std::string state;     // "State_Running", without the exec and err fields
		bool active = false;
		bool resettable = false;
		std::vector<ApaceNodeRow> nodes;
	};

	// unexpected: when given, every line of the reply the parser has no use for is added to it (an unknown key, a row
	// with too few columns, text between rows), so a difference between APACE's replies and these shapes shows in the log.
	bool ParseApaceAppState(std::string_view text, ApaceAppState& state, std::vector<std::string>* unexpected = nullptr);
	// stillActive: the processes APACE names in its note that an execution is still active (it blocks closing APACE and
	// editing graphs until a reset).
	bool ParseApaceProcessList(std::string_view text, std::vector<ApaceProcessRow>& rows, std::vector<std::string>* unexpected = nullptr,
		std::vector<std::string>* stillActive = nullptr);
	bool ParseApaceProcessState(std::string_view text, ApaceProcessDetail& detail, std::vector<std::string>* unexpected = nullptr);

	// The shapes of the page's messages (see docs/apace/RemoteControlMessages.md). Each returns false for a reply
	// that is not "ok ...".
	bool ParseApaceAppInfo(std::string_view text, ApaceAppInfo& info);
	bool ParseApaceAxisState(std::string_view text, std::vector<ApaceAxisRow>& rows);   // axes.state
	bool ParseApaceAxisList(std::string_view text, std::vector<ApaceAxisRow>& rows);    // axes.list, as APACE has it today
	// process.groups: one row per process, "<name>" TAB "<state text>" TAB "<open>" or empty TAB "group=Global|Definition".
	bool ParseApaceProcessGroups(std::string_view text, std::map<std::string, std::string>& groupOfProcess);
	// log.tail's first line "ok last=<newest id>": the id, 0 when it is not there. Ids restart at 1 when APACE restarts.
	unsigned long long ApaceLogLastId(std::string_view text);
	// The clock time of a log line for a narrow column: "22:14:58" of "[2026:11:24 22:14:58.788]"; anything else as it is.
	std::string ApaceLogClock(std::string_view time);
	// process.selected: "ok <name>", or "ok -" for none.
	bool ParseApaceSelected(std::string_view text, std::string& process);
	// A reason APACE gives for refusing (ApaceReplyReason), as words for a person. Known: "no active session",
	// "simulation-off", "running", "axis not at standstill: <axes>", "save failed: <module>". Any other reason as it is.
	std::string ApaceRefusalInWords(const std::string& reason);
	bool ApaceMachineHasAlarm(std::string_view machine);   // InitWithAlarm, IdleWithAlarm, AlarmPaused, Abort
	// graph.problems: free-text lines, one per problem; no line when the graphs are fine.
	bool ParseApaceGraphProblems(std::string_view text, std::vector<std::string>& lines);
	bool ParseApaceProcessCheck(std::string_view text, std::vector<ApaceGraphProblem>& problems);
	bool ParseApaceLogTail(std::string_view text, std::vector<ApaceLogLine>& lines);
	bool ParseApaceSimState(std::string_view text, bool& simulation);
	bool ParseApaceDirty(std::string_view text, std::vector<std::string>& modules);

	// "State_Running" -> "Running"; anything else as it is.
	std::string ApaceStateLabel(std::string_view state);
	bool ApaceProcessIsRunning(std::string_view state, bool active);   // execution active and not Done or Error
	bool ApaceStateIsOver(std::string_view state);       // Done or Error
}

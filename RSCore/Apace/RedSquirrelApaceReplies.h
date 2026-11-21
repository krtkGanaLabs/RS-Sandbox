#pragma once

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
		Refused,       // starts "err ": APACE said no, and why
		Unsupported,   // "err unknown verb": this APACE build does not have the verb
		Nothing,       // no reply arrived: nothing is known about what APACE did
	};
	ApaceReplyKind KindOfApaceReply(const ApaceReply& reply);
	// The reason of a refusal without "err ", or why nothing arrived.
	std::string ApaceReplyReason(const ApaceReply& reply);
	inline constexpr std::string_view kApaceUnsupportedText = "not supported by this APACE build";

	struct ApaceAppState
	{
		bool known = false;              // false: app.state was not read (older APACE, or not reachable)
		bool loggedIn = false;
		std::string user;
		bool simulation = false;
		int resourcesSimulated = 0;
		int resourcesOnHardware = 0;
		std::string hardware;            // the names of what is on hardware
		int axes = 0;
		bool licenceValid = false;
		bool executionActive = false;
		std::vector<std::string> running;
	};

	struct ApaceProcessRow
	{
		std::string name;
		std::string state;     // "State_Running"
		std::string flags;     // the text after exec=
		int errors = 0;
		bool open = false;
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
		std::string state;
		bool resettable = false;
		std::vector<ApaceNodeRow> nodes;
	};

	bool ParseApaceAppState(std::string_view text, ApaceAppState& state);
	bool ParseApaceProcessList(std::string_view text, std::vector<ApaceProcessRow>& rows);
	bool ParseApaceProcessState(std::string_view text, ApaceProcessDetail& detail);

	// "State_Running" -> "Running"; anything else as it is.
	std::string ApaceStateLabel(std::string_view state);
	bool ApaceStateIsRunning(std::string_view state);    // Running or Paused: started and not over
	bool ApaceStateIsOver(std::string_view state);       // Done or Error
}

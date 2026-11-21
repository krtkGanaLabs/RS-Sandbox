#pragma once

#include <functional>
#include <string>
#include <vector>

#include "RedSquirrelApaceLinkClient.h"
#include "RedSquirrelCommand.h"

namespace redsquirrel
{
	// "Run the process": the chain behind the chat card, the typed phrase and the APACE page's Run button.
	// It never continues past a step that failed, and it starts nothing unless APACE itself reports global
	// simulation on and no resource on hardware.
	struct ApaceRunStep
	{
		enum class State { Pending, Done, Failed };
		std::string title;
		State state = State::Pending;
		std::string detail;
	};

	struct ApaceRunReport
	{
		std::string asked;                  // the name as asked for
		std::string process;                // the name as APACE lists it, once found
		std::vector<ApaceRunStep> steps;    // all five from the start, so a card reserves its rows
		bool started = false;
		std::string failure;                // why it stopped, empty when started
		std::vector<std::string> choices;   // when the name fits several processes: ask which
	};

	struct ApaceRunHooks
	{
		// Starts APACE and waits until it answers; false with the reason. Empty: APACE is not started from here.
		std::function<bool(std::string& error)> launch;
		// Called after every step with the report so far, for a card that shows the steps live.
		std::function<void(const ApaceRunReport&)> progress;
	};

	// The process the name means: exact (case ignored), else the only one starting with it. Empty when none or
	// several fit; choices then holds the candidates (all processes when none fits).
	std::string ResolveApaceProcess(const std::string& asked, const std::vector<ApaceProcessRow>& processes, std::vector<std::string>& choices);

	// Blocks: run it in a task, never on the UI thread.
	ApaceRunReport RunApaceProcess(ApaceLinkClient& client, const std::string& asked, const ApaceRunHooks& hooks = {});

	Json ApaceRunReportToJson(const ApaceRunReport& report);

	// The registered action "apace.run process=<name>". Tier Approve: a person's click or typed phrase starts it;
	// a model or another tool has to ask. client and hooks must outlive the command.
	Command MakeApaceRunCommand(ApaceLinkClient& client, ApaceRunHooks hooks);
}

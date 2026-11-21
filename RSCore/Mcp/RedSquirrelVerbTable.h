#pragma once

#include <filesystem>
#include <map>
#include <set>
#include <string>
#include <string_view>

namespace redsquirrel
{
	// What a raw command for another program does, by its verb: the table APACE's remote-control guard and
	// RedSquirrel's client share (integration/apace/rsguard-verbs.json). A raw-command tool such as the
	// Netherlands server's apace_do carries any verb, so its tool name says nothing; the verb does.
	//
	// Classes: "read" (looks only), "view" (changes what is shown), "input" (mouse and keys, can press any
	// button), "edit" (changes a process), "config" (swaps configuration, quits), "file" (writes or reads a
	// path), "motion" (moves the machine), "stop" (Stop, Abort: always allowed), "ask" (a person at the
	// machine decides), "simulation" (allowed in simulation, else asked). A verb the table does not know
	// is "refuse".
	struct VerbTable
	{
		std::map<std::string, std::string> verbs;           // "ping" -> "read"; patterns with '*' ("graph.*")
		std::map<std::string, std::string> withArgument;    // the class when the verb has arguments ("sim.speed 2" -> view)
		std::map<std::string, std::string> axisCommands;    // "axes.cmd <axis> <command>": "Stop" -> stop
		std::map<std::string, std::map<std::string, std::string>> byArgument;   // "log.level" -> { "None" -> refuse }
		std::set<std::string> readOnly;                     // RS Guard's export: the verbs a client may send without asking
		std::string axisVerb = "axes.cmd";

		std::string ClassOf(std::string_view line) const;
		// A line an agent may send unasked: its class is "read" and, when the table lists them, its verb is read-only.
		bool IsReadOnly(std::string_view line) const;
	};

	// Reads both forms: "verbs": { "ping": "read" } and RS Guard's export (format rsguard-verbs/1), where each verb is
	// { "class": ..., "args": { "<first argument>" or "*": class } } and "readOnly" lists what may go unasked.
	VerbTable ReadVerbTable(const std::filesystem::path& file, std::string& error);
}

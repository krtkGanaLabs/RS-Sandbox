#pragma once

// GEAR Record, the part without a screen: one recording ("walk") is a folder with walk.jsonl (one event per line, never a
// line dropped), about.json and shots/. This file writes and reads walks and makes what a walk is for: a fault report,
// a walkthrough document and a draft click test (.rsui). The app records (RedSquirrelGearRecorder); rs, MCP and agents
// read walks through the gear_* commands.

#include <filesystem>
#include <fstream>
#include <functional>
#include <mutex>
#include <optional>
#include <string>
#include <vector>

#include "RedSquirrelChat.h"

namespace redsquirrel
{
	class CommandRegistry;

	// What happened: click, dblclick, rclick, key, type, scroll, place, command, task, log, mark, shot, start, stop.
	struct WalkEvent
	{
		long long ms = 0;           // since the walk started
		std::string kind;
		std::string place;          // the window or place it happened in
		std::string item;           // the label as shown ("Reviews"), ids without their ##
		std::string raw;            // the label with its ##id, for a script to find it again
		float x = 0.0f;             // the pointer, in window pixels
		float y = 0.0f;
		int step = 0;               // the person's steps (clicks, keys, typing) numbered from 1
		std::string text;           // a key's name, "12 characters", a command's arguments, a log line, a mark's note
		std::string outcome;        // a command's "ok" or error; a log line's level
		std::string shot;           // shots/007.png, relative to the walk folder
		std::vector<std::string> keywords;   // the command's area, the place, "error"
	};

	Json WalkEventToJson(const WalkEvent& event);
	WalkEvent WalkEventFromJson(const Json& item);

	// Appends events to walk.jsonl at once, from any thread. It never drops a line: when a line cannot be written, the
	// writer stops, says why (Problem) and takes no more, so a walk is complete or plainly cut off.
	class WalkWriter
	{
	public:
		// Makes <root>/<name>/ with shots/ and about.json (the fields given, plus started).
		WalkWriter(const std::filesystem::path& root, const std::string& name, const Json& about);
		bool Write(const WalkEvent& event);
		bool Ok() const;
		std::string Problem() const;
		const std::filesystem::path& Folder() const { return folder; }
		std::filesystem::path ShotPath(int number) const;   // shots/007.png

	private:
		std::filesystem::path folder;
		std::ofstream stream;
		std::string problem;
		mutable std::mutex mutex;
	};

	struct WalkSummary
	{
		std::string name;
		std::filesystem::path folder;
		std::string started;     // from about.json
		long long durationMs = 0;
		int steps = 0;
		int shots = 0;
		int errors = 0;          // log events at error level, failed commands
		int marks = 0;
		bool complete = false;   // it has its stop event
	};

	std::vector<WalkEvent> ReadWalk(const std::filesystem::path& folder);
	WalkSummary SummarizeWalk(const std::filesystem::path& folder);
	std::vector<WalkSummary> ListWalks(const std::filesystem::path& root);   // newest first

	// What a person did, in plain words, for a list: "Clicked Git", "Pressed Enter", "Typed 12 characters into Ask".
	// Empty for events that are not the person's steps (commands, logs, places, marks).
	std::string WalkStepTitle(const WalkEvent& event);
	// The person's steps in order (clicks, keys, typing, scrolling), the ones the recording's step count counts.
	std::vector<WalkEvent> WalkPersonSteps(const std::vector<WalkEvent>& events);

	// What only the app knows, for the end of a fault report: its version and the last lines of its log.
	struct WalkReportContext
	{
		std::string appVersion;                               // empty: no "App version" section
		std::optional<std::vector<std::string>> lastLogLines; // none: no "Last log lines" section
	};
	// A fault report: what the walk was, the steps, every error and mark with the steps before it and their shots,
	// then the timeline, then (when given) the app version and the last log lines.
	std::string WalkToReport(const WalkSummary& summary, const std::vector<WalkEvent>& events, const WalkReportContext& context = {});
	// Numbered steps for people ("3. In PR, click Reviews"), each with its marked shot. stepsOnly: only the person's
	// steps are numbered, each as "Clicked Reviews" (no place changes between them), so the numbers are the step count.
	std::string WalkToWalkthrough(const WalkSummary& summary, const std::vector<WalkEvent>& events, bool stepsOnly = false);
	// The person's steps as a .rsui click test; after each click it expects the next step's item, so the test checks
	// that each click leads where it led. Masked typing becomes a comment for a person to fill in.
	std::string WalkToRsui(const WalkSummary& summary, const std::vector<WalkEvent>& events);

	// What the app lends the commands that start and stop a recording; empty where there is no app (rs alone).
	struct GearControl
	{
		std::function<std::string(const std::string& client)> start;   // the walk's name, or why not
		std::function<std::string()> stop;                             // the walk's name, or why not
		std::function<std::string(const std::string& note)> mark;
		std::function<bool()> recording;
	};

	// gear_recordings, gear_recording, gear_report, gear_walkthrough, gear_draft_test (Navigate: they read walks), and
	// gear_record_start, gear_record_stop, gear_mark (Change, area "ui": only with an app's control). Typing stays masked
	// whoever starts a walk; only the person can allow text, in the app.
	void AddGearCommands(CommandRegistry& registry, std::filesystem::path root, GearControl control = {});
}

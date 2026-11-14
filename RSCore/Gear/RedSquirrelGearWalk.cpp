#include "RedSquirrelGearWalk.h"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <ctime>
#include <set>
#include <sstream>

#include "RedSquirrelCommandRegistry.h"
#include "RedSquirrelPaths.h"

namespace redsquirrel
{
	namespace
	{
		const std::set<std::string> kSteps = { "click", "dblclick", "rclick", "key", "type", "scroll" };
		const std::set<std::string> kScriptPlaces = { "ask", "atlas", "pr", "memory", "home", "flows" };

		std::string NowUtc()
		{
			const std::time_t now = std::time(nullptr);
			std::tm utc{};
#ifdef _WIN32
			gmtime_s(&utc, &now);
#else
			gmtime_r(&now, &utc);
#endif
			char text[32];
			std::strftime(text, sizeof(text), "%Y-%m-%dT%H:%M:%SZ", &utc);
			return text;
		}

		std::string Clock(long long ms)
		{
			char text[32];
			std::snprintf(text, sizeof(text), "%02lld:%02lld.%03lld", ms / 60000, (ms / 1000) % 60, ms % 1000);
			return text;
		}

		bool IsError(const WalkEvent& event)
		{
			return ((event.kind == "log" && (event.outcome == "error" || event.outcome == "ERROR")) ||
				(event.kind == "command" && !event.outcome.empty() && event.outcome != "ok"));
		}

		// "In PR, click Reviews", "Press Enter", "Type 12 characters into Ask".
		std::string Describe(const WalkEvent& event)
		{
			const std::string where = event.place.empty() ? std::string() : "In " + event.place + ", ";
			const std::string what = event.item.empty() ? event.raw : event.item;
			if (event.kind == "click")
				return (where + "click **" + what + "**");
			if (event.kind == "dblclick")
				return (where + "double-click **" + what + "**");
			if (event.kind == "rclick")
				return (where + "right-click **" + what + "**");
			if (event.kind == "key")
				return (where + "press **" + event.text + "**");
			if (event.kind == "type")
				return (where + "type " + event.text + (what.empty() ? "" : " into **" + what + "**"));
			if (event.kind == "scroll")
				return (where + "scroll" + (what.empty() ? "" : " over **" + what + "**"));
			if (event.kind == "place")
				return ("Go to **" + event.place + "**");
			if (event.kind == "command")
				return ("RedSquirrel ran `" + event.item + "`: " + (event.outcome.empty() ? "ok" : event.outcome));
			if (event.kind == "task")
				return (event.item + (event.text.empty() ? "" : ": " + event.text));
			if (event.kind == "log")
				return (event.outcome + ": " + event.text);
			if (event.kind == "mark")
				return ("Marked" + (event.text.empty() ? std::string() : ": " + event.text));
			return event.kind;
		}

		std::string Quoted(const std::string& text)
		{
			std::string quoted = "\"";
			for (const char letter : text)
				quoted += letter == '"' ? std::string("'") : std::string(1, letter);
			return (quoted + "\"");
		}
	}

	std::string WalkStepTitle(const WalkEvent& event)
	{
		if (!kSteps.contains(event.kind))
			return {};
		const std::string what = event.item.empty() ? event.raw : event.item;
		if (event.kind == "click")
			return ("Clicked " + (what.empty() ? std::string("at ") + std::to_string(static_cast<int>(event.x)) + "," + std::to_string(static_cast<int>(event.y)) : what));
		if (event.kind == "dblclick")
			return ("Double-clicked " + what);
		if (event.kind == "rclick")
			return ("Right-clicked " + what);
		if (event.kind == "key")
			return ("Pressed " + event.text);
		if (event.kind == "type")
			return ("Typed " + event.text + (what.empty() ? "" : " into " + what));
		return ("Scrolled" + (what.empty() ? std::string() : " over " + what));
	}

	std::vector<WalkEvent> WalkPersonSteps(const std::vector<WalkEvent>& events)
	{
		std::vector<WalkEvent> steps;
		for (const WalkEvent& event : events)
			if (kSteps.contains(event.kind))
				steps.push_back(event);
		return steps;
	}

	Json WalkEventToJson(const WalkEvent& event)
	{
		Json item = { { "ms", event.ms }, { "kind", event.kind } };
		const auto put = [&item](const char* key, const std::string& value) {
			if (!value.empty())
				item[key] = value;
		};
		put("place", event.place);
		put("item", event.item);
		put("raw", event.raw);
		if (event.x != 0.0f || event.y != 0.0f)
		{
			item["x"] = event.x;
			item["y"] = event.y;
		}
		if (event.step > 0)
			item["step"] = event.step;
		put("text", event.text);
		put("outcome", event.outcome);
		put("shot", event.shot);
		if (!event.keywords.empty())
			item["keywords"] = event.keywords;
		return item;
	}

	WalkEvent WalkEventFromJson(const Json& item)
	{
		WalkEvent event;
		if (!item.is_object())
			return event;
		event.ms = item.value("ms", 0LL);
		event.kind = item.value("kind", "");
		event.place = item.value("place", "");
		event.item = item.value("item", "");
		event.raw = item.value("raw", "");
		event.x = item.value("x", 0.0f);
		event.y = item.value("y", 0.0f);
		event.step = item.value("step", 0);
		event.text = item.value("text", "");
		event.outcome = item.value("outcome", "");
		event.shot = item.value("shot", "");
		if (item.contains("keywords") && item["keywords"].is_array())
			for (const Json& word : item["keywords"])
				if (word.is_string())
					event.keywords.push_back(word.get<std::string>());
		return event;
	}

	// ---- writing ------------------------------------------------------------------------------------------

	WalkWriter::WalkWriter(const std::filesystem::path& root, const std::string& name, const Json& about)
		: folder(root / name)
	{
		std::error_code error;
		std::filesystem::create_directories(folder / "shots", error);
		if (error)
		{
			problem = "cannot make " + folder.string() + ": " + error.message();
			return;
		}
		Json details = about.is_object() ? about : Json::object();
		details["format"] = "rs-walk/1";
		details["started"] = NowUtc();
		std::ofstream(folder / "about.json", std::ios::binary) << details.dump(2) << "\n";
		stream.open(folder / "walk.jsonl", std::ios::binary | std::ios::app);
		if (!stream)
			problem = "cannot write " + (folder / "walk.jsonl").string();
	}

	bool WalkWriter::Write(const WalkEvent& event)
	{
		const std::scoped_lock lock(mutex);
		if (!problem.empty())
			return false;
		stream << WalkEventToJson(event).dump() << "\n";
		stream.flush();   // every line on disk at once: a crash keeps the steps before it
		if (!stream)
		{
			problem = "the disk took no more lines (full?); the recording stopped here";
			return false;
		}
		return true;
	}

	bool WalkWriter::Ok() const
	{
		const std::scoped_lock lock(mutex);
		return problem.empty();
	}

	std::string WalkWriter::Problem() const
	{
		const std::scoped_lock lock(mutex);
		return problem;
	}

	std::filesystem::path WalkWriter::ShotPath(int number) const
	{
		char name[16];
		std::snprintf(name, sizeof(name), "%03d.png", number);
		return (folder / "shots" / name);
	}

	// ---- reading --------------------------------------------------------------------------------------------

	std::vector<WalkEvent> ReadWalk(const std::filesystem::path& folder)
	{
		std::vector<WalkEvent> events;
		std::ifstream stream(folder / "walk.jsonl", std::ios::binary);
		for (std::string line; std::getline(stream, line);)
		{
			const Json item = Json::parse(line, nullptr, false);
			if (!item.is_discarded() && item.is_object())
				events.push_back(WalkEventFromJson(item));
		}
		return events;
	}

	WalkSummary SummarizeWalk(const std::filesystem::path& folder)
	{
		WalkSummary summary;
		summary.name = folder.filename().string();
		summary.folder = folder;
		std::ifstream aboutStream(folder / "about.json", std::ios::binary);
		const Json about = Json::parse(aboutStream, nullptr, false);
		if (!about.is_discarded() && about.is_object())
			summary.started = about.value("started", "");
		for (const WalkEvent& event : ReadWalk(folder))
		{
			summary.durationMs = (std::max)(summary.durationMs, event.ms);
			summary.steps = (std::max)(summary.steps, event.step);
			summary.shots += event.shot.empty() ? 0 : 1;
			summary.errors += IsError(event) ? 1 : 0;
			summary.marks += event.kind == "mark" ? 1 : 0;
			summary.complete = summary.complete || event.kind == "stop";
		}
		return summary;
	}

	std::vector<WalkSummary> ListWalks(const std::filesystem::path& root)
	{
		std::vector<WalkSummary> walks;
		std::error_code error;
		if (!std::filesystem::is_directory(root, error))
			return walks;
		for (const auto& entry : std::filesystem::directory_iterator(root, error))
			if (entry.is_directory(error) && std::filesystem::exists(entry.path() / "walk.jsonl", error))
				walks.push_back(SummarizeWalk(entry.path()));
		std::sort(walks.begin(), walks.end(), [](const WalkSummary& left, const WalkSummary& right) { return left.name > right.name; });
		return walks;
	}

	// ---- what a walk is for -------------------------------------------------------------------------------------

	std::string WalkToReport(const WalkSummary& summary, const std::vector<WalkEvent>& events, const WalkReportContext& context)
	{
		std::ostringstream out;
		out << "# Recording " << summary.name << "\n\n"
			<< summary.started << " · " << Clock(summary.durationMs) << " · " << summary.steps << " steps · " << summary.shots << " shots · "
			<< summary.errors << " errors · " << summary.marks << " marks" << (summary.complete ? "" : " · **cut off (no stop)**") << "\n";
		if (const std::vector<WalkEvent> steps = WalkPersonSteps(events); !steps.empty())
		{
			out << "\n## Steps\n\n";
			int number = 0;
			for (const WalkEvent& step : steps)
				out << ++number << ". " << WalkStepTitle(step) << "\n";
		}
		// What a reader needs first: the steps, then the version and the log, then the detail.
		if (!context.appVersion.empty())
			out << "\n## App version\n\n" << context.appVersion << "\n";
		if (context.lastLogLines)
		{
			out << "\n## Last log lines\n\n";
			if (context.lastLogLines->empty())
				out << "The log has no lines yet.\n";
			for (const std::string& line : *context.lastLogLines)
				out << "    " << line << "\n";
		}
		bool any = false;
		for (std::size_t index = 0; index < events.size(); ++index)
		{
			const WalkEvent& event = events[index];
			if (!IsError(event) && event.kind != "mark")
				continue;
			if (!any)
				out << "\n## What went wrong\n";
			any = true;
			out << "\n### " << Clock(event.ms) << " · " << Describe(event) << "\n\nThe steps before it:\n\n";
			// The last five steps of the person before this, oldest first.
			std::vector<const WalkEvent*> before;
			for (std::size_t back = index; back-- > 0 && before.size() < 5;)
				if (kSteps.contains(events[back].kind) || events[back].kind == "place")
					before.push_back(&events[back]);
			std::reverse(before.begin(), before.end());
			for (const WalkEvent* step : before)
				out << "- " << Clock(step->ms) << " " << Describe(*step) << "\n";
			if (!event.shot.empty())
				out << "\n![" << Clock(event.ms) << "](" << event.shot << ")\n";
			else if (!before.empty() && !before.back()->shot.empty())
				out << "\n![" << Clock(before.back()->ms) << "](" << before.back()->shot << ")\n";
		}
		if (!any)
			out << "\nNo errors and no marks.\n";
		out << "\n## Timeline\n\n| Time | Step | What |\n|---|---|---|\n";
		for (const WalkEvent& event : events)
		{
			if (event.kind == "start" || event.kind == "stop" || event.kind == "shot" || (event.kind == "log" && !IsError(event)))
				continue;   // info log lines stay in the log; warnings and errors show
			out << "| " << Clock(event.ms) << " | " << (event.step > 0 ? std::to_string(event.step) : "") << " | " << Describe(event)
				<< (event.shot.empty() ? "" : " ([shot](" + event.shot + "))") << " |\n";
		}
		return out.str();
	}

	std::string WalkToWalkthrough(const WalkSummary& summary, const std::vector<WalkEvent>& events, bool stepsOnly)
	{
		std::ostringstream out;
		out << "# Walkthrough\n\nRecorded " << summary.started << ".\n\n";
		int number = 0;
		for (const WalkEvent& event : events)
		{
			if (!kSteps.contains(event.kind) && (stepsOnly || event.kind != "place"))
				continue;
			out << ++number << ". " << (stepsOnly ? WalkStepTitle(event) : Describe(event)) << "\n";
			if (!event.shot.empty())
				out << "\n   ![Step " << number << "](" << event.shot << ")\n\n";
		}
		if (number == 0)
			out << "Nothing was done in this recording.\n";
		return out.str();
	}

	std::string WalkToRsui(const WalkSummary& summary, const std::vector<WalkEvent>& events)
	{
		std::ostringstream out;
		out << "# Draft UI test made from the recording " << summary.name << " (" << summary.started << ").\n"
			<< "# A draft: a person reviews it, fills in what was masked and approves it as a TestBench suite before it runs.\ntimeout 8\nscreenshot 00-start\n";
		long long lastMs = 0;
		std::vector<const WalkEvent*> steps;
		for (const WalkEvent& event : events)
			if (kSteps.contains(event.kind) || event.kind == "place")
				steps.push_back(&event);
		for (std::size_t index = 0; index < steps.size(); ++index)
		{
			const WalkEvent& event = *steps[index];
			if (event.ms - lastMs > 3000)
				out << "wait 2\n";
			lastMs = event.ms;
			const std::string target = !event.raw.empty() && event.raw.find("##") != std::string::npos && event.item.empty() ? event.raw
				: (event.item.empty() ? event.raw : event.item);
			const std::string in = event.place.empty() ? std::string() : " in " + Quoted(event.place);
			if (event.kind == "place")
			{
				std::string place = event.place;
				std::transform(place.begin(), place.end(), place.begin(), [](unsigned char letter) { return static_cast<char>(std::tolower(letter)); });
				out << (kScriptPlaces.contains(place) ? "place " + place : "# went to " + event.place + " (no place step for it)") << "\n";
				continue;
			}
			if (event.kind == "click" || event.kind == "dblclick")
			{
				if (target.empty())
				{
					out << "# a click on nothing labelled at " << event.x << "," << event.y << "\n";
					continue;
				}
				out << "click " << Quoted(target) << in << "\n";
				// What the click led to: the next step's item must be there.
				if (index + 1 < steps.size() && !steps[index + 1]->item.empty() && steps[index + 1]->kind != "place")
					out << "expect item " << Quoted(steps[index + 1]->item) << "\n";
			}
			else if (event.kind == "rclick")
				out << "# right-click on " << Quoted(target) << " (scripts do not right-click)\n";
			else if (event.kind == "key")
				out << "press " << event.text << "\n";
			else if (event.kind == "type")
			{
				if (event.outcome == "masked")
					out << "# typed " << event.text << " here (masked): fill in\ntype \"\"\n";
				else
					out << "type " << Quoted(event.text) << "\n";
			}
			if (!event.shot.empty())
				out << "screenshot " << std::filesystem::path(event.shot).stem().string() << "\n";
		}
		return out.str();
	}

	// ---- commands ------------------------------------------------------------------------------------------------------

	void AddGearCommands(CommandRegistry& registry, std::filesystem::path root, GearControl control)
	{
		const auto find = [root](const Json& arguments, WalkSummary& summary, std::string& why) {
			const std::string name = arguments.value("name", "");
			const std::vector<WalkSummary> walks = ListWalks(root);
			if (walks.empty())
			{
				why = "no recordings yet in " + root.string();
				return false;
			}
			const auto found = name.empty() ? walks.begin()
				: std::find_if(walks.begin(), walks.end(), [&name](const WalkSummary& walk) { return walk.name == name; });
			if (found == walks.end() || name.find_first_of("/\\") != std::string::npos)
			{
				why = "no recording called " + name + " (gear_recordings lists them)";
				return false;
			}
			summary = *found;
			return true;
		};
		const CommandParameter nameParameter = { "name", ParameterKind::Text, "A recording's name from gear_recordings; empty for the newest", false, "", {}, {}, {} };

		registry.Add({ "gear", "gear_recordings", "List GEAR recordings (clicks and screenshots of the app), newest first", {
			{ "limit", ParameterKind::Integer, "At most this many", false, 20, {}, 1.0, 200.0 } }, CommandTier::Navigate,
			[root](const Json& arguments)
			{
				CommandResult result;
				result.data = Json::array();
				int shown = 0;
				for (const WalkSummary& walk : ListWalks(root))
				{
					if (shown++ >= arguments.value("limit", 20))
						break;
					result.data.push_back({ { "name", walk.name }, { "started", walk.started }, { "ms", walk.durationMs }, { "steps", walk.steps },
						{ "shots", walk.shots }, { "errors", walk.errors }, { "marks", walk.marks }, { "complete", walk.complete } });
					result.text += walk.name + "  " + walk.started + "  " + std::to_string(walk.steps) + " steps, " + std::to_string(walk.errors) +
						" errors, " + std::to_string(walk.marks) + " marks" + (walk.complete ? "" : ", cut off") + "\n";
				}
				if (result.text.empty())
					result.text = "No recordings yet.";
				return result;
			} });
		registry.Add({ "gear", "gear_recording", "Read a GEAR recording's events (what was clicked, typed, run and logged)", {
			nameParameter, { "limit", ParameterKind::Integer, "At most this many events, the last ones", false, 200, {}, 1.0, 5000.0 } },
			CommandTier::Navigate, [find](const Json& arguments)
			{
				WalkSummary summary;
				std::string why;
				if (!find(arguments, summary, why))
					return CommandResult::Failed(why);
				const std::vector<WalkEvent> events = ReadWalk(summary.folder);
				const std::size_t limit = static_cast<std::size_t>(arguments.value("limit", 200));
				CommandResult result;
				result.data = { { "name", summary.name }, { "folder", ToUtf8(summary.folder) }, { "events", Json::array() } };
				for (std::size_t index = events.size() > limit ? events.size() - limit : 0; index < events.size(); ++index)
					result.data["events"].push_back(WalkEventToJson(events[index]));
				result.text = summary.name + ": " + std::to_string(events.size()) + " events, " + std::to_string(summary.errors) + " errors";
				return result;
			} });
		registry.Add({ "gear", "gear_report", "Make the fault report of a GEAR recording: each error and mark with the steps before it and their screenshots",
			{ nameParameter }, CommandTier::Navigate, [find](const Json& arguments)
			{
				WalkSummary summary;
				std::string why;
				if (!find(arguments, summary, why))
					return CommandResult::Failed(why);
				CommandResult result;
				result.text = WalkToReport(summary, ReadWalk(summary.folder));
				result.data = { { "name", summary.name }, { "folder", ToUtf8(summary.folder) } };
				return result;
			} });
		registry.Add({ "gear", "gear_walkthrough", "Make a step-by-step walkthrough document from a GEAR recording, a screenshot per step",
			{ nameParameter }, CommandTier::Navigate, [find](const Json& arguments)
			{
				WalkSummary summary;
				std::string why;
				if (!find(arguments, summary, why))
					return CommandResult::Failed(why);
				CommandResult result;
				result.text = WalkToWalkthrough(summary, ReadWalk(summary.folder));
				result.data = { { "name", summary.name }, { "folder", ToUtf8(summary.folder) } };
				return result;
			} });
		registry.Add({ "gear", "gear_draft_test", "Draft a click test (.rsui) from a GEAR recording's steps; a person reviews and approves it before it runs",
			{ nameParameter }, CommandTier::Navigate, [find](const Json& arguments)
			{
				WalkSummary summary;
				std::string why;
				if (!find(arguments, summary, why))
					return CommandResult::Failed(why);
				CommandResult result;
				result.text = WalkToRsui(summary, ReadWalk(summary.folder));
				result.data = { { "name", summary.name } };
				return result;
			} });

		// Starting and stopping needs the app; without it these say so.
		registry.Add({ "ui", "gear_record_start", "Start a GEAR recording in the app (the person sees REC; typing stays masked)", {},
			CommandTier::Change, [control](const Json&)
			{
				if (!control.start)
					return CommandResult::Failed("recording needs the RedSquirrel app; it is not running here");
				const std::string answer = control.start("command");
				CommandResult result;
				result.text = "Recording " + answer + ". The app shows REC while it records.";
				return result;
			} });
		registry.Add({ "ui", "gear_record_stop", "Stop the GEAR recording in the app", {}, CommandTier::Change, [control](const Json&)
			{
				if (!control.stop)
					return CommandResult::Failed("recording needs the RedSquirrel app; it is not running here");
				CommandResult result;
				result.text = "Stopped " + control.stop() + ". gear_report and gear_walkthrough read it.";
				return result;
			} });
		registry.Add({ "ui", "gear_mark", "Mark this moment in the GEAR recording (the fault is here), with a note and a screenshot", {
			{ "note", ParameterKind::Text, "What is wrong", false, "", {}, {}, {} } }, CommandTier::Change, [control](const Json& arguments)
			{
				if (!control.mark || !control.recording || !control.recording())
					return CommandResult::Failed("nothing is being recorded; gear_record_start first");
				CommandResult result;
				result.text = control.mark(arguments.value("note", ""));
				return result;
			} });
	}
}

#include "RedSquirrelApaceReplies.h"

#include <algorithm>
#include <cstdlib>

namespace redsquirrel
{
	namespace
	{
		std::vector<std::string_view> Split(std::string_view text, char separator)
		{
			std::vector<std::string_view> parts;
			std::size_t start = 0;
			for (std::size_t end = text.find(separator); end != std::string_view::npos; end = text.find(separator, start))
			{
				parts.push_back(text.substr(start, end - start));
				start = end + 1;
			}
			parts.push_back(text.substr(start));
			return parts;
		}

		std::string_view WithoutCarriageReturn(std::string_view line)
		{
			return (!line.empty() && line.back() == '\r') ? line.substr(0, line.size() - 1) : line;
		}

		bool StartsWith(std::string_view text, std::string_view start)
		{
			return (text.substr(0, start.size()) == start);
		}

		int Number(std::string_view text)
		{
			return std::atoi(std::string(text).c_str());
		}

		bool Truthy(std::string_view text)
		{
			return (text == "1" || text == "true" || text == "yes" || text == "on");
		}

		// A value that is "-" stands for nothing.
		std::string_view OrEmpty(std::string_view value)
		{
			return (value == "-") ? std::string_view() : value;
		}

		// The names of a comma list; "-", "0" and an empty value are no names.
		std::vector<std::string> Names(std::string_view value)
		{
			std::vector<std::string> names;
			if (value == "0")
				return names;
			for (const std::string_view name : Split(OrEmpty(value), ','))
				if (!name.empty())
					names.emplace_back(name);
			return names;
		}

		bool HasFlag(std::string_view flags, std::string_view flag)
		{
			for (const std::string_view one : Split(flags, ','))
				if (one == flag)
					return true;
			return false;
		}

		void Unexpected(std::vector<std::string>* unexpected, std::string_view line)
		{
			if (unexpected != nullptr && !line.empty())
				unexpected->emplace_back(line.substr(0, 200));
		}

		// The value of "key=" inside a text of words, "" when the key is missing.
		std::string_view ValueOf(std::string_view text, std::string_view key)
		{
			for (const std::string_view word : Split(text, ' '))
				if (StartsWith(word, key) && word.size() > key.size() && word[key.size()] == '=')
					return word.substr(key.size() + 1);
			return {};
		}
	}

	bool ApaceReplySaysStalled(const ApaceReply& reply)
	{
		return (reply.arrived && StartsWith(reply.text, "err pump stalled"));
	}

	ApaceReplyKind KindOfApaceReply(const ApaceReply& reply)
	{
		if (!reply.arrived)
			return ApaceReplyKind::Nothing;
		if (StartsWith(reply.text, "err unknown"))
			return ApaceReplyKind::Unsupported;
		if (StartsWith(reply.text, "err"))
			return ApaceReplyKind::Refused;
		return ApaceReplyKind::Ok;
	}

	std::string ApaceReplyReason(const ApaceReply& reply)
	{
		switch (KindOfApaceReply(reply))
		{
		case ApaceReplyKind::Nothing: return reply.error.empty() ? "no reply" : reply.error;
		case ApaceReplyKind::Unsupported: return std::string(kApaceUnsupportedText);
		case ApaceReplyKind::Refused:
		{
			const std::string firstLine = reply.text.substr(0, reply.text.find('\n'));
			const std::size_t skip = StartsWith(firstLine, "err refused ") ? 12 : 4;
			return (firstLine.size() > skip) ? firstLine.substr(skip) : "refused";
		}
		case ApaceReplyKind::Ok: break;
		}
		return {};
	}

	bool ParseApaceAppState(std::string_view text, ApaceAppState& state, std::vector<std::string>* unexpected)
	{
		state = {};
		if (!StartsWith(text, "ok"))
		{
			Unexpected(unexpected, text.substr(0, text.find('\n')));
			return false;
		}
		bool first = true;
		for (std::string_view line : Split(text, '\n'))
		{
			line = WithoutCarriageReturn(line);
			const std::size_t equals = line.find('=');
			if (equals == std::string_view::npos)
			{
				if (!first)
					Unexpected(unexpected, line);   // the first line is "ok"
				first = false;
				continue;
			}
			first = false;
			const std::string_view key = line.substr(0, equals);
			const std::string_view value = line.substr(equals + 1);
			if (key == "login") state.loggedIn = Truthy(value);
			else if (key == "user") state.user = std::string(OrEmpty(value));
			else if (key == "sim") state.simulation = Truthy(value);
			else if (key == "resourcesSim") state.resourcesSimulated = Number(value);
			else if (key == "resourcesHw") state.resourcesOnHardware = Number(value);
			else if (key == "hw") state.hardware = std::string(OrEmpty(value));
			else if (key == "axes")
			{
				for (const std::string& axis : Names(value))   // "AxisX:sim"
					state.axisNames.push_back(axis.substr(0, axis.find(':')));
				state.axes = static_cast<int>(state.axisNames.size());
			}
			else if (key == "licence" || key == "license")
			{
				state.licence = std::string(value);
				state.licenceValid = (value == "licensed" || value == "demo");
			}
			else if (key == "execActive")
			{
				state.executing = Names(value);
				state.executionActive = (!state.executing.empty() || Truthy(value));
			}
			else if (key == "running") state.running = Names(value);
			else Unexpected(unexpected, line);   // a key this build does not know
		}
		state.known = true;
		return true;
	}

	bool ParseApaceProcessList(std::string_view text, std::vector<ApaceProcessRow>& rows, std::vector<std::string>* unexpected, std::vector<std::string>* stillActive)
	{
		rows.clear();
		if (stillActive != nullptr)
			stillActive->clear();
		if (StartsWith(text, "err"))
		{
			Unexpected(unexpected, text.substr(0, text.find('\n')));
			return false;   // the list itself has no "ok" line: rows, or "(none)"
		}
		for (std::string_view line : Split(text, '\n'))
		{
			line = WithoutCarriageReturn(line);
			const std::vector<std::string_view> columns = Split(line, '\t');
			constexpr std::string_view activeNote = "(execution active in: ";
			if (StartsWith(line, activeNote))
			{
				// "(execution active in: <process>[, <process>] - this blocks ...)": the names up to " - " or the bracket.
				std::string_view names = line.substr(activeNote.size());
				names = names.substr(0, (std::min)(names.find(" - "), names.find(')')));
				if (stillActive != nullptr)
					for (std::string_view name : Split(names, ','))
					{
						while (!name.empty() && name.front() == ' ')
							name.remove_prefix(1);
						if (!name.empty())
							stillActive->emplace_back(name);
					}
				continue;
			}
			if (columns.size() < 2 || columns[0].empty())
			{
				if (line != "(none)" && !StartsWith(line, "ok"))
					Unexpected(unexpected, line);   // not a row
				continue;
			}
			if (!StartsWith(columns[1], "State_"))
				Unexpected(unexpected, line);   // a row, but its state text has another shape
			ApaceProcessRow row;
			row.name = std::string(columns[0]);
			row.state = std::string(columns[1].substr(0, columns[1].find(' ')));
			row.flags = std::string(ValueOf(columns[1], "exec"));
			row.active = HasFlag(row.flags, "active");
			row.paused = HasFlag(row.flags, "paused");
			row.errors = Number(ValueOf(columns[1], "err"));
			row.open = (columns.size() > 2 && !columns[2].empty());
			rows.push_back(std::move(row));
		}
		return true;
	}

	bool ParseApaceProcessState(std::string_view text, ApaceProcessDetail& detail, std::vector<std::string>* unexpected)
	{
		detail = {};
		if (!StartsWith(text, "ok "))
		{
			Unexpected(unexpected, text.substr(0, text.find('\n')));
			return false;
		}
		const std::vector<std::string_view> lines = Split(text, '\n');
		const std::vector<std::string_view> header = Split(WithoutCarriageReturn(lines.front()).substr(3), '\t');
		detail.name = std::string(header[0]);
		if (header.size() > 1)
		{
			detail.state = std::string(header[1].substr(0, header[1].find(' ')));
			detail.active = HasFlag(ValueOf(header[1], "exec"), "active");
		}
		for (std::size_t index = 2; index < header.size(); ++index)
			if (StartsWith(header[index], "resettable="))
				detail.resettable = Truthy(header[index].substr(11));
		for (std::size_t index = 1; index < lines.size(); ++index)
		{
			const std::vector<std::string_view> columns = Split(WithoutCarriageReturn(lines[index]), '\t');
			if (columns.size() < 5)
			{
				Unexpected(unexpected, WithoutCarriageReturn(lines[index]));
				continue;
			}
			ApaceNodeRow node;
			node.path = std::string(OrEmpty(columns[0]));
			node.id = std::string(columns[1]);
			node.name = std::string(columns[2]);
			node.type = std::string(columns[3]);
			node.state = std::string(columns[4]);
			node.breakpoint = (columns.size() > 5 && Number(columns[5]) != 0);   // 1 stops the execution, 2 is on a child
			if (columns.size() > 6)
				node.error = std::string(OrEmpty(columns[6]));
			detail.nodes.push_back(std::move(node));
		}
		detail.known = true;
		return true;
	}

	namespace
	{
		// The lines after the first of a reply that starts "ok"; nothing for any other reply.
		bool RowsOfOk(std::string_view text, std::vector<std::string_view>& rows, std::string_view* first = nullptr)
		{
			rows.clear();
			if (!StartsWith(text, "ok"))
				return false;
			const std::vector<std::string_view> lines = Split(text, '\n');
			if (first != nullptr)
				*first = WithoutCarriageReturn(lines.front());
			for (std::size_t index = 1; index < lines.size(); ++index)
			{
				const std::string_view line = WithoutCarriageReturn(lines[index]);
				if (!line.empty())
					rows.push_back(line);
			}
			return true;
		}

		std::string_view AfterEquals(std::string_view field, std::string_view key)
		{
			return (StartsWith(field, key) && field.size() > key.size() && field[key.size()] == '=') ? field.substr(key.size() + 1) : std::string_view();
		}
	}

	bool ParseApaceAppInfo(std::string_view text, ApaceAppInfo& info)
	{
		info = ApaceAppInfo();
		std::vector<std::string_view> rows;
		if (!RowsOfOk(text, rows))
			return false;
		for (const std::string_view row : rows)
		{
			if (const std::string_view value = AfterEquals(row, "version"); !value.empty()) info.version = std::string(OrEmpty(value));
			else if (const std::string_view user = AfterEquals(row, "user"); !user.empty()) info.user = std::string(OrEmpty(user));
			else if (const std::string_view licence = AfterEquals(row, "licence"); !licence.empty()) info.licence = std::string(licence);
			else if (const std::string_view machine = AfterEquals(row, "machine"); !machine.empty()) info.machine = std::string(machine);
		}
		info.known = true;
		return true;
	}

	// "<name>" TAB "<type>" TAB "sim|hw" TAB "<state>" TAB "<encoderPos>" TAB "<targetPos>"; a first line "ok" is skipped.
	bool ParseApaceAxisList(std::string_view text, std::vector<ApaceAxisRow>& axes)
	{
		axes.clear();
		if (StartsWith(text, "err"))
			return false;
		for (std::string_view line : Split(text, '\n'))
		{
			line = WithoutCarriageReturn(line);
			const std::vector<std::string_view> columns = Split(line, '\t');
			if (columns.size() < 3 || columns[0].empty() || (columns[2] != "sim" && columns[2] != "hw"))
				continue;   // "ok", "(none)" or a line of another shape
			ApaceAxisRow axis;
			axis.name = std::string(columns[0]);
			axis.type = std::string(columns[1]);
			axis.mode = std::string(columns[2]);
			if (columns.size() > 3) axis.state = std::string(columns[3]);
			if (columns.size() > 4) axis.position = std::string(columns[4]);
			if (columns.size() > 5) axis.target = std::string(columns[5]);
			axes.push_back(axis);
		}
		return true;
	}

	bool ParseApaceProcessGroups(std::string_view text, std::map<std::string, std::string>& groupOfProcess)
	{
		groupOfProcess.clear();
		std::vector<std::string_view> rows;
		if (!RowsOfOk(text, rows))
			return false;
		for (const std::string_view row : rows)
		{
			const std::vector<std::string_view> columns = Split(row, '\t');
			if (columns[0].empty())
				continue;
			for (std::size_t column = 1; column < columns.size(); ++column)
				if (const std::string_view group = AfterEquals(columns[column], "group"); !group.empty())
					groupOfProcess[std::string(columns[0])] = std::string(group);
		}
		return true;
	}

	unsigned long long ApaceLogLastId(std::string_view text)
	{
		const std::string_view first = text.substr(0, text.find('\n'));
		const std::size_t at = first.find("last=");
		return (at == std::string_view::npos) ? 0 : std::strtoull(std::string(first.substr(at + 5)).c_str(), nullptr, 10);
	}

	std::string ApaceLogClock(std::string_view time)
	{
		// "[2026:11:24 22:14:58.788]": what stands between the space and the dot.
		const std::size_t space = time.find(' ');
		const std::size_t dot = time.rfind('.');
		if (time.empty() || time.front() != '[' || space == std::string_view::npos || dot == std::string_view::npos || dot <= space)
			return std::string(time);
		return std::string(time.substr(space + 1, dot - space - 1));
	}

	bool ParseApaceSelected(std::string_view text, std::string& process)
	{
		process.clear();
		std::vector<std::string_view> rows;
		std::string_view first;
		if (!RowsOfOk(text, rows, &first))
			return false;
		if (first.size() > 3)
			process = std::string(OrEmpty(first.substr(3)));
		return true;
	}

	std::string ApaceRefusalInWords(const std::string& reason)
	{
		if (reason == "no active session")
			return "nobody is logged in: log in to APACE";
		if (reason == "simulation-off")
			return "global simulation is off in APACE (simulation-off)";
		if (reason == "running" || reason == "execution active")
			return "a process is running: stop the run first";
		constexpr std::string_view standstill = "axis not at standstill";
		if (StartsWith(reason, standstill))
			return ("an axis is still moving" + (reason.size() > standstill.size() + 2 ? " (" + reason.substr(standstill.size() + 2) + ")" : std::string()) + ": wait until it stands still");
		if (reason == "SetGlobalSimulation failed")
			return "APACE could not switch global simulation off";
		constexpr std::string_view saveFailed = "save failed";
		if (StartsWith(reason, saveFailed))
			return ("APACE could not save" + (reason.size() > saveFailed.size() + 2 ? " " + reason.substr(saveFailed.size() + 2) : std::string()) + ", so it stays open");
		return reason;
	}

	bool ApaceMachineHasAlarm(std::string_view machine)
	{
		return (machine == "InitWithAlarm" || machine == "IdleWithAlarm" || machine == "AlarmPaused" || machine == "Abort");
	}

	bool ParseApaceGraphProblems(std::string_view text, std::vector<std::string>& lines)
	{
		lines.clear();
		if (StartsWith(text, "err"))
			return false;
		for (std::string_view line : Split(text, '\n'))
		{
			line = WithoutCarriageReturn(line);
			if (!line.empty() && line != "(none)" && line != "ok" && !StartsWith(line, "ok "))
				lines.emplace_back(line);
		}
		return true;
	}

	bool ParseApaceAxisState(std::string_view text, std::vector<ApaceAxisRow>& axes)
	{
		axes.clear();
		std::vector<std::string_view> rows;
		if (!RowsOfOk(text, rows))
			return false;
		for (const std::string_view row : rows)
		{
			const std::vector<std::string_view> columns = Split(row, '\t');
			if (columns[0].empty() || row == "(none)")
				continue;
			ApaceAxisRow axis;
			axis.name = std::string(columns[0]);
			for (std::size_t column = 1; column < columns.size(); ++column)
			{
				const std::string_view field = columns[column];
				if (field == "sim" || field == "hw") axis.mode = std::string(field);
				else if (const std::string_view position = AfterEquals(field, "pos"); !position.empty()) axis.position = std::string(position);
				else if (const std::string_view homed = AfterEquals(field, "homed"); !homed.empty()) axis.homed = Truthy(homed) ? "yes" : "no";
				else if (const std::string_view state = AfterEquals(field, "state"); !state.empty()) axis.state = std::string(state);
				else if (const std::string_view power = AfterEquals(field, "power"); !power.empty()) axis.power = Truthy(power) ? "on" : "off";
			}
			axes.push_back(axis);
		}
		return true;
	}

	bool ParseApaceProcessCheck(std::string_view text, std::vector<ApaceGraphProblem>& problems)
	{
		problems.clear();
		std::vector<std::string_view> rows;
		if (!RowsOfOk(text, rows))
			return false;
		for (const std::string_view row : rows)
		{
			const std::vector<std::string_view> columns = Split(row, '\t');
			if (columns.size() < 2)
				continue;
			// With "other" the second field is the whole problem text, tabs and all.
			problems.push_back({ columns[0] == "deadend" ? std::string("dead end") : std::string(columns[0]), std::string(row.substr(columns[0].size() + 1)) });
		}
		return true;
	}

	bool ParseApaceLogTail(std::string_view text, std::vector<ApaceLogLine>& lines)
	{
		lines.clear();
		std::vector<std::string_view> rows;
		if (!RowsOfOk(text, rows))
			return false;
		for (const std::string_view row : rows)
		{
			const std::vector<std::string_view> columns = Split(row, '\t');
			if (columns.size() < 4)
				continue;
			ApaceLogLine line;
			line.id = std::strtoull(std::string(columns[0]).c_str(), nullptr, 10);
			line.time = std::string(columns[1]);
			line.level = std::string(columns[2]);
			line.text = std::string(row.substr(columns[0].size() + columns[1].size() + columns[2].size() + 3));
			lines.push_back(line);
		}
		return true;
	}

	bool ParseApaceSimState(std::string_view text, bool& simulation)
	{
		std::vector<std::string_view> rows;
		std::string_view first;
		if (!RowsOfOk(text, rows, &first))
			return false;
		simulation = (first.find("simulation=on") != std::string_view::npos);
		return (first.find("simulation=") != std::string_view::npos);
	}

	bool ParseApaceDirty(std::string_view text, std::vector<std::string>& modules)
	{
		modules.clear();
		std::vector<std::string_view> rows;
		if (!RowsOfOk(text, rows))
			return false;
		for (const std::string_view row : rows)
			if (row != "-" && row != "(none)")
				modules.emplace_back(row);
		return true;
	}

	std::string ApaceStateLabel(std::string_view state)
	{
		return std::string(StartsWith(state, "State_") ? state.substr(6) : state);
	}

	bool ApaceProcessIsRunning(std::string_view state, bool active)
	{
		return (active && !ApaceStateIsOver(state));
	}

	bool ApaceStateIsOver(std::string_view state)
	{
		return (state == "State_Done" || state == "State_Error");
	}
}

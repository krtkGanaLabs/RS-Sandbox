#include "RedSquirrelApaceReplies.h"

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
			return (text == "1" || text == "true" || text == "yes" || text == "on" || text == "valid");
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

	ApaceReplyKind KindOfApaceReply(const ApaceReply& reply)
	{
		if (!reply.arrived)
			return ApaceReplyKind::Nothing;
		if (StartsWith(reply.text, "err unknown verb"))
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
		case ApaceReplyKind::Refused: return (reply.text.size() > 4) ? reply.text.substr(4) : "refused";
		case ApaceReplyKind::Ok: break;
		}
		return {};
	}

	bool ParseApaceAppState(std::string_view text, ApaceAppState& state)
	{
		state = {};
		if (!StartsWith(text, "ok"))
			return false;
		for (std::string_view line : Split(text, '\n'))
		{
			line = WithoutCarriageReturn(line);
			const std::size_t equals = line.find('=');
			if (equals == std::string_view::npos)
				continue;
			const std::string_view key = line.substr(0, equals);
			const std::string_view value = line.substr(equals + 1);
			if (key == "login") state.loggedIn = Truthy(value);
			else if (key == "user") state.user = std::string(value);
			else if (key == "sim") state.simulation = Truthy(value);
			else if (key == "resourcesSim") state.resourcesSimulated = Number(value);
			else if (key == "resourcesHw") state.resourcesOnHardware = Number(value);
			else if (key == "hw") state.hardware = std::string(value);
			else if (key == "axes") state.axes = Number(value);
			else if (key == "licence" || key == "license") state.licenceValid = Truthy(value);
			else if (key == "execActive") state.executionActive = Truthy(value);
			else if (key == "running")
			{
				for (const std::string_view name : Split(value, ','))
					if (!name.empty())
						state.running.emplace_back(name);
			}
		}
		state.known = true;
		return true;
	}

	bool ParseApaceProcessList(std::string_view text, std::vector<ApaceProcessRow>& rows)
	{
		rows.clear();
		if (!StartsWith(text, "ok"))
			return false;
		for (std::string_view line : Split(text, '\n'))
		{
			line = WithoutCarriageReturn(line);
			const std::vector<std::string_view> columns = Split(line, '\t');
			if (columns.size() < 2 || columns[0].empty())
				continue;   // the "ok" line, "(none)", anything that is not a row
			ApaceProcessRow row;
			row.name = std::string(columns[0]);
			row.state = std::string(columns[1].substr(0, columns[1].find(' ')));
			row.flags = std::string(ValueOf(columns[1], "exec"));
			row.errors = Number(ValueOf(columns[1], "err"));
			row.open = (columns.size() > 2 && !columns[2].empty());
			rows.push_back(std::move(row));
		}
		return true;
	}

	bool ParseApaceProcessState(std::string_view text, ApaceProcessDetail& detail)
	{
		detail = {};
		if (!StartsWith(text, "ok "))
			return false;
		const std::vector<std::string_view> lines = Split(text, '\n');
		const std::vector<std::string_view> header = Split(WithoutCarriageReturn(lines.front()).substr(3), '\t');
		detail.name = std::string(header[0]);
		if (header.size() > 1)
			detail.state = std::string(header[1]);
		for (std::size_t index = 2; index < header.size(); ++index)
			if (StartsWith(header[index], "resettable="))
				detail.resettable = Truthy(header[index].substr(11));
		for (std::size_t index = 1; index < lines.size(); ++index)
		{
			const std::vector<std::string_view> columns = Split(WithoutCarriageReturn(lines[index]), '\t');
			if (columns.size() < 5)
				continue;
			ApaceNodeRow node;
			node.path = std::string(columns[0]);
			node.id = std::string(columns[1]);
			node.name = std::string(columns[2]);
			node.type = std::string(columns[3]);
			node.state = std::string(columns[4]);
			node.breakpoint = (columns.size() > 5 && Truthy(columns[5]));
			if (columns.size() > 6)
				node.error = std::string(columns[6]);
			detail.nodes.push_back(std::move(node));
		}
		detail.known = true;
		return true;
	}

	std::string ApaceStateLabel(std::string_view state)
	{
		return std::string(StartsWith(state, "State_") ? state.substr(6) : state);
	}

	bool ApaceStateIsRunning(std::string_view state)
	{
		return (state == "State_Running" || state == "State_Paused");
	}

	bool ApaceStateIsOver(std::string_view state)
	{
		return (state == "State_Done" || state == "State_Error");
	}
}

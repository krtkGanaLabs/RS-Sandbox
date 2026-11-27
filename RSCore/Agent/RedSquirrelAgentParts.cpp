#include "RedSquirrelAgentParts.h"

#include <cctype>

namespace redsquirrel
{
	namespace
	{
		const std::string kIdMarker = "\n\nContent id: ";

		std::string TitleOf(const std::string& heading)
		{
			std::string title = heading;
			// "C1 Story": the number only orders the cards.
			if (title.size() > 2 && title[0] == 'C' && std::isdigit(static_cast<unsigned char>(title[1])) != 0)
			{
				std::size_t at = 1;
				while (at < title.size() && std::isdigit(static_cast<unsigned char>(title[at])) != 0)
					++at;
				if (at < title.size() && title[at] == ' ')
					title = title.substr(at + 1);
			}
			return title;
		}

		std::string IdOf(const std::string& title)
		{
			std::string id;
			for (const char letter : title)
			{
				const unsigned char byte = static_cast<unsigned char>(letter);
				if (std::isalnum(byte) != 0)
					id += static_cast<char>(std::tolower(byte));
				else if (!id.empty() && id.back() != '_')
					id += '_';
			}
			while (!id.empty() && id.back() == '_')
				id.pop_back();
			return (id.empty() ? std::string("part") : id);
		}
	}

	std::size_t AgentPacketParts::Size() const
	{
		std::size_t size = 0;
		for (const AgentPart& part : parts)
			size += part.text.size();
		return size;
	}

	AgentPacketParts SplitAgentPacket(const std::string& markdown)
	{
		AgentPacketParts split;
		const std::size_t idAt = markdown.rfind(kIdMarker);
		const std::string body = (idAt == std::string::npos) ? markdown : markdown.substr(0, idAt);
		split.tail = (idAt == std::string::npos) ? std::string() : markdown.substr(idAt);

		std::vector<std::size_t> starts;   // where a "## " heading line begins, outside code fences
		bool fenced = false;
		for (std::size_t lineStart = 0; lineStart < body.size();)
		{
			std::size_t lineEnd = body.find('\n', lineStart);
			if (lineEnd == std::string::npos)
				lineEnd = body.size();
			if (body.compare(lineStart, 3, "```") == 0 || body.compare(lineStart, 3, "~~~") == 0)
				fenced = !fenced;
			else if (!fenced && body.compare(lineStart, 3, "## ") == 0)
				starts.push_back(lineStart);
			lineStart = lineEnd + 1;
		}

		const std::size_t leadEnd = starts.empty() ? body.size() : starts.front();
		if (leadEnd > 0)
			split.parts.push_back({ "header", "Header", body.substr(0, leadEnd) });
		for (std::size_t index = 0; index < starts.size(); ++index)
		{
			const std::size_t from = starts[index];
			const std::size_t to = (index + 1 < starts.size()) ? starts[index + 1] : body.size();
			std::size_t headingEnd = body.find('\n', from);
			if (headingEnd == std::string::npos || headingEnd > to)
				headingEnd = to;
			const std::string title = TitleOf(body.substr(from + 3, headingEnd - from - 3));
			std::string id = IdOf(title);
			for (int copy = 2;; ++copy)
			{
				bool taken = false;
				for (const AgentPart& part : split.parts)
					taken = taken || (part.id == id);
				if (!taken)
					break;
				id = IdOf(title) + "_" + std::to_string(copy);
			}
			split.parts.push_back({ id, title, body.substr(from, to - from) });
		}
		return split;
	}

	std::size_t AgentPacketKeptSize(const AgentPacketParts& split, const std::set<std::string>& off)
	{
		std::size_t size = 0;
		for (const AgentPart& part : split.parts)
			if (off.count(part.id) == 0)
				size += part.text.size();
		return size;
	}

	std::string ComposeAgentPacket(const AgentPacketParts& split, const std::set<std::string>& off)
	{
		std::string text;
		std::string left;
		for (const AgentPart& part : split.parts)
		{
			if (off.count(part.id) != 0)
			{
				left += (left.empty() ? "" : ", ") + part.title;
				continue;
			}
			text += part.text;
		}
		if (left.empty())
			return (text + split.tail);
		while (!text.empty() && (text.back() == '\n' || text.back() == '\r'))
			text.pop_back();
		return (text + "\n\nLeft out on purpose by the sender: " + left + ".\n");
	}
}

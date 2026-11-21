#include "RedSquirrelApaceTransport.h"

#include <cstdlib>

namespace redsquirrel
{
	std::string CheckApaceLine(std::string_view line)
	{
		if (line.empty())
			return "the request is empty";
		if (line.find_first_of("\r\n") != std::string_view::npos)
			return "the request holds a line break";
		if (line.size() + 1 > kApaceLineLimit)
			return "the request is longer than 64 KiB";
		return {};
	}

	bool TakeApaceReply(std::string& received, std::string& reply)
	{
		const std::size_t marker = received.find(kApaceEndMarker);
		if (marker == std::string::npos)
			return false;
		reply = received.substr(0, marker);
		received.erase(0, marker + kApaceEndMarker.size());
		return true;
	}

	int ApacePortFromEnvironment()
	{
#ifdef _MSC_VER
#pragma warning(suppress : 4996)   // getenv: read once, never written here
#endif
		const char* text = std::getenv("APACE_REMOTE_CONTROL_PORT");
		if (text == nullptr || *text == '\0')
			return kApaceDefaultPort;
		char* end = nullptr;
		const long port = std::strtol(text, &end, 10);
		if (end == nullptr || *end != '\0' || port < 1 || port > 65535)
			return kApaceDefaultPort;
		return static_cast<int>(port);
	}

	ApaceReply ScriptedApaceTransport::Exchange(const std::string& line, std::chrono::milliseconds)
	{
		const std::string refused = CheckApaceLine(line);
		if (!refused.empty())
		{
			ApaceReply reply;
			reply.error = refused;
			return reply;
		}
		sent.push_back(line);
		return answer(line);
	}
}

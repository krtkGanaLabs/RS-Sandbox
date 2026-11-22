#include "RedSquirrelAdoRecorded.h"

#include <cctype>
#include <cstdint>
#include <cstdio>
#include <fstream>
#include <sstream>

namespace redsquirrel::ado
{
	AdoTarget DemoTarget()
	{
		return { "Contoso-DevOps", "Demo", "Demo" };
	}

	std::string RecordedFileName(const std::string& url)
	{
		const std::size_t schemeEnd = url.find("://");
		const std::size_t pathStart = url.find('/', schemeEnd == std::string::npos ? 0 : schemeEnd + 3);
		if (pathStart == std::string::npos)
			return {};
		const std::size_t queryStart = url.find('?', pathStart);
		const std::string path = url.substr(pathStart, queryStart == std::string::npos ? std::string::npos : queryStart - pathStart);

		// The last two parts of the path, readable: letters, digits, '.', '-' kept, anything else '_'.
		const std::size_t lastSlash = path.find_last_of('/');
		const std::size_t previousSlash = lastSlash == std::string::npos || lastSlash == 0 ? std::string::npos : path.find_last_of('/', lastSlash - 1);
		std::string readable = path.substr(previousSlash == std::string::npos ? 0 : previousSlash + 1);
		for (char& letter : readable)
			if (!std::isalnum(static_cast<unsigned char>(letter)) && letter != '.' && letter != '-')
				letter = '_';
		while (!readable.empty() && readable.front() == '_')
			readable.erase(0, 1);
		if (readable.size() > 40)
			readable.resize(40);

		// FNV-1a 64 of the whole address tells apart the addresses that share their last parts.
		std::uint64_t hash = 14695981039346656037ull;
		for (const unsigned char letter : url)
		{
			hash ^= letter;
			hash *= 1099511628211ull;
		}
		char hex[17];
		std::snprintf(hex, sizeof(hex), "%016llx", static_cast<unsigned long long>(hash));
		return readable + "-" + std::string(hex, 12);
	}

	AdoFetch RecordedFetch(const std::filesystem::path& folder)
	{
		return [folder](const std::string& url)
		{
			const std::string name = RecordedFileName(url);
			if (name.empty())
				return FetchReply{ 404, {}, {} };
			std::ifstream file(folder / name, std::ios::binary);
			if (!file)
				return FetchReply{ 404, {}, {} };
			std::ostringstream text;
			text << file.rdbuf();
			return FetchReply{ 200, text.str(), {} };
		};
	}
}

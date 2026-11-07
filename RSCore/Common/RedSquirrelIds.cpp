#include "RedSquirrelIds.h"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cstdio>
#include <ctime>
#include <initializer_list>
#include <random>
#include <string>

#include "RedSquirrelHash.h"

namespace redsquirrel
{
	namespace
	{
		constexpr std::size_t kIdLength = 24;

		std::string Digest(std::initializer_list<std::string_view> parts)
		{
			Blake2b hash;
			for (const std::string_view part : parts)
			{
				hash.Update(part);
				hash.Update("\x1f");
			}
			return hash.HexDigest().substr(0, kIdLength);
		}
	}

	std::string NormalisePath(std::string_view path)
	{
		std::string normal(path);
		std::replace(normal.begin(), normal.end(), '\\', '/');
		const std::size_t first = normal.find_first_not_of('/');
		if (first == std::string::npos)
			return std::string();
		const std::size_t last = normal.find_last_not_of('/');
		normal = normal.substr(first, last - first + 1);
		std::transform(normal.begin(), normal.end(), normal.begin(),
			[](unsigned char character) { return static_cast<char>(std::tolower(character)); });
		return normal;
	}

	std::string RepositoryId(std::string_view rootPath)
	{
		return Digest({ "repo", NormalisePath(rootPath) });
	}

	std::string FileId(std::string_view repositoryId, std::string_view relPath)
	{
		return Digest({ "file", repositoryId, NormalisePath(relPath) });
	}

	std::string SymbolId(std::string_view fileId, std::string_view qualifiedName, std::string_view kind, int startLine)
	{
		return Digest({ "sym", fileId, qualifiedName, kind, std::to_string(startLine) });
	}

	std::string RandomId()
	{
		static thread_local std::mt19937_64 generator(std::random_device{}());
		char text[33];
		std::snprintf(text, sizeof(text), "%016llx%016llx", static_cast<unsigned long long>(generator()),
			static_cast<unsigned long long>(generator()));
		return text;
	}

	std::string NowUtc()
	{
		const auto now = std::chrono::system_clock::now();
		const std::time_t seconds = std::chrono::system_clock::to_time_t(now);
		const auto micros = std::chrono::duration_cast<std::chrono::microseconds>(now.time_since_epoch()).count() % 1000000;
		std::tm utc{};
#ifdef _WIN32
		gmtime_s(&utc, &seconds);
#else
		gmtime_r(&seconds, &utc);
#endif
		char text[96];
		std::snprintf(text, sizeof(text), "%04d-%02d-%02dT%02d:%02d:%02d.%06lld+00:00", utc.tm_year + 1900, utc.tm_mon + 1,
			utc.tm_mday, utc.tm_hour, utc.tm_min, utc.tm_sec, static_cast<long long>(micros));
		return text;
	}
}

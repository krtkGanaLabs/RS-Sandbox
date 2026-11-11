#include "RedSquirrelIndexVersion.h"

#include <cctype>
#include <string>

#include "RedSquirrelCppParser.h"
#include "RedSquirrelLog.h"
#include "RedSquirrelResolver.h"

namespace redsquirrel
{
	namespace
	{
		// The leading number of a version ("7", "7.2"); -1 when it does not start with one.
		long LeadingNumber(std::string_view text)
		{
			if (text.empty() || !std::isdigit(static_cast<unsigned char>(text.front())))
				return -1;
			long number = 0;
			int digits = 0;
			for (const char character : text)
			{
				if (!std::isdigit(static_cast<unsigned char>(character)) || ++digits > 9)
					break;   // nine digits at most: no overflow, whatever the text says
				number = number * 10 + (character - '0');
			}
			return number;
		}

		int ReadSchema(Connection& connection)
		{
			Statement row = connection.Prepare("SELECT value FROM index_info WHERE key = 'index_schema'");
			return (row.Step() ? static_cast<int>(LeadingNumber(row.Text(0))) : 0);
		}
	}

	bool VersionAccepted(std::string_view stored, std::string_view compatibleSince)
	{
		const long storedNumber = LeadingNumber(stored);
		const long since = LeadingNumber(compatibleSince);
		if (storedNumber < 0 || since < 0)
			return (stored == compatibleSince);   // not numbers: only the same text is known to fit
		return (storedNumber >= since);
	}

	bool ParserVersionAccepted(std::string_view stored)
	{
		return VersionAccepted(stored, CppParser::kCompatibleVersion);
	}

	bool ResolverVersionAccepted(std::string_view stored)
	{
		return VersionAccepted(stored, Resolver::kCompatibleVersion);
	}

	IndexSchemaCheck CheckIndexSchema(Connection& connection)
	{
		IndexSchemaCheck check;
		check.stored = ReadSchema(connection);
		if (check.stored > kIndexSchema)
		{
			check.newerBuild = true;
			Log(LogLevel::Info, "The index was written by a newer build (schema " + std::to_string(check.stored) + "); it is used as it is");
			return check;
		}
		if (check.stored == kIndexSchema)
			return check;
		Transaction transaction(connection);
		if (check.stored > 0 && check.stored < kIndexSchemaCompatibleSince)
		{
			// Facts and links an older build wrote that this one cannot use: the next run of each repository parses
			// and links again. Files, symbols and the rest stay, so the panels show something meanwhile.
			connection.Execute("DELETE FROM file_facts; DELETE FROM graph_file_hashes;");
			check.rebuild = true;
			Log(LogLevel::Warning, "The index schema changed (" + std::to_string(check.stored) + " to " + std::to_string(kIndexSchema)
				+ "): the repositories are parsed again on their next update");
		}
		connection.Prepare("INSERT INTO index_info(key, value) VALUES ('index_schema', ?) "
			"ON CONFLICT(key) DO UPDATE SET value = excluded.value").Bind(1, std::to_string(kIndexSchema)).Run();
		transaction.Commit();
		return check;
	}
}

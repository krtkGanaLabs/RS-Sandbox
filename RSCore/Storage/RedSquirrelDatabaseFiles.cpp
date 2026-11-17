#include "RedSquirrelDatabaseFiles.h"

#include <algorithm>
#include <string>
#include <system_error>
#include <vector>

#include "RedSquirrelDatabase.h"
#include "RedSquirrelLog.h"
#include "RedSquirrelMigrations.h"
#include "RedSquirrelPaths.h"

namespace redsquirrel
{
	namespace
	{
		namespace fs = std::filesystem;

		void RemoveWithSideFiles(const fs::path& file)
		{
			std::error_code ignored;
			for (const char* suffix : { "", "-wal", "-shm", "-journal" })
				fs::remove(fs::path(file.string() + suffix), ignored);
		}

		std::string Quote(const fs::path& file)
		{
			std::string quoted;
			for (const char character : ToUtf8(file))
			{
				quoted.push_back(character);
				if (character == '\'')
					quoted.push_back('\'');
			}
			return ("'" + quoted + "'");
		}

		std::vector<std::string> ColumnsOf(Connection& connection, const std::string& schema, const std::string& table)
		{
			std::vector<std::string> columns;
			Statement info = connection.Prepare("PRAGMA " + schema + ".table_info(" + table + ")");
			while (info.Step())
				columns.push_back("\"" + info.Text(1) + "\"");
			return columns;
		}

		std::string Joined(const std::vector<std::string>& columns)
		{
			std::string text;
			for (const std::string& column : columns)
				text += (text.empty() ? "" : ", ") + column;
			return text;
		}

		void CheckpointAndClose(Connection& connection)
		{
			connection.Execute("PRAGMA wal_checkpoint(TRUNCATE)");
		}
	}

	DatabaseFiles DeriveDatabaseFiles(const fs::path& databaseFile)
	{
		DatabaseFiles files;
		files.index = databaseFile;
		const fs::path folder = databaseFile.parent_path();
		std::string stem = ToUtf8(databaseFile.stem());
		std::string lowered = stem;
		for (char& character : lowered)
			character = static_cast<char>(std::tolower(static_cast<unsigned char>(character)));
		const bool defaultName = (lowered == "redsquirrel" || lowered == "index");
		files.app = folder / (defaultName ? fs::path("app.db") : FromUtf8(stem + "-app.db"));
		files.single = (lowered == "index" ? folder / "redsquirrel.db" : databaseFile);
		return files;
	}

	SplitOutcome SplitLegacyDatabase(const DatabaseFiles& files)
	{
		SplitOutcome outcome;
		std::error_code error;
		if (fs::exists(files.app, error))
			return outcome;   // already split (a stopped earlier try is finished by the index file's own migrations)
		const fs::path source = (fs::exists(files.index, error) ? files.index : files.single);
		if (!fs::exists(source, error))
			return outcome;   // a new install
		outcome.needed = true;
		outcome.backup = fs::path(source.string() + ".pre-split.bak");

		const fs::path appSide = fs::path(files.app.string() + ".migrating");
		const auto fail = [&](const std::string& reason)
		{
			RemoveWithSideFiles(appSide);
			RemoveWithSideFiles(outcome.backup);
			outcome.ok = false;
			outcome.error = reason;
			Log(LogLevel::Error, "Splitting " + ToUtf8(source) + " into the index and " + ToUtf8(files.app.filename()) + " failed; the file is untouched: " + reason);
			return outcome;
		};
		try
		{
			RemoveWithSideFiles(appSide);
			RemoveWithSideFiles(outcome.backup);
			Log(LogLevel::Info, "Splitting " + ToUtf8(source) + ": the app tables go to " + ToUtf8(files.app.filename()));
			{
				// Everything in the log goes into the file first, so a plain copy of the one file is the whole database.
				Connection original(source);
				CheckpointAndClose(original);
			}
			fs::copy_file(source, outcome.backup, fs::copy_options::overwrite_existing);
			{
				// All the work on the copy: the single file itself is not opened for writing again.
				Connection app(appSide);
				ApplyMigrations(app, DatabaseKind::App);
				CheckpointAndClose(app);
			}
			{
				Connection copy(outcome.backup);
				copy.Execute("ATTACH DATABASE " + Quote(appSide) + " AS app");
				{
					Transaction transaction(copy);
					for (const std::string& table : AppTableNames())
					{
						// What both sides have: a single file from an older build may lack a table or a later column.
						const std::vector<std::string> have = ColumnsOf(copy, "main", table);
						std::vector<std::string> columns;
						for (const std::string& column : ColumnsOf(copy, "app", table))
							if (std::find(have.begin(), have.end(), column) != have.end())
								columns.push_back(column);
						if (columns.empty())
							continue;
						copy.Execute("INSERT INTO app." + table + " (" + Joined(columns) + ") SELECT " + Joined(columns) + " FROM main." + table);
						outcome.rowsCopied += copy.Changes();
					}
					transaction.Commit();
				}
				copy.Execute("DETACH DATABASE app");
				CheckpointAndClose(copy);
			}
			// The app file goes in place first: from here a stopped start is finished by the index file's migrations, which
			// take the app tables out (their rows are in the app file, and nothing wrote in between).
			fs::rename(appSide, files.app);
			RemoveWithSideFiles(appSide);
			if (source != files.index)
			{
				fs::rename(source, files.index);   // "redsquirrel.db" becomes "index.db"
				RemoveWithSideFiles(source);
			}
			Log(LogLevel::Info, "Split done: " + std::to_string(outcome.rowsCopied) + " app rows copied to " + ToUtf8(files.app.filename()) +
				"; a copy of the single file is kept as " + ToUtf8(outcome.backup.filename()));
			return outcome;
		}
		catch (const std::exception& problem)
		{
			return fail(problem.what());
		}
	}
}

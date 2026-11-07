#include "RedSquirrelDatabase.h"

#include <sqlite3.h>

#include "RedSquirrelPaths.h"

namespace redsquirrel
{
	namespace
	{
		std::string Message(sqlite3* connection, std::string_view context)
		{
			return std::string(context) + ": " + (connection ? sqlite3_errmsg(connection) : "out of memory");
		}
	}

	Statement::Statement(sqlite3* connection, std::string_view sql)
		: connection(connection)
	{
		if (sqlite3_prepare_v2(connection, sql.data(), static_cast<int>(sql.size()), &statement, nullptr) != SQLITE_OK)
			throw DatabaseError(Message(connection, "Prepare failed"));
	}

	Statement::~Statement()
	{
		sqlite3_finalize(statement);
	}

	Statement::Statement(Statement&& other) noexcept
		: connection(other.connection), statement(other.statement)
	{
		other.statement = nullptr;
	}

	void Statement::Check(int result) const
	{
		if (result != SQLITE_OK)
			throw DatabaseError(Message(connection, "Bind failed"));
	}

	Statement& Statement::Bind(int index, std::string_view value)
	{
		Check(sqlite3_bind_text(statement, index, value.data(), static_cast<int>(value.size()), SQLITE_TRANSIENT));
		return *this;
	}

	Statement& Statement::Bind(int index, int value)
	{
		return Bind(index, static_cast<std::int64_t>(value));
	}

	Statement& Statement::Bind(int index, std::int64_t value)
	{
		Check(sqlite3_bind_int64(statement, index, value));
		return *this;
	}

	Statement& Statement::Bind(int index, double value)
	{
		Check(sqlite3_bind_double(statement, index, value));
		return *this;
	}

	Statement& Statement::BindNull(int index)
	{
		Check(sqlite3_bind_null(statement, index));
		return *this;
	}

	int Statement::ParameterCount() const
	{
		return sqlite3_bind_parameter_count(statement);
	}

	bool Statement::Step()
	{
		const int result = sqlite3_step(statement);
		if (result == SQLITE_ROW)
			return true;
		if (result == SQLITE_DONE)
			return false;
		throw DatabaseError(Message(connection, "Step failed"));
	}

	void Statement::Run()
	{
		while (Step())
		{
		}
	}

	void Statement::Reset()
	{
		sqlite3_reset(statement);
		sqlite3_clear_bindings(statement);
	}

	std::string Statement::Text(int column) const
	{
		const auto* text = reinterpret_cast<const char*>(sqlite3_column_text(statement, column));
		return text ? std::string(text, static_cast<std::size_t>(sqlite3_column_bytes(statement, column))) : std::string();
	}

	std::int64_t Statement::Int(int column) const
	{
		return sqlite3_column_int64(statement, column);
	}

	double Statement::Real(int column) const
	{
		return sqlite3_column_double(statement, column);
	}

	bool Statement::IsNull(int column) const
	{
		return sqlite3_column_type(statement, column) == SQLITE_NULL;
	}

	Connection::Connection(const std::filesystem::path& file)
	{
		const int flags = SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE | SQLITE_OPEN_FULLMUTEX;
		if (sqlite3_open_v2(ToUtf8(file).c_str(), &handle, flags, nullptr) != SQLITE_OK)
		{
			const std::string error = Message(handle, "Cannot open " + ToUtf8(file));
			sqlite3_close(handle);
			throw DatabaseError(error);
		}
		Execute("PRAGMA journal_mode=WAL;"
			"PRAGMA synchronous=NORMAL;"
			"PRAGMA foreign_keys=ON;"
			"PRAGMA busy_timeout=10000;"
			"PRAGMA temp_store=MEMORY;");
	}

	Connection::~Connection()
	{
		sqlite3_close(handle);
	}

	void Connection::Execute(std::string_view sql)
	{
		const std::string script(sql);
		char* error = nullptr;
		if (sqlite3_exec(handle, script.c_str(), nullptr, nullptr, &error) != SQLITE_OK)
		{
			const std::string message = error ? error : "unknown error";
			sqlite3_free(error);
			throw DatabaseError("Execute failed: " + message);
		}
	}

	Statement Connection::Prepare(std::string_view sql)
	{
		return Statement(handle, sql);
	}

	int Connection::Changes() const
	{
		return sqlite3_changes(handle);
	}

	Transaction::Transaction(Connection& connection)
		: connection(connection)
	{
		connection.Execute("BEGIN IMMEDIATE");
	}

	Transaction::~Transaction()
	{
		if (finished)
			return;
		try
		{
			connection.Execute("ROLLBACK");
		}
		catch (const DatabaseError&)
		{
			// Nothing left to undo; never throw from a destructor.
		}
	}

	void Transaction::Commit()
	{
		connection.Execute("COMMIT");
		finished = true;
	}

	Database::Database(std::filesystem::path file)
		: file(std::move(file))
	{
		if (this->file.has_parent_path())
			std::filesystem::create_directories(this->file.parent_path());
	}

	Connection& Database::ForThisThread()
	{
		std::lock_guard<std::mutex> lock(mutex);
		std::unique_ptr<Connection>& connection = connections[std::this_thread::get_id()];
		if (!connection)
			connection = std::make_unique<Connection>(file);
		return *connection;
	}
}

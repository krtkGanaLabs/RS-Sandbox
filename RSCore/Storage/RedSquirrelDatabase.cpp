#include "RedSquirrelDatabase.h"

#include <sqlite3.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <string_view>
#include <thread>
#include <utility>

#include "RedSquirrelDbWriter.h"
#include "RedSquirrelPaths.h"
#include "RedSquirrelSlowScope.h"
#include "RedSquirrelThreads.h"

namespace redsquirrel
{
	namespace
	{
		// How long this thread waits for another connection's write lock: 10 s, or what SetBusyBudgetForThisThread said
		// (the UI thread asks for less, so a frame never hangs on a long write; it gets "busy" and tries again).
		thread_local std::chrono::milliseconds busyBudget{ 10000 };
		thread_local std::chrono::steady_clock::time_point busySince;

		// SQLite's busy timeout sleeps longer and longer (up to 100 ms a try); this one tries every 2 ms. Timed by the clock, not by tries: a 2 ms sleep lasts up to
		// 15.6 ms on Windows.
		int RetrySoon(void*, int count)
		{
			const auto now = std::chrono::steady_clock::now();
			if (count == 0)
				busySince = now;
			if (now - busySince >= busyBudget)
				return 0;
			std::this_thread::sleep_for(std::chrono::milliseconds(2));
			return 1;
		}

		std::string Message(sqlite3* connection, std::string_view context)
		{
			if (connection != nullptr && (sqlite3_errcode(connection) & 0xff) == SQLITE_BUSY)
				return std::string(context) + ": the database is busy (another write is running); try again in a moment";
			return std::string(context) + ": " + (connection ? sqlite3_errmsg(connection) : "out of memory");
		}
	}

	Statement::Statement(sqlite3* connection, std::string_view sql)
		: connection(connection)
	{
		AssertNotUiThread("database");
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
		AssertNotUiThread("database");
		const char* sqlText = sqlite3_sql(statement);
		const SlowScope slow(sqlText != nullptr ? std::string_view(sqlText).substr(0, 40) : std::string_view("db.step"), SlowKind::Wait);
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
			sqlite3_close_v2(handle);   // v2: a statement still alive never keeps the file open
			throw DatabaseError(error);
		}
		// The busy handler first: switching to WAL can need a lock another connection holds for a moment.
		sqlite3_busy_handler(handle, RetrySoon, nullptr);
		try
		{
			Execute("PRAGMA journal_mode=WAL;"
				"PRAGMA synchronous=NORMAL;"
				"PRAGMA foreign_keys=ON;"
				"PRAGMA temp_store=MEMORY;");
		}
		catch (...)
		{
			// A damaged file fails here; no destructor runs for a throwing constructor, so close it now or the file stays locked (Windows).
			sqlite3_close_v2(handle);
			handle = nullptr;
			throw;
		}
	}

	Connection::Connection(const std::filesystem::path& file, bool readOnly)
	{
		if (!readOnly)
		{
			Connection opened(file);
			std::swap(handle, opened.handle);
			return;
		}
		if (sqlite3_open_v2(ToUtf8(file).c_str(), &handle, SQLITE_OPEN_READONLY | SQLITE_OPEN_FULLMUTEX, nullptr) != SQLITE_OK)
		{
			const std::string error = Message(handle, "Cannot open " + ToUtf8(file));
			sqlite3_close_v2(handle);   // v2: a statement still alive never keeps the file open
			handle = nullptr;
			throw DatabaseError(error);
		}
		sqlite3_busy_handler(handle, RetrySoon, nullptr);
		try
		{
			Execute("PRAGMA query_only=ON;");
		}
		catch (...)
		{
			sqlite3_close_v2(handle);   // as above: never leave a failed open holding the file
			handle = nullptr;
			throw;
		}
	}

	Connection::~Connection()
	{
		sqlite3_close_v2(handle);   // v2: a statement still alive never keeps the file open
	}

	void Connection::Execute(std::string_view sql)
	{
		AssertNotUiThread("database");
		const SlowScope slow(sql.substr(0, 40), SlowKind::Wait);
		const std::string script(sql);
		char* error = nullptr;
		if (sqlite3_exec(handle, script.c_str(), nullptr, nullptr, &error) != SQLITE_OK)
		{
			const std::string message = error ? error : "unknown error";
			sqlite3_free(error);
			if ((sqlite3_errcode(handle) & 0xff) == SQLITE_BUSY)
				throw DatabaseError(Message(handle, "Execute failed"));   // says "busy", so the UI can say so too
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

	void SetBusyBudgetForThisThread(std::chrono::milliseconds budget)
	{
		busyBudget = budget;
	}

	WriteParts::WriteParts(Connection& connection, std::chrono::milliseconds budget)
		: connection(connection), budget(budget)
	{
		transaction.emplace(connection);
		partStarted = std::chrono::steady_clock::now();
	}

	bool WriteParts::Boundary(bool force)
	{
		const auto ran = std::chrono::steady_clock::now() - partStarted;
		if (!transaction || (!force && ran < budget))
			return false;
		transaction->Commit();
		++parts;
		transaction.reset();   // the lock goes here
		// The part goes into the database file now, on this thread: otherwise the next small write would do it when
		// the log passes SQLite's checkpoint size, and wait for it.
		connection.Execute("PRAGMA wal_checkpoint(PASSIVE)");
		if (betweenParts)
			betweenParts();   // the short writes that queued up get their turn here
		transaction.emplace(connection);
		partStarted = std::chrono::steady_clock::now();
		return true;
	}

	void WriteParts::Commit()
	{
		if (!transaction)
			return;
		transaction->Commit();
		++parts;
		transaction.reset();
		if (parts > 1)
			connection.Execute("PRAGMA wal_checkpoint(PASSIVE)");   // a long write leaves no backlog for the next small one
	}

	void PendingWrites::Add(std::future<void> write)
	{
		std::lock_guard<std::mutex> lock(mutex);
		// Done ones go, so a store that writes every frame does not collect futures.
		writes.erase(std::remove_if(writes.begin(), writes.end(), [](std::future<void>& item)
		{
			return (item.wait_for(std::chrono::seconds(0)) == std::future_status::ready);
		}), writes.end());
		writes.push_back(std::move(write));
	}

	void PendingWrites::WaitAll()
	{
		std::vector<std::future<void>> waiting;
		{
			std::lock_guard<std::mutex> lock(mutex);
			waiting.swap(writes);
		}
		for (std::future<void>& write : waiting)
		{
			try
			{
				write.get();
			}
			catch (...)
			{
				// logged by the writer when it failed
			}
		}
	}

	Database::Database(std::filesystem::path file)
		: file(std::move(file))
	{
		if (this->file.has_parent_path())
			std::filesystem::create_directories(this->file.parent_path());
	}

	Database::~Database()
	{
		std::unique_ptr<DbWriter> ending;
		{
			std::lock_guard<std::mutex> lock(mutex);
			ending = std::move(writer);
		}
		ending.reset();   // runs what is queued; the connections close after it
	}

	void Database::LinkApp(Database& app)
	{
		appSide = &app;
		app.indexSide = this;
		attachedApp = app.File();
	}

	Connection& Database::ForThisThread()
	{
		const std::thread::id thread = std::this_thread::get_id();
		{
			std::lock_guard<std::mutex> lock(mutex);
			const auto found = connections.find(thread);
			if (found != connections.end())
				return *found->second;
		}
		// Opened without the lock: opening can wait on the file, and every other thread asks this map for its connection.
		auto opened = std::make_unique<Connection>(file);
		if (!attachedApp.empty())
		{
			std::string quoted;
			for (const char character : ToUtf8(attachedApp))
			{
				quoted.push_back(character);
				if (character == '\'')
					quoted.push_back('\'');
			}
			opened->Execute("ATTACH DATABASE '" + quoted + "' AS app");
		}
		std::lock_guard<std::mutex> lock(mutex);
		std::unique_ptr<Connection>& connection = connections[thread];
		if (!connection)
			connection = std::move(opened);
		return *connection;
	}

	Connection& Database::WriterConnection()
	{
		const std::thread::id thread = std::this_thread::get_id();
		{
			std::lock_guard<std::mutex> lock(mutex);
			const auto found = connections.find(thread);
			if (found != connections.end())
				return *found->second;
		}
		auto opened = std::make_unique<Connection>(file);   // no app.db attached: a write here locks only this file
		std::lock_guard<std::mutex> lock(mutex);
		std::unique_ptr<Connection>& connection = connections[thread];
		if (!connection)
			connection = std::move(opened);
		return *connection;
	}

	DbWriter& Database::Writer()
	{
		std::lock_guard<std::mutex> lock(mutex);
		if (!writer)
			writer = std::make_unique<DbWriter>(*this);
		return *writer;
	}

	void Database::RunBlocking(bool chunked, const char* label, const std::function<void(Connection&)>& work)
	{
		DbWriter& active = Writer();
		if (active.OnWriterThread())
		{
			work(ForThisThread());   // a store called from inside a write: inside the open transaction
			return;
		}
		std::future<void> done = (chunked ? active.WriteChunked(work, label) : active.Write(work, label));
		done.get();
	}

	std::future<void> Database::WriteAsync(const char* label, std::function<void(Connection&)> work)
	{
		DbWriter& active = Writer();
		if (active.OnWriterThread())
		{
			std::promise<void> finished;
			work(ForThisThread());
			finished.set_value();
			return finished.get_future();
		}
		return active.WriteDetached(std::move(work), label);
	}

	bool Database::YieldPoint(bool force)
	{
		return Writer().YieldPoint(force);
	}
}

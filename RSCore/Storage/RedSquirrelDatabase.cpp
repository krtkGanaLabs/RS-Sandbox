#include "RedSquirrelDatabase.h"

#include <sqlite3.h>

#include <atomic>
#include <chrono>
#include <cstdint>
#include <string_view>
#include <thread>
#include <utility>

#include "RedSquirrelPaths.h"
#include "RedSquirrelSlowScope.h"
#include "RedSquirrelThreads.h"

namespace redsquirrel
{
	namespace
	{
		// When a connection of this process last waited for the write lock. A long write (WriteParts) looks at it between
		// two units and lets the waiting one in first, so a small write never starves behind part after part.
		std::atomic<std::int64_t> lastBusyTicks{ 0 };
		// Counts the waits that began: a long write yields once to each, so a UI that writes every frame cannot keep it
		// yielding. The long writer's own waits are not counted.
		std::atomic<std::uint64_t> waitGeneration{ 0 };
		thread_local bool longWriter = false;

		std::int64_t Ticks()
		{
			return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
		}

		bool SomeoneWaits()
		{
			return (Ticks() - lastBusyTicks.load() < 30);
		}

		// How long this thread waits for another connection's write lock: 10 s, or what SetBusyBudgetForThisThread said
		// (the UI thread asks for less, so a frame never hangs on a long write; it gets "busy" and tries again).
		thread_local std::chrono::milliseconds busyBudget{ 10000 };
		thread_local std::chrono::steady_clock::time_point busySince;

		// SQLite's busy timeout sleeps longer and longer (up to 100 ms a try) and so misses the short gaps between the
		// parts of a long write; this one tries every 2 ms. Timed by the clock, not by tries: a 2 ms sleep lasts up to
		// 15.6 ms on Windows.
		int RetrySoon(void*, int count)
		{
			const auto now = std::chrono::steady_clock::now();
			if (!longWriter)
			{
				lastBusyTicks = Ticks();
				if (count == 0)
					++waitGeneration;
			}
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
		longWriter = true;
		yieldedGeneration = waitGeneration.load();
		transaction.emplace(connection);
		partStarted = std::chrono::steady_clock::now();
	}

	WriteParts::~WriteParts()
	{
		longWriter = false;
	}

	bool WriteParts::Boundary(bool force)
	{
		const auto ran = std::chrono::steady_clock::now() - partStarted;
		const std::uint64_t generation = waitGeneration.load();
		// A writer waiting that this write has not yielded to yet: let it in once at least 30 ms of work are done.
		const bool newWaiter = SomeoneWaits() && generation != yieldedGeneration;
		if (!transaction || (!force && ran < budget && !(newWaiter && ran >= std::chrono::milliseconds(30))))
			return false;
		transaction->Commit();
		++parts;
		transaction.reset();   // the lock goes here: a writer waiting for it gets its turn
		// The part goes into the database file now, on this thread: otherwise the next small write (the chat, a
		// setting, on the UI thread) would do it when the log passes SQLite's checkpoint size, and wait for it.
		connection.Execute("PRAGMA wal_checkpoint(PASSIVE)");
		// A writer that waited gets its turn before the next part: its busy handler retries every 2 ms.
		// Until it is in: its busy handler marks each try, and a try comes every 2 ms (about 16 ms on Windows, whose
		// sleeps are that coarse), so a quiet 30 ms means it got the lock. Never more than a fifth of a second.
		if (newWaiter)
		{
			yieldedGeneration = generation;
			const auto yielded = std::chrono::steady_clock::now();
			while (SomeoneWaits() && std::chrono::steady_clock::now() - yielded < std::chrono::milliseconds(40))
				std::this_thread::sleep_for(std::chrono::milliseconds(1));
		}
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

	Database::Database(std::filesystem::path file)
		: file(std::move(file))
	{
		if (this->file.has_parent_path())
			std::filesystem::create_directories(this->file.parent_path());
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
		std::lock_guard<std::mutex> lock(mutex);
		std::unique_ptr<Connection>& connection = connections[thread];
		if (!connection)
			connection = std::move(opened);
		return *connection;
	}
}

#pragma once

#include <chrono>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <future>
#include <memory>
#include <mutex>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <thread>
#include <type_traits>
#include <unordered_map>
#include <vector>

struct sqlite3;
struct sqlite3_stmt;

namespace redsquirrel
{
	class DatabaseError : public std::runtime_error
	{
	public:
		using std::runtime_error::runtime_error;
	};

	// One prepared SQL statement. Bind from 1, read columns from 0.
	class Statement
	{
	public:
		Statement(sqlite3* connection, std::string_view sql);
		~Statement();
		Statement(Statement&& other) noexcept;
		Statement& operator=(Statement&&) = delete;
		Statement(const Statement&) = delete;
		Statement& operator=(const Statement&) = delete;

		Statement& Bind(int index, std::string_view value);
		Statement& Bind(int index, int value);
		Statement& Bind(int index, std::int64_t value);
		Statement& Bind(int index, double value);
		Statement& BindNull(int index);
		int ParameterCount() const;   // the highest parameter number in the SQL

		bool Step();   // true while a row is ready
		void Run();    // to the end, for statements without rows
		void Reset();  // ready to bind and run again; keeps the compiled SQL

		std::string Text(int column) const;
		std::int64_t Int(int column) const;
		double Real(int column) const;
		bool IsNull(int column) const;

	private:
		void Check(int result) const;

		sqlite3* connection = nullptr;
		sqlite3_stmt* statement = nullptr;
	};

	// One open SQLite connection; use it from one thread only.
	class Connection
	{
	public:
		explicit Connection(const std::filesystem::path& file);
		// readOnly: an existing file opened as it is (no WAL switch, nothing written), e.g. a pack from a share.
		Connection(const std::filesystem::path& file, bool readOnly);
		~Connection();
		Connection(const Connection&) = delete;
		Connection& operator=(const Connection&) = delete;

		void Execute(std::string_view sql);   // one or more statements without rows
		Statement Prepare(std::string_view sql);
		int Changes() const;

	private:
		sqlite3* handle = nullptr;
	};

	// Rolls back unless committed, so an exception never leaves half a change.
	class Transaction
	{
	public:
		explicit Transaction(Connection& connection);
		~Transaction();
		Transaction(const Transaction&) = delete;
		Transaction& operator=(const Transaction&) = delete;

		void Commit();

	private:
		Connection& connection;
		bool finished = false;
	};

	// How long the calling thread waits for another connection's write lock before its statement fails as busy (default
	// 10 s). The UI thread sets a short one, so a frame shows "busy" instead of hanging behind a long write.
	void SetBusyBudgetForThisThread(std::chrono::milliseconds budget);

	// A long write cut into short transactions, so the other writes (the chat, the settings, the Atlas) wait a moment
	// instead of minutes. Call Boundary between two whole units (a file's rows): it commits once the open part has run
	// past the budget and begins the next one. What is not committed rolls back when this goes out of scope.
	// Used by the DbWriter, which runs the short writes that queued up in the gap between two parts (SetBetweenParts).
	class WriteParts
	{
	public:
		explicit WriteParts(Connection& connection, std::chrono::milliseconds budget = std::chrono::milliseconds(150));
		~WriteParts() = default;
		WriteParts(const WriteParts&) = delete;
		WriteParts& operator=(const WriteParts&) = delete;

		bool Boundary(bool force = false);   // true when it committed a part; force: commit now, whatever the budget
		void Commit();     // the last part
		int Parts() const { return parts; }
		// Runs after a part is committed (the write lock is free) and before the next one begins.
		void SetBetweenParts(std::function<void()> work) { betweenParts = std::move(work); }
		std::chrono::milliseconds RunningFor() const { return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - partStarted); }

	private:
		Connection& connection;
		std::chrono::milliseconds budget;
		std::optional<Transaction> transaction;
		std::chrono::steady_clock::time_point partStarted;
		int parts = 0;
		std::function<void()> betweenParts;
	};

	class DbWriter;

	// Writes that wait for each other's commit, so a read right after sees them (fire-and-forget writes of one store).
	class PendingWrites
	{
	public:
		void Add(std::future<void> write);
		void WaitAll();   // returns when the writes added so far are done; a failed one is ignored (it was logged)

	private:
		std::mutex mutex;
		std::vector<std::future<void>> writes;
	};

	// The database file with one connection per thread for reading (WAL lets indexing write while the chat reads),
	// and ONE writer thread that does every write (threading model, rule 2): Write, WriteChunked and WriteAsync send
	// the work to it. The work gets the writer's connection; it must not keep it. Called from the writer thread itself
	// (a store called from inside a write), the work runs at once, inside the open transaction.
	//
	// Two files make one app: index.db (files, symbols, graph, facts, runs) and app.db (settings, conversations, memory,
	// ADO copy, repositories). LinkApp ties them: the stores ask ForApp() and ForIndex() for the file their tables live
	// in, so a store built on either of the two works. The read connections of the index file also have app.db attached
	// (as "app") so older code that reads both with plain SQL keeps working; the writer connection never has.
	class Database
	{
	public:
		explicit Database(std::filesystem::path file);
		~Database();   // runs the queued writes, ends the writer thread, closes the connections

		Connection& ForThisThread();
		const std::filesystem::path& File() const { return file; }

		// The writer thread's own connection (no app.db attached). DbWriter only.
		Connection& WriterConnection();
		DbWriter& Writer();

		// Makes this the index file and `app` its small sibling. Call before any thread asks for a connection.
		void LinkApp(Database& app);
		Database& ForApp() { return (appSide != nullptr ? *appSide : *this); }
		Database& ForIndex() { return (indexSide != nullptr ? *indexSide : *this); }
		bool IsSplit() const { return (appSide != nullptr || indexSide != nullptr); }

		// Short write: waits for its commit, hands back what the work returned or throws what it threw. label: a literal.
		template <class Work>
		auto Write(const char* label, Work&& work)
		{
			return Run(false, label, work);
		}
		// Long write, in parts: the work calls YieldPoint between whole units so short writes get in between.
		template <class Work>
		auto WriteChunked(const char* label, Work&& work)
		{
			return Run(true, label, work);
		}
		// The fire-and-forget writes of this file that a read must see: the store adds them, a read waits for them.
		PendingWrites& Pending() { return pending; }
		// Fire-and-forget: queued, a failure is logged. The future is for a caller that wants to wait for the commit.
		std::future<void> WriteAsync(const char* label, std::function<void(Connection&)> work);
		// Inside a WriteChunked work: commits the open part when it ran long enough or `force` (an other write is waiting).
		bool YieldPoint(bool force = false);

	private:
		template <class Work>
		auto Run(bool chunked, const char* label, Work& work)
		{
			using Result = std::invoke_result_t<Work&, Connection&>;
			if constexpr (std::is_void_v<Result>)
			{
				RunBlocking(chunked, label, [&work](Connection& connection) { work(connection); });
			}
			else
			{
				std::optional<Result> result;
				RunBlocking(chunked, label, [&work, &result](Connection& connection) { result.emplace(work(connection)); });
				return std::move(*result);
			}
		}
		void RunBlocking(bool chunked, const char* label, const std::function<void(Connection&)>& work);

		std::filesystem::path file;
		std::mutex mutex;
		std::unordered_map<std::thread::id, std::unique_ptr<Connection>> connections;
		Database* appSide = nullptr;     // set on the index file
		Database* indexSide = nullptr;   // set on the app file
		std::filesystem::path attachedApp;   // the app file the read connections of the index file attach
		PendingWrites pending;
		std::unique_ptr<DbWriter> writer;
	};

	// The part-by-part commit of a long write for the stores: Boundary asks the writer to commit the open part (and
	// to run the short writes that are waiting), Commit does nothing (the writer commits the last part).
	class WriterParts
	{
	public:
		explicit WriterParts(Database& database) : database(database) {}
		bool Boundary(bool force = false)
		{
			const bool committed = database.YieldPoint(force);
			parts += (committed ? 1 : 0);
			return committed;
		}
		void Commit() {}
		int Parts() const { return (parts + 1); }

	private:
		Database& database;
		int parts = 0;
	};
}

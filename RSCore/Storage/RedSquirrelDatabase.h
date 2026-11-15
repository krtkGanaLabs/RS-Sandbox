#pragma once

#include <chrono>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <mutex>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <thread>
#include <unordered_map>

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

	// A long write cut into short transactions, so the other writers (the chat, the settings, the Atlas) wait a moment
	// instead of minutes. Call Boundary between two whole units (a file's rows): it commits once the open part has run
	// past the budget and begins the next one. What is not committed rolls back when this goes out of scope.
	class WriteParts
	{
	public:
		explicit WriteParts(Connection& connection, std::chrono::milliseconds budget = std::chrono::milliseconds(150));
		~WriteParts();
		WriteParts(const WriteParts&) = delete;
		WriteParts& operator=(const WriteParts&) = delete;

		bool Boundary(bool force = false);   // true when it committed a part; force: commit now, whatever the budget
		void Commit();     // the last part
		int Parts() const { return parts; }

	private:
		Connection& connection;
		std::chrono::milliseconds budget;
		std::optional<Transaction> transaction;
		std::chrono::steady_clock::time_point partStarted;
		int parts = 0;
		std::uint64_t yieldedGeneration = 0;   // the last waiter this write let in
	};

	// The database file with one connection per thread. WAL lets indexing write while the chat reads.
	class Database
	{
	public:
		explicit Database(std::filesystem::path file);

		Connection& ForThisThread();
		const std::filesystem::path& File() const { return file; }

	private:
		std::filesystem::path file;
		std::mutex mutex;
		std::unordered_map<std::thread::id, std::unique_ptr<Connection>> connections;
	};
}

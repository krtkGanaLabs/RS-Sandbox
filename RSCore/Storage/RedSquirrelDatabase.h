#pragma once

#include <cstdint>
#include <filesystem>
#include <memory>
#include <mutex>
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

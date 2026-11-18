#pragma once

// One log of everything RedSquirrel does outward and every action it takes: the processes it starts, the hosts it asks, the files
// it writes, the clipboard, the jobs it runs, the Run APACE program. Plan: "Action and network log" in RedSquirrel_OfflineOnline_Plan.
// Rules kept here:
//  - Entries are fed from the choke points only (the process starter, the ADO reader, WriteFileAtomic, the clipboard writer, the job
//    runner, the Run APACE runner), never from callers around them.
//  - What RedSquirrel asked for is logged, not what git or WebView2 do inside themselves.
//  - Secrets are hidden before an entry is kept (HideCredentials plus token/password/authorization values).
//  - ActionRecord() only takes a short lock and queues the entry; one writer thread appends one JSON line per entry to a file per day
//    in the log folder, so no caller (the UI thread above all) ever writes. A file over the size limit moves to a numbered sibling,
//    files older than the age limit are deleted.
//  - It stays on this PC: nothing here sends anything anywhere.
// Entries below the "detail" level (housekeeping such as settings and caches) are kept but hidden by the page's default filter.

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <string>
#include <thread>
#include <vector>

#include "nlohmann/json.hpp"

namespace redsquirrel
{
	enum class ActionSource { Person, Chain, Background };
	enum class ActionKind { Outbound, Process, File, Clipboard, Job, Ado, Git, Apace };
	enum class ActionLevel { Normal, Detail };

	struct ActionEntry
	{
		std::int64_t utcMillis = 0;       // 0 = now, filled in by ActionRecord
		int localOffsetMinutes = 0;       // local time minus UTC at that moment
		ActionSource source = ActionSource::Background;
		ActionKind kind = ActionKind::Process;
		ActionLevel level = ActionLevel::Normal;
		std::string target;               // host+path, program+args, or a file path
		std::string result;               // "ok", "exit 1", "refused: ...", "HTTP 200" ...
		std::int64_t durationMillis = 0;
		std::string note;                 // a short remark
	};

	const char* ActionSourceName(ActionSource source);
	const char* ActionKindName(ActionKind kind);
	const char* ActionLevelName(ActionLevel level);
	bool ActionSourceFromName(const std::string& name, ActionSource& source);
	bool ActionKindFromName(const std::string& name, ActionKind& kind);

	// The entry as one JSON line (no newline): t (UTC, ISO 8601 with ms), local (same moment with the local offset), source, kind, level,
	// target, result, ms, note. Secrets are hidden here too, so a line on the disk never holds one.
	nlohmann::json ActionEntryToJson(const ActionEntry& entry);
	bool ActionEntryFromJson(const nlohmann::json& line, ActionEntry& entry);
	// Secrets out of a text: scheme://user:secret@, "Authorization: ...", token=..., password=... Used on target, result and note.
	std::string HideActionSecrets(const std::string& text);

	// Who is asking, for the entries made on this thread: set by whoever starts the work (a chain job says Chain, a click says Person).
	// Without a scope, the UI thread is Person and every other thread is Background.
	class ActionSourceScope
	{
	public:
		explicit ActionSourceScope(ActionSource source);
		~ActionSourceScope();
		ActionSourceScope(const ActionSourceScope&) = delete;
		ActionSourceScope& operator=(const ActionSourceScope&) = delete;
	private:
		int previous;
	};
	ActionSource CurrentActionSource();

	// Housekeeping writes (settings, autosave, caches): entries made on this thread while the scope lives are kept at level Detail.
	class ActionQuietScope
	{
	public:
		ActionQuietScope();
		~ActionQuietScope();
		ActionQuietScope(const ActionQuietScope&) = delete;
		ActionQuietScope& operator=(const ActionQuietScope&) = delete;
	};

	// Entries made on this thread while the scope lives are dropped (the log's own files, the My runs file).
	class ActionSuppressScope
	{
	public:
		ActionSuppressScope();
		~ActionSuppressScope();
		ActionSuppressScope(const ActionSuppressScope&) = delete;
		ActionSuppressScope& operator=(const ActionSuppressScope&) = delete;
	};

	struct ActionLogSettings
	{
		std::filesystem::path folder;                       // empty = DefaultDataFolder() / "actions"
		std::size_t maxFileBytes = 5u * 1024u * 1024u;      // a day file over this moves to <name>.<n>.jsonl
		int maxAgeDays = 30;                                // older day files are deleted at start and at midnight
		std::size_t memoryEntries = 2000;                   // what ActionLogRecent can give
		std::function<std::int64_t()> clockMillis;          // tests; empty = the system clock
	};

	// Starts the writer thread, which prunes and rotates, then reads the newest day files back into memory. Any thread, once at start
	// (the app and the CLI); a second call changes the settings. Without it entries are only kept in memory.
	void ActionLogConfigure(const ActionLogSettings& settings);
	// Stops the writer after it has written everything queued. Runs by itself at exit.
	void ActionLogShutdown();
	// Returns once every entry recorded before the call is on the disk (tests, the export, program end).
	void ActionLogFlush();

	// Any thread, never blocks on the disk. Time, source and level are filled in when left at their defaults.
	void ActionRecord(ActionEntry entry);
	// A plain helper for the choke points: kind, target, result, duration (started from ActionClock()), note.
	void ActionRecordAt(ActionKind kind, const std::string& target, const std::string& result, std::chrono::steady_clock::time_point started,
		const std::string& note = {});
	inline std::chrono::steady_clock::time_point ActionClock() { return std::chrono::steady_clock::now(); }

	// The newest entries in memory, oldest first, at most maxCount. A copy: safe from the UI thread. The revision grows with every entry.
	std::vector<ActionEntry> ActionLogRecent(std::size_t maxCount = 2000);
	std::uint64_t ActionLogRevision();
	// The folder the writer appends to; empty when not configured.
	std::filesystem::path ActionLogFolder();
	// The writer thread's id (default-constructed when no writer runs): never the UI thread.
	std::thread::id ActionLogWriterThread();
	// Forgets the entries in memory (tests).
	void ActionLogClearMemory();

	// The remote host (and path) of a URL or scp-style address with the credentials left out: "dev.azure.com/org/project/_git/repo".
	std::string ActionHostOf(const std::string& address);
}

#pragma once

#include <atomic>
#include <cstdint>
#include <source_location>
#include <string>
#include <thread>
#include <vector>

namespace redsquirrel
{
	// Thread-affinity checks for the threading model (see RedSquirrel_ThreadingModel.md).
	//
	//   UI thread   : draws and posts; never does file, database, process or network IO.
	//   IO services : one owner thread each (database writer, git pool, ...); only the owner touches the resource.
	//
	// Checks sit at IO entry points: AssertNotUiThread("database"), ("process"), ("file"), ("network").
	// A service that owns a resource holds a ThreadOwner and calls owner.Assert("...") in its private functions.
	//
	// Mode (env REDSQUIRREL_THREAD_CHECKS = off | log | fail):
	//   off  : the checks cost one atomic load and do nothing.
	//   log  : one line "thread-check: <what> on <thread role> at <file:line>" to stderr and the log, once per
	//          (what, location); every violation is counted (ThreadCheckViolations).
	//   fail : like log, then std::abort() (for tests that expect the process to die).
	// Default without the variable: log in Debug builds, off in Release. The UI-script runner switches to log
	// (EnableThreadChecksForUiScript) unless the variable says otherwise.
	enum class ThreadCheckMode { Off, Log, Fail };

	// The thread that draws. Call once from main / app start, on that thread. Until it is called, both
	// AssertUiThread and AssertNotUiThread pass (nothing can be judged).
	void MarkUiThread();
	bool IsUiThread();

	// Optional label shown in the log line for the calling thread, e.g. "db writer", "git worker". Stored as the
	// pointer given: pass a string literal. Threads without one are "worker thread" (or "UI thread").
	void SetThreadRoleName(const char* name);

	// Violation when the caller is not the UI thread (AssertUiThread) or is the UI thread (AssertNotUiThread).
	// what: the kind of work, e.g. "database", "process", "file", "network".
	void AssertUiThread(const char* what, std::source_location where = std::source_location::current());
	void AssertNotUiThread(const char* what, std::source_location where = std::source_location::current());

	// Names the part of the UI that is running, so a violation says who asked for the IO and not only where the IO is.
	// Put `ScopedUiArea area("Home");` at the start of a place's Draw or of a big panel; areas nest and the innermost
	// one is recorded. The label must outlive the scope (pass a string literal). Cheap: a thread-local stack push.
	class ScopedUiArea
	{
	public:
		explicit ScopedUiArea(const char* label);
		~ScopedUiArea();
		ScopedUiArea(const ScopedUiArea&) = delete;
		ScopedUiArea& operator=(const ScopedUiArea&) = delete;
	};
	// The calling thread's innermost area label, or "" when none.
	const char* CurrentUiArea();

	// A small object a service holds. Bind() on the owner thread; Assert(what) from the service's private
	// functions checks the caller is that thread. Before Bind (or after Unbind) every caller passes.
	class ThreadOwner
	{
	public:
		void Bind();
		void Unbind();
		bool IsOwnerThread() const;   // true while unbound
		void Assert(const char* what, std::source_location where = std::source_location::current()) const;

	private:
		std::atomic<bool> bound{ false };
		std::atomic<std::thread::id> owner{};
	};

	ThreadCheckMode GetThreadCheckMode();
	void SetThreadCheckMode(ThreadCheckMode mode);   // tests; wins over the environment
	void EnableThreadChecksForUiScript();            // log, unless REDSQUIRREL_THREAD_CHECKS is set

	// Every violation so far (not only the distinct ones).
	std::uint64_t ThreadCheckViolations();

	struct ThreadCheckViolation
	{
		std::string what;
		std::string role;
		std::string file;
		int line = 0;
		std::uint64_t count = 0;
		std::string area;   // the innermost ScopedUiArea of the calling thread ("Home", "Settings"); empty when none
		std::string callers;   // Windows: the nearest callers outside the checked code ("Fn (file:line) < Fn2 (...)"); empty elsewhere
	};
	// The distinct violations (what, location), in first-seen order, with how often each happened.
	std::vector<ThreadCheckViolation> ThreadCheckViolationList();

	// Tests: forget the violations, the counter and (optionally) the UI thread mark.
	void ResetThreadChecksForTests(bool clearUiThread = true);
}

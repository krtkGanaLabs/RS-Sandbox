#include "RedSquirrelThreads.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <string>

#include "RedSquirrelLog.h"

namespace redsquirrel
{
	namespace
	{
		constexpr int kModeUnset = -1;

		std::atomic<int> modeValue{ kModeUnset };
		std::atomic<bool> uiMarked{ false };
		std::atomic<std::thread::id> uiThreadId{};
		std::atomic<std::uint64_t> violationCount{ 0 };
		thread_local const char* threadRoleName = nullptr;
		constexpr int kAreaDepthMax = 16;
		thread_local const char* areaStack[kAreaDepthMax] = {};
		thread_local int areaDepth = 0;

		std::mutex& ViolationMutex()
		{
			static std::mutex mutex;
			return mutex;
		}

		std::vector<ThreadCheckViolation>& Violations()
		{
			static std::vector<ThreadCheckViolation> list;
			return list;
		}

		// The environment variable's text, or empty (MSVC: _dupenv_s, getenv is C4996).
		std::string ThreadChecksEnvironment()
		{
#ifdef _WIN32
			char* value = nullptr;
			std::size_t length = 0;
			if (_dupenv_s(&value, &length, "REDSQUIRREL_THREAD_CHECKS") != 0 || value == nullptr)
				return {};
			std::string text(value);
			std::free(value);
			return text;
#else
			const char* value = std::getenv("REDSQUIRREL_THREAD_CHECKS");
			return (value != nullptr ? std::string(value) : std::string());
#endif
		}

		ThreadCheckMode ModeFromEnvironment()
		{
			const std::string text = ThreadChecksEnvironment();
			if (!text.empty())
			{
				if (text == "off")
					return ThreadCheckMode::Off;
				if (text == "log")
					return ThreadCheckMode::Log;
				if (text == "fail")
					return ThreadCheckMode::Fail;
			}
#ifdef NDEBUG
			return ThreadCheckMode::Off;
#else
			return ThreadCheckMode::Log;
#endif
		}

		bool EnvironmentNamesAMode()
		{
			const std::string text = ThreadChecksEnvironment();
			return (text == "off" || text == "log" || text == "fail");
		}

		bool CallerIsUiThread()
		{
			return (uiThreadId.load() == std::this_thread::get_id());
		}

		std::string RoleOfThisThread()
		{
			if (threadRoleName != nullptr)
				return threadRoleName;
			return (CallerIsUiThread() ? "UI thread" : "worker thread");
		}

		void Report(const char* what, const std::string& role, const std::source_location& where)
		{
			const ThreadCheckMode mode = GetThreadCheckMode();
			violationCount.fetch_add(1);
			const std::string file = where.file_name() != nullptr ? where.file_name() : "";
			const int line = static_cast<int>(where.line());
			const std::string area = CurrentUiArea();
			bool first = true;
			{
				std::lock_guard<std::mutex> lock(ViolationMutex());
				for (ThreadCheckViolation& known : Violations())
				{
					if (known.what == what && known.file == file && known.line == line && known.area == area)
					{
						++known.count;
						first = false;
						break;
					}
				}
				if (first)
					Violations().push_back({ what, role, file, line, 1, area });
			}
			if (first || mode == ThreadCheckMode::Fail)
			{
				const std::string text = "thread-check: " + std::string(what) + " on " + role + (area.empty() ? std::string() : " in " + area) + " at " + file + ":" + std::to_string(line);
				std::fprintf(stderr, "%s\n", text.c_str());
				std::fflush(stderr);
				if (mode != ThreadCheckMode::Fail)
					Log(LogLevel::Warning, text);
			}
			if (mode == ThreadCheckMode::Fail)
				std::abort();
		}
	}

	ScopedUiArea::ScopedUiArea(const char* label)
	{
		if (areaDepth < kAreaDepthMax)
			areaStack[areaDepth] = label;
		++areaDepth;   // deeper than the stack: counted, not stored
	}

	ScopedUiArea::~ScopedUiArea()
	{
		--areaDepth;
	}

	const char* CurrentUiArea()
	{
		if (areaDepth <= 0)
			return "";
		const int top = (areaDepth > kAreaDepthMax ? kAreaDepthMax : areaDepth) - 1;
		return (areaStack[top] != nullptr ? areaStack[top] : "");
	}

	void MarkUiThread()
	{
		uiThreadId.store(std::this_thread::get_id());
		uiMarked.store(true);
	}

	bool IsUiThread()
	{
		return (uiMarked.load() && CallerIsUiThread());
	}

	void SetThreadRoleName(const char* name)
	{
		threadRoleName = name;
	}

	ThreadCheckMode GetThreadCheckMode()
	{
		int value = modeValue.load(std::memory_order_relaxed);
		if (value == kModeUnset)
		{
			int expected = kModeUnset;
			modeValue.compare_exchange_strong(expected, static_cast<int>(ModeFromEnvironment()));
			value = modeValue.load(std::memory_order_relaxed);
		}
		return static_cast<ThreadCheckMode>(value);
	}

	void SetThreadCheckMode(ThreadCheckMode mode)
	{
		modeValue.store(static_cast<int>(mode));
	}

	void EnableThreadChecksForUiScript()
	{
		if (!EnvironmentNamesAMode())
			SetThreadCheckMode(ThreadCheckMode::Log);
	}

	void AssertUiThread(const char* what, std::source_location where)
	{
		if (GetThreadCheckMode() == ThreadCheckMode::Off || !uiMarked.load(std::memory_order_relaxed))
			return;
		if (!CallerIsUiThread())
			Report(what, RoleOfThisThread() + " (needs the UI thread)", where);
	}

	void AssertNotUiThread(const char* what, std::source_location where)
	{
		if (GetThreadCheckMode() == ThreadCheckMode::Off || !uiMarked.load(std::memory_order_relaxed))
			return;
		if (CallerIsUiThread())
			Report(what, "UI thread", where);
	}

	void ThreadOwner::Bind()
	{
		owner.store(std::this_thread::get_id());
		bound.store(true);
	}

	void ThreadOwner::Unbind()
	{
		bound.store(false);
		owner.store(std::thread::id{});
	}

	bool ThreadOwner::IsOwnerThread() const
	{
		return (!bound.load() || owner.load() == std::this_thread::get_id());
	}

	void ThreadOwner::Assert(const char* what, std::source_location where) const
	{
		if (GetThreadCheckMode() == ThreadCheckMode::Off)
			return;
		if (!IsOwnerThread())
			Report(what, RoleOfThisThread() + " (not the owner thread)", where);
	}

	std::uint64_t ThreadCheckViolations()
	{
		return violationCount.load();
	}

	std::vector<ThreadCheckViolation> ThreadCheckViolationList()
	{
		std::lock_guard<std::mutex> lock(ViolationMutex());
		return Violations();
	}

	void ResetThreadChecksForTests(bool clearUiThread)
	{
		{
			std::lock_guard<std::mutex> lock(ViolationMutex());
			Violations().clear();
		}
		violationCount.store(0);
		if (clearUiThread)
		{
			uiMarked.store(false);
			uiThreadId.store(std::thread::id{});
		}
	}
}

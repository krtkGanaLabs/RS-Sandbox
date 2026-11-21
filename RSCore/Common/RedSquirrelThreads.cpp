#include "RedSquirrelThreads.h"

#include <cstdio>
#include <cstdlib>
#include <cstdint>
#include <cstring>
#include <map>
#include <mutex>
#include <string>

#include "RedSquirrelLog.h"

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <dbghelp.h>
#pragma comment(lib, "dbghelp.lib")
#endif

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

		// Without a PDB the check's own frames cannot be told from the callers (they are only module+offset), so more frames are kept: the
		// first few are the check itself and the IO layer, the ones after them are the UI code that asked.
		[[maybe_unused]] constexpr int kCallerFramesMax = 8;

		// The nearest callers of the checked call, skipping the check itself and the IO layer it guards (Storage, Process, UserData,
		// Threads), so one database line reached from several places is told apart. Symbols come from the PDB next to the exe.
		std::string CallerChain()
		{
#ifdef _WIN32
			static std::mutex symbolMutex;
			std::lock_guard<std::mutex> lock(symbolMutex);
			static bool symbolsReady = false;
			HANDLE process = GetCurrentProcess();
			if (!symbolsReady)
			{
				SymSetOptions(SYMOPT_UNDNAME | SYMOPT_DEFERRED_LOADS | SYMOPT_LOAD_LINES);
				symbolsReady = (SymInitialize(process, nullptr, TRUE) != FALSE);
			}
			void* frames[32] = {};
			const USHORT captured = CaptureStackBackTrace(1, 32, frames, nullptr);
			// The same call path repeats thousands of times: symbolize each distinct path once.
			std::string pathKey;
			for (USHORT index = 0; index < captured && index < 12; ++index)
				pathKey += std::to_string(reinterpret_cast<std::uintptr_t>(frames[index])) + ",";
			static std::map<std::string, std::string> known;
			const auto cached = known.find(pathKey);
			if (cached != known.end())
				return cached->second;
			std::string chain;
			int kept = 0;
			alignas(SYMBOL_INFO) char buffer[sizeof(SYMBOL_INFO) + 256] = {};
			for (USHORT index = 0; index < captured && kept < kCallerFramesMax; ++index)
			{
				const DWORD64 address = reinterpret_cast<DWORD64>(frames[index]);
				SYMBOL_INFO* symbol = reinterpret_cast<SYMBOL_INFO*>(buffer);
				symbol->SizeOfStruct = sizeof(SYMBOL_INFO);
				symbol->MaxNameLen = 255;
				std::string name;
				std::string place;
				if (symbolsReady && SymFromAddr(process, address, nullptr, symbol))
				{
					name = symbol->Name;
					IMAGEHLP_LINE64 lineInfo = {};
					lineInfo.SizeOfStruct = sizeof(IMAGEHLP_LINE64);
					DWORD displacement = 0;
					if (SymGetLineFromAddr64(process, address, &displacement, &lineInfo) && lineInfo.FileName != nullptr)
					{
						const std::string fileName = lineInfo.FileName;
						const std::size_t slash = fileName.find_last_of("\\/");
						place = fileName.substr(slash == std::string::npos ? 0 : slash + 1) + ":" + std::to_string(lineInfo.LineNumber);
					}
				}
				else
				{
					// No symbols (no PDB next to the exe): still name the frame as module+offset so the line is never blank.
					HMODULE module = nullptr;
					if (!GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
							reinterpret_cast<LPCSTR>(frames[index]), &module) || module == nullptr)
						continue;
					char modulePath[MAX_PATH] = {};
					GetModuleFileNameA(module, modulePath, MAX_PATH);
					const std::string modulePathText = modulePath;
					const std::size_t slash = modulePathText.find_last_of("\\/");
					name = modulePathText.substr(slash == std::string::npos ? 0 : slash + 1);
					place = "+0x" + [&] { char hex[32] = {}; std::snprintf(hex, sizeof(hex), "%llx", static_cast<unsigned long long>(address - reinterpret_cast<DWORD64>(module))); return std::string(hex); }();
				}
				// The check itself and the IO layer it guards are not callers; a frame without line info is judged by its name.
				const bool checkedLayer = place.rfind("RedSquirrelThreads", 0) == 0 || place.rfind("RedSquirrelDatabase", 0) == 0 ||
					place.rfind("RedSquirrelProcess", 0) == 0 || place.rfind("RedSquirrelUserData.cpp", 0) == 0 ||
					name.find("CallerChain") != std::string::npos || name.find("::Report") != std::string::npos ||
					name.find("AssertNotUiThread") != std::string::npos || name.find("AssertUiThread") != std::string::npos ||
					name.find("ThreadOwner::Assert") != std::string::npos;
				if (checkedLayer)
					continue;
				if (!chain.empty())
					chain += " < ";
				chain += name + " (" + place + ")";
				++kept;
			}
			known[pathKey] = chain;
			return chain;
#else
			return {};
#endif
		}

		void Report(const char* what, const std::string& role, const std::source_location& where)
		{
			const ThreadCheckMode mode = GetThreadCheckMode();
			violationCount.fetch_add(1);
			const std::string file = where.file_name() != nullptr ? where.file_name() : "";
			const int line = static_cast<int>(where.line());
			const std::string area = CurrentUiArea();
			const std::string callers = CallerChain();
			bool first = true;
			{
				std::lock_guard<std::mutex> lock(ViolationMutex());
				for (ThreadCheckViolation& known : Violations())
				{
					if (known.what == what && known.file == file && known.line == line && known.area == area && known.callers == callers)
					{
						++known.count;
						first = false;
						break;
					}
				}
				if (first)
					Violations().push_back({ what, role, file, line, 1, area, callers });
			}
			if (first || mode == ThreadCheckMode::Fail)
			{
				const std::string text = "thread-check: " + std::string(what) + " on " + role + (area.empty() ? std::string() : " in " + area) + " at " + file + ":" + std::to_string(line) +
					(callers.empty() ? std::string() : " from " + callers);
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

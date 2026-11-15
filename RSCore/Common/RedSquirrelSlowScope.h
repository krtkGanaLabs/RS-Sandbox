#pragma once

#include <algorithm>
#include <chrono>
#include <string>
#include <string_view>
#include <vector>

namespace redsquirrel
{
	// Finds what makes a frame slow. The UI thread opens a frame with SlowFrames::Begin; named SlowScope objects on
	// that thread add their time to it; End says which scopes took the most. On every other thread (and outside a
	// frame) a SlowScope costs one thread_local flag check, so scopes can sit in shared code such as the database.
	class SlowFrames
	{
	public:
		struct Entry
		{
			std::string name;
			double milliseconds = 0.0;
			int calls = 0;
			bool waiting = false;   // a wait, lock or IO on this thread (a SlowKind::Wait scope), not drawing or computing
		};

		static void Begin()
		{
			State& state = Current();
			state.active = true;
			state.entries.clear();
			state.started = std::chrono::steady_clock::now();
		}

		// Ends the frame: its length in ms and its scopes, the slowest first.
		static double End(std::vector<Entry>& slowest, std::size_t most = 4)
		{
			State& state = Current();
			state.active = false;
			const double total = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - state.started).count();
			state.lastWait = Entry{};
			for (const Entry& entry : state.entries)
				if (entry.waiting && entry.milliseconds > state.lastWait.milliseconds)
					state.lastWait = entry;
			slowest = state.entries;
			std::sort(slowest.begin(), slowest.end(), [](const Entry& left, const Entry& right) { return left.milliseconds > right.milliseconds; });
			if (slowest.size() > most)
				slowest.resize(most);
			return total;
		}

		static bool Active() { return Current().active; }

		// The longest waiting scope (wait, lock, IO) of the frame that End closed last on this thread; an empty name when it had none.
		// Reads the frame's own measurement, so nothing needs to parse the log line.
		static Entry LastWait() { return Current().lastWait; }

		static void Add(std::string_view name, double milliseconds, bool waiting = false)
		{
			State& state = Current();
			for (Entry& entry : state.entries)
			{
				if (entry.name == name)
				{
					entry.milliseconds += milliseconds;
					++entry.calls;
					entry.waiting = entry.waiting || waiting;
					return;
				}
			}
			if (state.entries.size() < kMostNames)
				state.entries.push_back({ std::string(name), milliseconds, 1, waiting });
		}

	private:
		static constexpr std::size_t kMostNames = 64;

		struct State
		{
			bool active = false;
			std::chrono::steady_clock::time_point started;
			std::vector<Entry> entries;
			Entry lastWait;
		};

		static State& Current()
		{
			thread_local State state;
			return state;
		}
	};

	// What a scope spends its time on: Work is drawing and computing; Wait is a wait, a lock or IO on the UI thread
	// (the click-script runner counts a frame that is slow in a Wait scope as a freeze).
	enum class SlowKind { Work, Wait };

	// Times its own lifetime into the current frame. The name must stay valid until the scope ends (a literal, or a
	// string that outlives it). Only scopes of 1 ms and more are kept: the rest is not what freezes a window.
	class SlowScope
	{
	public:
		explicit SlowScope(std::string_view scopeName, SlowKind scopeKind = SlowKind::Work)
			: name(scopeName), kind(scopeKind), counted(SlowFrames::Active())
		{
			if (counted)
				started = std::chrono::steady_clock::now();
		}

		~SlowScope()
		{
			if (!counted)
				return;
			const double milliseconds = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - started).count();
			if (milliseconds >= 1.0)
				SlowFrames::Add(name, milliseconds, kind == SlowKind::Wait);
		}

		SlowScope(const SlowScope&) = delete;
		SlowScope& operator=(const SlowScope&) = delete;

	private:
		std::string_view name;
		SlowKind kind = SlowKind::Work;
		bool counted = false;
		std::chrono::steady_clock::time_point started;
	};
}

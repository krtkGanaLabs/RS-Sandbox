#pragma once

#include <atomic>
#include <exception>
#include <functional>
#include <utility>

#include "RedSquirrelUiBackground.h"

namespace redsquirrel
{
	// Work of a test hook (a do-action of a click script) that touches git or files: it runs on the UiBackground queue so
	// the frame goes on drawing, and the script runner waits (Busy) before its next step, so a script reads the same state
	// as when the hook ran on the UI thread. The work returns what must happen on the UI thread afterwards (or an empty
	// function); Busy stays true until that has run, so a continuation may start more work without a gap.
	class PendingWork
	{
	public:
		using Continuation = std::function<void()>;

		// UI thread.
		static void Post(std::function<Continuation()> work)
		{
			Counter().fetch_add(1);
			UiBackground::Instance().Post([work = std::move(work)]
			{
				Continuation after;
				try
				{
					after = work();
				}
				catch (const std::exception&)
				{
				}
				UiBackground::Instance().ToUi([after = std::move(after)]
				{
					if (after)
						after();
					Counter().fetch_sub(1);
				});
			});
		}

		// Any thread: some posted work, or its continuation, has not finished.
		static bool Busy() { return (Counter().load() > 0); }

	private:
		static std::atomic<int>& Counter()
		{
			static std::atomic<int> count{ 0 };
			return count;
		}
	};
}

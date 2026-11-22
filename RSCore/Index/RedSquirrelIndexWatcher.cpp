#include "RedSquirrelIndexWatcher.h"

#include <algorithm>
#include <cctype>
#include <chrono>

#include "RedSquirrelLog.h"
#include "RedSquirrelScanner.h"

namespace redsquirrel
{
	namespace
	{
		bool IsProjectFile(std::string relPath)
		{
			std::transform(relPath.begin(), relPath.end(), relPath.begin(),
				[](unsigned char character) { return static_cast<char>(std::tolower(character)); });
			for (const std::string_view suffix : { ".sln", ".vcxproj", ".vcxproj.filters" })
				if (relPath.size() >= suffix.size() && relPath.compare(relPath.size() - suffix.size(), suffix.size(), suffix) == 0)
					return true;
			return false;
		}

		double SteadySeconds()
		{
			return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
		}
	}

	namespace
	{
		struct WalkStopped {};   // the app is closing: a walk of a large tree ends here instead of keeping it open
	}

	IndexWatcher::IndexWatcher(std::filesystem::path root, FileRules rules, Callbacks callbacks, double settleSeconds,
		Clock clock, const std::atomic<bool>* cancel)
		: root(std::move(root)), rules(std::move(rules)), callbacks(std::move(callbacks)), settleSeconds(settleSeconds),
		clock(clock ? std::move(clock) : Clock(SteadySeconds))
	{
		try
		{
			TakeFingerprints(files, projects, cancel);
		}
		catch (const WalkStopped&)
		{
			stopped = true;   // cancelled while it first looked: it is never started
		}
	}

	IndexWatcher::~IndexWatcher()
	{
		Stop();
	}


	void IndexWatcher::TakeFingerprints(Fingerprint& foundFiles, Fingerprint& foundProjects, const std::atomic<bool>* cancel) const
	{
		ForEachFile(root, rules, [&](const std::filesystem::directory_entry& entry, const std::string& relPath)
		{
			if (stopped.load() || (cancel != nullptr && cancel->load()))
				throw WalkStopped{};
			const bool project = IsProjectFile(relPath);
			const bool indexed = rules.Accepts(relPath);
			if (!project && !indexed)
				return;
			std::error_code error;
			const auto stamp = std::make_pair(ModifiedNs(entry.path()), entry.file_size(error));
			if (project)
				foundProjects[relPath] = stamp;
			if (indexed)
				foundFiles[relPath] = stamp;
		});
	}

	void IndexWatcher::Poll()
	{
		const double now = clock();
		Fingerprint nowFiles;
		Fingerprint nowProjects;
		const auto started = std::chrono::steady_clock::now();
		try
		{
			TakeFingerprints(nowFiles, nowProjects);
		}
		catch (const WalkStopped&)
		{
			return;
		}
		const double seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - started).count();
		lastLookSeconds = seconds;
		// A slow look is said once every ten minutes, with how long the watcher now waits between looks.
		if (seconds > 1.0 && (!slowSaidAt || now - *slowSaidAt > 600.0))
		{
			slowSaidAt = now;
			Log(LogLevel::Warning, "Watching " + root.generic_string() + ": one look at " + std::to_string(nowFiles.size()) + " files took "
				+ std::to_string(seconds).substr(0, 5) + " s; looking every " + std::to_string(static_cast<int>(seconds * kSlowLookFactor + 0.5)) + " s");
		}
		if (nowFiles != files)
		{
			files = std::move(nowFiles);
			filesChangedAt = now;
		}
		if (nowProjects != projects)
		{
			projects = std::move(nowProjects);
			projectsChangedAt = now;
		}
		if (projectsChangedAt && now - *projectsChangedAt >= settleSeconds)
		{
			projectsChangedAt.reset();
			callbacks.projectsChanged();
		}
		if (filesChangedAt && now - *filesChangedAt >= settleSeconds && callbacks.filesChanged())
			filesChangedAt.reset();
	}

	void IndexWatcher::Start(double intervalSeconds)
	{
		if (thread.joinable())
		{
			thread.request_stop();
			thread.join();
		}
		if (stopped.load())
			return;   // stopped, or cancelled during its first look
		thread = std::jthread([this, intervalSeconds](std::stop_token stop)
		{
			std::unique_lock<std::mutex> lock(mutex);
			for (;;)
			{
				// A big tree that takes long to look at is looked at less often: the watcher never spends more than
				// about a fifth of its time walking the folder.
				const auto interval = std::chrono::duration<double>((std::max)(intervalSeconds, lastLookSeconds.load() * kSlowLookFactor));
				wake.wait_for(lock, stop, interval, [] { return false; });   // wakes early only to stop
				if (stop.stop_requested())
					return;
				lock.unlock();
				try
				{
					Poll();
				}
				catch (const std::exception& error)
				{
					Log(LogLevel::Warning, std::string("Watching the repository failed once: ") + error.what());
				}
				catch (...)
				{
					Log(LogLevel::Warning, "Watching the repository failed once: unknown error");   // not a std::exception: still must not end the process
				}
				lock.lock();
			}
		});
	}

	void IndexWatcher::Stop()
	{
		stopped = true;
		if (!thread.joinable())
			return;
		thread.request_stop();
		thread.join();
	}
}

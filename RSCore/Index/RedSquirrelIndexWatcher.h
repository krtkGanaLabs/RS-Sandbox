#pragma once

#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <map>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <utility>

#include "RedSquirrelFileRules.h"

namespace redsquirrel
{
	// Keeps the index current without being asked. It compares size and change time of the
	// files the index covers, waits until changes settle, then asks for an incremental run;
	// the hashes decide what is parsed again. Project files (.sln, .vcxproj, .filters) also
	// tell the UI to reload the Solution Explorer.
	class IndexWatcher
	{
	public:
		struct Callbacks
		{
			std::function<bool()> filesChanged;      // false when indexing is busy; asked again next poll
			std::function<void()> projectsChanged;
		};
		using Clock = std::function<double()>;      // seconds; replaceable for tests

		// The first look at the tree happens here; `cancel` (a TaskHub task's flag) ends it early, and the watcher then
		// never starts.
		IndexWatcher(std::filesystem::path root, FileRules rules, Callbacks callbacks, double settleSeconds,
			Clock clock = nullptr, const std::atomic<bool>* cancel = nullptr);
		bool Stopped() const { return stopped.load(); }
		~IndexWatcher();
		IndexWatcher(const IndexWatcher&) = delete;
		IndexWatcher& operator=(const IndexWatcher&) = delete;

		void Poll();   // one check; the thread calls it every interval
		void Start(double intervalSeconds);
		void Stop();

	private:
		using Fingerprint = std::map<std::string, std::pair<std::int64_t, std::uintmax_t>>;
		void TakeFingerprints(Fingerprint& files, Fingerprint& projects, const std::atomic<bool>* cancel = nullptr) const;
		std::atomic<bool> stopped{ false };   // set by Stop: any walk, the first one too, ends at the next file

		std::filesystem::path root;
		FileRules rules;
		Callbacks callbacks;
		double settleSeconds;
		Clock clock;
		Fingerprint files;
		Fingerprint projects;
		std::optional<double> filesChangedAt;
		static constexpr double kSlowLookFactor = 5.0;   // wait at least this many times one look's length
		std::atomic<double> lastLookSeconds{ 0.0 };      // how long the last look over the folder took
		std::optional<double> slowSaidAt;                // when a slow look was last logged
		std::optional<double> projectsChangedAt;

		std::mutex mutex;
		std::condition_variable_any wake;
		std::jthread thread;
	};
}

#include "RedSquirrelGitService.h"

#include <algorithm>
#include <cctype>
#include <deque>
#include <chrono>
#include <fstream>
#include <map>
#include <mutex>
#include <optional>
#include <set>
#include <utility>

#include "RedSquirrelThreads.h"

namespace redsquirrel
{
	namespace
	{
		ProcessResult Stopped()
		{
			ProcessResult result;
			result.errors = "git service stopped";
			return result;
		}
	}

	namespace
	{
		std::string CacheKey(const std::vector<std::string>& args, const ProcessEnvironment& environment)
		{
			std::string key;
			for (const std::string& argument : args)
			{
				key += argument;
				key += '\x1f';
			}
			for (const auto& [name, value] : environment)
				key += name + "=" + value + '\x1e';
			return key;
		}

		// The folder that holds HEAD, index and refs: root/.git, or where a ".git" file (worktree, submodule) points.
		std::filesystem::path GitFolderOf(const std::filesystem::path& root)
		{
			std::error_code error;
			const std::filesystem::path dotGit = root / ".git";
			if (std::filesystem::is_directory(dotGit, error))
				return dotGit;
			std::ifstream file(dotGit);
			std::string line;
			if (file && std::getline(file, line) && line.rfind("gitdir:", 0) == 0)
			{
				std::size_t start = 7;
				while (start < line.size() && line[start] == ' ')
					++start;
				while (!line.empty() && (line.back() == '\r' || line.back() == '\n'))
					line.pop_back();
				std::filesystem::path target(line.substr(start));
				return (target.is_absolute() ? target : (root / target));
			}
			return {};
		}

		// What the last full look at one repository's .git found: the folders under refs, and the stamps that look gave.
		struct RefsWatch
		{
			bool known = false;
			std::vector<std::filesystem::path> directories;   // every folder under refs (not the ref files in them)
			std::uint64_t quickStamp = 0;                     // the times of the top-level files and of those folders
			std::uint64_t stamp = 0;                          // the stamp of the full look
			std::filesystem::file_time_type newest = std::filesystem::file_time_type::min();
		};

		std::mutex refsWatchMutex;   // taken inside the service's cache lock, never the other way round
		std::map<std::string, RefsWatch>& RefsWatches()
		{
			static std::map<std::string, RefsWatch> watches;
			return watches;
		}

		// Changes when HEAD, the index, packed-refs, FETCH_HEAD or any folder under refs changes (a ref update renames a
		// file into its folder, which moves the folder's time). 0 when there is no .git.
		// Cheap: the refs tree is walked in full only the first time and after a change. A call that finds the times of the
		// top-level files and of the folders the last walk found all as before answers with the last stamp, without reading the
		// (maybe thousands of) ref files. A new or removed folder moves its parent's time, so that is a change and the next walk
		// finds the new list.
		// settling: something changed in the last 100 ms, so a result read now could still predate that change (the file
		// times are too coarse to tell); such a result is used but not kept.
		std::uint64_t StampOf(const std::filesystem::path& root, bool* settling = nullptr)
		{
			if (settling != nullptr)
				*settling = false;
			const std::filesystem::path folder = GitFolderOf(root);
			if (folder.empty())
			{
				if (settling != nullptr)
					*settling = true;   // no .git to watch: nothing is kept
				return 0;
			}
			constexpr std::uint64_t kSeed = 1469598103934665603ull;
			const auto mixInto = [](std::uint64_t& stamp, std::uint64_t value) { stamp = ((stamp ^ value) * 1099511628211ull); };
			std::lock_guard<std::mutex> lock(refsWatchMutex);
			RefsWatch& watch = RefsWatches()[folder.generic_string()];
			std::error_code error;
			const auto timeOf = [&error](const std::filesystem::path& path, std::filesystem::file_time_type& newest)
			{
				const auto time = std::filesystem::last_write_time(path, error);
				const std::uint64_t count = (error ? 0ull : static_cast<std::uint64_t>(time.time_since_epoch().count()));
				if (!error && time > newest)
					newest = time;
				error.clear();
				return count;
			};
			const auto topLevel = [&](std::uint64_t& stamp, std::filesystem::file_time_type& newest)
			{
				for (const char* name : { "HEAD", "index", "packed-refs", "FETCH_HEAD", "ORIG_HEAD", "MERGE_HEAD", "refs" })
					mixInto(stamp, timeOf(folder / name, newest));
			};
			std::uint64_t quick = kSeed;
			std::filesystem::file_time_type newest = std::filesystem::file_time_type::min();
			topLevel(quick, newest);
			for (const std::filesystem::path& directory : watch.directories)
				mixInto(quick, timeOf(directory, newest));
			if (!watch.known || quick != watch.quickStamp)
			{
				// Something changed (or the first look): the full walk, as before, and the folder list for the next calls.
				watch.directories.clear();
				std::uint64_t stamp = kSeed;
				newest = std::filesystem::file_time_type::min();
				topLevel(stamp, newest);
				std::filesystem::recursive_directory_iterator iterator(folder / "refs", std::filesystem::directory_options::skip_permission_denied, error);
				for (; !error && iterator != std::filesystem::recursive_directory_iterator(); iterator.increment(error))
				{
					std::error_code entryError;
					if (iterator->is_directory(entryError))
					{
						const auto time = iterator->last_write_time(entryError);
						mixInto(stamp, static_cast<std::uint64_t>(time.time_since_epoch().count()));
						if (time > newest)
							newest = time;
						watch.directories.push_back(iterator->path());
					}
				}
				error.clear();
				watch.stamp = stamp;
				std::uint64_t again = kSeed;
				std::filesystem::file_time_type ignored = std::filesystem::file_time_type::min();
				topLevel(again, ignored);
				for (const std::filesystem::path& directory : watch.directories)
					mixInto(again, timeOf(directory, ignored));
				watch.quickStamp = again;
				watch.newest = newest;
				watch.known = true;
			}
			else
				newest = watch.newest;
			if (settling != nullptr)
				*settling = (newest != std::filesystem::file_time_type::min() && std::filesystem::file_time_type::clock::now() - newest < std::chrono::milliseconds(100));
			return watch.stamp;
		}

		std::string NormalizedKey(const std::filesystem::path& root)
		{
			std::error_code error;
			std::filesystem::path normal = std::filesystem::weakly_canonical(root, error);
			if (error)
				normal = root.lexically_normal();
			std::string text = normal.generic_string();
			while (text.size() > 1 && text.back() == '/')
				text.pop_back();
#ifdef _WIN32
			std::transform(text.begin(), text.end(), text.begin(), [](unsigned char character) { return static_cast<char>(std::tolower(character)); });
#endif
			return text;
		}

		std::mutex registryMutex;
		std::map<std::string, std::shared_ptr<GitService>>& Registry()
		{
			static std::map<std::string, std::shared_ptr<GitService>> services;
			return services;
		}
	}

	bool GitCommandIsReadOnly(const std::vector<std::string>& args)
	{
		std::size_t at = 0;
		while (at < args.size() && !args[at].empty() && args[at][0] == '-')
		{
			if (args[at] == "-c" || args[at] == "-C")
				++at;   // takes a value
			++at;
		}
		if (at >= args.size())
			return false;
		const std::string& command = args[at];
		static const std::set<std::string> kReads = { "status", "log", "rev-parse", "for-each-ref", "rev-list", "diff", "diff-tree", "show", "cat-file",
			"merge-base", "show-ref", "ls-files", "ls-tree", "describe", "name-rev", "grep", "shortlog", "blame", "check-ref-format", "count-objects", "--version", "version" };
		if (kReads.count(command) != 0)
			return true;
		std::size_t plain = 0;
		bool listOnly = false;
		for (std::size_t index = at + 1; index < args.size(); ++index)
		{
			if (args[index].empty() || args[index][0] != '-')
				++plain;
			else if (args[index] == "--list" || args[index] == "--show-current" || args[index] == "get-url")
				listOnly = true;
		}
		if (command == "symbolic-ref")
			return (plain <= 1 && !std::any_of(args.begin() + static_cast<std::ptrdiff_t>(at), args.end(), [](const std::string& value) { return (value == "-d" || value == "--delete"); }));
		if (command == "remote")
			return (plain == 0 || (at + 1 < args.size() && args[at + 1] == "get-url"));
		if (command == "branch")
			return (plain == 0 && (listOnly || args.size() == at + 1));
		(void)listOnly;
		return false;
	}

	bool GitCommandIsCacheable(const std::vector<std::string>& args)
	{
		if (!GitCommandIsReadOnly(args))
			return false;
		std::size_t at = 0;
		while (at < args.size() && !args[at].empty() && args[at][0] == '-')
		{
			if (args[at] == "-c" || args[at] == "-C")
				++at;
			++at;
		}
		if (at >= args.size())
			return false;
		const std::string& command = args[at];
		// What depends on the working tree (edits to files) cannot be kept: .git does not change when a file is saved.
		if (command == "status" || command == "ls-files" || command == "grep" || command == "blame" || command == "describe" || command == "--version" || command == "version")
			return false;
		if (command == "diff")
			return std::any_of(args.begin() + static_cast<std::ptrdiff_t>(at), args.end(), [](const std::string& argument) { return (argument.find("..") != std::string::npos); });
		return true;
	}

	std::shared_ptr<GitService> GitServiceFor(const std::filesystem::path& root)
	{
		const std::string key = NormalizedKey(root);
		std::lock_guard<std::mutex> lock(registryMutex);
		std::map<std::string, std::shared_ptr<GitService>>& services = Registry();
		static std::deque<std::string> recentlyUsed;   // newest last
		recentlyUsed.erase(std::remove(recentlyUsed.begin(), recentlyUsed.end(), key), recentlyUsed.end());
		recentlyUsed.push_back(key);
		std::shared_ptr<GitService>& service = services[key];
		if (!service)
			service = std::make_shared<GitService>(root);
		std::shared_ptr<GitService> chosen = service;
		// Each service may hold up to three idle workers: forget the oldest roots (callers still using one keep it alive).
		constexpr std::size_t kMostRoots = 24;
		while (services.size() > kMostRoots && recentlyUsed.size() > 1)
		{
			services.erase(recentlyUsed.front());
			recentlyUsed.pop_front();
		}
		return chosen;
	}

	void GitInvalidateRepository(const std::filesystem::path& root)
	{
		std::shared_ptr<GitService> service;
		{
			std::lock_guard<std::mutex> lock(registryMutex);
			const auto found = Registry().find(NormalizedKey(root));
			if (found != Registry().end())
				service = found->second;
		}
		if (service)
			service->Invalidate();
	}

	void GitReleaseRepository(const std::filesystem::path& root)
	{
		const std::string key = NormalizedKey(root);
		const std::string below = (key.empty() || key.back() == '/' ? key : key + "/");
		std::vector<std::shared_ptr<GitService>> released;
		{
			std::lock_guard<std::mutex> lock(registryMutex);
			std::map<std::string, std::shared_ptr<GitService>>& services = Registry();
			for (auto it = services.begin(); it != services.end();)
			{
				if (it->first == key || it->first.compare(0, below.size(), below) == 0)
				{
					released.push_back(it->second);
					it = services.erase(it);
				}
				else
					++it;
			}
		}
		for (const std::shared_ptr<GitService>& service : released)
			service->StopCatFile();
	}

	void GitInvalidateAll()
	{
		std::vector<std::shared_ptr<GitService>> services;
		{
			std::lock_guard<std::mutex> lock(registryMutex);
			for (auto& [key, service] : Registry())
				services.push_back(service);
		}
		for (const std::shared_ptr<GitService>& service : services)
			service->Invalidate();
	}

	GitService::GitService(std::filesystem::path repositoryRoot, int workers, Runner runnerToUse)
		: root(std::move(repositoryRoot)), workerLimit(std::clamp(workers, 1, kMostWorkers)), runner(std::move(runnerToUse))
	{
		customRunner = static_cast<bool>(runner);
		repositoryStamp = StampOf(root);
	}

	GitService::~GitService()
	{
		std::deque<Task> abandoned;
		{
			std::lock_guard<std::mutex> lock(mutex);
			stopping = true;
			cancel.store(true);
			for (auto& queue : queues)
			{
				for (Task& task : queue)
					abandoned.push_back(std::move(task));
				queue.clear();
			}
		}
		wake.notify_all();
		for (Task& task : abandoned)
			task.done.set_value(Stopped());
		for (std::thread& worker : workers)
			worker.join();
		StopCatFile();
	}

	std::future<ProcessResult> GitService::Run(std::vector<std::string> args, GitPriority priority)
	{
		GitRequest request;
		request.args = std::move(args);
		return Submit(std::move(request), priority);
	}

	ProcessResult GitService::Execute(GitRequest request, GitPriority priority)
	{
		const bool reads = GitCommandIsReadOnly(request.args);
		ProcessResult result = Submit(std::move(request), priority).get();
		if (!reads)
			Invalidate();   // a command that may move refs or the index: nothing kept before it is safe
		return result;
	}

	ProcessResult GitService::Execute(std::vector<std::string> args, GitPriority priority)
	{
		GitRequest request;
		request.args = std::move(args);
		return Execute(std::move(request), priority);
	}

	ProcessResult GitService::ExecuteCached(std::vector<std::string> args, GitPriority priority)
	{
		GitRequest request;
		request.args = std::move(args);
		return ExecuteCached(std::move(request), priority);
	}

	ProcessResult GitService::ExecuteCached(GitRequest request, GitPriority priority)
	{
		std::vector<GitRequest> one;
		one.push_back(std::move(request));
		return ExecuteMany(std::move(one), priority, true).front();
	}

	std::vector<ProcessResult> GitService::ExecuteMany(std::vector<GitRequest> requests, GitPriority priority, bool cached)
	{
		std::vector<ProcessResult> results(requests.size());
		struct Pending
		{
			std::size_t index = 0;
			std::string key;
			bool keep = false;
			std::future<ProcessResult> future;
		};
		std::vector<Pending> pending;
		bool mutated = false;
		const bool settling = cached ? DropIfRepositoryChanged() : false;
		const std::uint64_t before = generation.load();
		for (std::size_t index = 0; index < requests.size(); ++index)
		{
			GitRequest& request = requests[index];
			const bool reads = GitCommandIsReadOnly(request.args);
			Pending entry;
			entry.index = index;
			// A read of the working tree (status) is kept only for the caller that allowed it, and only for that long.
			const bool shortLived = (cached && reads && request.input.empty() && request.reuseFor.count() > 0 && !GitCommandIsCacheable(request.args));
			entry.keep = (cached && reads && request.input.empty() && (shortLived || GitCommandIsCacheable(request.args)));
			if (entry.keep)
			{
				entry.key = CacheKey(request.args, request.environment);
				std::lock_guard<std::mutex> lock(cacheMutex);
				const auto found = cache.find(entry.key);
				if (found != cache.end() && found->second.generation == before
					&& (!shortLived || std::chrono::steady_clock::now() - found->second.storedAt <= request.reuseFor))
				{
					cacheHits.fetch_add(1);
					results[index] = found->second.result;
					continue;
				}
			}
			if (cached && reads)
			{
				// Optional locks off: a status must not rewrite the index (that would look like a change to the stamp, and
				// would fight the person's own git over index.lock).
				request.args.insert(request.args.begin(), "--no-optional-locks");
			}
			mutated = (mutated || !reads);
			entry.future = Submit(std::move(request), priority);
			pending.push_back(std::move(entry));
		}
		for (Pending& entry : pending)
		{
			results[entry.index] = entry.future.get();
			if (entry.keep && results[entry.index].Succeeded() && !settling)
			{
				std::lock_guard<std::mutex> lock(cacheMutex);
				if (generation.load() == before)   // not invalidated while it ran
					cache[entry.key] = CacheEntry{ before, results[entry.index], std::chrono::steady_clock::now() };
			}
		}
		if (mutated)
			Invalidate();   // a command that may move refs or the index: nothing kept before it is safe
		return results;
	}

	bool GitService::DropIfRepositoryChanged()
	{
		bool settling = false;
		const std::uint64_t now = StampOf(root, &settling);
		bool changed = false;
		{
			std::lock_guard<std::mutex> lock(cacheMutex);
			if (now != repositoryStamp)
			{
				repositoryStamp = now;
				changed = true;
			}
		}
		if (changed)
			Invalidate();
		return settling;
	}

	std::future<ProcessResult> GitService::Submit(GitRequest request, GitPriority priority)
	{
		Task task;
		task.request = std::move(request);
		std::future<ProcessResult> result = task.done.get_future();
		std::unique_lock<std::mutex> lock(mutex);
		if (stopping)
		{
			lock.unlock();
			task.done.set_value(Stopped());
			return result;
		}
		queues[static_cast<int>(priority)].push_back(std::move(task));
		// A worker is started only when more commands wait than workers are free and the limit is not reached.
		if (static_cast<int>(queues[0].size() + queues[1].size() + queues[2].size()) > idleWorkers && static_cast<int>(workers.size()) < workerLimit)
			workers.emplace_back([this] { WorkerLoop(); });
		lock.unlock();
		wake.notify_one();
		return result;
	}

	void GitService::Invalidate()
	{
		{
			std::lock_guard<std::mutex> lock(cacheMutex);
			generation.fetch_add(1);
			cache.clear();
			repositoryStamp = StampOf(root);
		}
		catStale.store(true);   // its refs may be old; objects by id stay valid, so it restarts on next use
	}

	std::size_t GitService::QueuedCount() const
	{
		std::lock_guard<std::mutex> lock(mutex);
		return (queues[0].size() + queues[1].size() + queues[2].size());
	}

	void GitService::WorkerLoop()
	{
		SetThreadRoleName("git worker");
		for (;;)
		{
			Task task;
			{
				std::unique_lock<std::mutex> lock(mutex);
				for (;;)
				{
					bool found = false;
					for (auto& queue : queues)
					{
						if (!queue.empty())
						{
							task = std::move(queue.front());
							queue.pop_front();
							found = true;
							break;
						}
					}
					if (found)
						break;
					if (stopping)
						return;
					++idleWorkers;
					wake.wait(lock);
					--idleWorkers;
				}
			}
			const int now = running.fetch_add(1) + 1;
			for (int peak = peakRunning.load(); now > peak && !peakRunning.compare_exchange_weak(peak, now);)
			{
			}
			spawns.fetch_add(1);
			try
			{
				if (customRunner)
					task.done.set_value(runner(task.request.args, cancel));
				else
				{
					const ProcessEnvironment environment = task.request.environment.empty() ? ProcessEnvironment{ { "LC_ALL", "C" } } : task.request.environment;
					task.done.set_value(RunProcess("git", task.request.args, root, task.request.input, task.request.timeout, environment, &cancel));
				}
			}
			catch (...)
			{
				task.done.set_exception(std::current_exception());
			}
			running.fetch_sub(1);
		}
	}
}

namespace redsquirrel
{
	void GitService::StopCatFile()
	{
		std::lock_guard<std::mutex> lock(catMutex);
		if (catFile)
			catFile->Stop();
		catFile.reset();
	}

	void GitService::KillCatFileForTest()
	{
		std::lock_guard<std::mutex> lock(catMutex);
		if (catFile)
			catFile->Stop();   // the object stays, no longer Running(): the next read restarts it
	}

	GitObject GitService::ReadObject(const std::string& spec)
	{
		GitObject object;
		if (spec.empty() || spec.find('\n') != std::string::npos || spec.front() == '-')
		{
			object.failed = true;
			return object;
		}
		std::lock_guard<std::mutex> lock(catMutex);
		if (cancel.load())
		{
			object.failed = true;
			return object;
		}
		constexpr std::chrono::seconds kWait(20);
		for (int attempt = 0; attempt < 2; ++attempt)
		{
			if (catFile && (catStale.load() || !catFile->Running()))
			{
				catFile->Stop();
				catFile.reset();
			}
			catStale.store(false);
			if (!catFile)
			{
				auto fresh = std::make_unique<ChildProcess>();
				fresh->KeepCarriageReturns(true);
				std::string error;
				if (!fresh->Start("git", { "cat-file", "--batch" }, root, error, false, { { "LC_ALL", "C" } }))
					break;
				catFile = std::move(fresh);
				catStarts.fetch_add(1);
				spawns.fetch_add(1);
			}
			bool broken = !catFile->WriteLine(spec);
			if (!broken)
			{
				const std::optional<std::string> header = catFile->ReadLine(kWait);
				if (!header.has_value())
					broken = true;
				else
				{
					// "<id> <type> <size>", or "<spec> missing" / "<spec> ambiguous"
					const std::size_t lastSpace = header->rfind(' ');
					const std::string tail = (lastSpace == std::string::npos ? std::string() : header->substr(lastSpace + 1));
					if (tail == "missing" || tail == "ambiguous")
						return object;
					const std::size_t typeSpace = (lastSpace == std::string::npos || lastSpace == 0 ? std::string::npos : header->rfind(' ', lastSpace - 1));
					if (lastSpace == std::string::npos || typeSpace == std::string::npos || tail.empty()
						|| tail.size() > 12 || tail.find_first_not_of("0123456789") != std::string::npos)
						broken = true;   // 12 digits is a terabyte: stoull would throw on more, and reserve would not be sane
					else
					{
						const std::size_t size = static_cast<std::size_t>(std::stoull(tail));
						object.type = header->substr(typeSpace + 1, lastSpace - typeSpace - 1);
						// The bytes arrive as lines: size bytes of content, then one line feed.
						std::string content;
						content.reserve((std::min<std::size_t>)(size, 1u << 24) + 1);
						while (!broken && content.size() < size + 1)
						{
							const std::optional<std::string> line = catFile->ReadLine(kWait);
							if (!line.has_value())
								broken = true;
							else
							{
								content += *line;
								content += '\n';
							}
						}
						if (!broken)
						{
							content.resize(size);
							object.content = std::move(content);
							object.found = true;
							return object;
						}
					}
				}
			}
			catFile->Stop();   // out of step or dead: start clean and ask once more
			catFile.reset();
			object = GitObject{};
		}
		object.failed = true;
		return object;
	}

	std::vector<GitObject> GitService::ReadObjectsOnce(const std::vector<std::string>& specs)
	{
		std::vector<GitObject> objects(specs.size());
		std::vector<std::size_t> asked;   // positions written to git, in order
		std::string request;
		for (std::size_t position = 0; position < specs.size(); ++position)
		{
			const std::string& spec = specs[position];
			if (spec.empty() || spec.find('\n') != std::string::npos || spec.find('\r') != std::string::npos || spec.front() == '-')
			{
				objects[position].failed = true;
				continue;
			}
			request += spec + "\n";
			asked.push_back(position);
		}
		if (asked.empty())
			return objects;
		GitRequest batch;
		batch.args = { "cat-file", "--batch" };
		batch.input = std::move(request);
		batch.timeout = std::chrono::seconds(120);
		const ProcessResult run = Execute(std::move(batch), GitPriority::Normal);   // the process ends before this returns
		std::size_t at = 0;
		bool broken = !run.Succeeded();
		for (const std::size_t position : asked)
		{
			GitObject& object = objects[position];
			if (broken)
			{
				object.failed = true;
				continue;
			}
			const std::size_t lineEnd = run.output.find('\n', at);
			if (lineEnd == std::string::npos)
			{
				broken = true;
				object.failed = true;
				continue;
			}
			const std::string header = run.output.substr(at, lineEnd - at);   // "<id> <type> <size>", or "<spec> missing" / "<spec> ambiguous"
			at = lineEnd + 1;
			const std::size_t lastSpace = header.rfind(' ');
			const std::string tail = (lastSpace == std::string::npos ? std::string() : header.substr(lastSpace + 1));
			if (tail == "missing" || tail == "ambiguous")
				continue;   // not found, not failed: as ReadObject
			const std::size_t typeSpace = ((lastSpace == std::string::npos || lastSpace == 0) ? std::string::npos : header.rfind(' ', lastSpace - 1));
			if (typeSpace == std::string::npos || tail.empty() || tail.size() > 12 || tail.find_first_not_of("0123456789") != std::string::npos)
			{
				broken = true;
				object.failed = true;
				continue;
			}
			const std::size_t size = static_cast<std::size_t>(std::stoull(tail));
			if (at + size + 1 > run.output.size())
			{
				broken = true;
				object.failed = true;
				continue;
			}
			object.type = header.substr(typeSpace + 1, lastSpace - typeSpace - 1);
			object.content = run.output.substr(at, size);
			object.found = true;
			at += size + 1;   // the content, then one line feed
		}
		return objects;
	}

	std::vector<GitObject> GitService::ReadObjects(const std::vector<std::string>& specs)
	{
		return ReadObjectsOnce(specs);
	}
}

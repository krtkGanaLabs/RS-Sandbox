#pragma once

#include <cstddef>
#include <exception>
#include <functional>
#include <future>
#include <map>
#include <mutex>
#include <string>
#include <utility>
#include <vector>

namespace redsquirrel
{
	// What a read-only git question answered: whether it succeeded and its text (stdout, or the error words).
	struct GitAnswer
	{
		bool ok = false;
		std::string text;
	};

	// One identical git question asked by two runs at the same moment (the page's load and Copy to agent's packet, both on one
	// branch) is run once: the second caller waits for the first one's answer instead of starting a second git process. Only while
	// the first is running: when it is done nothing is kept (a later question runs again), so a branch that moves is seen. scope
	// names the repository (its root). For the same read-only questions a GitRunCache is allowed for; never for a status or a
	// working-tree diff. A caller that joins waits as long as the first run takes. Any thread.
	inline GitAnswer JoinRunning(const std::string& scope, const std::vector<std::string>& arguments, const std::function<GitAnswer()>& run)
	{
		static std::mutex mutex;
		static std::map<std::pair<std::string, std::vector<std::string>>, std::shared_future<GitAnswer>> running;
		const std::pair<std::string, std::vector<std::string>> key{ scope, arguments };
		std::promise<GitAnswer> promise;
		std::shared_future<GitAnswer> first;
		{
			std::lock_guard<std::mutex> lock(mutex);
			const auto found = running.find(key);
			if (found != running.end())
				first = found->second;
			else
				running.emplace(key, promise.get_future().share());
		}
		if (first.valid())
			return first.get();   // waits outside the lock for the run that is already going
		try
		{
			GitAnswer answer = run();
			{
				std::lock_guard<std::mutex> lock(mutex);
				running.erase(key);
			}
			promise.set_value(answer);
			return answer;
		}
		catch (...)
		{
			{
				std::lock_guard<std::mutex> lock(mutex);
				running.erase(key);
			}
			promise.set_exception(std::current_exception());
			throw;
		}
	}

	// The answers of one run (one packet, one review): the same git arguments are answered once. Made at the start of a run and
	// handed down to what asks; it is not shared between runs, so a branch that moves later is seen by the next run. Only for
	// read-only commands whose inputs do not change during the run (commit ids, trees, a ref read once); never for a status or a
	// working-tree diff. Failures are kept too: the same question fails the same way. Any thread.
	class GitRunCache
	{
	public:
		// The kept answer of these arguments, else what `run` gives (kept). `run` is not called while the lock is held.
		GitAnswer Answer(const std::vector<std::string>& arguments, const std::function<GitAnswer()>& run)
		{
			{
				std::lock_guard<std::mutex> lock(mutex);
				const auto found = answers.find(arguments);
				if (found != answers.end())
				{
					++hitCount;
					return found->second;
				}
			}
			GitAnswer fresh = run();
			std::lock_guard<std::mutex> lock(mutex);
			return answers.emplace(arguments, std::move(fresh)).first->second;
		}

		// Whether these arguments already have a kept answer.
		bool Has(const std::vector<std::string>& arguments) const
		{
			std::lock_guard<std::mutex> lock(mutex);
			return (answers.find(arguments) != answers.end());
		}

		// Keeps an answer read some other way (one batch for many questions); an answer already kept stays.
		void Put(const std::vector<std::string>& arguments, GitAnswer answer)
		{
			std::lock_guard<std::mutex> lock(mutex);
			answers.emplace(arguments, std::move(answer));
		}

		std::size_t Hits() const
		{
			std::lock_guard<std::mutex> lock(mutex);
			return hitCount;
		}

	private:
		mutable std::mutex mutex;
		std::map<std::vector<std::string>, GitAnswer> answers;
		std::size_t hitCount = 0;
	};
}

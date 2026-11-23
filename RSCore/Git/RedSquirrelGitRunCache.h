#pragma once

#include <cstddef>
#include <functional>
#include <map>
#include <mutex>
#include <string>
#include <vector>

namespace redsquirrel
{
	// What a read-only git question answered: whether it succeeded and its text (stdout, or the error words).
	struct GitAnswer
	{
		bool ok = false;
		std::string text;
	};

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

#pragma once

#include <atomic>
#include <cstdint>
#include <memory>
#include <mutex>
#include <utility>
#include <version>

namespace redsquirrel
{
	// An immutable value one thread publishes and any thread reads (threading model, rule 4).
	//
	//   Snapshot<Rows> rows;
	//   rows.Publish(std::make_shared<const Rows>(Build()));   // a service thread
	//   auto current = rows.Get();                              // any thread; null before the first Publish
	//   if (rows.Version() != seen) { current = rows.Get(); seen = rows.Version(); }   // the UI, once a frame
	//
	// Never mutate what Get returns (it is const); publish a new one. Readers keep the pointer they have for as
	// long as they like. Version starts at 0 and grows by one per Publish; it never goes back, so "version
	// changed" means "fetch again". Reading Version first and then Get can return a newer value than the version
	// (never an older one), which at worst costs one extra refresh.
	// Implementation: std::atomic<std::shared_ptr> where the standard library has it, otherwise a mutex held only
	// for the pointer copy.
	template <class T>
	class Snapshot
	{
	public:
		void Publish(std::shared_ptr<const T> next)
		{
			Store(std::move(next));
			version.fetch_add(1, std::memory_order_release);
		}

		std::shared_ptr<const T> Get() const
		{
			return Load();
		}

		std::uint64_t Version() const
		{
			return version.load(std::memory_order_acquire);
		}

	private:
#if defined(__cpp_lib_atomic_shared_ptr) && __cpp_lib_atomic_shared_ptr >= 201711L
		void Store(std::shared_ptr<const T> next) { current.store(std::move(next)); }
		std::shared_ptr<const T> Load() const { return current.load(); }
		std::atomic<std::shared_ptr<const T>> current;
#else
		void Store(std::shared_ptr<const T> next)
		{
			{
				std::lock_guard<std::mutex> lock(mutex);
				current.swap(next);
			}
			// `next` now holds the old value and is released here, outside the lock.
		}
		std::shared_ptr<const T> Load() const
		{
			std::lock_guard<std::mutex> lock(mutex);
			return current;
		}
		mutable std::mutex mutex;
		std::shared_ptr<const T> current;
#endif
		std::atomic<std::uint64_t> version{ 0 };
	};
}

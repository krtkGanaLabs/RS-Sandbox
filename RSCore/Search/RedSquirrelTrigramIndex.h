#pragma once

#include <cstdint>
#include <mutex>
#include <shared_mutex>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace redsquirrel::grep
{
	// A per-root, in-memory prefilter for literal searches: for every file it has read it keeps a small Bloom filter of the
	// file's three-byte sequences (ASCII case-folded). A literal of three or more bytes whose sequences are not all in the
	// filter cannot occur in the file, so the file is skipped without being read. It never says "no" wrongly: a file that is
	// unknown, changed (mtime or size differ) or written in the last two seconds is always searched.
	// Filled lazily by the searches themselves (a file that was read is recorded), so the first search pays for the build.
	// Safe on any thread.
	class TrigramIndex
	{
	public:
		enum class Verdict { Unknown, No, Maybe };

		struct Stamp
		{
			std::int64_t modified = 0;   // file time ticks
			std::uint64_t size = 0;
			bool operator==(const Stamp& other) const { return (modified == other.modified && size == other.size); }
		};

		// The distinct, case-folded three-byte sequences of a literal; empty when it is shorter than three bytes.
		static std::vector<std::uint32_t> SequencesOf(std::string_view literal);

		// Reads the content (folding ASCII letters) and keeps the filter for this stamp.
		void Record(const std::string& relativePath, const Stamp& stamp, std::string_view content);
		Verdict Check(const std::string& relativePath, const Stamp& stamp, const std::vector<std::uint32_t>& sequences) const;

		void Forget(const std::string& relativePath);
		void Clear();
		std::size_t FileCount() const;
		std::size_t MemoryBytes() const;

	private:
		struct Entry
		{
			Stamp stamp;
			unsigned bitsLog2 = 10;
			std::vector<std::uint64_t> bits;
		};
		mutable std::shared_mutex mutex;
		std::unordered_map<std::string, Entry> entries;
	};
}

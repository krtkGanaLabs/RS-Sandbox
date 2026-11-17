#include "RedSquirrelTrigramIndex.h"

#include <algorithm>

namespace redsquirrel::grep
{
	namespace
	{
		unsigned char Fold(unsigned char letter)
		{
			return ((letter >= 'A' && letter <= 'Z') ? static_cast<unsigned char>(letter + ('a' - 'A')) : letter);
		}

		std::uint32_t Sequence(unsigned char first, unsigned char second, unsigned char third)
		{
			return ((static_cast<std::uint32_t>(first) << 16) | (static_cast<std::uint32_t>(second) << 8) | third);
		}

		std::uint32_t FirstBit(std::uint32_t sequence, unsigned bitsLog2)
		{
			return ((sequence * 0x9E3779B1u) >> (32u - bitsLog2));
		}

		std::uint32_t SecondBit(std::uint32_t sequence, unsigned bitsLog2)
		{
			return (((sequence ^ 0x5bd1e995u) * 0x85EBCA6Bu + 0x27d4eb2fu) >> (32u - bitsLog2));
		}

		unsigned BitsLog2For(std::size_t contentSize)
		{
			const std::size_t clamped = (std::clamp)(contentSize, static_cast<std::size_t>(512), static_cast<std::size_t>(65536));
			unsigned log2 = 9;
			while ((static_cast<std::size_t>(1) << log2) < clamped)
				++log2;
			return (log2 + 1);   // about two bits per byte of content
		}
	}

	std::vector<std::uint32_t> TrigramIndex::SequencesOf(std::string_view literal)
	{
		std::vector<std::uint32_t> sequences;
		for (std::size_t at = 0; at + 3 <= literal.size(); ++at)
			sequences.push_back(Sequence(Fold(static_cast<unsigned char>(literal[at])), Fold(static_cast<unsigned char>(literal[at + 1])),
				Fold(static_cast<unsigned char>(literal[at + 2]))));
		std::sort(sequences.begin(), sequences.end());
		sequences.erase(std::unique(sequences.begin(), sequences.end()), sequences.end());
		return sequences;
	}

	void TrigramIndex::Record(const std::string& relativePath, const Stamp& stamp, std::string_view content)
	{
		Entry entry;
		entry.stamp = stamp;
		entry.bitsLog2 = BitsLog2For(content.size());
		entry.bits.assign((static_cast<std::size_t>(1) << entry.bitsLog2) / 64, 0);
		for (std::size_t at = 0; at + 3 <= content.size(); ++at)
		{
			const std::uint32_t sequence = Sequence(Fold(static_cast<unsigned char>(content[at])), Fold(static_cast<unsigned char>(content[at + 1])),
				Fold(static_cast<unsigned char>(content[at + 2])));
			const std::uint32_t first = FirstBit(sequence, entry.bitsLog2);
			const std::uint32_t second = SecondBit(sequence, entry.bitsLog2);
			entry.bits[first >> 6] |= (static_cast<std::uint64_t>(1) << (first & 63));
			entry.bits[second >> 6] |= (static_cast<std::uint64_t>(1) << (second & 63));
		}
		std::unique_lock<std::shared_mutex> lock(mutex);
		entries[relativePath] = std::move(entry);
	}

	TrigramIndex::Verdict TrigramIndex::Check(const std::string& relativePath, const Stamp& stamp, const std::vector<std::uint32_t>& sequences) const
	{
		std::shared_lock<std::shared_mutex> lock(mutex);
		const auto found = entries.find(relativePath);
		if (found == entries.end() || !(found->second.stamp == stamp))
			return Verdict::Unknown;
		const Entry& entry = found->second;
		for (const std::uint32_t sequence : sequences)
		{
			const std::uint32_t first = FirstBit(sequence, entry.bitsLog2);
			const std::uint32_t second = SecondBit(sequence, entry.bitsLog2);
			const bool hasFirst = ((entry.bits[first >> 6] >> (first & 63)) & 1u) != 0;
			const bool hasSecond = ((entry.bits[second >> 6] >> (second & 63)) & 1u) != 0;
			if (!hasFirst || !hasSecond)
				return Verdict::No;
		}
		return Verdict::Maybe;
	}

	void TrigramIndex::Forget(const std::string& relativePath)
	{
		std::unique_lock<std::shared_mutex> lock(mutex);
		entries.erase(relativePath);
	}

	void TrigramIndex::Clear()
	{
		std::unique_lock<std::shared_mutex> lock(mutex);
		entries.clear();
	}

	std::size_t TrigramIndex::FileCount() const
	{
		std::shared_lock<std::shared_mutex> lock(mutex);
		return entries.size();
	}

	std::size_t TrigramIndex::MemoryBytes() const
	{
		std::shared_lock<std::shared_mutex> lock(mutex);
		std::size_t total = 0;
		for (const auto& [path, entry] : entries)
			total += (path.size() + entry.bits.size() * sizeof(std::uint64_t));
		return total;
	}
}

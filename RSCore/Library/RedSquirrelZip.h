#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace redsquirrel
{
	// A zip archive held in memory, as Word files are: the entry list from the central directory, and an
	// entry's bytes, stored or deflated. Enough for .docx; no encryption, no zip64, no spanning.
	class ZipReader
	{
	public:
		struct Entry
		{
			std::string name;
			std::uint16_t method = 0;   // 0 stored, 8 deflated
			std::uint32_t compressedSize = 0;
			std::uint32_t size = 0;
			std::uint32_t localHeader = 0;
		};

		// The archive's bytes; a reason in error when it is not a zip this reader understands.
		ZipReader(std::string bytes, std::string& error);

		const std::vector<Entry>& Entries() const { return entries; }
		std::optional<std::string> Read(const std::string& name, std::string& error) const;

		static constexpr std::uint32_t largestEntry = 64u * 1024u * 1024u;

	private:
		std::string bytes;
		std::vector<Entry> entries;
	};

	// Writes a zip with stored entries (no compression): what Publish needs for .docx, and what tests use to
	// make Word files. Names in the order added.
	class ZipWriter
	{
	public:
		void Add(const std::string& name, const std::string& content);
		std::string Finish();

	private:
		struct Written
		{
			std::string name;
			std::uint32_t crc = 0;
			std::uint32_t size = 0;
			std::uint32_t offset = 0;
		};
		std::string out;
		std::vector<Written> written;
	};

	std::uint32_t Crc32(const std::string& data);
}

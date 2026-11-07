#pragma once

#include <array>
#include <cstdint>
#include <filesystem>
#include <string>
#include <string_view>

namespace redsquirrel
{
	// File content hashes, so an unchanged file is never parsed twice.
	class Sha256
	{
	public:
		Sha256();
		void Update(std::string_view data);
		std::string HexDigest();

	private:
		void Compress(const std::uint8_t* block);

		std::array<std::uint32_t, 8> state{};
		std::array<std::uint8_t, 64> buffer{};
		std::size_t buffered = 0;
		std::uint64_t totalBytes = 0;
	};

	// Stable ids; the same algorithm the Python core used, so both share one database.
	class Blake2b
	{
	public:
		explicit Blake2b(std::size_t digestBytes = 32);
		void Update(std::string_view data);
		std::string HexDigest();

	private:
		void Compress(const std::uint8_t* block, bool last);

		std::array<std::uint64_t, 8> state{};
		std::array<std::uint8_t, 128> buffer{};
		std::size_t buffered = 0;
		std::uint64_t totalBytes = 0;
		std::size_t digestBytes;
	};

	// Empty when the file cannot be read.
	std::string Sha256OfFile(const std::filesystem::path& file);
}

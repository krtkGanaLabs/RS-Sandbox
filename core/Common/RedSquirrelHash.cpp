#include "RedSquirrelHash.h"

#include <fstream>
#include <vector>

namespace redsquirrel
{
	namespace
	{
		constexpr std::array<std::uint32_t, 64> kShaRounds = {
			0x428a2f98, 0x71374491, 0xb5c0fbcf, 0xe9b5dba5, 0x3956c25b, 0x59f111f1, 0x923f82a4, 0xab1c5ed5,
			0xd807aa98, 0x12835b01, 0x243185be, 0x550c7dc3, 0x72be5d74, 0x80deb1fe, 0x9bdc06a7, 0xc19bf174,
			0xe49b69c1, 0xefbe4786, 0x0fc19dc6, 0x240ca1cc, 0x2de92c6f, 0x4a7484aa, 0x5cb0a9dc, 0x76f988da,
			0x983e5152, 0xa831c66d, 0xb00327c8, 0xbf597fc7, 0xc6e00bf3, 0xd5a79147, 0x06ca6351, 0x14292967,
			0x27b70a85, 0x2e1b2138, 0x4d2c6dfc, 0x53380d13, 0x650a7354, 0x766a0abb, 0x81c2c92e, 0x92722c85,
			0xa2bfe8a1, 0xa81a664b, 0xc24b8b70, 0xc76c51a3, 0xd192e819, 0xd6990624, 0xf40e3585, 0x106aa070,
			0x19a4c116, 0x1e376c08, 0x2748774c, 0x34b0bcb5, 0x391c0cb3, 0x4ed8aa4a, 0x5b9cca4f, 0x682e6ff3,
			0x748f82ee, 0x78a5636f, 0x84c87814, 0x8cc70208, 0x90befffa, 0xa4506ceb, 0xbef9a3f7, 0xc67178f2,
		};

		constexpr std::array<std::uint64_t, 8> kBlakeStart = {
			0x6a09e667f3bcc908, 0xbb67ae8584caa73b, 0x3c6ef372fe94f82b, 0xa54ff53a5f1d36f1,
			0x510e527fade682d1, 0x9b05688c2b3e6c1f, 0x1f83d9abfb41bd6b, 0x5be0cd19137e2179,
		};

		constexpr std::uint8_t kBlakeOrder[10][16] = {
			{ 0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15 },
			{ 14, 10, 4, 8, 9, 15, 13, 6, 1, 12, 0, 2, 11, 7, 5, 3 },
			{ 11, 8, 12, 0, 5, 2, 15, 13, 10, 14, 3, 6, 7, 1, 9, 4 },
			{ 7, 9, 3, 1, 13, 12, 11, 14, 2, 6, 5, 10, 4, 0, 15, 8 },
			{ 9, 0, 5, 7, 2, 4, 10, 15, 14, 1, 11, 12, 6, 8, 3, 13 },
			{ 2, 12, 6, 10, 0, 11, 8, 3, 4, 13, 7, 5, 15, 14, 1, 9 },
			{ 12, 5, 1, 15, 14, 13, 4, 10, 0, 7, 6, 3, 9, 2, 8, 11 },
			{ 13, 11, 7, 14, 12, 1, 3, 9, 5, 0, 15, 4, 8, 6, 2, 10 },
			{ 6, 15, 14, 9, 11, 3, 0, 8, 12, 2, 13, 7, 1, 4, 10, 5 },
			{ 10, 2, 8, 4, 7, 6, 1, 5, 15, 11, 9, 14, 3, 12, 13, 0 },
		};

		std::uint32_t RotateRight(std::uint32_t value, int bits) { return ((value >> bits) | (value << (32 - bits))); }
		std::uint64_t RotateRight(std::uint64_t value, int bits) { return ((value >> bits) | (value << (64 - bits))); }

		std::string ToHex(const std::uint8_t* bytes, std::size_t count)
		{
			static const char digits[] = "0123456789abcdef";
			std::string hex;
			hex.reserve(count * 2);
			for (std::size_t index = 0; index < count; ++index)
			{
				hex.push_back(digits[bytes[index] >> 4]);
				hex.push_back(digits[bytes[index] & 0x0f]);
			}
			return hex;
		}
	}

	Sha256::Sha256()
	{
		state = { 0x6a09e667, 0xbb67ae85, 0x3c6ef372, 0xa54ff53a, 0x510e527f, 0x9b05688c, 0x1f83d9ab, 0x5be0cd19 };
	}

	void Sha256::Update(std::string_view data)
	{
		totalBytes += data.size();
		for (const char character : data)
		{
			buffer[buffered++] = static_cast<std::uint8_t>(character);
			if (buffered == buffer.size())
			{
				Compress(buffer.data());
				buffered = 0;
			}
		}
	}

	std::string Sha256::HexDigest()
	{
		const std::uint64_t totalBits = totalBytes * 8;
		const std::string_view one("\x80", 1);
		Update(one);
		const char zero = 0;
		while (buffered != 56)
			Update(std::string_view(&zero, 1));
		for (int shift = 56; shift >= 0; shift -= 8)
		{
			buffer[buffered++] = static_cast<std::uint8_t>(totalBits >> shift);
		}
		Compress(buffer.data());
		std::array<std::uint8_t, 32> digest{};
		for (std::size_t word = 0; word < state.size(); ++word)
			for (int byte = 0; byte < 4; ++byte)
				digest[word * 4 + byte] = static_cast<std::uint8_t>(state[word] >> (24 - byte * 8));
		return ToHex(digest.data(), digest.size());
	}

	void Sha256::Compress(const std::uint8_t* block)
	{
		std::array<std::uint32_t, 64> words{};
		for (int index = 0; index < 16; ++index)
			words[index] = (std::uint32_t(block[index * 4]) << 24) | (std::uint32_t(block[index * 4 + 1]) << 16) |
				(std::uint32_t(block[index * 4 + 2]) << 8) | std::uint32_t(block[index * 4 + 3]);
		for (int index = 16; index < 64; ++index)
		{
			const std::uint32_t low = RotateRight(words[index - 15], 7) ^ RotateRight(words[index - 15], 18) ^ (words[index - 15] >> 3);
			const std::uint32_t high = RotateRight(words[index - 2], 17) ^ RotateRight(words[index - 2], 19) ^ (words[index - 2] >> 10);
			words[index] = words[index - 16] + low + words[index - 7] + high;
		}
		std::array<std::uint32_t, 8> work = state;
		for (int index = 0; index < 64; ++index)
		{
			const std::uint32_t sumE = RotateRight(work[4], 6) ^ RotateRight(work[4], 11) ^ RotateRight(work[4], 25);
			const std::uint32_t choose = (work[4] & work[5]) ^ (~work[4] & work[6]);
			const std::uint32_t first = work[7] + sumE + choose + kShaRounds[index] + words[index];
			const std::uint32_t sumA = RotateRight(work[0], 2) ^ RotateRight(work[0], 13) ^ RotateRight(work[0], 22);
			const std::uint32_t majority = (work[0] & work[1]) ^ (work[0] & work[2]) ^ (work[1] & work[2]);
			work = { first + sumA + majority, work[0], work[1], work[2], work[3] + first, work[4], work[5], work[6] };
		}
		for (std::size_t index = 0; index < state.size(); ++index)
			state[index] += work[index];
	}

	Blake2b::Blake2b(std::size_t digestBytes)
		: digestBytes(digestBytes)
	{
		state = kBlakeStart;
		state[0] ^= 0x01010000 ^ digestBytes;
	}

	void Blake2b::Update(std::string_view data)
	{
		for (const char character : data)
		{
			if (buffered == buffer.size())
			{
				totalBytes += buffered;
				Compress(buffer.data(), false);   // the last block is only known in HexDigest
				buffered = 0;
			}
			buffer[buffered++] = static_cast<std::uint8_t>(character);
		}
	}

	std::string Blake2b::HexDigest()
	{
		totalBytes += buffered;
		std::fill(buffer.begin() + static_cast<std::ptrdiff_t>(buffered), buffer.end(), std::uint8_t(0));
		Compress(buffer.data(), true);
		std::array<std::uint8_t, 64> digest{};
		for (std::size_t index = 0; index < digest.size(); ++index)
			digest[index] = static_cast<std::uint8_t>(state[index / 8] >> (8 * (index % 8)));
		return ToHex(digest.data(), digestBytes);
	}

	void Blake2b::Compress(const std::uint8_t* block, bool last)
	{
		std::array<std::uint64_t, 16> message{};
		for (std::size_t word = 0; word < message.size(); ++word)
			for (int byte = 0; byte < 8; ++byte)
				message[word] |= std::uint64_t(block[word * 8 + byte]) << (8 * byte);
		std::array<std::uint64_t, 16> work{};
		for (int index = 0; index < 8; ++index)
		{
			work[index] = state[index];
			work[index + 8] = kBlakeStart[index];
		}
		work[12] ^= totalBytes;
		if (last)
			work[14] = ~work[14];
		const auto mix = [&](int a, int b, int c, int d, std::uint64_t x, std::uint64_t y)
		{
			work[a] = work[a] + work[b] + x;
			work[d] = RotateRight(work[d] ^ work[a], 32);
			work[c] = work[c] + work[d];
			work[b] = RotateRight(work[b] ^ work[c], 24);
			work[a] = work[a] + work[b] + y;
			work[d] = RotateRight(work[d] ^ work[a], 16);
			work[c] = work[c] + work[d];
			work[b] = RotateRight(work[b] ^ work[c], 63);
		};
		for (int round = 0; round < 12; ++round)
		{
			const std::uint8_t* order = kBlakeOrder[round % 10];
			mix(0, 4, 8, 12, message[order[0]], message[order[1]]);
			mix(1, 5, 9, 13, message[order[2]], message[order[3]]);
			mix(2, 6, 10, 14, message[order[4]], message[order[5]]);
			mix(3, 7, 11, 15, message[order[6]], message[order[7]]);
			mix(0, 5, 10, 15, message[order[8]], message[order[9]]);
			mix(1, 6, 11, 12, message[order[10]], message[order[11]]);
			mix(2, 7, 8, 13, message[order[12]], message[order[13]]);
			mix(3, 4, 9, 14, message[order[14]], message[order[15]]);
		}
		for (int index = 0; index < 8; ++index)
			state[index] ^= work[index] ^ work[index + 8];
	}

	std::string Sha256OfFile(const std::filesystem::path& file)
	{
		std::ifstream stream(file, std::ios::binary);
		if (!stream)
			return std::string();
		Sha256 hash;
		std::vector<char> chunk(1 << 16);
		while (stream.read(chunk.data(), static_cast<std::streamsize>(chunk.size())) || stream.gcount() > 0)
			hash.Update(std::string_view(chunk.data(), static_cast<std::size_t>(stream.gcount())));
		return hash.HexDigest();
	}
}

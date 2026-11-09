#include "RedSquirrelPng.h"

#include <algorithm>
#include <array>
#include <cstdint>
#include <fstream>
#include <string>

namespace redsquirrel
{
	namespace
	{
		// Bits go out least significant first, as deflate wants.
		class BitWriter
		{
		public:
			explicit BitWriter(std::vector<unsigned char>& out) : out(out) {}

			void Put(std::uint32_t value, int count)
			{
				buffer |= value << used;
				used += count;
				while (used >= 8)
				{
					out.push_back(static_cast<unsigned char>(buffer & 0xFFu));
					buffer >>= 8;
					used -= 8;
				}
			}

			// A Huffman code goes out most significant bit first.
			void PutCode(std::uint32_t code, int length)
			{
				std::uint32_t reversed = 0;
				for (int bit = 0; bit < length; ++bit)
					reversed |= ((code >> bit) & 1u) << (length - 1 - bit);
				Put(reversed, length);
			}

			void Flush()
			{
				if (used > 0)
					out.push_back(static_cast<unsigned char>(buffer & 0xFFu));
				buffer = 0;
				used = 0;
			}

		private:
			std::vector<unsigned char>& out;
			std::uint32_t buffer = 0;
			int used = 0;
		};

		void Literal(BitWriter& bits, int symbol)
		{
			if (symbol < 144)
				bits.PutCode(0x30u + static_cast<std::uint32_t>(symbol), 8);
			else if (symbol < 256)
				bits.PutCode(0x190u + static_cast<std::uint32_t>(symbol - 144), 9);
			else if (symbol < 280)
				bits.PutCode(static_cast<std::uint32_t>(symbol - 256), 7);
			else
				bits.PutCode(0xC0u + static_cast<std::uint32_t>(symbol - 280), 8);
		}

		constexpr std::array<int, 29> kLengthBase = { 3, 4, 5, 6, 7, 8, 9, 10, 11, 13, 15, 17, 19, 23, 27, 31, 35, 43, 51, 59, 67, 83, 99, 115,
			131, 163, 195, 227, 258 };
		constexpr std::array<int, 29> kLengthExtra = { 0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2, 2, 3, 3, 3, 3, 4, 4, 4, 4, 5, 5, 5, 5, 0 };
		constexpr std::array<int, 30> kDistanceBase = { 1, 2, 3, 4, 5, 7, 9, 13, 17, 25, 33, 49, 65, 97, 129, 193, 257, 385, 513, 769, 1025, 1537,
			2049, 3073, 4097, 6145, 8193, 12289, 16385, 24577 };
		constexpr std::array<int, 30> kDistanceExtra = { 0, 0, 0, 0, 1, 1, 2, 2, 3, 3, 4, 4, 5, 5, 6, 6, 7, 7, 8, 8, 9, 9, 10, 10, 11, 11, 12, 12,
			13, 13 };

		void Match(BitWriter& bits, int length, int distance)
		{
			int code = 28;
			while (kLengthBase[static_cast<std::size_t>(code)] > length)
				--code;
			Literal(bits, 257 + code);
			bits.Put(static_cast<std::uint32_t>(length - kLengthBase[static_cast<std::size_t>(code)]), kLengthExtra[static_cast<std::size_t>(code)]);
			int distanceCode = 29;
			while (kDistanceBase[static_cast<std::size_t>(distanceCode)] > distance)
				--distanceCode;
			bits.PutCode(static_cast<std::uint32_t>(distanceCode), 5);
			bits.Put(static_cast<std::uint32_t>(distance - kDistanceBase[static_cast<std::size_t>(distanceCode)]),
				kDistanceExtra[static_cast<std::size_t>(distanceCode)]);
		}

		// One fixed-code block with matches found through a hash of the next three bytes and a short chain.
		std::vector<unsigned char> Deflate(const std::vector<unsigned char>& data)
		{
			std::vector<unsigned char> out;
			BitWriter bits(out);
			bits.Put(1, 1);   // last block
			bits.Put(1, 2);   // fixed codes
			constexpr int kWindow = 32768;
			constexpr int kHashSize = 1 << 15;
			std::vector<int> head(kHashSize, -1);
			std::vector<int> previous(data.size(), -1);
			const auto hashAt = [&](std::size_t at)
			{
				return static_cast<int>(((data[at] << 10) ^ (data[at + 1] << 5) ^ data[at + 2]) & (kHashSize - 1));
			};
			std::size_t at = 0;
			while (at < data.size())
			{
				int bestLength = 0;
				int bestDistance = 0;
				if (at + 2 < data.size())
				{
					const int hash = hashAt(at);
					int candidate = head[static_cast<std::size_t>(hash)];
					for (int tries = 0; tries < 16 && candidate >= 0 && static_cast<int>(at) - candidate <= kWindow; ++tries)
					{
						const std::size_t limit = (std::min)(data.size() - at, std::size_t(258));
						std::size_t length = 0;
						while (length < limit && data[static_cast<std::size_t>(candidate) + length] == data[at + length])
							++length;
						if (static_cast<int>(length) > bestLength)
						{
							bestLength = static_cast<int>(length);
							bestDistance = static_cast<int>(at) - candidate;
							if (length == limit)
								break;
						}
						candidate = previous[static_cast<std::size_t>(candidate)];
					}
				}
				const std::size_t step = bestLength >= 3 ? static_cast<std::size_t>(bestLength) : 1;
				if (bestLength >= 3)
					Match(bits, bestLength, bestDistance);
				else
					Literal(bits, data[at]);
				for (std::size_t index = at; index < at + step && index + 2 < data.size(); ++index)
				{
					const int hash = hashAt(index);
					previous[index] = head[static_cast<std::size_t>(hash)];
					head[static_cast<std::size_t>(hash)] = static_cast<int>(index);
				}
				at += step;
			}
			Literal(bits, 256);   // end of block
			bits.Flush();
			return out;
		}

		std::uint32_t Crc(const unsigned char* data, std::size_t size, std::uint32_t crc = 0xFFFFFFFFu)
		{
			static const std::array<std::uint32_t, 256> table = []
			{
				std::array<std::uint32_t, 256> built{};
				for (std::uint32_t index = 0; index < 256; ++index)
				{
					std::uint32_t value = index;
					for (int bit = 0; bit < 8; ++bit)
						value = (value & 1u) ? 0xEDB88320u ^ (value >> 1) : value >> 1;
					built[index] = value;
				}
				return built;
			}();
			for (std::size_t index = 0; index < size; ++index)
				crc = table[(crc ^ data[index]) & 0xFFu] ^ (crc >> 8);
			return crc;
		}

		void PutBig(std::vector<unsigned char>& out, std::uint32_t value)
		{
			for (int shift = 24; shift >= 0; shift -= 8)
				out.push_back(static_cast<unsigned char>((value >> shift) & 0xFFu));
		}

		void Chunk(std::vector<unsigned char>& png, const char* type, const std::vector<unsigned char>& body)
		{
			PutBig(png, static_cast<std::uint32_t>(body.size()));
			std::vector<unsigned char> typed(type, type + 4);
			typed.insert(typed.end(), body.begin(), body.end());
			png.insert(png.end(), typed.begin(), typed.end());
			PutBig(png, Crc(typed.data(), typed.size()) ^ 0xFFFFFFFFu);
		}
	}

	bool WritePng(const std::filesystem::path& file, int width, int height, const std::vector<unsigned char>& rgb)
	{
		if (width <= 0 || height <= 0 || rgb.size() < static_cast<std::size_t>(width) * static_cast<std::size_t>(height) * 3)
			return false;
		// Each row behind filter 0; the rows go through zlib's frame: a header, the deflate stream, an Adler-32.
		const std::size_t rowBytes = static_cast<std::size_t>(width) * 3;
		std::vector<unsigned char> raw;
		raw.reserve((rowBytes + 1) * static_cast<std::size_t>(height));
		for (int row = 0; row < height; ++row)
		{
			raw.push_back(0);
			raw.insert(raw.end(), rgb.begin() + static_cast<long>(rowBytes * static_cast<std::size_t>(row)),
				rgb.begin() + static_cast<long>(rowBytes * static_cast<std::size_t>(row + 1)));
		}
		std::uint32_t sumA = 1;
		std::uint32_t sumB = 0;
		for (const unsigned char byte : raw)
		{
			sumA = (sumA + byte) % 65521u;
			sumB = (sumB + sumA) % 65521u;
		}
		std::vector<unsigned char> zlib = { 0x78, 0x01 };
		const std::vector<unsigned char> deflated = Deflate(raw);
		zlib.insert(zlib.end(), deflated.begin(), deflated.end());
		PutBig(zlib, (sumB << 16) | sumA);

		std::vector<unsigned char> png = { 0x89, 'P', 'N', 'G', '\r', '\n', 0x1A, '\n' };
		std::vector<unsigned char> header;
		PutBig(header, static_cast<std::uint32_t>(width));
		PutBig(header, static_cast<std::uint32_t>(height));
		header.insert(header.end(), { 8, 2, 0, 0, 0 });   // 8 bits, RGB
		Chunk(png, "IHDR", header);
		Chunk(png, "IDAT", zlib);
		Chunk(png, "IEND", {});
		std::error_code error;
		std::filesystem::create_directories(file.parent_path(), error);
		std::ofstream stream(file, std::ios::binary | std::ios::trunc);
		stream.write(reinterpret_cast<const char*>(png.data()), static_cast<std::streamsize>(png.size()));
		return static_cast<bool>(stream);
	}

	bool WriteThumbnail(const std::filesystem::path& file, int width, int height, const std::vector<unsigned char>& rgb, int widest)
	{
		if (width <= 0 || height <= 0)
			return false;
		const int step = (width + widest - 1) / widest;   // whole pixels skipped, each kept one the mean of its block
		const std::uint32_t smallWidth = static_cast<std::uint32_t>(width / step);
		const std::uint32_t smallHeight = static_cast<std::uint32_t>(height / step);
		std::vector<unsigned char> small(static_cast<std::size_t>(smallWidth) * smallHeight * 3);
		for (std::uint32_t row = 0; row < smallHeight; ++row)
			for (std::uint32_t column = 0; column < smallWidth; ++column)
				for (int channel = 0; channel < 3; ++channel)
				{
					unsigned int sum = 0;
					for (int down = 0; down < step; ++down)
						for (int across = 0; across < step; ++across)
							sum += rgb[(static_cast<std::size_t>(row * step + down) * width + column * step + across) * 3 + channel];
					small[(static_cast<std::size_t>(row) * smallWidth + column) * 3 + channel] = static_cast<unsigned char>(sum / (step * step));
				}
		std::ofstream stream(file, std::ios::binary);
		stream.write("RST1", 4);
		stream.write(reinterpret_cast<const char*>(&smallWidth), 4);
		stream.write(reinterpret_cast<const char*>(&smallHeight), 4);
		stream.write(reinterpret_cast<const char*>(small.data()), static_cast<std::streamsize>(small.size()));
		return (static_cast<bool>(stream));
	}
}

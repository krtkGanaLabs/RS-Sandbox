#include "RedSquirrelZip.h"

#include <array>
#include <cstdlib>
#include <utility>

// stb_image carries a small raw-deflate decoder; static here, so the app's own copy of stb_image does not clash.
#define STB_IMAGE_STATIC
#define STB_IMAGE_IMPLEMENTATION
#define STBI_NO_STDIO
#define STBI_ONLY_PNG
#include "stb/stb_image.h"

namespace redsquirrel
{
	namespace
	{
		std::uint32_t Read16(const std::string& bytes, std::size_t at)
		{
			return (static_cast<std::uint32_t>(static_cast<unsigned char>(bytes[at])) |
			        (static_cast<std::uint32_t>(static_cast<unsigned char>(bytes[at + 1])) << 8));
		}

		std::uint32_t Read32(const std::string& bytes, std::size_t at)
		{
			return (Read16(bytes, at) | (Read16(bytes, at + 2) << 16));
		}

		void Write16(std::string& out, std::uint32_t value)
		{
			out += static_cast<char>(value & 0xFF);
			out += static_cast<char>((value >> 8) & 0xFF);
		}

		void Write32(std::string& out, std::uint32_t value)
		{
			Write16(out, value & 0xFFFF);
			Write16(out, value >> 16);
		}
	}

	std::uint32_t Crc32(const std::string& data)
	{
		static const std::array<std::uint32_t, 256> table = []
		{
			std::array<std::uint32_t, 256> values{};
			for (std::uint32_t index = 0; index < 256; ++index)
			{
				std::uint32_t value = index;
				for (int bit = 0; bit < 8; ++bit)
					value = (value & 1u) ? 0xEDB88320u ^ (value >> 1) : value >> 1;
				values[index] = value;
			}
			return values;
		}();
		std::uint32_t crc = 0xFFFFFFFFu;
		for (const char letter : data)
			crc = table[(crc ^ static_cast<unsigned char>(letter)) & 0xFFu] ^ (crc >> 8);
		return (crc ^ 0xFFFFFFFFu);
	}

	ZipReader::ZipReader(std::string bytesToUse, std::string& error) : bytes(std::move(bytesToUse))
	{
		error.clear();
		// The end-of-central-directory record is in the last 64 KB + 22 bytes (a comment may follow it).
		const std::size_t smallest = 22;
		if (bytes.size() < smallest)
		{
			error = "not a zip archive";
			return;
		}
		std::size_t end = std::string::npos;
		const std::size_t lowest = bytes.size() > 65535 + smallest ? bytes.size() - 65535 - smallest : 0;
		for (std::size_t at = bytes.size() - smallest + 1; at-- > lowest;)
			if (Read32(bytes, at) == 0x06054b50u)
			{
				end = at;
				break;
			}
		if (end == std::string::npos)
		{
			error = "not a zip archive";
			return;
		}
		const std::uint32_t count = Read16(bytes, end + 10);
		std::size_t at = Read32(bytes, end + 16);
		for (std::uint32_t index = 0; index < count; ++index)
		{
			if (at + 46 > bytes.size() || Read32(bytes, at) != 0x02014b50u)
			{
				error = "damaged zip directory";
				entries.clear();
				return;
			}
			Entry entry;
			entry.method = static_cast<std::uint16_t>(Read16(bytes, at + 10));
			entry.compressedSize = Read32(bytes, at + 20);
			entry.size = Read32(bytes, at + 24);
			const std::uint32_t nameLength = Read16(bytes, at + 28);
			const std::uint32_t extraLength = Read16(bytes, at + 30);
			const std::uint32_t commentLength = Read16(bytes, at + 32);
			entry.localHeader = Read32(bytes, at + 42);
			if (at + 46 + nameLength > bytes.size())
			{
				error = "damaged zip directory";
				entries.clear();
				return;
			}
			entry.name = bytes.substr(at + 46, nameLength);
			entries.push_back(std::move(entry));
			at += 46 + nameLength + extraLength + commentLength;
		}
	}

	std::optional<std::string> ZipReader::Read(const std::string& name, std::string& error) const
	{
		error.clear();
		for (const Entry& entry : entries)
		{
			if (entry.name != name)
				continue;
			const std::size_t header = entry.localHeader;
			if (header + 30 > bytes.size() || Read32(bytes, header) != 0x04034b50u)
			{
				error = "damaged zip entry " + name;
				return std::nullopt;
			}
			const std::size_t start = header + 30 + Read16(bytes, header + 26) + Read16(bytes, header + 28);
			if (start + entry.compressedSize > bytes.size() || entry.size > largestEntry)
			{
				error = "zip entry " + name + " is damaged or too large";
				return std::nullopt;
			}
			if (entry.method == 0)
				return bytes.substr(start, entry.compressedSize);
			if (entry.method != 8)
			{
				error = "zip entry " + name + " uses a compression this reader does not know";
				return std::nullopt;
			}
			int length = 0;
			char* inflated = stbi_zlib_decode_noheader_malloc(bytes.data() + start, static_cast<int>(entry.compressedSize), &length);
			if (inflated == nullptr || length < 0 || static_cast<std::uint32_t>(length) != entry.size)
			{
				std::free(inflated);
				error = "zip entry " + name + " could not be inflated";
				return std::nullopt;
			}
			std::string content(inflated, static_cast<std::size_t>(length));
			std::free(inflated);
			return content;
		}
		error = "no " + name + " in the archive";
		return std::nullopt;
	}

	void ZipWriter::Add(const std::string& name, const std::string& content)
	{
		Written entry{ name, Crc32(content), static_cast<std::uint32_t>(content.size()), static_cast<std::uint32_t>(out.size()) };
		Write32(out, 0x04034b50u);
		Write16(out, 20);   // version needed
		Write16(out, 0x0800);   // names are UTF-8
		Write16(out, 0);    // stored
		Write32(out, 0);    // time and date
		Write32(out, entry.crc);
		Write32(out, entry.size);
		Write32(out, entry.size);
		Write16(out, static_cast<std::uint32_t>(name.size()));
		Write16(out, 0);
		out += name;
		out += content;
		written.push_back(std::move(entry));
	}

	std::string ZipWriter::Finish()
	{
		const std::uint32_t directory = static_cast<std::uint32_t>(out.size());
		for (const Written& entry : written)
		{
			Write32(out, 0x02014b50u);
			Write16(out, 20);
			Write16(out, 20);
			Write16(out, 0x0800);
			Write16(out, 0);
			Write32(out, 0);
			Write32(out, entry.crc);
			Write32(out, entry.size);
			Write32(out, entry.size);
			Write16(out, static_cast<std::uint32_t>(entry.name.size()));
			Write16(out, 0);
			Write16(out, 0);
			Write16(out, 0);
			Write16(out, 0);
			Write32(out, 0);
			Write32(out, entry.offset);
			out += entry.name;
		}
		const std::uint32_t directorySize = static_cast<std::uint32_t>(out.size()) - directory;
		Write32(out, 0x06054b50u);
		Write16(out, 0);
		Write16(out, 0);
		Write16(out, static_cast<std::uint32_t>(written.size()));
		Write16(out, static_cast<std::uint32_t>(written.size()));
		Write32(out, directorySize);
		Write32(out, directory);
		Write16(out, 0);
		written.clear();
		return std::exchange(out, std::string());
	}
}

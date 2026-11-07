#include "RedSquirrelBase64.h"

namespace redsquirrel
{
	namespace
	{
		constexpr char kDigits[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";

		int DigitValue(char digit)
		{
			if (digit >= 'A' && digit <= 'Z')
				return (digit - 'A');
			if (digit >= 'a' && digit <= 'z')
				return (digit - 'a' + 26);
			if (digit >= '0' && digit <= '9')
				return (digit - '0' + 52);
			return digit == '+' ? 62 : digit == '/' ? 63 : -1;
		}
	}

	std::string Base64(std::string_view bytes)
	{
		std::string encoded;
		encoded.reserve((bytes.size() + 2) / 3 * 4);
		for (size_t index = 0; index < bytes.size(); index += 3)
		{
			const size_t left = bytes.size() - index;
			const unsigned int chunk = (static_cast<unsigned char>(bytes[index]) << 16)
				| (left > 1 ? static_cast<unsigned char>(bytes[index + 1]) << 8 : 0)
				| (left > 2 ? static_cast<unsigned char>(bytes[index + 2]) : 0);
			encoded += kDigits[(chunk >> 18) & 63];
			encoded += kDigits[(chunk >> 12) & 63];
			encoded += left > 1 ? kDigits[(chunk >> 6) & 63] : '=';
			encoded += left > 2 ? kDigits[chunk & 63] : '=';
		}
		return encoded;
	}

	std::optional<std::string> FromBase64(std::string_view text)
	{
		if (text.size() % 4 != 0)
			return std::nullopt;
		std::string bytes;
		bytes.reserve(text.size() / 4 * 3);
		for (size_t index = 0; index < text.size(); index += 4)
		{
			const bool lastGroup = index + 4 == text.size();
			const int padding = lastGroup ? (text[index + 3] == '=') + (text[index + 2] == '=') : 0;
			unsigned int chunk = 0;
			for (int offset = 0; offset < 4; ++offset)
			{
				const int value = offset >= 4 - padding ? 0 : DigitValue(text[index + offset]);
				if (value < 0)
					return std::nullopt;
				chunk = (chunk << 6) | static_cast<unsigned int>(value);
			}
			bytes += static_cast<char>((chunk >> 16) & 255);
			if (padding < 2)
				bytes += static_cast<char>((chunk >> 8) & 255);
			if (padding < 1)
				bytes += static_cast<char>(chunk & 255);
		}
		return bytes;
	}
}

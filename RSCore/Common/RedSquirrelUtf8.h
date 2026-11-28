#pragma once

#include <cstddef>
#include <string>

// Small UTF-8 helpers for text that is cut to fit or read from files of unknown encoding: a cut never splits a
// character, and bytes that are not UTF-8 (a Windows-1252 file) become U+FFFD instead of breaking a JSON answer.
namespace redsquirrel
{
	// The length of the valid UTF-8 sequence starting at text[at]; 0 when the bytes there are not one.
	inline std::size_t Utf8SequenceLength(const std::string& text, std::size_t at)
	{
		const unsigned char lead = static_cast<unsigned char>(text[at]);
		std::size_t length = 0;
		if (lead < 0x80)
			return 1;
		if (lead >= 0xC2 && lead <= 0xDF)
			length = 2;
		else if (lead >= 0xE0 && lead <= 0xEF)
			length = 3;
		else if (lead >= 0xF0 && lead <= 0xF4)
			length = 4;
		else
			return 0;
		if (at + length > text.size())
			return 0;
		for (std::size_t next = 1; next < length; ++next)
			if ((static_cast<unsigned char>(text[at + next]) & 0xC0) != 0x80)
				return 0;
		return length;
	}

	// The text with every byte that is not part of valid UTF-8 replaced by U+FFFD.
	inline std::string ValidUtf8(const std::string& text)
	{
		std::string clean;
		clean.reserve(text.size());
		for (std::size_t at = 0; at < text.size();)
		{
			const std::size_t length = Utf8SequenceLength(text, at);
			if (length == 0)
			{
				clean += "\xEF\xBF\xBD";
				++at;
				continue;
			}
			clean.append(text, at, length);
			at += length;
		}
		return clean;
	}

	// The longest prefix of at most maxBytes bytes that ends on a character boundary.
	inline std::string Utf8Prefix(const std::string& text, std::size_t maxBytes)
	{
		if (text.size() <= maxBytes)
			return text;
		std::size_t end = maxBytes;
		while (end > 0 && (static_cast<unsigned char>(text[end - 1]) & 0xC0) == 0x80)
			--end;
		return text.substr(0, end);
	}

	// At most maxBytes bytes ending with "..." when cut, preferring to cut at a space; never inside a character.
	inline std::string Utf8Shorten(const std::string& text, std::size_t maxBytes)
	{
		if (text.size() <= maxBytes || maxBytes <= 3)
			return (text.size() <= maxBytes ? text : Utf8Prefix(text, maxBytes));
		std::string cut = Utf8Prefix(text, maxBytes - 3);
		if (const std::size_t space = cut.rfind(' '); space != std::string::npos && space > cut.size() / 2)
			cut.resize(space);
		return (cut + "...");
	}

	// The longest prefix (with "..." when cut) whose measured width fits: a binary search over character
	// boundaries, so a long text costs a handful of measurements. measure(text) gives a width.
	template <typename Measure>
	std::string Utf8Fit(const std::string& text, float room, const Measure& measure)
	{
		if (measure(text) <= room)
			return text;
		std::size_t low = 0;
		std::size_t high = text.size();
		while (low < high)
		{
			const std::size_t middle = (low + high + 1) / 2;
			if (measure(Utf8Prefix(text, middle) + "...") <= room)
				low = middle;
			else
				high = middle - 1;
		}
		return (Utf8Prefix(text, low) + "...");
	}
}

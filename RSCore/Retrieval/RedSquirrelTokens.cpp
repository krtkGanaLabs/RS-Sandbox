#include "RedSquirrelTokens.h"

#include <cctype>

namespace redsquirrel
{
	int EstimateTokens(std::string_view text)
	{
		int tokens = 0;
		int word = 0;
		for (const char character : text)
		{
			const unsigned char code = static_cast<unsigned char>(character);
			if (std::isalnum(code) || character == '_' || code >= 0x80)
			{
				++word;
				continue;
			}
			tokens += (word + 3) / 4;
			word = 0;
			if (character == '\n' || !std::isspace(code))
				++tokens;
		}
		return (tokens + (word + 3) / 4);
	}
}

#pragma once

#include <optional>
#include <string>
#include <string_view>

namespace redsquirrel
{
	std::string Base64(std::string_view bytes);
	// nullopt when the text is not Base64.
	std::optional<std::string> FromBase64(std::string_view text);
}

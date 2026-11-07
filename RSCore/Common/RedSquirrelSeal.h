#pragma once

#include <optional>
#include <string>
#include <string_view>

namespace redsquirrel
{
	// Text that only this person on this machine can read again: Windows DPAPI (CryptProtectData),
	// which needs no key of our own. Where there is no DPAPI the text stays as it is and the log's file
	// permissions keep it private.
	bool CanSeal();
	std::string Seal(std::string_view text);                     // "dpapi:<base64>", or the text itself without DPAPI
	std::optional<std::string> Unseal(std::string_view sealed);  // nullopt when sealed by someone else or broken
}

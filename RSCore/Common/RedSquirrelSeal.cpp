#include "RedSquirrelSeal.h"

#include "RedSquirrelBase64.h"

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <wincrypt.h>   // CryptProtectData; windows.h leaves it out under WIN32_LEAN_AND_MEAN
#endif

namespace redsquirrel
{
	namespace
	{
		constexpr std::string_view kPrefix = "dpapi:";
	}

	bool CanSeal()
	{
#ifdef _WIN32
		return true;
#else
		return false;
#endif
	}

	std::string Seal(std::string_view text)
	{
#ifdef _WIN32
		DATA_BLOB input{ static_cast<DWORD>(text.size()), reinterpret_cast<BYTE*>(const_cast<char*>(text.data())) };
		DATA_BLOB output{};
		if (!CryptProtectData(&input, L"RedSquirrel", nullptr, nullptr, nullptr, CRYPTPROTECT_UI_FORBIDDEN, &output))
			return {};   // nothing rather than the plain text
		const std::string sealed = std::string(kPrefix) + Base64(std::string_view(reinterpret_cast<const char*>(output.pbData), output.cbData));
		LocalFree(output.pbData);
		return sealed;
#else
		return std::string(text);
#endif
	}

	std::optional<std::string> Unseal(std::string_view sealed)
	{
		if (sealed.substr(0, kPrefix.size()) != kPrefix)
			return std::string(sealed);
#ifdef _WIN32
		std::optional<std::string> bytes = FromBase64(sealed.substr(kPrefix.size()));
		if (!bytes)
			return std::nullopt;
		DATA_BLOB input{ static_cast<DWORD>(bytes->size()), reinterpret_cast<BYTE*>(bytes->data()) };
		DATA_BLOB output{};
		if (!CryptUnprotectData(&input, nullptr, nullptr, nullptr, nullptr, CRYPTPROTECT_UI_FORBIDDEN, &output))
			return std::nullopt;
		std::string text(reinterpret_cast<const char*>(output.pbData), output.cbData);
		LocalFree(output.pbData);
		return text;
#else
		return std::nullopt;
#endif
	}
}

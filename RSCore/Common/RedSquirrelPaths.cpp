#include "RedSquirrelPaths.h"

#include <algorithm>
#include <cstdlib>

namespace redsquirrel
{
	std::string ToUtf8(const std::filesystem::path& path)
	{
		const auto text = path.generic_u8string();
		return std::string(text.begin(), text.end());
	}

	std::filesystem::path FromUtf8(std::string_view text)
	{
		return std::filesystem::path(std::u8string(text.begin(), text.end()));
	}

	std::optional<std::filesystem::path> InsideRoot(const std::filesystem::path& root, std::string_view relPath)
	{
		const std::filesystem::path relative = FromUtf8(relPath);
		if (relative.empty() || relative.is_absolute() || relative.has_root_name() || relative.has_root_directory())
			return std::nullopt;
		std::error_code error;
		const std::filesystem::path base = std::filesystem::weakly_canonical(root, error);
		if (error)
			return std::nullopt;
		const std::filesystem::path candidate = std::filesystem::weakly_canonical(base / relative, error);
		if (error)
			return std::nullopt;
		const auto mismatch = std::mismatch(base.begin(), base.end(), candidate.begin(), candidate.end());
		if (mismatch.first != base.end())
			return std::nullopt;
		return candidate;
	}

	std::filesystem::path DefaultDataFolder()
	{
		const auto fromEnvironment = [](const char* name) -> std::filesystem::path
		{
#ifdef _WIN32
			wchar_t* value = nullptr;
			std::size_t length = 0;
			std::wstring wide(name, name + std::char_traits<char>::length(name));
			if (_wdupenv_s(&value, &length, wide.c_str()) != 0 || value == nullptr)
				return {};
			std::filesystem::path path(value);
			std::free(value);
			return path;
#else
			const char* value = std::getenv(name);
			return value ? std::filesystem::path(value) : std::filesystem::path();
#endif
		};
#ifdef _WIN32
		std::filesystem::path base = fromEnvironment("LOCALAPPDATA");
#else
		std::filesystem::path base = fromEnvironment("XDG_DATA_HOME");
		if (base.empty() && !fromEnvironment("HOME").empty())
			base = fromEnvironment("HOME") / ".local" / "share";
#endif
		if (base.empty())
			base = std::filesystem::temp_directory_path();
		return (base / "RedSquirrel");
	}
}

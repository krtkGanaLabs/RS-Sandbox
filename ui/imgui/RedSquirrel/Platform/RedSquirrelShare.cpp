#include "RedSquirrelShare.h"

#include <cctype>

#include "RedSquirrelPaths.h"
#include "RedSquirrelProcess.h"
#include "RedSquirrelProvider.h"

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <shellapi.h>
#endif

namespace redsquirrel
{
	std::filesystem::path ShareFolder()
	{
		std::string home = ReadEnvironment("USERPROFILE");
		if (home.empty())
			home = ReadEnvironment("HOME");
		std::error_code ignored;
		const std::filesystem::path base = home.empty() ? std::filesystem::temp_directory_path(ignored) : FromUtf8(home) / "Documents";
		const std::filesystem::path folder = base / "RedSquirrel" / "Share";
		std::filesystem::create_directories(folder, ignored);
		return folder;
	}

	bool OpenWithSystem(const std::filesystem::path& target, std::string& error)
	{
#ifdef _WIN32
		const auto result = reinterpret_cast<INT_PTR>(ShellExecuteW(nullptr, L"open", target.wstring().c_str(), nullptr, nullptr, SW_SHOWNORMAL));
		if (result > 32)
			return true;
		error = "Windows could not open " + ToUtf8(target);
		return false;
#else
#ifdef __APPLE__
		const char* opener = "open";
#else
		const char* opener = "xdg-open";
#endif
		if (RunProcess(opener, { ToUtf8(target) }, {}, {}, std::chrono::seconds(10)).Succeeded())
			return true;
		error = "Saved " + ToUtf8(target);
		return false;
#endif
	}

	std::string FileNamePart(const std::string& text)
	{
		std::string name;
		for (const char character : text)
		{
			const unsigned char letter = static_cast<unsigned char>(character);
			if (std::isalnum(letter) || character == '-' || character == '_')
				name += character;
			else if (!name.empty() && name.back() != '_')
				name += '_';
		}
		while (!name.empty() && name.back() == '_')
			name.pop_back();
		return name.empty() ? "redsquirrel" : name;
	}
}

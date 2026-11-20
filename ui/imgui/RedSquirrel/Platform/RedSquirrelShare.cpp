#include "RedSquirrelShare.h"

#include <algorithm>
#include <cctype>
#include <set>

#include "RedSquirrelActionLog.h"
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

	namespace
	{
		bool OpenWithSystemUnchecked(const std::filesystem::path& target, std::string& error)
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
	}

	namespace
	{
		std::function<void(const std::string&)>& LinkCopier()
		{
			static std::function<void(const std::string&)> copier;
			return copier;
		}

		// "https://x", "mailto:a@b": letters, digits, + - . then ':' and at least two characters before it, so "C:\\x" is not a scheme.
		std::string SchemeOf(const std::string& text)
		{
			const std::size_t colon = text.find(':');
			if (colon == std::string::npos || colon < 2 || !std::isalpha(static_cast<unsigned char>(text[0])))
				return {};
			std::string scheme;
			for (std::size_t index = 0; index < colon; ++index)
			{
				const unsigned char letter = static_cast<unsigned char>(text[index]);
				if (!std::isalnum(letter) && letter != '+' && letter != '-' && letter != '.')
					return {};
				scheme += static_cast<char>(std::tolower(letter));
			}
			return scheme;
		}

		bool StartsWithSeparators(const std::string& text)
		{
			return (text.size() >= 2 && (text[0] == '\\' || text[0] == '/') && (text[1] == '\\' || text[1] == '/'));
		}
	}

	void SetOpenLinkCopier(std::function<void(const std::string&)> copier)
	{
		LinkCopier() = std::move(copier);
	}

	OpenVerdict DecideOpenWithSystem(const std::string& callerText, const std::filesystem::path& resolved, OpenTargetKind kind)
	{
		const std::string scheme = SchemeOf(callerText);
		if (!scheme.empty())
		{
			if (scheme == "http" || scheme == "https" || scheme == "mailto" || scheme == "ftp")
				return { OpenVerdictKind::CopyLink, "address: copied, not opened" };
			return { OpenVerdictKind::Refused, "scheme " + scheme + " is not opened" };
		}
		const std::string resolvedText = ToUtf8(resolved);
		if (StartsWithSeparators(callerText) || StartsWithSeparators(resolvedText))
			return { OpenVerdictKind::Refused, "network or device path" };
		if (kind == OpenTargetKind::Missing)
			return { OpenVerdictKind::Refused, "does not exist" };
		if (kind == OpenTargetKind::Folder)
			return { OpenVerdictKind::Allowed, "folder" };
		// A ':' in the file name is an NTFS alternate data stream (name.txt:program.exe), never a plain document. Folders are done above.
		if (ToUtf8(resolved.filename()).find(':') != std::string::npos || callerText.find(':', 2) != std::string::npos)
			return { OpenVerdictKind::Refused, "stream or device name in the file name" };
		std::string extension = ToUtf8(resolved.extension());
		std::transform(extension.begin(), extension.end(), extension.begin(), [](unsigned char letter) { return static_cast<char>(std::tolower(letter)); });
		static const std::set<std::string> allowed = { ".md", ".txt", ".json", ".html", ".png", ".log", ".csv", ".xml" };
		if (extension.empty())
			return { OpenVerdictKind::Refused, "file without an extension" };
		if (allowed.count(extension) == 0)
			return { OpenVerdictKind::Refused, "file type " + extension + " is not on the list" };
		return { OpenVerdictKind::Allowed, "document " + extension };
	}

	// IT (Phase 1): the app must not be a second program launcher, and must not reach the network outside the action log.
	// So the Phase 1 build opens folders and plain documents only, decides on the resolved path, and logs every call with its reason.
	bool OpenWithSystem(const std::filesystem::path& target, std::string& error)
	{
		constexpr bool phase1Build =
#ifdef REDSQUIRREL_PHASE1
			true;
#else
			false;
#endif
		if (phase1Build)   // an ordinary if, so the Phase 1 code is compiled and checked in every build
		{
			const auto started = ActionClock();
			const std::string callerText = ToUtf8(target);
			std::error_code ignored;
			const std::filesystem::path resolved = std::filesystem::weakly_canonical(target, ignored);   // follows a link once
			OpenTargetKind kind = OpenTargetKind::Missing;
			if (!ignored)
				kind = (std::filesystem::is_directory(resolved, ignored) ? OpenTargetKind::Folder : (std::filesystem::is_regular_file(resolved, ignored) ? OpenTargetKind::File : OpenTargetKind::Missing));
			const OpenVerdict verdict = DecideOpenWithSystem(callerText, resolved, kind);
			if (verdict.kind == OpenVerdictKind::CopyLink)
			{
				if (LinkCopier())
					LinkCopier()(callerText);
				ActionRecordAt(ActionKind::Clipboard, callerText, "link copied, not opened", started, "OpenWithSystem: " + verdict.reason);
				error = "Link copied: open it yourself";
				return false;
			}
			if (verdict.kind == OpenVerdictKind::Refused)
			{
				ActionRecordAt(ActionKind::Process, callerText, "refused: " + verdict.reason, started, "OpenWithSystem in the Phase 1 build");
				error = "Not opened (" + verdict.reason + "): open it yourself";
				return false;
			}
			const bool opened = OpenWithSystemUnchecked(resolved, error);
			ActionRecordAt(ActionKind::Process, ToUtf8(resolved), opened ? "ok" : "failed", started, "OpenWithSystem: " + verdict.reason);
			return opened;
		}
		return OpenWithSystemUnchecked(target, error);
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

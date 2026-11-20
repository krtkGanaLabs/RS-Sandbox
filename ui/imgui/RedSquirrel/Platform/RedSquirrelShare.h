#pragma once

#include <filesystem>
#include <functional>
#include <string>

namespace redsquirrel
{
	// Where files for sharing go (Documents/RedSquirrel/Share): a review or a picture the person drags
	// into Copilot, Teams, SharePoint or a pull request. Created when missing.
	std::filesystem::path ShareFolder();

	// Opens a file or folder the way the system would on a double click (browser, Explorer, Finder).
	// Phase 1 build (REDSQUIRREL_PHASE1): only an existing folder or a document of an allowed type opens; an address is copied, never opened.
	bool OpenWithSystem(const std::filesystem::path& target, std::string& error);

	// The decision behind OpenWithSystem in the Phase 1 build, free of any system call so a test can cover it.
	// callerText: what the caller passed (looked at for a scheme only). resolved: that path after weakly_canonical, which follows a link once.
	// kind: what the resolved path is on disk. Allowlist: an existing folder, or a file ending in .md .txt .json .html .png .log .csv .xml
	// (.log: Nightly logs; .csv .xml: report exports). Everything else is refused: no extension, .lnk .url .hta, unknown types, network
	// paths (\\server\share, \\?\UNC\...), device paths and every scheme but http/https/mailto/ftp, which are copied as a link.
	enum class OpenTargetKind { Missing, Folder, File };
	enum class OpenVerdictKind { Allowed, Refused, CopyLink };
	struct OpenVerdict
	{
		OpenVerdictKind kind = OpenVerdictKind::Refused;
		std::string reason;
	};
	OpenVerdict DecideOpenWithSystem(const std::string& callerText, const std::filesystem::path& resolved, OpenTargetKind kind);

	// Where an address is copied to when OpenWithSystem refuses to open it. The window sets it once (the clipboard writer).
	void SetOpenLinkCopier(std::function<void(const std::string&)> copier);

	// Letters, digits, '-' and '_' only, so any name becomes a file name: "Axis::Home" -> "Axis_Home".
	std::string FileNamePart(const std::string& text);
}

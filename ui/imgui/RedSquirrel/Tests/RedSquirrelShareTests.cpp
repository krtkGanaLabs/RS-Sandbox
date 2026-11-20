#include <gtest/gtest.h>

#include <filesystem>
#include <string>

#include "RedSquirrelShare.h"

using namespace redsquirrel;

namespace
{
	OpenVerdictKind Decide(const std::string& text, OpenTargetKind kind = OpenTargetKind::File)
	{
		return DecideOpenWithSystem(text, std::filesystem::path(text), kind).kind;
	}
}

TEST(OpenWithSystemDecision, AnExistingFolderOpens)
{
	EXPECT_EQ(Decide("C:/work/reports", OpenTargetKind::Folder), OpenVerdictKind::Allowed);
}

TEST(OpenWithSystemDecision, OnlyTheListedDocumentTypesOpen)
{
	for (const char* name : { "a.md", "a.txt", "a.json", "a.html", "a.png", "a.log", "a.csv", "a.xml", "A.MD", "report.Html" })
		EXPECT_EQ(Decide(std::string("C:/work/") + name), OpenVerdictKind::Allowed) << name;
}

TEST(OpenWithSystemDecision, ProgramsScriptsLinksAndUnknownTypesAreRefused)
{
	for (const char* name : { "a.exe", "a.bat", "a.cmd", "a.ps1", "a.vbs", "a.js", "a.msi", "a.lnk", "a.url", "a.hta", "a.reg", "a.cpp", "a.pdf", "a.sarif", "a.unknown" })
		EXPECT_EQ(Decide(std::string("C:/work/") + name), OpenVerdictKind::Refused) << name;
	EXPECT_EQ(Decide("C:/work/README"), OpenVerdictKind::Refused);      // no extension
	EXPECT_EQ(Decide("C:/work/a.txt.exe"), OpenVerdictKind::Refused);   // the last extension counts
	EXPECT_EQ(Decide("C:/work/a.txt:evil.exe"), OpenVerdictKind::Refused);
}

TEST(OpenWithSystemDecision, TheResolvedPathDecidesNotTheTextTheCallerPassed)
{
	// A link named notes.txt that resolves to a program is judged as the program.
	EXPECT_EQ(DecideOpenWithSystem("C:/work/notes.txt", "C:/tools/run.exe", OpenTargetKind::File).kind, OpenVerdictKind::Refused);
	EXPECT_EQ(DecideOpenWithSystem("C:/work/run.exe", "C:/work/notes.txt", OpenTargetKind::File).kind, OpenVerdictKind::Allowed);
}

TEST(OpenWithSystemDecision, MissingTargetsAreRefused)
{
	EXPECT_EQ(Decide("C:/work/gone.txt", OpenTargetKind::Missing), OpenVerdictKind::Refused);
}

TEST(OpenWithSystemDecision, NetworkAndDevicePathsAreRefused)
{
	EXPECT_EQ(Decide("\\\\server\\share\\a.txt"), OpenVerdictKind::Refused);
	EXPECT_EQ(Decide("//server/share/a.txt"), OpenVerdictKind::Refused);
	EXPECT_EQ(Decide("\\\\?\\UNC\\server\\share\\a.txt"), OpenVerdictKind::Refused);
	EXPECT_EQ(Decide("\\\\.\\C:\\a.txt"), OpenVerdictKind::Refused);
	EXPECT_EQ(Decide("\\\\server\\share", OpenTargetKind::Folder), OpenVerdictKind::Refused);
	// Fine on the caller side, but it resolves to a network path.
	EXPECT_EQ(DecideOpenWithSystem("C:/work/link.txt", "\\\\server\\share\\a.txt", OpenTargetKind::File).kind, OpenVerdictKind::Refused);
}

TEST(OpenWithSystemDecision, AddressesAreCopiedAndOtherSchemesRefused)
{
	EXPECT_EQ(Decide("https://example.com/a", OpenTargetKind::Missing), OpenVerdictKind::CopyLink);
	EXPECT_EQ(Decide("HTTP://example.com", OpenTargetKind::Missing), OpenVerdictKind::CopyLink);
	EXPECT_EQ(Decide("mailto:someone@example.com", OpenTargetKind::Missing), OpenVerdictKind::CopyLink);
	EXPECT_EQ(Decide("file:///C:/work/a.txt"), OpenVerdictKind::Refused);
	EXPECT_EQ(Decide("ms-msdt:/id", OpenTargetKind::Missing), OpenVerdictKind::Refused);
	EXPECT_EQ(Decide("javascript:alert(1)", OpenTargetKind::Missing), OpenVerdictKind::Refused);
	EXPECT_NE(Decide("C:/work/a.txt"), OpenVerdictKind::CopyLink);   // a drive letter is not a scheme
}

#include <gtest/gtest.h>

#include "RedSquirrelSessionLinks.h"

using namespace redsquirrel;

namespace
{
	SessionLinkQuery InSession(const std::string& kind, bool touched)
	{
		SessionLinkQuery query;
		query.currentSession = "pr:1174";
		query.subjectKind = kind;
		query.touchedByCurrent = touched;
		return query;
	}
}

TEST(SessionLinks, ATouchedFileStaysInTheSessionWithoutChip)
{
	const SessionLinkTarget target = ResolveSessionLink(InSession("file", true));
	EXPECT_EQ(target.group, "pr:1174");
	EXPECT_FALSE(target.globalChip);
	EXPECT_FALSE(target.switchesSession);
}

TEST(SessionLinks, AnUntouchedSubjectOpensGlobalInTheSameGroupWithAChip)
{
	for (const char* kind : { "file", "symbol" })
	{
		const SessionLinkTarget target = ResolveSessionLink(InSession(kind, false));
		EXPECT_EQ(target.group, "pr:1174") << kind;
		EXPECT_TRUE(target.globalChip) << kind;
		EXPECT_FALSE(target.switchesSession) << kind;
		EXPECT_TRUE(target.banner.empty()) << kind;
	}
}

TEST(SessionLinks, OtherPagesNeverWearTheChip)
{
	for (const char* kind : { "module", "note", "" })
		EXPECT_FALSE(ResolveSessionLink(InSession(kind, false)).globalChip) << kind;
}

TEST(SessionLinks, GlobalPageOffersTheSessionThatChangedItButNeverSwitches)
{
	SessionLinkQuery query;
	query.subjectKind = "file";
	query.changedInSession = "pr:1174";
	const SessionLinkTarget target = ResolveSessionLink(query);
	EXPECT_EQ(target.group, "global");
	EXPECT_FALSE(target.globalChip);
	EXPECT_EQ(target.banner, "pr:1174");
	EXPECT_FALSE(target.switchesSession);
}

TEST(SessionLinks, GlobalPageOfAnUntouchedFileHasNoBanner)
{
	SessionLinkQuery query;
	query.subjectKind = "symbol";
	EXPECT_TRUE(ResolveSessionLink(query).banner.empty());
}

TEST(SessionLinks, OpenInIsADeliberateSwitchToTheChangingSession)
{
	const SessionLinkTarget target = ResolveOpenInSession("pr:1174");
	EXPECT_EQ(target.group, "pr:1174");
	EXPECT_TRUE(target.switchesSession);
	EXPECT_FALSE(ResolveOpenInSession("").switchesSession);
}

TEST(SessionLinks, ASnippetOpensInTheSessionItCameFrom)
{
	SessionLinkQuery query = InSession("file", false);
	query.snippetSession = "pr:1200";
	query.changedInSession = "pr:1200";
	const SessionLinkTarget target = ResolveSessionLink(query);
	EXPECT_EQ(target.group, "pr:1200");
	EXPECT_TRUE(target.switchesSession);
	EXPECT_FALSE(target.globalChip);   // it is that session's own change

	query.changedInSession.clear();
	EXPECT_TRUE(ResolveSessionLink(query).globalChip);
}

TEST(SessionLinks, ASnippetFromTheActiveSessionDoesNotSwitch)
{
	SessionLinkQuery query = InSession("file", true);
	query.snippetSession = "pr:1174";
	const SessionLinkTarget target = ResolveSessionLink(query);
	EXPECT_FALSE(target.switchesSession);
	EXPECT_FALSE(target.globalChip);
}

TEST(SessionLinks, ASnippetFromGlobalOpensGlobal)
{
	SessionLinkQuery query = InSession("file", false);
	query.snippetSession = "global";
	query.changedInSession = "pr:1174";
	const SessionLinkTarget target = ResolveSessionLink(query);
	EXPECT_EQ(target.group, "global");
	EXPECT_TRUE(target.switchesSession);
	EXPECT_EQ(target.banner, "pr:1174");
}

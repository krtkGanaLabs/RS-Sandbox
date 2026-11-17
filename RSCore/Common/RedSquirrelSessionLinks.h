#pragma once

#include <string>

// The session link rules as one pure function, so the pages and the tests agree on them.
//  - Inside a session a link stays in the session's tab group. A file or symbol the session's change did not touch
//    opens as its global page in that same group, marked with a grey "Global" chip.
//  - A Global page of something a session changed offers "Changed in !<pr> · Open in !<pr>"; that switch is a
//    deliberate step and never happens by following a link.
//  - A code snippet (from a chat, say) opens in the session it came from.
namespace redsquirrel
{
	struct SessionLinkQuery
	{
		std::string currentSession = "global";   // the active session's id ("global", "pr:1174", ...)
		std::string subjectKind;                  // "file", "symbol", or anything else (a module, a note, a page of the app)
		bool touchedByCurrent = false;            // the current session's change touched the subject (or owns a page of it)
		std::string changedInSession;             // another session whose change touched it, "" when none
		std::string snippetSession;               // the session a snippet came from, "" for a plain link
	};

	struct SessionLinkTarget
	{
		std::string group;           // the tab group the page opens in
		bool globalChip = false;     // the tab wears the grey "Global" chip
		std::string banner;          // on a Global page: the session to offer "Open in" for, else ""
		bool switchesSession = false;   // the active session changes (only for a snippet from another session)
	};

	inline bool IsSessionSubject(const std::string& subjectKind)
	{
		return (subjectKind == "file" || subjectKind == "symbol");
	}

	inline SessionLinkTarget ResolveSessionLink(const SessionLinkQuery& query)
	{
		SessionLinkTarget target;
		target.group = query.currentSession;
		if (!query.snippetSession.empty() && query.snippetSession != query.currentSession)
		{
			target.group = query.snippetSession;
			target.switchesSession = true;
		}
		if (!IsSessionSubject(query.subjectKind))
			return target;
		if (target.group == "global")
		{
			target.banner = query.changedInSession;
			return target;
		}
		// The touched flag describes the current session; a snippet's own session decides for itself, so a snippet
		// opened from another session only keeps the chip off when it is that session's own change.
		const bool touched = (target.switchesSession ? (query.changedInSession == target.group) : query.touchedByCurrent);
		target.globalChip = !touched;
		return target;
	}

	// Where "Open in !<pr>" goes: the session that changed the subject, always a deliberate switch.
	inline SessionLinkTarget ResolveOpenInSession(const std::string& changedInSession)
	{
		SessionLinkTarget target;
		target.group = changedInSession;
		target.switchesSession = !changedInSession.empty();
		return target;
	}
}

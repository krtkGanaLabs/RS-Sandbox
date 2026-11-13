#pragma once

// One meaning, one icon, everywhere (Font Awesome 7 solid, merged into every RedSquirrel font). Pages use these names, not
// raw ICON_FA_ codes, so a bug is the same red bug on Tests, PR checks and Copy to agent. Icons are drawn as their own
// text next to a label, never glued into a label a click script looks for.

#include "IconsFontAwesome7.h"

namespace redsquirrel::icons
{
	// Findings and states
	constexpr const char* Bug = ICON_FA_BUG;                     // error-level finding
	constexpr const char* Warning = ICON_FA_TRIANGLE_EXCLAMATION;
	constexpr const char* Note = ICON_FA_CIRCLE_INFO;
	constexpr const char* Ok = ICON_FA_CIRCLE_CHECK;
	constexpr const char* Failed = ICON_FA_CIRCLE_XMARK;
	constexpr const char* Tip = ICON_FA_LIGHTBULB;
	constexpr const char* Running = ICON_FA_HOURGLASS_HALF;
	constexpr const char* Locked = ICON_FA_LOCK;
	constexpr const char* Hotspot = ICON_FA_FIRE;

	// Git
	constexpr const char* Branch = ICON_FA_CODE_BRANCH;
	constexpr const char* Commit = ICON_FA_CODE_COMMIT;
	constexpr const char* Merge = ICON_FA_CODE_MERGE;
	constexpr const char* PullRequest = ICON_FA_CODE_PULL_REQUEST;
	constexpr const char* Compare = ICON_FA_CODE_COMPARE;
	constexpr const char* Fork = ICON_FA_CODE_FORK;
	constexpr const char* Remote = ICON_FA_CLOUD;
	constexpr const char* Backup = ICON_FA_BOX_ARCHIVE;
	constexpr const char* Ahead = ICON_FA_ARROW_UP;
	constexpr const char* Behind = ICON_FA_ARROW_DOWN;
	constexpr const char* History = ICON_FA_CLOCK_ROTATE_LEFT;
	constexpr const char* Sync = ICON_FA_ROTATE;
	constexpr const char* Uncommitted = ICON_FA_PEN;
	constexpr const char* Tag = ICON_FA_TAG;
	constexpr const char* Local = ICON_FA_LAPTOP;
	constexpr const char* Connection = ICON_FA_PLUG;

	// People and review
	constexpr const char* Me = ICON_FA_USER;
	constexpr const char* Team = ICON_FA_USERS;
	constexpr const char* ToReview = ICON_FA_EYE;

	// Code and tests
	constexpr const char* File = ICON_FA_FILE_CODE;
	constexpr const char* Folder = ICON_FA_FOLDER;
	constexpr const char* Test = ICON_FA_FLASK;
	constexpr const char* Checks = ICON_FA_LIST_CHECK;
	constexpr const char* Rules = ICON_FA_BOOK;
	constexpr const char* Guard = ICON_FA_SHIELD_HALVED;
	constexpr const char* Tool = ICON_FA_WRENCH;
	constexpr const char* Compiler = ICON_FA_MICROCHIP;
	constexpr const char* Search = ICON_FA_MAGNIFYING_GLASS;
	constexpr const char* Parts = ICON_FA_CIRCLE_NODES;
	constexpr const char* Speed = ICON_FA_GAUGE;
	constexpr const char* Run = ICON_FA_CIRCLE_PLAY;

	// A finding's severity ("error" | "warning" | "note" | anything else) as its icon.
	inline const char* ForSeverity(const char* severity)
	{
		if (severity == nullptr)
			return Note;
		const char first = severity[0];
		return (first == 'e' ? Bug : first == 'w' ? Warning : Note);
	}
}

#pragma once

#include <functional>
#include <string>

#include "RedSquirrelAdo.h"
#include "RedSquirrelAdoView.h"
#include "RedSquirrelTheme.h"

struct ImFont;

namespace redsquirrel
{
	// Azure DevOps' own PR and board pieces, drawn as RedSquirrel widgets in its theme. Everything they show comes
	// from the stored copy; people's words are drawn as plain text, never as markup.

	// A round avatar with the person's initials, its colour fixed by the name; with a vote, a badge at its lower right.
	void DrawAvatar(const RedSquirrelTheme& theme, const std::string& name, float diameter, bool withVote = false,
		ado::VoteKind vote = ado::VoteKind::None);

	// The PR's head: "!id title", its state, source → target branches, the author and auto-complete.
	void DrawPullRequestHeader(const RedSquirrelTheme& theme, const ado::PullRequest& pullRequest, ado::ReadyState overall);

	// The reviewers in a row: avatar with vote badge, name, the vote in words, "required" when it is.
	void DrawReviewers(const RedSquirrelTheme& theme, const ado::PullRequest& pullRequest);

	// One policy: its kind's icon, name, state in words, and "required" for blocking ones.
	void DrawPolicyRow(const RedSquirrelTheme& theme, const ado::Policy& policy);

	// A pill shaped like a graph node (tinted, with a ring in its tone), one control high. True when clicked.
	// maxWidth above 0: a longer label is cut with "..." and shown whole in the tooltip.
	bool DrawNodePill(const RedSquirrelTheme& theme, const std::string& label, Token tone, float maxWidth = 0.0f);
	float NodePillWidth(const RedSquirrelTheme& theme, const std::string& label);

	// A check as one row shaped like a graph node: tinted by its state, the state's icon, the kind's icon, the name,
	// the detail muted and cut to the room, a chip at the right ("required"). The whole text in a tooltip when cut.
	// True when clicked; selected draws it in the accent.
	bool DrawNodeRow(const RedSquirrelTheme& theme, Token tone, const char* stateIcon, const char* kindIcon, const std::string& name,
		const std::string& detail, const std::string& right, Token rightTone, bool selected = false, bool twoLines = false);
	// A readiness item that is not a policy (merges cleanly, published) as the same row.
	void DrawReadinessRow(const RedSquirrelTheme& theme, ado::ReadyState state, const std::string& label, const std::string& detail);

	struct ThreadActions
	{
		std::function<void(const std::string& relPath, int line)> openFile;     // to the reader
		std::function<void(const std::string& relPath, int line)> showInDiff;   // to the side-by-side diff
	};
	// A comment thread as a card: status pill, file:line, the first comment, its replies indented.
	void DrawThreadCard(const RedSquirrelTheme& theme, const ado::Thread& thread, bool highlighted, const ThreadActions& actions);

	// A work item as a card with its type's colour bar, "#id title", state and assignee. Returns true when clicked.
	bool DrawWorkItemCard(const RedSquirrelTheme& theme, const ado::WorkItem& workItem, float width, int activePullRequest = 0,
		bool mine = false);

	// A board column's head: its name and the count.
	void DrawColumnHead(const RedSquirrelTheme& theme, const std::string& name, std::size_t count, float width);

	Token WorkItemTone(const std::string& type);   // User Story blue, Bug red, Task amber, Feature purple, Epic orange
}

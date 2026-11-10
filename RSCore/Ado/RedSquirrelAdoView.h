#pragma once

// What the PR panel's Azure DevOps pages show, worked out from the stored copy without drawing anything:
// reviewer initials and votes, thread states, policy kinds, the threads to list, markers for the diff,
// the board's columns and a story's links. Pure, so every page can be tested offline on the demo copy.

#include <map>
#include <string>
#include <utility>
#include <vector>

#include "RedSquirrelAdo.h"

namespace redsquirrel::ado
{
	// "Karthik Krishnan" → "KK", "Krishnan, Karthik" → "KK", "Tim" → "TI", "" → "?".
	std::string Initials(const std::string& name);

	enum class VoteKind { Approved, Suggestions, None, Waiting, Rejected };
	VoteKind VoteKindOf(int vote);
	const char* VoteLabel(VoteKind kind);   // "Approved", "Approved with suggestions", "No vote", "Waiting for author", "Rejected"

	// People's thread states as ADO names them on its pages.
	enum class ThreadState { Active, Resolved, WontFix, Closed };
	ThreadState ThreadStateOf(const std::string& status);   // active/pending, fixed, wontFix, closed/byDesign
	const char* ThreadStateLabel(ThreadState state);        // "Active", "Resolved", "Won't fix", "Closed"

	enum class PolicyKind { Build, Reviewers, WorkItems, Comments, Other };
	PolicyKind PolicyKindOf(const std::string& name);
	ReadyState PolicyState(const Policy& policy);   // approved: Ok; rejected or broken: Blocked; the rest: Waiting

	// The people's threads to list, active first, then the rest when showResolved; ADO's own threads never.
	std::vector<const Thread*> VisibleThreads(const MergeView& view, bool showResolved);

	// A thread on a line of a changed file, for the side-by-side diff. Paths are repository-relative.
	struct ThreadMarker
	{
		int threadId = 0;
		bool open = false;
		int comments = 0;
	};
	std::map<std::pair<std::string, int>, std::vector<ThreadMarker>> ThreadMarkers(const MergeView& view);
	std::string RepositoryPath(const std::string& adoPath);   // "/motion/Axis.cpp" → "motion/Axis.cpp"

	// The board: the copy's columns in order, then any column a story names that the board did not list.
	struct BoardColumn
	{
		std::string name;
		std::vector<const WorkItem*> items;
	};
	std::vector<BoardColumn> BoardColumns(const AdoSnapshot& snapshot, bool mineOnly);

	// A story's links: its active pull requests first (ids), then completed ones, and its parent, if the copy has it.
	struct StoryLinks
	{
		std::vector<int> activePullRequests;
		std::vector<int> completedPullRequests;
		const WorkItem* parent = nullptr;
	};
	StoryLinks LinksOf(const AdoSnapshot& snapshot, const WorkItem& workItem);
}

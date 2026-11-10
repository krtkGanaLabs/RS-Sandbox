#include "RedSquirrelAdoView.h"

#include <algorithm>
#include <cctype>

namespace redsquirrel::ado
{
	namespace
	{
		char Upper(char letter)
		{
			return static_cast<char>(std::toupper(static_cast<unsigned char>(letter)));
		}

		std::string Lower(std::string text)
		{
			std::transform(text.begin(), text.end(), text.begin(), [](unsigned char letter) { return static_cast<char>(std::tolower(letter)); });
			return text;
		}

		std::vector<std::string> Words(const std::string& text)
		{
			std::vector<std::string> words;
			std::string word;
			for (const char letter : text)
			{
				if (std::isalnum(static_cast<unsigned char>(letter)) != 0 || (static_cast<unsigned char>(letter) & 0x80) != 0)
					word += letter;
				else if (!word.empty())
				{
					words.push_back(word);
					word.clear();
				}
			}
			if (!word.empty())
				words.push_back(word);
			return words;
		}
	}

	std::string Initials(const std::string& name)
	{
		std::vector<std::string> words = Words(name);
		if (words.empty())
			return "?";
		if (name.find(',') != std::string::npos && words.size() >= 2)
			std::swap(words[0], words[1]);   // "Last, First" as ADO writes some names
		if (words.size() == 1)
		{
			const std::string& only = words.front();
			return (only.size() >= 2 ? std::string{ Upper(only[0]), Upper(only[1]) } : std::string{ Upper(only[0]) });
		}
		return (std::string{ Upper(words.front()[0]), Upper(words.back()[0]) });
	}

	VoteKind VoteKindOf(int vote)
	{
		if (vote >= 10)
			return VoteKind::Approved;
		if (vote >= 5)
			return VoteKind::Suggestions;
		if (vote <= -10)
			return VoteKind::Rejected;
		if (vote < 0)
			return VoteKind::Waiting;
		return VoteKind::None;
	}

	const char* VoteLabel(VoteKind kind)
	{
		switch (kind)
		{
		case VoteKind::Approved: return "Approved";
		case VoteKind::Suggestions: return "Approved with suggestions";
		case VoteKind::Waiting: return "Waiting for author";
		case VoteKind::Rejected: return "Rejected";
		case VoteKind::None: break;
		}
		return "No vote";
	}

	ThreadState ThreadStateOf(const std::string& status)
	{
		if (status == "fixed")
			return ThreadState::Resolved;
		if (status == "wontFix")
			return ThreadState::WontFix;
		if (status == "closed" || status == "byDesign")
			return ThreadState::Closed;
		return ThreadState::Active;   // active, pending, and anything ADO adds later stays in sight
	}

	const char* ThreadStateLabel(ThreadState state)
	{
		switch (state)
		{
		case ThreadState::Resolved: return "Resolved";
		case ThreadState::WontFix: return "Won't fix";
		case ThreadState::Closed: return "Closed";
		case ThreadState::Active: break;
		}
		return "Active";
	}

	PolicyKind PolicyKindOf(const std::string& name)
	{
		const std::string lower = Lower(name);
		if (lower.find("build") != std::string::npos)
			return PolicyKind::Build;
		if (lower.find("reviewer") != std::string::npos)
			return PolicyKind::Reviewers;
		if (lower.find("work item") != std::string::npos)
			return PolicyKind::WorkItems;
		if (lower.find("comment") != std::string::npos)
			return PolicyKind::Comments;
		return PolicyKind::Other;
	}

	ReadyState PolicyState(const Policy& policy)
	{
		if (policy.status == "approved" || policy.status == "notApplicable")
			return ReadyState::Ok;
		if (policy.status == "rejected" || policy.status == "broken")
			return ReadyState::Blocked;
		return ReadyState::Waiting;
	}

	std::vector<const Thread*> VisibleThreads(const MergeView& view, bool showResolved)
	{
		std::vector<const Thread*> shown;
		for (const Thread& thread : view.threads)
			if (!thread.system && thread.IsOpen())
				shown.push_back(&thread);
		if (showResolved)
			for (const Thread& thread : view.threads)
				if (!thread.system && !thread.IsOpen())
					shown.push_back(&thread);
		return shown;
	}

	std::string RepositoryPath(const std::string& adoPath)
	{
		return ((adoPath.empty() || adoPath.front() != '/') ? adoPath : adoPath.substr(1));
	}

	std::map<std::pair<std::string, int>, std::vector<ThreadMarker>> ThreadMarkers(const MergeView& view)
	{
		std::map<std::pair<std::string, int>, std::vector<ThreadMarker>> markers;
		for (const Thread& thread : view.threads)
		{
			if (thread.system || thread.filePath.empty() || thread.line <= 0)
				continue;
			const int comments = static_cast<int>(std::count_if(thread.comments.begin(), thread.comments.end(),
				[](const ThreadComment& comment) { return !comment.system; }));
			markers[{ RepositoryPath(thread.filePath), thread.line }].push_back({ thread.id, thread.IsOpen(), comments });
		}
		return markers;
	}

	std::vector<BoardColumn> BoardColumns(const AdoSnapshot& snapshot, bool mineOnly)
	{
		const auto columnOf = [](const WorkItem& workItem) { return (workItem.boardColumn.empty() ? workItem.state : workItem.boardColumn); };
		std::vector<BoardColumn> columns;
		for (const std::string& name : snapshot.boardColumns)
			columns.push_back({ name, {} });
		for (const WorkItem& workItem : snapshot.workItems)
		{
			if (workItem.boardColumn.empty() && workItem.state.empty())
				continue;
			const std::string name = columnOf(workItem);
			auto column = std::find_if(columns.begin(), columns.end(), [&name](const BoardColumn& existing) { return existing.name == name; });
			if (column == columns.end())
			{
				columns.push_back({ name, {} });
				column = columns.end() - 1;
			}
			if (!mineOnly || (!snapshot.signedInAs.empty() && workItem.assignedTo == snapshot.signedInAs))
				column->items.push_back(&workItem);
		}
		for (BoardColumn& column : columns)
			std::stable_sort(column.items.begin(), column.items.end(), [](const WorkItem* left, const WorkItem* right)
			{
				const int leftPriority = left->priority > 0 ? left->priority : 99;
				const int rightPriority = right->priority > 0 ? right->priority : 99;
				return leftPriority < rightPriority;
			});
		return columns;
	}

	StoryLinks LinksOf(const AdoSnapshot& snapshot, const WorkItem& workItem)
	{
		StoryLinks links;
		for (const int pullRequestId : workItem.pullRequests)
		{
			if (snapshot.FindPullRequest(pullRequestId) != nullptr)
				links.activePullRequests.push_back(pullRequestId);
			else
				links.completedPullRequests.push_back(pullRequestId);
		}
		if (workItem.parent != 0)
			links.parent = snapshot.FindWorkItem(workItem.parent);
		return links;
	}
}

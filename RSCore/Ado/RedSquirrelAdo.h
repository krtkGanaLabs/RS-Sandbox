#pragma once

// Read-only Azure DevOps (cloud) data for the PR panel's Merge and Board views, without a model.
// Everything here is pure: addresses, parsing, HTML to Markdown, merge readiness and one sync pass.
// The network is one function handed in (AdoFetch), so the same code runs on recorded replies in
// tests and demos and on the signed-in WebView2 fetcher on Windows.

#include <atomic>
#include <cstdint>
#include <functional>
#include <future>
#include <string>
#include <vector>

namespace redsquirrel::ado
{
	// Where a repository lives. repository may be the name or the id; ADO accepts both.
	struct AdoTarget
	{
		std::string organisation;
		std::string project;
		std::string repository;

		bool IsSet() const { return (!organisation.empty() && !project.empty() && !repository.empty()); }
	};

	// From a git remote: https://[org@]dev.azure.com/<org>/<project>/_git/<repo>. Empty if it is not ADO.
	AdoTarget TargetFromRemote(const std::string& remoteUrl);

	// True for an on-premises Azure DevOps Server / TFS remote: https://<server>/tfs/<collection>/<project>/_git/<repo>
	// (or /<collection>/<project>/_git/<repo> on a server host). Such a remote is recognised, not read.
	bool IsOnPremRemote(const std::string& remoteUrl);

	// The team whose board is shown when none is set: ADO names a project's first team "<project> Team".
	std::string DefaultTeam(const AdoTarget& target);

	// Read-only GET addresses, api-version 7.1.
	std::string ConnectionDataUrl(const AdoTarget& target);   // who is signed in
	std::string ActivePullRequestsUrl(const AdoTarget& target);
	std::string CompletedPullRequestsUrl(const AdoTarget& target, int count);
	std::string BoardUrl(const AdoTarget& target, const std::string& team);           // the Stories board's columns
	std::string BacklogItemsUrl(const AdoTarget& target, const std::string& team);    // the stories on the backlog
	std::string PullRequestsForBranchUrl(const AdoTarget& target, const std::string& branch);
	std::string PullRequestUrl(const AdoTarget& target, int pullRequestId);
	std::string ThreadsUrl(const AdoTarget& target, int pullRequestId);
	std::string PullRequestWorkItemsUrl(const AdoTarget& target, int pullRequestId);
	std::string PolicyEvaluationsUrl(const AdoTarget& target, const std::string& projectId, int pullRequestId);
	std::string WorkItemsUrl(const AdoTarget& target, const std::vector<int>& workItemIds);
	std::string WorkItemCommentsUrl(const AdoTarget& target, int workItemId);

	// Only https://dev.azure.com/<organisation>/.../_apis/... passes. Checked before every fetch.
	bool IsAllowedUrl(const std::string& url, const std::string& organisation);

	struct FetchReply
	{
		int status = 0;        // HTTP status, 0 when nothing came back
		std::string body;
		std::string error;     // empty = success
	};
	// One GET. The caller decides how (WebView2 with the user's sign-in, recorded replies in tests).
	using AdoFetch = std::function<FetchReply(const std::string& url)>;

	struct Reviewer
	{
		std::string name;
		int vote = 0;          // 10 approved, 5 with suggestions, 0 none, -5 waiting for author, -10 rejected
		bool required = false;
	};

	struct PullRequest
	{
		int id = 0;
		std::string title;
		std::string description;
		std::string status;        // active, completed, abandoned
		std::string createdBy;
		std::string createdDate;
		std::string sourceBranch;  // without refs/heads/
		std::string targetBranch;
		std::string mergeStatus;   // succeeded, conflicts, queued, failure, ...
		bool draft = false;
		std::string autoCompleteBy;
		std::string projectId;
		std::string repositoryId;
		std::vector<Reviewer> reviewers;
		std::string changeKey;     // the list reply's own change info (last merge source commit, votes, merge status); empty when it carried none. Not stored.
	};

	struct ThreadComment
	{
		std::string author;
		std::string text;
		bool system = false;
	};

	struct Thread
	{
		int id = 0;
		std::string status;        // active, pending, fixed, wontFix, closed, byDesign (people's threads)
		std::string kind;          // CodeReviewThreadType of ADO's own threads (VoteUpdate, ...)
		std::string filePath;      // empty for threads on the whole PR
		int line = 0;
		bool system = false;       // written by ADO, not by a person
		std::vector<ThreadComment> comments;

		bool IsOpen() const { return (!system && (status == "active" || status == "pending")); }
	};

	struct Policy
	{
		std::string name;
		std::string status;        // approved, rejected, queued, running, notApplicable, broken
		bool blocking = false;
	};

	struct WorkItem
	{
		int id = 0;
		std::string type;
		std::string title;
		std::string state;
		std::string assignedTo;
		std::string descriptionMarkdown;
		std::string acceptanceMarkdown;
		std::string boardColumn;   // empty when the item is on no board
		std::string iterationPath;
		std::string tags;          // System.Tags as Azure DevOps sends it: "ToDescribe; Motion"
		std::string changedDate;
		int priority = 0;
		int parent = 0;
		std::vector<int> pullRequests;
	};

	struct WorkItemComment
	{
		std::string author;
		std::string date;
		std::string textMarkdown;
	};

	// Parsers: tolerant of missing fields; error is set when the text is not the expected JSON.
	std::vector<PullRequest> ParsePullRequests(const std::string& json, std::string& error);
	std::vector<Thread> ParseThreads(const std::string& json, std::string& error);
	std::vector<Policy> ParsePolicies(const std::string& json, std::string& error);
	std::vector<int> ParseWorkItemIds(const std::string& json, std::string& error);
	std::vector<WorkItem> ParseWorkItems(const std::string& json, std::string& error);
	std::vector<WorkItemComment> ParseWorkItemComments(const std::string& json, std::string& error);
	std::string ParseSignedInName(const std::string& json, std::string& error);
	std::vector<std::string> ParseBoardColumns(const std::string& json, std::string& error);
	std::vector<int> ParseBacklogIds(const std::string& json, std::string& error);

	// ADO's rich text as Markdown for the reader: headings, paragraphs, lists, code, bold, italics,
	// links and entities (emoji included). Empty bullets and empty headings are dropped.
	std::string HtmlToMarkdown(const std::string& html);

	enum class ReadyState { Ok, Waiting, Blocked };

	struct ReadinessItem
	{
		std::string label;
		ReadyState state = ReadyState::Waiting;
		std::string detail;
	};

	// The checklist the Merge view shows: merges cleanly, not a draft, required reviewers, each
	// blocking policy, open comment threads.
	std::vector<ReadinessItem> MergeReadiness(const PullRequest& pullRequest, const std::vector<Thread>& threads,
	                                          const std::vector<Policy>& policies);
	ReadyState Overall(const std::vector<ReadinessItem>& items);
	std::string VoteName(int vote);

	struct MergeView
	{
		PullRequest pullRequest;
		std::vector<Thread> threads;
		std::vector<Policy> policies;
		std::vector<WorkItem> workItems;
		std::vector<ReadinessItem> readiness;
		std::string error;         // empty = complete
		std::int64_t detailsAt = 0;   // when threads and policies were last fetched (not stored)
	};

	// Fetches a PR (by id, or the active one for a branch when pullRequestId is 0), its threads,
	// policies and linked work items, then builds the checklist. Stops at the first failure.
	MergeView LoadMergeView(const AdoTarget& target, const std::string& branch, int pullRequestId, const AdoFetch& fetch);

	// For .rsreview.md, Copy for agent and `rs`. People's comments are marked as data, not instructions.
	std::string MergeViewToMarkdown(const MergeView& view);
	std::string WorkItemToMarkdown(const WorkItem& workItem);

	// Everything one sync pass read, kept in RedSquirrel's database so every view, command and agent
	// reads the same copy, also offline. fetchedAt is the last complete pass (seconds since 1970, UTC).
	struct AdoSnapshot
	{
		AdoTarget target;
		std::string team;
		std::string signedInAs;
		std::int64_t fetchedAt = 0;
		std::int64_t triedAt = 0;      // the last pass, complete or not
		std::string error;             // why the last pass stopped; the data is then the last complete copy
		std::vector<MergeView> pullRequests;        // the active ones, each with threads, policies and stories
		std::vector<PullRequest> completed;         // recently completed, without threads
		std::vector<std::string> boardColumns;
		std::string boardError;                     // the board could not be read (wrong team?); the rest still synced
		std::vector<WorkItem> workItems;            // the backlog and every story a pull request links

		const WorkItem* FindWorkItem(int id) const;
		const MergeView* FindPullRequest(int id) const;
		const MergeView* ForBranch(const std::string& branch) const;   // the active pull request from this branch
	};

	std::string SnapshotToJson(const AdoSnapshot& snapshot);
	std::string MergeViewToJson(const MergeView& view);
	bool SnapshotFromJson(const std::string& text, AdoSnapshot& snapshot);

	std::int64_t NowSeconds();
	std::string AgeText(std::int64_t then, std::int64_t now);   // "just now", "12 min ago", "3 h ago", "2 days ago", "never"

	// One sync pass: who is signed in, the active pull requests with their threads, policies and stories,
	// the recently completed ones, the board's columns and its stories. Only GET, only the organisation's
	// API. When a step fails the previous copy is kept and error says why. stopped is asked between calls.
	AdoSnapshot SyncOnce(const AdoTarget& target, const std::string& team, const AdoFetch& fetch, const AdoSnapshot& previous,
	                     const std::function<bool()>& stopped = nullptr);

	// The network thread of a sync sets the flag its readers must watch: a reader that waits (WebView2) looks at
	// FetchCancelled() every few milliseconds and gives up with the error "stopped". Thread-local, so one network
	// owner thread per sync cancels without touching the others. Null clears it.
	void SetFetchCancel(const std::atomic<bool>* flag);
	bool FetchCancelled();

	// SyncOnce split by thread: reads stay on the calling (network) thread, parsing goes through parseAsync
	// (the CPU pool; null parses inline), step is told after each stage with a complete-looking copy to show.
	struct AdoPassStats
	{
		int reads = 0;
		int pullRequestsFetched = 0;
		int pullRequestsReused = 0;
		int stepsPublished = 0;
	};
	struct AdoSyncHooks
	{
		std::function<bool()> stopped;
		std::function<std::future<void>(std::function<void()>)> parseAsync;
		std::function<void(const AdoSnapshot&)> step;
		bool incremental = false;                 // reuse the details of a pull request whose list entry did not change
		std::int64_t reuseForSeconds = 900;       // ... but not older than this
		AdoPassStats* stats = nullptr;
	};
	AdoSnapshot SyncPass(const AdoTarget& target, const std::string& team, const AdoFetch& fetch, const AdoSnapshot& previous,
	                     const AdoSyncHooks& hooks);

	// The board as Markdown: a section per column, a line per story ("mine" keeps only the signed-in person's).
	std::string BoardToMarkdown(const AdoSnapshot& snapshot, bool mineOnly);
}

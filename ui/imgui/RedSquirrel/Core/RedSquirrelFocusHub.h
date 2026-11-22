#pragma once

#include <filesystem>
#include <memory>
#include <mutex>
#include <string>

#include "RedSquirrelFocus.h"

// The app's one focus (docs/design/RedSquirrel_Focus.md). Pages read Snapshot() and never work out branch or base
// themselves; they change the focus only through the Select/Clear/Open calls below. Git work runs on a worker,
// never on the UI thread.
namespace redsquirrel
{
	// The few fields the header chip and Home read every frame, so a frame does not copy the commit and file lists of Snapshot().
	struct FocusBrief
	{
		FocusKind kind = FocusKind::Repo;
		std::filesystem::path repoRoot;
		std::string branch;
		std::string branchSha;
		int pullRequest = 0;
		std::size_t commitCount = 0;
	};

	class RedSquirrelFocusHub
	{
	public:
		static RedSquirrelFocusHub& Instance();
		static void Shutdown();   // stops and joins the worker before statics go; later requests are dropped

		void OpenRepository(const std::filesystem::path& repoRoot);   // focus becomes Repo of that repository
		FocusData Snapshot() const;                                     // any thread; a copy under the lock
		FocusBrief Brief() const;                                       // any thread; the light fields only, under the lock

		// Requests, applied on the worker in order; Snapshot() shows the result when done.
		void SelectBranch(const std::string& branch);
		void SelectPullRequest(int pullRequest, const std::string& sourceBranch, const std::string& targetBranch);
		void Clear();
		// Opening something bound to a focus switches to it: "branch:<name>", "pr:<id>" (source/target looked up
		// in the stored ADO copy), "chat:<id>" (the focus the chat was started in), "repo".
		void Open(const std::string& key);

		// UI thread, once a frame: applies queued requests and, every 4 s, a Refresh() on the worker.
		void Tick(double now);
		bool Busy() const;   // a request or refresh is running

	private:
		mutable std::mutex mutex;
		FocusData published;
		std::unique_ptr<FocusState> state;   // worker only
	};
}

#pragma once

namespace redsquirrel
{
	// Tests > Static: whether "Run the checks" has to wait for the git read of the branch. Before git has answered, the
	// scope still shows Repository (the default flips to Branch only when the branch has changed lines), and a run started
	// then would walk the whole repository. It waits while a branch is set, its read is not finished, and the scope is the
	// untouched default or Branch (which has no files yet). A scope the person or a script picked on purpose does not wait.
	// scope: 0 Repository, 1 Branch, 2 Path.
	inline bool StaticStartMustWait(int scope, bool scopeTouched, bool branchSet, bool branchFilesRead)
	{
		if (!branchSet || branchFilesRead)
			return false;
		return (scope == 1 || (scope == 0 && !scopeTouched));
	}
}

#include "RedSquirrelFocus.h"

// Stub from the contract commit: every function compiles and every RedSquirrelFocus test fails until the
// implementation ticket (T1) fills it in.
namespace redsquirrel
{
	std::string ResolveFocusBase(const std::filesystem::path&, const std::string&)
	{
		return std::string();
	}

	int WorkItemFromBranch(const std::string&)
	{
		return 0;
	}

	FocusState::FocusState(std::filesystem::path repoRoot)
	{
		data.repoRoot = std::move(repoRoot);
	}

	bool FocusState::SelectBranch(const std::string&)
	{
		return false;
	}

	bool FocusState::SelectPullRequest(int, const std::string&, const std::string&)
	{
		return false;
	}

	void FocusState::Clear()
	{
	}

	bool FocusState::Refresh()
	{
		return false;
	}

	bool FocusState::Load(FocusKind, const std::string&, const std::string&, int)
	{
		return false;
	}
}

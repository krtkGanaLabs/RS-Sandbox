#include "RedSquirrelFocusHub.h"

// Stub from the contract commit; filled in by ticket T1.
namespace redsquirrel
{
	RedSquirrelFocusHub& RedSquirrelFocusHub::Instance()
	{
		static RedSquirrelFocusHub hub;
		return hub;
	}

	void RedSquirrelFocusHub::OpenRepository(const std::filesystem::path&) {}
	FocusData RedSquirrelFocusHub::Snapshot() const
	{
		std::scoped_lock lock(mutex);
		return published;
	}
	void RedSquirrelFocusHub::SelectBranch(const std::string&) {}
	void RedSquirrelFocusHub::SelectPullRequest(int, const std::string&, const std::string&) {}
	void RedSquirrelFocusHub::Clear() {}
	void RedSquirrelFocusHub::Open(const std::string&) {}
	void RedSquirrelFocusHub::Tick(double) {}
	bool RedSquirrelFocusHub::Busy() const { return false; }
}

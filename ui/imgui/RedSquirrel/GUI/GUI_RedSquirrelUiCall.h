#pragma once

#include <functional>
#include <string>

#include "nlohmann/json.hpp"

namespace redsquirrel
{
	// How a button runs a registered UI action (session.switch, pr.view, tests.tab, ...), so a click and a tool call take the same
	// path. The main window sets it; true when the action ran. Without one (a hosted panel, a test) the panel sets its own state.
	using UiCall = std::function<bool(const std::string& id, const nlohmann::json& arguments)>;

	// Runs the action when there is a call for it; otherwise (or when it did not run) `direct` sets the state itself.
	template <typename Direct>
	void ChooseVia(const UiCall& call, const char* actionId, const nlohmann::json& arguments, Direct direct)
	{
		if (call && call(actionId, arguments))
			return;
		direct();
	}
}

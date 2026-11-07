#pragma once

#include <deque>
#include <filesystem>
#include <mutex>
#include <string>
#include <vector>

#include "RedSquirrelCommandRegistry.h"

namespace redsquirrel
{
	// What a command asked the app to show. Commands run on worker and run threads; the window takes
	// the requests once per frame on the UI thread.
	struct UiRequest
	{
		std::string action;   // "open_file" or "show_picture"
		std::string path;     // open_file: repository-relative
		int line = 0;
		std::string view;     // show_picture: an explain kind
		std::string target;
	};

	class UiRequestQueue
	{
	public:
		void Push(UiRequest request);
		std::vector<UiRequest> TakeAll();

	private:
		std::mutex mutex;
		std::deque<UiRequest> requests;
	};

	// The app's own commands (area "ui", Navigate): open_file shows a file at a line in the code view,
	// show_picture draws an explain view in the Atlas. They only show; nothing changes.
	void AddUiCommands(CommandRegistry& registry, std::shared_ptr<UiRequestQueue> queue, const std::filesystem::path& root);
	const std::vector<std::string>& UiCommandNames();
}

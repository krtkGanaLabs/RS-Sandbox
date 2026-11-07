#include "RedSquirrelUiCommands.h"

#include <algorithm>
#include <memory>

#include "RedSquirrelExplainView.h"
#include "RedSquirrelPaths.h"

namespace redsquirrel
{
	namespace
	{
		constexpr std::size_t kMaxQueued = 32;   // a looping agent cannot flood the window
	}

	void UiRequestQueue::Push(UiRequest request)
	{
		const std::scoped_lock lock(mutex);
		if (requests.size() >= kMaxQueued)
			requests.pop_front();
		requests.push_back(std::move(request));
	}

	std::vector<UiRequest> UiRequestQueue::TakeAll()
	{
		const std::scoped_lock lock(mutex);
		std::vector<UiRequest> taken(std::make_move_iterator(requests.begin()), std::make_move_iterator(requests.end()));
		requests.clear();
		return taken;
	}

	const std::vector<std::string>& UiCommandNames()
	{
		static const std::vector<std::string> names = { "open_file", "pin_file", "show_picture" };
		return names;
	}

	void AddUiCommands(CommandRegistry& registry, std::shared_ptr<UiRequestQueue> queue, const std::filesystem::path& root)
	{
		registry.Add({ "ui", "open_file", "Show the person a file of the repository in the app's code view, at a line.",
			{ { "path", ParameterKind::Text, "Repository-relative file", true, {}, {}, {}, {} },
			  { "line", ParameterKind::Integer, "Line to show", false, 1, {}, 1.0, 10000000.0 } },
			CommandTier::Navigate, [queue, root](const Json& arguments)
			{
				const std::string path = arguments["path"].get<std::string>();
				const std::optional<std::filesystem::path> file = InsideRoot(root, path);
				std::error_code error;
				if (!file || !std::filesystem::is_regular_file(*file, error))
					return CommandResult::Failed("No file " + path + " in the repository");
				queue->Push({ "open_file", path, arguments["line"].get<int>(), {}, {} });
				CommandResult result;
				result.text = "Shown " + path + " at line " + std::to_string(arguments["line"].get<int>());
				return result;
			} });

		registry.Add({ "ui", "pin_file", "Keep a file of the repository in the open conversation's context, so later answers see it.",
			{ { "path", ParameterKind::Text, "Repository-relative file", true, {}, {}, {}, {} } },
			CommandTier::Navigate, [queue, root](const Json& arguments)
			{
				const std::string path = arguments["path"].get<std::string>();
				const std::optional<std::filesystem::path> file = InsideRoot(root, path);
				std::error_code error;
				if (!file || !std::filesystem::is_regular_file(*file, error))
					return CommandResult::Failed("No file " + path + " in the repository");
				queue->Push({ "pin_file", path, 0, {}, {} });
				CommandResult result;
				result.text = "Pinned " + path + " to the conversation";
				return result;
			} });

		registry.Add({ "ui", "show_picture", "Draw a picture of the code for the person in the app's Atlas: module_map, call_flow, impact, "
			"class_tree, include_cycles or file_impact, about a function, class or file.",
			{ { "view", ParameterKind::Choice, "Which picture", true, {}, ExplainKinds(), {}, {} },
			  { "target", ParameterKind::Text, "Function, class or file it is about", false, "", {}, {}, {} } },
			CommandTier::Navigate, [queue](const Json& arguments)
			{
				const std::string view = arguments["view"].get<std::string>();
				const std::string target = arguments["target"].get<std::string>();
				queue->Push({ "show_picture", {}, 0, view, target });
				CommandResult result;
				result.text = "Drawing " + view + (target.empty() ? "" : " of " + target) + " in the Atlas";
				return result;
			} });
	}
}

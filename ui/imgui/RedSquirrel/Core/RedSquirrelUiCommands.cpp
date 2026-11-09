#include "RedSquirrelUiCommands.h"

#include <algorithm>
#include <chrono>
#include <memory>

#include "RedSquirrelExplainView.h"
#include "RedSquirrelCapabilities.h"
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
		static const std::vector<std::string> names = { "open_file", "pin_file", "show_picture", "show_html", "show_place", "open_page", "screenshot" };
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
				queue->Push({ "open_file", path, arguments["line"].get<int>(), {}, {}, {} });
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
				queue->Push({ "pin_file", path, 0, {}, {}, {} });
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
				queue->Push({ "show_picture", {}, 0, view, target, {} });
				CommandResult result;
				result.text = "Drawing " + view + (target.empty() ? "" : " of " + target) + " in the Atlas";
				return result;
			} });

		// A page with free layout or SVG pictures (what rs-html pages leave out), drawn natively as a card.
		registry.Add({ "ui", "show_html", "Show the person an HTML page as a card in the app: free layout, tables and inline <svg> pictures. "
			"Give the page in html, or a .html file in the repository in file. Scripts, forms and remote pictures are ignored.",
			{ { "title", ParameterKind::Text, "The card's title", true, {}, {}, {}, {} },
			  { "html", ParameterKind::Text, "The page; wins over file", false, "", {}, {}, {} },
			  { "file", ParameterKind::Text, "A repository-relative .html or .svg file, when html is empty", false, "", {}, {}, {} },
			  { "source", ParameterKind::Text, "Who sent it, shown on the card", false, "agent", {}, {}, {} } },
			CommandTier::Navigate, [queue, root](const Json& arguments)
			{
				constexpr std::size_t kLargestPage = 512 * 1024;
				const std::string html = arguments["html"].get<std::string>();
				const std::string file = arguments["file"].get<std::string>();
				if (html.empty() && file.empty())
					return CommandResult::Failed("Give html or file");
				if (html.size() > kLargestPage)
					return CommandResult::Failed("The page is larger than 512 KB");
				if (html.empty() && !InsideRoot(root, file))
					return CommandResult::Failed("The file must be inside the repository: " + file);
				queue->Push({ "show_html", html.empty() ? file : std::string(), 0, arguments["title"].get<std::string>(),
					arguments["source"].get<std::string>(), html });
				CommandResult result;
				result.text = "Showing \"" + arguments["title"].get<std::string>() + "\" as a card";
				return result;
			} });

		// The app's places and pages, so an agent can put something on screen and then take its picture.
		registry.Add({ "ui", "show_place", "Bring a place of the app to the front: home, atlas, pr, memory, flows or settings.",
			{ { "place", ParameterKind::Choice, "Which place", true, {}, Json::array({ "home", "atlas", "pr", "memory", "flows", "settings" }), {}, {} } },
			CommandTier::Navigate, [queue](const Json& arguments)
			{
				const std::string place = arguments["place"].get<std::string>();
				queue->Push({ "show_place", {}, 0, place, {}, {} });
				CommandResult result;
				result.text = "Showing " + place;
				return result;
			} });

		registry.Add({ "ui", "open_page", "Open an Atlas page: symbol:<name>, file:<path>, module:<folder> or overview:.",
			{ { "key", ParameterKind::Text, "The page, e.g. symbol:Axis::Home or file:motion/Axis.cpp", true, {}, {}, {}, {} } },
			CommandTier::Navigate, [queue](const Json& arguments)
			{
				const std::string key = arguments["key"].get<std::string>();
				queue->Push({ "open_page", {}, 0, {}, key, {} });
				CommandResult result;
				result.text = "Opened " + key;
				return result;
			} });

		registry.Add({ "ui", "screenshot", "Take a picture of the app as the person sees it: the whole window or one panel, now, after a delay, or "
			"when the answer, the index run or a change of place is done. Saved as a PNG on this PC; the result says where and gives the "
			"Markdown picture line. copy=on also puts that line on the clipboard after every shot (the camera menu's toggle), copy=off stops it.",
			{ { "panel", ParameterKind::Choice, "What to take", false, "window", Json::array({ "window", "atlas", "chat", "pr", "memory", "flows" }), {}, {} },
			  { "when", ParameterKind::Choice, "When", false, "now", Json::array({ "now", "delay:3", "event:answer_done", "event:index_done",
				"event:place_changed" }), {}, {} },
			  { "copy", ParameterKind::Choice, "Copy each shot as Markdown: on, off, or keep as it is", false, "keep", Json::array({ "keep", "on", "off" }), {}, {} } },
			CommandTier::Navigate, [queue](const Json& arguments)
			{
				if (const std::string copy = arguments["copy"].get<std::string>(); copy != "keep")
					RedSquirrelCapabilities::SetSetting("screenshot_copy", copy);
				const std::string panel = arguments["panel"].get<std::string>();
				const std::string when = arguments["when"].get<std::string>();
				const std::filesystem::path file = DefaultDataFolder() / "Screenshots" / ("RedSquirrel-agent-" + std::to_string(
					std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now().time_since_epoch()).count()) + "-" + panel + ".png");
				queue->Push({ "screenshot", ToUtf8(file), 0, panel, when, {} });
				CommandResult result;
				result.text = "The " + panel + " will be saved " + (when == "now" ? "in a moment" : "(" + when + ")") + " as " + ToUtf8(file)
					+ "\nIn Markdown: ![" + panel + "](" + std::filesystem::path(file).generic_string() + ")";
				result.data = { { "file", ToUtf8(file) }, { "markdown", "![" + panel + "](" + std::filesystem::path(file).generic_string() + ")" } };
				return result;
			} });
	}
}

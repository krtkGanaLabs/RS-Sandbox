#pragma once

#include <filesystem>
#include <map>
#include <optional>
#include <string>
#include <vector>

#include "imgui.h"
#include "RedSquirrelTheme.h"

namespace redsquirrel
{
	// Screenshots of the app: the camera in the header, and the same pictures for agents (ui/screenshot). A shot is the
	// whole window or one panel (Atlas, Chat, PR, Memory, Flows), now, after a delay or when something finishes (an
	// answer, an index run, a switch of place). Each is saved as a PNG with a small .thumb beside it, so Markdown
	// anywhere can show it as a picture card: ![Atlas](path). "Copy the screenshot" puts that line on the clipboard
	// after every shot, and is also what lets agents take them. UI thread only.
	class GUI_RedSquirrelScreenshots
	{
	public:
		struct Request
		{
			std::filesystem::path file;
			ImVec4 crop{ 0.0f, 0.0f, 0.0f, 0.0f };   // framebuffer pixels, min x y and max x y; zero: the whole window
		};

		static std::filesystem::path Folder();
		// The newest screenshot's path for a picture line, looked up at most once a second; empty when there is none.
		static std::string NewestShot();
		static bool CopyOn();   // the toggle: copy each shot as Markdown (agents can take shots and set it too)
		// A file name for a shot of `panel` taken now.
		static std::filesystem::path NewFile(const std::string& panel);

		// Standalone only: the plugin's host draws the frame, so it has no camera.
		void SetAvailable(bool available) { canCapture = available; }
		bool Available() const { return canCapture; }
		// The round camera button in the place's accent and, on hover, its panel. A click takes the place in front.
		void DrawButton(const RedSquirrelTheme& theme, const RedSquirrelTheme& placeTheme, float size);
		// Asks for a shot. `when`: "now", "delay:<seconds>", "event:answer_done", "event:index_done", "event:place_changed".
		void Ask(const std::string& panel, const std::string& when, std::filesystem::path file = {});
		// Once a frame, after the windows are drawn: what is running, which place is in front. Ctrl+Shift+S takes that
		// place, Ctrl+Shift+Alt+S the whole window.
		void Tick(bool answerBusy, bool indexBusy, int place);
		// The shot to take at the end of this frame, once.
		std::optional<Request> TakeRequest();
		// A plain picture of a saved shot (its thumbnail), scaled to fit inside `largest`, at the cursor. False when there is none.
		bool DrawThumbnail(const std::string& path, ImVec2 largest);
		// Markdown's ![alt](path): the picture as a card, from its thumbnail. False when there is none.
		bool DrawImage(const RedSquirrelTheme& theme, const std::string& path, const std::string& alt, float width);

	private:
		struct Pending
		{
			std::filesystem::path file;
			std::string panel;
			double due = 0.0;       // ImGui time; 0 while waiting for an event
			std::string event;
		};
		struct Thumbnail
		{
			ImTextureData* texture = nullptr;
			int width = 0;
			int height = 0;
			bool missing = false;
			bool picture = false;   // a document's picture, not a screenshot
		};
		const Thumbnail& Load(const std::filesystem::path& file);
		void DrawPanel(const RedSquirrelTheme& theme, const RedSquirrelTheme& placeTheme);

		bool canCapture = false;
		std::vector<Pending> pending;
		std::optional<Request> ready;
		std::vector<std::filesystem::path> recent;   // the newest shots, for the panel
		double recentRead = -100.0;
		double flashUntil = 0.0;
		int panelChoice = 0;
		bool lastAnswerBusy = false;
		bool lastIndexBusy = false;
		int lastPlace = -1;
		std::string currentPanel = "window";   // the place in front, as a panel name: what the lens and the shortcut take
		std::string lastMessage;
		std::map<std::string, Thumbnail> thumbnails;
	};
}

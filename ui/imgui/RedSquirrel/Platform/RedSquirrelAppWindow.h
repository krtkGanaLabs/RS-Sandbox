#pragma once

#include <filesystem>
#include <string>
#include <vector>

#include "imgui.h"
#include "RedSquirrelTaskHub.h"

struct GLFWwindow;

namespace redsquirrel
{
	// The standalone window: GLFW and OpenGL 3, like APACE, so the same code runs on Windows, Linux
	// and macOS. It owns the ImGui context; load fonts after Open and before the first frame.
	class RedSquirrelAppWindow
	{
	public:
		RedSquirrelAppWindow() = default;
		~RedSquirrelAppWindow();
		RedSquirrelAppWindow(const RedSquirrelAppWindow&) = delete;
		RedSquirrelAppWindow& operator=(const RedSquirrelAppWindow&) = delete;

		bool Open(const char* title, int width, int height, std::string& error);
		// Takes the window's events and starts an ImGui frame; false once the window is closing.
		bool BeginFrame();
		// Draws the frame with the given background and shows it.
		void EndFrame(float red, float green, float blue);
		void RequestClose();
		// The scale of the monitor the window is on (its DPI / 96): 1 at 100 %, 1.25 at 125 %. 1 before Open.
		float ContentScale() const;
		// Windows only: the title bar and border take the theme's colours (dark mode flag, caption, text, border).
		// Older Windows keeps its own frame; other platforms do nothing.
		void ApplyFrameTheme(bool dark, ImVec4 caption, ImVec4 text, ImVec4 border);
		void Hide();   // gone from the screen at once, while the rest shuts down
		// The next frame drawn is also saved as a PNG (the tour's screenshots).
		void CaptureNextFrame(const std::filesystem::path& file) { captureFile = file; captureCrop[0] = captureCrop[1] = captureCrop[2] = captureCrop[3] = 0; }
		// Only a part of it (framebuffer pixels: left, top, right, bottom), with a thumbnail beside for picture cards.
		void CaptureNextFrame(const std::filesystem::path& file, int left, int top, int right, int bottom)
		{
			captureFile = file;
			captureCrop[0] = left; captureCrop[1] = top; captureCrop[2] = right; captureCrop[3] = bottom;
			captureThumbnail = true;
		}

		// The whole next frame as a PNG with its thumbnail, encoded and written on a TaskHub Background task (tracked, cancelled on close) so the UI never waits
		// for the disk (GEAR Record: one picture per click).
		void CaptureNextFrameInBackground(const std::filesystem::path& file, bool withThumbnail = true)
		{
			captureFile = file;
			captureCrop[0] = captureCrop[1] = captureCrop[2] = captureCrop[3] = 0;
			captureThumbnail = withThumbnail;
			captureInBackground = true;
		}

		// Waits (up to a few seconds) for the pictures still being written; the script report refers to them.
		void WaitForPictures();

	private:
		GLFWwindow* window = nullptr;
		double lastFrameStart = 0.0;   // glfwGetTime() at the start of the previous frame
		bool backendsReady = false;
		std::filesystem::path captureFile;
		int captureCrop[4] = { 0, 0, 0, 0 };
		bool captureThumbnail = false;
		bool captureInBackground = false;
		std::vector<TaskId> pictureTasks;   // click pictures being saved; UI thread only
	};
}

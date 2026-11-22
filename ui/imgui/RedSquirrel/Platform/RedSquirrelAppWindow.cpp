#include "RedSquirrelAppWindow.h"

#include <algorithm>
#include <chrono>
#include <thread>
#include <memory>

#include <GLFW/glfw3.h>
#ifdef _WIN32
#ifndef GLFW_EXPOSE_NATIVE_WIN32
#define GLFW_EXPOSE_NATIVE_WIN32
#endif
#include <GLFW/glfw3native.h>
#include <dwmapi.h>
#endif

#include "imgui.h"
#include "imgui_impl_glfw.h"
#include "RedSquirrelClipboard.h"
#include "RedSquirrelShare.h"
#include "RedSquirrelThreads.h"
#include "imgui_impl_opengl3.h"
#include "RedSquirrelPng.h"
#include "RedSquirrelSlowScope.h"
#include "RedSquirrelTaskHub.h"

namespace redsquirrel
{
	namespace
	{
		// The window as the system placed it, kept inside the work area of the monitor it mostly sits on (the one with the most
		// overlap; the primary when it is on none, then centred). A window scaled up for a 125 % or 150 % monitor, or put back
		// where a disconnected monitor was, would otherwise reach past the screen or sit out of reach.
		void KeepWindowOnScreen(GLFWwindow* window)
		{
			int monitorCount = 0;
			GLFWmonitor** monitors = glfwGetMonitors(&monitorCount);
			if (monitors == nullptr || monitorCount <= 0)
				return;
			int frameLeft = 0, frameTop = 0, frameRight = 0, frameBottom = 0;
			glfwGetWindowFrameSize(window, &frameLeft, &frameTop, &frameRight, &frameBottom);
			int windowX = 0, windowY = 0, windowWidth = 0, windowHeight = 0;
			glfwGetWindowPos(window, &windowX, &windowY);
			glfwGetWindowSize(window, &windowWidth, &windowHeight);
			int areaX = 0, areaY = 0, areaWidth = 0, areaHeight = 0;   // the work area chosen
			long long bestOverlap = -1;
			GLFWmonitor* bestMonitor = nullptr;
			for (int index = 0; index < monitorCount; ++index)
			{
				int x = 0, y = 0, width = 0, height = 0;
				glfwGetMonitorWorkarea(monitors[index], &x, &y, &width, &height);
				if (width <= 0 || height <= 0)
					continue;
				const long long overlapWidth = (std::max)(0, (std::min)(windowX + windowWidth, x + width) - (std::max)(windowX, x));
				const long long overlapHeight = (std::max)(0, (std::min)(windowY + windowHeight, y + height) - (std::max)(windowY, y));
				const long long overlap = overlapWidth * overlapHeight;
				if (overlap > bestOverlap)
				{
					bestOverlap = overlap;
					areaX = x; areaY = y; areaWidth = width; areaHeight = height;
					bestMonitor = monitors[index];
				}
			}
			if (bestOverlap < 0)
				return;   // no monitor reports a work area (headless): the window stays as it is
			// Shrink only a window larger than the whole monitor: one that merely overlaps the taskbar keeps its size (the click
			// scripts and their screenshots rely on the size they ask for); its position is still kept inside the work area.
			const GLFWvidmode* mode = (bestMonitor != nullptr ? glfwGetVideoMode(bestMonitor) : nullptr);
			const int limitWidth = (mode != nullptr ? mode->width : areaWidth);
			const int limitHeight = (mode != nullptr ? mode->height : areaHeight);
			const int newWidth = (std::min)(windowWidth, (std::max)(320, limitWidth - frameLeft - frameRight));
			const int newHeight = (std::min)(windowHeight, (std::max)(240, limitHeight - frameTop - frameBottom));
			const int lowestX = areaX + frameLeft;
			const int lowestY = areaY + frameTop;
			const int highestX = (std::max)(lowestX, areaX + areaWidth - frameRight - newWidth);
			const int highestY = (std::max)(lowestY, areaY + areaHeight - frameBottom - newHeight);
			const int newX = (bestOverlap == 0 ? (lowestX + highestX) / 2 : std::clamp(windowX, lowestX, highestX));
			const int newY = (bestOverlap == 0 ? (lowestY + highestY) / 2 : std::clamp(windowY, lowestY, highestY));
			if (newWidth != windowWidth || newHeight != windowHeight)
				glfwSetWindowSize(window, newWidth, newHeight);
			if (newX != windowX || newY != windowY)
				glfwSetWindowPos(window, newX, newY);
		}
	}

	RedSquirrelAppWindow::~RedSquirrelAppWindow()
	{
		// Click pictures still being written: cancel the ones not started, wait for the one in flight (a few seconds at most).
		TaskHub& hub = TaskHub::Instance();
		for (const TaskId id : pictureTasks)
			hub.Cancel(id);
		if (!pictureTasks.empty())
			hub.WaitForIdle(5.0);
		if (backendsReady)
		{
			ImGui_ImplOpenGL3_Shutdown();
			ImGui_ImplGlfw_Shutdown();
		}
		if (ImGui::GetCurrentContext() != nullptr)
			ImGui::DestroyContext();
		if (window != nullptr)
			glfwDestroyWindow(window);
		glfwTerminate();
	}

	bool RedSquirrelAppWindow::Open(const char* title, int width, int height, std::string& error)
	{
		MarkUiThread();   // whoever opens the window draws it (also when embedded in a host)
		if (!glfwInit())
		{
			error = "GLFW could not start (no display?)";
			return false;
		}
		// OpenGL 3.2 core is the highest every desktop has, macOS included.
		glfwWindowHint(GLFW_CONTEXT_VERSION_MAJOR, 3);
		glfwWindowHint(GLFW_CONTEXT_VERSION_MINOR, 2);
		glfwWindowHint(GLFW_OPENGL_PROFILE, GLFW_OPENGL_CORE_PROFILE);
		glfwWindowHint(GLFW_OPENGL_FORWARD_COMPAT, GLFW_TRUE);
		glfwWindowHint(GLFW_SCALE_TO_MONITOR, GLFW_TRUE);
		window = glfwCreateWindow(width, height, title, nullptr, nullptr);
		if (window == nullptr)
		{
			error = "No OpenGL 3.2 window could be made";
			return false;
		}
		KeepWindowOnScreen(window);
		glfwMakeContextCurrent(window);
		glfwSwapInterval(1);

		IMGUI_CHECKVERSION();
		ImGui::CreateContext();
		ImGui_ImplGlfw_InitForOpenGL(window, true);
		ClipboardInstall();   // after the backend: replaces its blocking clipboard functions (Windows)
		SetOpenLinkCopier([](const std::string& link) { ClipboardWrite(link); });   // Phase 1: an address is copied, not opened
		ImGui_ImplOpenGL3_Init("#version 150");
		backendsReady = true;
		return true;
	}

	bool RedSquirrelAppWindow::BeginFrame()
	{
		// At most 60 frames a second, whatever the driver does with vsync: some drivers return from the swap at
		// once, and the window then redrew thousands of times a second, two cores busy doing nothing.
		constexpr double kFrameSeconds = 1.0 / 60.0;
		// Waiting handles input as it comes; a busy mouse still gets at most one frame per 1/60 s.
		for (double sinceLast = glfwGetTime() - lastFrameStart; sinceLast < kFrameSeconds; sinceLast = glfwGetTime() - lastFrameStart)
			glfwWaitEventsTimeout(kFrameSeconds - sinceLast);
		lastFrameStart = glfwGetTime();
		glfwPollEvents();
		if (glfwWindowShouldClose(window))
			return false;
		while (glfwGetWindowAttrib(window, GLFW_ICONIFIED) != 0 && !glfwWindowShouldClose(window))
			glfwWaitEventsTimeout(0.1);   // minimised: no frames, no busy loop
		ImGui_ImplOpenGL3_NewFrame();
		ImGui_ImplGlfw_NewFrame();
		ImGui::NewFrame();
		return true;
	}

	void RedSquirrelAppWindow::EndFrame(float red, float green, float blue)
	{
		ImGui::Render();
		int width = 0;
		int height = 0;
		glfwGetFramebufferSize(window, &width, &height);
		glViewport(0, 0, width, height);
		glClearColor(red, green, blue, 1.0f);
		glClear(GL_COLOR_BUFFER_BIT);
		ImGui_ImplOpenGL3_RenderDrawData(ImGui::GetDrawData());
		if (!captureFile.empty())
		{
			const SlowScope captureScope("capture screenshot", SlowKind::Wait);
			// Read before the swap, from the frame just drawn; OpenGL's rows run bottom up.
			std::vector<unsigned char> rgba(static_cast<std::size_t>(width) * static_cast<std::size_t>(height) * 4);
			glPixelStorei(GL_PACK_ALIGNMENT, 1);
			glReadPixels(0, 0, width, height, GL_RGBA, GL_UNSIGNED_BYTE, rgba.data());
			std::vector<unsigned char> rgb(static_cast<std::size_t>(width) * static_cast<std::size_t>(height) * 3);
			for (int row = 0; row < height; ++row)
				for (int column = 0; column < width; ++column)
					for (int channel = 0; channel < 3; ++channel)
						rgb[(static_cast<std::size_t>(row) * width + column) * 3 + channel] =
							rgba[(static_cast<std::size_t>(height - 1 - row) * width + column) * 4 + channel];
			// A part only: the rectangle asked for, kept inside the frame.
			int left = std::clamp(captureCrop[0], 0, width), top = std::clamp(captureCrop[1], 0, height);
			int right = std::clamp(captureCrop[2], 0, width), bottom = std::clamp(captureCrop[3], 0, height);
			if (right - left < 8 || bottom - top < 8)
			{
				left = 0; top = 0; right = width; bottom = height;
			}
			const int partWidth = right - left;
			const int partHeight = bottom - top;
			std::vector<unsigned char> part(static_cast<std::size_t>(partWidth) * static_cast<std::size_t>(partHeight) * 3);
			for (int row = 0; row < partHeight; ++row)
				std::copy_n(&rgb[(static_cast<std::size_t>(top + row) * width + left) * 3], static_cast<std::size_t>(partWidth) * 3,
					&part[static_cast<std::size_t>(row) * partWidth * 3]);
			const auto save = [](std::filesystem::path file, int pictureWidth, int pictureHeight, std::vector<unsigned char> pixels, bool withThumbnail)
			{
				WritePng(file, pictureWidth, pictureHeight, pixels);
				if (withThumbnail)
					WriteThumbnail(file.replace_extension(".thumb"), pictureWidth, pictureHeight, pixels);
			};
			if (captureInBackground)
			{
				// A tracked Background task (Activity lists it; closing the app cancels it), not a detached thread.
				TaskHub& hub = TaskHub::Instance();
				pictureTasks.erase(std::remove_if(pictureTasks.begin(), pictureTasks.end(), [&hub](TaskId id)
					{ TaskInfo info; return (!hub.Find(id, info) || IsFinished(info.state)); }), pictureTasks.end());
				auto pixels = std::make_shared<std::vector<unsigned char>>(std::move(part));
				const std::filesystem::path file = captureFile;
				const bool withThumbnail = captureThumbnail;
				pictureTasks.push_back(hub.Submit("Save click picture " + file.filename().string(), TaskKind::Export,
					[save, file, partWidth, partHeight, pixels, withThumbnail](TaskContext& context)
					{
						if (!context.Cancelled())
							save(file, partWidth, partHeight, std::move(*pixels), withThumbnail);
					},
					SubmitOptions{ TaskLane::Background, std::string(), 0.0 }));
			}
			else
				save(captureFile, partWidth, partHeight, std::move(part), captureThumbnail);
			captureFile.clear();
			captureThumbnail = false;
			captureInBackground = false;
		}
		glfwSwapBuffers(window);
	}

	void RedSquirrelAppWindow::WaitForPictures()
	{
		TaskHub& hub = TaskHub::Instance();
		const auto until = std::chrono::steady_clock::now() + std::chrono::seconds(10);
		for (const TaskId id : pictureTasks)
		{
			TaskInfo info;
			while (hub.Find(id, info) && !IsFinished(info.state) && std::chrono::steady_clock::now() < until)
				std::this_thread::sleep_for(std::chrono::milliseconds(5));
		}
		pictureTasks.clear();
	}

	void RedSquirrelAppWindow::Hide()
	{
		if (window != nullptr)
			glfwHideWindow(window);
	}

	void RedSquirrelAppWindow::ApplyFrameTheme(bool dark, ImVec4 caption, ImVec4 text, ImVec4 border)
	{
#ifdef _WIN32
		if (window == nullptr)
			return;
		HWND handle = glfwGetWin32Window(window);
		if (handle == nullptr)
			return;
		const auto toColorRef = [](const ImVec4& colour) {
			const auto channel = [](float value) { return static_cast<DWORD>(value < 0.0f ? 0.0f : (value > 1.0f ? 255.0f : value * 255.0f + 0.5f)); };
			return static_cast<COLORREF>(channel(colour.x) | (channel(colour.y) << 8) | (channel(colour.z) << 16));
		};
		// 20 is the dark-mode flag from Windows 10 20H1 on; 19 on the first builds that had it. Every failure is ignored.
		const BOOL useDark = dark ? TRUE : FALSE;
		if (FAILED(DwmSetWindowAttribute(handle, 20, &useDark, sizeof(useDark))))
			DwmSetWindowAttribute(handle, 19, &useDark, sizeof(useDark));
		// Windows 11 only (34 border, 35 caption, 36 caption text); older Windows returns an error and keeps its frame.
		const COLORREF captionColour = toColorRef(caption);
		const COLORREF textColour = toColorRef(text);
		const COLORREF borderColour = toColorRef(border);
		DwmSetWindowAttribute(handle, 35, &captionColour, sizeof(captionColour));
		DwmSetWindowAttribute(handle, 36, &textColour, sizeof(textColour));
		DwmSetWindowAttribute(handle, 34, &borderColour, sizeof(borderColour));
#else
		(void)dark; (void)caption; (void)text; (void)border;
#endif
	}

	float RedSquirrelAppWindow::ContentScale() const
	{
		float horizontal = 1.0f;
		float vertical = 1.0f;
		if (window != nullptr)
			glfwGetWindowContentScale(window, &horizontal, &vertical);
		return (horizontal > 0.0f ? horizontal : 1.0f);
	}

	void RedSquirrelAppWindow::RequestClose()
	{
		glfwSetWindowShouldClose(window, GLFW_TRUE);
	}
}

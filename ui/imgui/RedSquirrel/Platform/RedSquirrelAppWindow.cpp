#include "RedSquirrelAppWindow.h"

#include <GLFW/glfw3.h>

#include "imgui.h"
#include "imgui_impl_glfw.h"
#include "imgui_impl_opengl3.h"
#include "RedSquirrelPng.h"

namespace redsquirrel
{
	RedSquirrelAppWindow::~RedSquirrelAppWindow()
	{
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
		glfwMakeContextCurrent(window);
		glfwSwapInterval(1);

		IMGUI_CHECKVERSION();
		ImGui::CreateContext();
		ImGui_ImplGlfw_InitForOpenGL(window, true);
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
			WritePng(captureFile, width, height, rgb);
			captureFile.clear();
		}
		glfwSwapBuffers(window);
	}

	void RedSquirrelAppWindow::Hide()
	{
		if (window != nullptr)
			glfwHideWindow(window);
	}

	void RedSquirrelAppWindow::RequestClose()
	{
		glfwSetWindowShouldClose(window, GLFW_TRUE);
	}
}

#include "GUI_RedSquirrelMainWindow.h"

#include "IconsFontAwesome7.h"
#include "imgui_internal.h"   // DockBuilder, for the first-run layout only

namespace redsquirrel
{
	GUI_RedSquirrelMainWindow::GUI_RedSquirrelMainWindow(RedSquirrelBridge& bridgeToUse)
		: bridge(bridgeToUse), settings(bridgeToUse), chat(bridgeToUse, settings), code(bridgeToUse, chat),
		  navigator(bridgeToUse, chat, code, [this] { settings.Open(); }), atlas(bridgeToUse, chat)
	{
	}

	void GUI_RedSquirrelMainWindow::Start()
	{
		theme = std::make_unique<GUI_RedSquirrelThemeRuntime>("ui.toml");
		chat.SetOpenFile([this](const std::string& relPath, int line) { code.Open(relPath, line); });
		settings.SetAppearanceFile("ui.toml");
		settings.Start();
		navigator.Start();
	}

	void GUI_RedSquirrelMainWindow::PumpEvents()
	{
		for (const Event& event : bridge.PollEvents())
		{
			settings.OnEvent(event);
			chat.OnEvent(event);
			navigator.OnEvent(event);
			code.OnEvent(event);
			atlas.OnEvent(event);
		}
	}

	void GUI_RedSquirrelMainWindow::DrawMenuContents()
	{
		ImGui::MenuItem(ICON_FA_COMMENTS "  Chat", nullptr, &showChat);
		ImGui::MenuItem(ICON_FA_FOLDER_TREE "  Navigator", nullptr, &showNavigator);
		ImGui::MenuItem(ICON_FA_FILE_CODE "  Code", nullptr, &showCode);
		ImGui::MenuItem(ICON_FA_MAP "  Atlas", nullptr, &showAtlas);
		ImGui::Separator();
		const bool canUndo = chat.CanUndo();
		if (ImGui::MenuItem(ICON_FA_ROTATE_LEFT "  Undo last step", "Ctrl+Z", false, canUndo))
			chat.Undo();
		if (ImGui::MenuItem(ICON_FA_ROTATE_RIGHT "  Redo step", "Ctrl+Y", false, canUndo))
			chat.Redo();
		ImGui::Separator();
		if (ImGui::MenuItem(ICON_FA_GEAR "  Settings..."))
			settings.Open();
	}

	void GUI_RedSquirrelMainWindow::DrawWindows()
	{
		PumpEvents();
		theme->Refresh();
		const RedSquirrelTheme& current = theme->Current();
		if (showNavigator)
			navigator.Draw(current);
		atlas.SetRepository(navigator.RepositoryId());
		if (showCode)
			code.Draw(current);
		if (showAtlas)
			atlas.Draw(current);
		if (showChat)
			chat.Draw(current);
		settings.Draw(current);
	}

	void GUI_RedSquirrelMainWindow::BuildDefaultLayout(unsigned int dockspaceId)
	{
#ifdef IMGUI_HAS_DOCK
		ImGuiDockNode* node = ImGui::DockBuilderGetNode(dockspaceId);
		if (node != nullptr && node->IsSplitNode())
			return;   // the person's saved layout wins
		ImGui::DockBuilderRemoveNode(dockspaceId);
		ImGui::DockBuilderAddNode(dockspaceId, ImGuiDockNodeFlags_DockSpace);
		ImGui::DockBuilderSetNodeSize(dockspaceId, ImGui::GetMainViewport()->WorkSize);
		ImGuiID chatNode = dockspaceId;
		const ImGuiID leftNode = ImGui::DockBuilderSplitNode(chatNode, ImGuiDir_Left, 0.24f, nullptr, &chatNode);
		ImGui::DockBuilderDockWindow("###RedSquirrel/Navigator", leftNode);
		ImGui::DockBuilderDockWindow("###RedSquirrel/Code", chatNode);
		ImGui::DockBuilderDockWindow("###RedSquirrel/Atlas", chatNode);
		ImGui::DockBuilderDockWindow("###RedSquirrel/Chat", chatNode);   // docked last, so the chat tab is in front
		ImGui::DockBuilderFinish(dockspaceId);
#else
		(void)dockspaceId;
#endif
	}

	void GUI_RedSquirrelMainWindow::Frame()
	{
		if (ImGui::BeginMainMenuBar())
		{
			if (ImGui::BeginMenu("RedSquirrel"))
			{
				DrawMenuContents();
				ImGui::Separator();
				if (ImGui::MenuItem("Exit", "Alt+F4"))
					quitRequested = true;
				ImGui::EndMenu();
			}
			if (ImGui::BeginMenu("View"))
			{
				if (ImGui::MenuItem("Dark", nullptr, darkStyle))
				{
					darkStyle = true;
					ImGui::StyleColorsDark();
				}
				if (ImGui::MenuItem("Light", nullptr, !darkStyle))
				{
					darkStyle = false;
					ImGui::StyleColorsLight();
				}
				ImGui::EndMenu();
			}
			ImGui::EndMainMenuBar();
		}
#ifdef IMGUI_HAS_DOCK
		const ImGuiID dockspaceId = ImGui::GetID("RedSquirrel/Dockspace");
		if (!layoutChecked)
		{
			layoutChecked = true;
			BuildDefaultLayout(dockspaceId);
		}
		ImGui::DockSpaceOverViewport(dockspaceId, ImGui::GetMainViewport());
#endif
		DrawWindows();
	}
}

#include "GUI_RedSquirrelMainWindow.h"

#include <string>

#include <map>

#include <chrono>

#include "IconsFontAwesome7.h"
#include "GUI_RedSquirrelMarkdown.h"
#include "GUI_RedSquirrelWidgets.h"
#include "RedSquirrelLog.h"
#include "imgui_internal.h"   // DockBuilder, for the first-run layout only

namespace redsquirrel
{
	GUI_RedSquirrelMainWindow::GUI_RedSquirrelMainWindow(RedSquirrelBridge& bridgeToUse)
		: bridge(bridgeToUse), settings(bridgeToUse), chat(bridgeToUse, settings, bridgeToUse.Session()), code(bridgeToUse, chat),
		  navigator(bridgeToUse, chat, code, bridgeToUse.Session(), [this] { settings.Open(); }), atlas(bridgeToUse, chat),
		  flowEditor(bridgeToUse.Session())
	{
	}

	void GUI_RedSquirrelMainWindow::Start()
	{
		theme = std::make_unique<GUI_RedSquirrelThemeRuntime>("ui.toml");
		chat.SetOpenFile([this](const std::string& relPath, int line) { code.Open(relPath, line); });
		atlas.SetOpenFile([this](const std::string& relPath, int line) { code.Open(relPath, line); });
		// A code name in the chat (or anywhere Markdown is drawn) opens in the side panel, in its own tab.
		SetInlineCodeAction([this](const std::string& name) { atlas.OpenName(name); });
		code.SetShowInAtlas([this](const std::string& relPath) { atlas.Open("file", relPath); });
		navigator.SetShowInAtlas([this](const std::string& relPath)
		{
			showAtlas = true;
			atlas.Open("file", relPath);
		});
		chat.SetOpenPicture([this](const std::string& kind, const std::string& target) { atlas.Explain(kind, target); });
		chat.SetOpenDiff([this](const std::string& title, const std::vector<DiffFile>& files) { diffViewer.Show(title, files); });
		chat.SetConversationsChanged([this] {
			navigator.RefreshConversations();
			if (!gitRepoId.empty())
				bridge.GetGitStatus(gitRepoId);   // a finished Build run may have committed a change
		});
		chat.SetOpenTrace([this](const std::string& traceId) {
			tracePanel.Show(traceId);
			LoadTrace(traceId);
		});
		settings.SetAppearanceFile("ui.toml");
		settings.Start();
		navigator.Start();
	}

	void GUI_RedSquirrelMainWindow::PumpEvents()
	{
		for (const UiRequest& request : bridge.Session().TakeUiRequests())
		{
			if (request.action == "open_file")
				code.Open(request.path, request.line);
			else if (request.action == "pin_file" && !chat.ConversationId().empty())
				bridge.AddPin(chat.ConversationId(), request.path);
			else if (request.action == "show_picture")
				atlas.Explain(request.view, request.target);
		}
		for (const Event& event : bridge.PollEvents())
		{
			settings.OnEvent(event);
			chat.OnEvent(event);
			navigator.OnEvent(event);
			code.OnEvent(event);
			if (event.type == EventType::GitStatus && event.ctxRepo == gitRepoId && event.ok)
			{
				branch = event.payload.value("branch", "");
				uncommitted = event.payload.value("uncommitted", 0);
			}
			const bool workTreeMayHaveChanged = event.type == EventType::Undo || event.type == EventType::Redo;
			if (workTreeMayHaveChanged && !gitRepoId.empty())
				bridge.GetGitStatus(gitRepoId);
			atlas.OnEvent(event);
		}
	}

	void GUI_RedSquirrelMainWindow::LoadTrace(const std::string& traceId)
	{
		const RunTrace* trace = chat.Trace(traceId);
		if (trace == nullptr)
		{
			tracePanel.Load(traceId, false, "This run's steps were not seen in this session.", {}, {});
			return;
		}
		std::vector<TraceStepRow> steps;
		for (const RunTraceStep& step : trace->steps)
			steps.push_back({ step.kind, step.name, step.input, step.output, step.error, step.durationMs });
		const std::string summary = "Flow: " + trace->flow + "   Status: " + trace->status + "   Time: " + std::to_string(trace->totalMs) +
			" ms   Tokens: " + std::to_string(trace->usage.input) + " in, " + std::to_string(trace->usage.output) + " out" +
			(trace->usage.cacheRead > 0 ? ", " + std::to_string(trace->usage.cacheRead) + " from cache" : "");
		tracePanel.Load(traceId, true, {}, steps, summary);
	}

	void GUI_RedSquirrelMainWindow::DrawStatusStrip()
	{
#ifdef IMGUI_HAS_DOCK
		const ImGuiWindowFlags flags = ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_MenuBar;
		if (ImGui::BeginViewportSideBar("##RedSquirrelStatus", ImGui::GetMainViewport(), ImGuiDir_Down, ImGui::GetFrameHeight(), flags))
		{
			if (ImGui::BeginMenuBar())
			{
				const RedSquirrelTheme& current = theme->Current();
				const ImVec4 muted = ToVec4(current.Get(Token::TextMuted));
				const RepositoryRow* repository = navigator.CurrentRepository();
				ImGui::TextColored(muted, ICON_FA_CODE_BRANCH "  %s", repository ? repository->name.c_str() : "No repository");
				if (repository != nullptr)
				{
					const IndexStatusView& index = navigator.Index();
					ImGui::SameLine(0.0f, current.metrics.Space(5));
					if (index.running)
						ImGui::TextColored(muted, ICON_FA_ARROWS_ROTATE "  %s", index.Describe().c_str());
					else
						ImGui::TextColored(muted, "%d files, %d symbols", repository->files, repository->symbols);
					if (!branch.empty())
					{
						ImGui::SameLine(0.0f, current.metrics.Space(5));
						if (uncommitted > 0)
							ImGui::TextColored(ToVec4(current.Get(Token::Warning)), ICON_FA_CODE_BRANCH "  %s  (%d uncommitted)", branch.c_str(), uncommitted);
						else
							ImGui::TextColored(muted, ICON_FA_CODE_BRANCH "  %s", branch.c_str());
					}
				}
				const std::string model = chat.SelectedModel().empty() ? std::string("default model") : chat.SelectedModel();
				const float modelWidth = ImGui::CalcTextSize(model.c_str()).x + ImGui::GetFontSize() * 2.0f;
				ImGui::SameLine(ImGui::GetWindowWidth() - modelWidth - current.metrics.Space(3));
				ImGui::TextColored(muted, ICON_FA_BRAIN "  %s", model.c_str());
				ImGui::EndMenuBar();
			}
		}
		ImGui::End();
#endif
	}

	void GUI_RedSquirrelMainWindow::DrawMenuContents()
	{
		ImGui::MenuItem(ICON_FA_COMMENTS "  Chat", nullptr, &showChat);
		ImGui::MenuItem(ICON_FA_FOLDER_TREE "  Navigator", nullptr, &showNavigator);
		ImGui::MenuItem(ICON_FA_FILE_CODE "  Code", nullptr, &showCode);
		if (ImGui::MenuItem(ICON_FA_MAP "  Side panel (Atlas)", nullptr, atlas.Visible()))
		{
			if (atlas.Visible())
				atlas.Hide();
			else
				atlas.Show();
		}
		if (ImGui::MenuItem(ICON_FA_TABLE_COLUMNS "  Reset layout"))
			resetLayout = true;
		ImGui::MenuItem(ICON_FA_DIAGRAM_PROJECT "  Flows", nullptr, &showFlows);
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
		const StyleScope style(current);   // the RedSquirrel look for its own windows only
		// A panel that takes long to draw is named in the log, at most once a second each: a frozen window shows where.
		const auto timed = [](const char* panel, const auto& draw)
		{
			static std::map<std::string, double> lastReported;
			const auto started = std::chrono::steady_clock::now();
			draw();
			const double seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - started).count();
			if (seconds > 0.25 && ImGui::GetTime() - lastReported[panel] > 1.0)
			{
				lastReported[panel] = ImGui::GetTime();
				Log(LogLevel::Warning, std::string("Slow frame: ") + panel + " took " + std::to_string(seconds).substr(0, 5) + " s");
			}
		};
		if (showNavigator)
			timed("Explorer", [&] { navigator.Draw(current); });
		atlas.SetRepository(navigator.RepositoryId());
		if (navigator.RepositoryId() != gitRepoId)
		{
			gitRepoId = navigator.RepositoryId();
			branch.clear();
			uncommitted = 0;
			if (!gitRepoId.empty())
				bridge.GetGitStatus(gitRepoId);
		}
		timed("Diff", [&] { diffViewer.Draw(current); });
		tracePanel.Draw(current);
		if (showCode)
			timed("Code", [&] { code.Draw(current); });
		if (showAtlas)
			timed("Atlas", [&] { atlas.Draw(current); });
		if (showChat)
			timed("Chat", [&] { chat.Draw(current); });
		if (showFlows)
			flowEditor.Draw(current, &showFlows);
		settings.Draw(current);
	}

	void GUI_RedSquirrelMainWindow::BuildDefaultLayout(unsigned int dockspaceId)
	{
#ifdef IMGUI_HAS_DOCK
		ImGuiDockNode* node = ImGui::DockBuilderGetNode(dockspaceId);
		if (node != nullptr && node->IsSplitNode() && !resetLayout)
			return;   // the person's saved layout wins, until they ask for the default again
		resetLayout = false;
		ImGui::DockBuilderRemoveNode(dockspaceId);
		ImGui::DockBuilderAddNode(dockspaceId, ImGuiDockNodeFlags_DockSpace);
		ImGui::DockBuilderSetNodeSize(dockspaceId, ImGui::GetMainViewport()->WorkSize);
		// Explorer on the left, the chat in the middle, the side panel (Atlas, with Code behind it) on the right.
		ImGuiID chatNode = dockspaceId;
		const ImGuiID leftNode = ImGui::DockBuilderSplitNode(chatNode, ImGuiDir_Left, 0.20f, nullptr, &chatNode);
		const ImGuiID sideNode = ImGui::DockBuilderSplitNode(chatNode, ImGuiDir_Right, 0.45f, nullptr, &chatNode);
		ImGui::DockBuilderDockWindow("###RedSquirrel/Navigator", leftNode);
		ImGui::DockBuilderDockWindow("###RedSquirrel/Chat", chatNode);
		ImGui::DockBuilderDockWindow("###RedSquirrel/Code", sideNode);
		ImGui::DockBuilderDockWindow("###RedSquirrel/Atlas", sideNode);   // docked last, so it is in front
		ImGui::DockBuilderFinish(dockspaceId);
#else
		(void)dockspaceId;
#endif
	}

	void GUI_RedSquirrelMainWindow::Frame()
	{
		ApplyAppChrome(theme->Current());   // the app is its own host: no blue frame around the panels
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
		DrawStatusStrip();
		const ImGuiID dockspaceId = ImGui::GetID("RedSquirrel/Dockspace");
		if (!layoutChecked || resetLayout)
		{
			layoutChecked = true;
			BuildDefaultLayout(dockspaceId);
		}
		ImGui::DockSpaceOverViewport(dockspaceId, ImGui::GetMainViewport());
#endif
		DrawWindows();
	}
}

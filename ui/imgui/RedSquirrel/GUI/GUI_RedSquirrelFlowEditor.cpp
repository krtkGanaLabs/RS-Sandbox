#include "GUI_RedSquirrelFlowEditor.h"
#include "GUI_RedSquirrelSessions.h"

#include <algorithm>
#include <vector>
#include <cfloat>
#include <cctype>
#include <cmath>
#include <cstdlib>
#include <set>

#include "GUI_RedSquirrelWidgets.h"
#include "RedSquirrelWorkState.h"
#include "imgui_internal.h"   // BringWindowToDisplayFront, for Flows over the chat and the reader
#include "RedSquirrelCapabilities.h"
#include "IconsFontAwesome7.h"
#include "GUI_RedSquirrelThemeRuntime.h"

namespace redsquirrel
{
	namespace
	{
		constexpr float kNodeWidth = 190.0f;
		constexpr float kZoomLeast = 0.4f;
		constexpr float kZoomReadable = 0.8f;   // fitting stops here, where names still read; a longer flow pans instead
		constexpr float kZoomMost = 1.6f;
		constexpr float kHeaderHeight = 26.0f;
		constexpr float kPinRow = 22.0f;
		constexpr float kPinRadius = 6.0f;

		int ResizeString(ImGuiInputTextCallbackData* data)
		{
			if (data->EventFlag == ImGuiInputTextFlags_CallbackResize)
			{
				auto* text = static_cast<std::string*>(data->UserData);
				text->resize(static_cast<size_t>(data->BufTextLen));
				data->Buf = text->data();
			}
			return 0;
		}

		// ImGui text input straight into a std::string.
		bool InputString(const char* label, std::string& text, bool multiline = false, float height = 0.0f)
		{
			const ImGuiInputTextFlags flags = ImGuiInputTextFlags_CallbackResize;
			return multiline
				? ImGui::InputTextMultiline(label, text.data(), text.capacity() + 1, ImVec2(-1.0f, height), flags, ResizeString, &text)
				: ImGui::InputText(label, text.data(), text.capacity() + 1, flags, ResizeString, &text);
		}

		float NodeHeight(const FlowNode& node)
		{
			const size_t rows = std::max<size_t>({ node.InputPins().size(), node.OutputPins().size(), 1 });
			return (kHeaderHeight + static_cast<float>(rows) * kPinRow + 6.0f + (node.name.empty() ? 0.0f : 18.0f));   // + the kind's line
		}

		float NodeWidth(const FlowNode&)
		{
			return kNodeWidth;
		}

		// Tidy, left to right: the pins sit on the sides of the boxes, so Start is on the left, End on the right and
		// links run sideways. The core lays out in rows (top to bottom); laying out with width and height swapped and
		// then turning the picture gives the columns.
		void TidySideways(FlowGraph& flow)
		{
			float tallest = 0.0f;
			for (const auto& node : flow.Nodes())
				tallest = (std::max)(tallest, NodeHeight(*node));
			flow.Arrange(tallest, &NodeWidth, 36.0f, 70.0f);
			for (const auto& node : flow.Nodes())
				std::swap(node->position.x, node->position.y);
		}

		ImVec2 PinPoint(ImVec2 nodeCorner, size_t index, bool output)
		{
			return ImVec2(nodeCorner.x + (output ? kNodeWidth : 0.0f), nodeCorner.y + kHeaderHeight + (static_cast<float>(index) + 0.5f) * kPinRow);
		}

		bool Near(ImVec2 point, ImVec2 target, float radius)
		{
			const float dx = point.x - target.x;
			const float dy = point.y - target.y;
			return dx * dx + dy * dy <= radius * radius;
		}

		// The run view's colours, by what a node is doing: idle grey, ready amber, running blue, done green, done on the other
		// output teal, error red (the states APACE's process editor shows).
		ImU32 StateColour(const RedSquirrelTheme& theme, NodeState state)
		{
			switch (state)
			{
			case NodeState::Ready: return ToU32(theme.Get(Token::Warning));
			case NodeState::Running: return ToU32(theme.Get(Token::Info));
			case NodeState::Done: return ToU32(theme.Get(Token::Success));
			case NodeState::DoneAlt: return ToU32(Mix(theme.Get(Token::Success), theme.Get(Token::Info), 0.5f));
			case NodeState::Error: return ToU32(theme.Get(Token::Error));
			case NodeState::Idle: break;
			}
			return ToU32(theme.Get(Token::TextMuted));
		}

		const char* StateLabel(NodeState state)
		{
			switch (state)
			{
			case NodeState::Ready: return "Ready";
			case NodeState::Running: return "Running";
			case NodeState::Done: return "Done";
			case NodeState::DoneAlt: return "Done (other)";
			case NodeState::Error: return "Error";
			case NodeState::Idle: break;
			}
			return "Idle";
		}

		ImVec2 BreakpointPoint(ImVec2 nodeCorner)
		{
			return ImVec2(nodeCorner.x + 2.0f, nodeCorner.y + 2.0f);
		}

		// The "on error" output every step has: on the card's bottom edge, right of the middle, in the error tone.
		ImVec2 ErrorPinPoint(ImVec2 nodeCorner, const FlowNode& node)
		{
			return ImVec2(nodeCorner.x + kNodeWidth - 26.0f, nodeCorner.y + NodeHeight(node));
		}

		bool HasErrorPin(const FlowNode& node)
		{
			const std::string type = node.Type();
			return (type != "NodeStart" && type != "NodeEnd" && type != "NodeNote" && type != "NodePlaceholder" && !node.OutputPins().empty());
		}

		std::string OriginName(FlowOrigin origin)
		{
			return origin == FlowOrigin::Team ? "team" : origin == FlowOrigin::Personal ? "yours" : "built-in";
		}
	}

	namespace
	{
		std::vector<std::string> Lines(const std::string& text)
		{
			std::vector<std::string> lines;
			std::size_t start = 0;
			while (start <= text.size())
			{
				std::size_t end = text.find('\n', start);
				if (end == std::string::npos)
					end = text.size();
				if (end > start)
					lines.push_back(text.substr(start, end - start));
				start = end + 1;
			}
			return lines;
		}

		std::string JoinLines(const std::vector<std::string>& lines)
		{
			std::string text;
			for (const std::string& line : lines)
				text += (text.empty() ? "" : "\n") + line;
			return text;
		}

		// A value name: typed, or picked from the names the flow already uses.
		bool ValueName(const char* id, std::string& value, const std::vector<std::string>& known)
		{
			bool changed = false;
			const float arrow = ImGui::GetFrameHeight();
			ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x - arrow - ImGui::GetStyle().ItemInnerSpacing.x);
			changed |= InputString(id, value);
			ImGui::SameLine(0.0f, ImGui::GetStyle().ItemInnerSpacing.x);
			ImGui::PushID(id);
			if (ImGui::ArrowButton("##known", ImGuiDir_Down))
				ImGui::OpenPopup("##knownValues");
			if (ImGui::IsItemHovered())
				ImGui::SetTooltip("Values this flow already uses");
			if (ImGui::BeginPopup("##knownValues"))
			{
				for (const std::string& name : known)
					if (ImGui::Selectable(name.c_str(), name == value))
					{
						value = name;
						changed = true;
					}
				ImGui::EndPopup();
			}
			ImGui::PopID();
			return changed;
		}

		// Ticks for a list property: each offered name once, the ones in the list ticked; names the list holds
		// that are not offered stay, ticked, at the end.
		bool TickList(std::string& value, const std::vector<std::pair<std::string, std::string>>& offered, const RedSquirrelTheme& theme)
		{
			std::vector<std::string> chosen = Lines(value);
			std::vector<std::pair<std::string, std::string>> rows = offered;
			for (const std::string& name : chosen)
				if (std::none_of(rows.begin(), rows.end(), [&](const auto& row) { return row.first == name; }))
					rows.push_back({ name, "" });
			bool changed = false;
			for (const auto& [name, note] : rows)
			{
				bool on = std::find(chosen.begin(), chosen.end(), name) != chosen.end();
				if (ImGui::Checkbox(name.c_str(), &on))
				{
					if (on)
						chosen.push_back(name);
					else
						chosen.erase(std::remove(chosen.begin(), chosen.end(), name), chosen.end());
					changed = true;
				}
				if (!note.empty())
				{
					ImGui::SameLine();
					TextColoredWrapped(ToVec4(theme.Get(note == "changes" ? Token::Warning : Token::TextMuted)), "%s", note.c_str());
				}
			}
			if (changed)
				value = JoinLines(chosen);
			return changed;
		}
	}

	void GUI_RedSquirrelFlowEditor::Open(const std::string& name)
	{
		std::vector<std::string> warnings;
		flow = session.FlowFiles().Load(name, &warnings);
		openName = flow ? name : std::string();
		presetId.clear();
		runKey = flow ? "flow:" + name : std::string();
		dirty = false;
		ResetRun();
		breakpoints.clear();
		selected = dragging = linkFrom = 0;
		status = warnings.empty() ? std::string() : warnings.front();
		if (!flow)
			return;
		// Every flow opens tidied, Start to End in columns, so it reads the same way each time; Save keeps a layout
		// only when the person saves it, and the next open tidies it again.
		TidySideways(*flow);
		centerView = true;
		centerFrames = 0;
	}

	void GUI_RedSquirrelFlowEditor::Save(FlowOrigin where)
	{
		std::filesystem::path saved;
		const std::string problem = session.FlowFiles().Save(*flow, where, &saved);
		if (!problem.empty())
		{
			status = problem;
			return;
		}
		dirty = false;
		openName = flow->name;
		status = "Saved " + ToUtf8(saved.filename()) + (where == FlowOrigin::Team ? " in the repository; commit it for the team" : " for you");
	}

	void GUI_RedSquirrelFlowEditor::Draw(const RedSquirrelTheme& theme, bool* open)
	{
		// A page in the reader's place, like Settings; without a place to dock into, centred and large.
		ImGuiWindowFlags placement = ImGuiWindowFlags_None;
		if (overlay)
		{
			ImGui::SetNextWindowPos(overlayPosition, ImGuiCond_Always);
			ImGui::SetNextWindowSize(overlaySize, ImGuiCond_Always);
			placement = ImGuiWindowFlags_NoDocking | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoCollapse;
		}
		else if (dockTarget != 0)
			ImGui::SetNextWindowDockID(dockTarget, ImGuiCond_Always);
		else
		{
			const ImGuiViewport* viewport = ImGui::GetMainViewport();
			ImGui::SetNextWindowPos(ImVec2(viewport->WorkPos.x + viewport->WorkSize.x * 0.5f, viewport->WorkPos.y + viewport->WorkSize.y * 0.5f),
				ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
			ImGui::SetNextWindowSize(ImVec2(viewport->WorkSize.x * 0.75f, viewport->WorkSize.y * 0.8f), ImGuiCond_Appearing);
		}
		if (BeginFloatingWindow(theme, ICON_FA_DIAGRAM_PROJECT "  Flows###RedSquirrel/Flows", open, placement))
		{
			if (overlay)
				if (!ImGui::IsPopupOpen("", ImGuiPopupFlags_AnyPopupId))   // under a popup from the header (the camera, View)
					ImGui::BringWindowToDisplayFront(ImGui::GetCurrentWindow());
			// The library of every flow as cards first; a card opens the editor, a page of its own with a way back.
			{
				GUI_RedSquirrelFlowLibrary::Request asked = GUI_RedSquirrelFlowLibrary::Request::None;
				std::string askedKey;
				std::string askedInput;
				if (library.TakeRequest(asked, askedKey, askedInput))
				{
					if (asked == GUI_RedSquirrelFlowLibrary::Request::New)
						NewFlow();
					else
					{
						const std::string problem = OpenCard(askedKey, asked == GUI_RedSquirrelFlowLibrary::Request::DryRun ? 1
							: asked == GUI_RedSquirrelFlowLibrary::Request::Run ? 2 : 0, askedInput);
						if (!problem.empty())
							runNote = problem;
					}
				}
			}
			if (!pendingOpen.empty() && session.IsOpen())
			{
				Open(pendingOpen);   // a double-click on a Subflow step, or the eye in the add menu
				pendingOpen.clear();
				page = View::Editor;
			}
			if (page == View::Editor && !flow)
				page = View::Library;   // nothing to edit: back to the cards
			if (!session.IsOpen())
				TextColoredWrapped(ToVec4(theme.Get(Token::TextMuted)), "Open a repository first.");
			else if (page == View::Library)
				library.Draw(theme);
			else
				DrawEditorPage(theme);
			PollRun();
			NoteRunEnd();
		}
		ImGui::End();
	}

	// The editor as a page of its own: a way back to the library and the flow's name on top, the actions and the run
	// bar under it, then the canvas over the whole page between two side panels that fold away: the step palette with
	// the run on the left, the inspector (the flow's name and description, the step chosen) on the right.
	void GUI_RedSquirrelFlowEditor::DrawEditorPage(const RedSquirrelTheme& theme)
	{
		const std::vector<FlowEntry> entries = session.Flows();
		const bool connected = RedSquirrelCapabilities::Mode() == ModelMode::Connected;
		openNeedsModel = !presetId.empty() && openName.empty() ? presetNeedsModel
			: openName.empty() ? FlowNeedsModel(*flow)
			: std::any_of(entries.begin(), entries.end(), [&](const FlowEntry& entry) { return entry.name == openName && entry.needsModel; });

		if (ImGui::Button(ICON_FA_CHEVRON_LEFT "  Flows##flowsBack"))
		{
			page = View::Library;
			return;
		}
		if (ImGui::IsItemHovered())
			ImGui::SetTooltip("Back to the library");
		ImGui::SameLine(0.0f, theme.metrics.Scaled(16.0f));
		TitleText(theme, flow->name.empty() ? "Untitled flow" : flow->name.c_str());
		ImGui::SameLine();
		ImGui::AlignTextToFramePadding();
		TextColoredWrapped(ToVec4(theme.Get(dirty ? Token::Warning : Token::TextMuted)), "%s", dirty ? "unsaved" : status.c_str());
		// The panels' switches at the right of the title.
		const char* paletteLabel = showPalette ? ICON_FA_CHECK "  Palette##togglePalette" : "Palette##togglePalette";
		const char* inspectorLabel = showInspector ? ICON_FA_CHECK "  Inspector##toggleInspector" : "Inspector##toggleInspector";
		const ImGuiStyle& style = ImGui::GetStyle();
		const float togglesWidth = ImGui::CalcTextSize(paletteLabel, nullptr, true).x + ImGui::CalcTextSize(inspectorLabel, nullptr, true).x
			+ style.FramePadding.x * 4.0f + style.ItemSpacing.x + theme.metrics.Scaled(8.0f);
		ImGui::SameLine((std::max)(ImGui::GetCursorPosX(), ImGui::GetContentRegionMax().x - togglesWidth));
		if (ChipButton(theme, paletteLabel))
			showPalette = !showPalette;
		ImGui::SameLine();
		if (ChipButton(theme, inspectorLabel))
			showInspector = !showInspector;
		DrawToolbar(theme);
		DrawRunBar(theme);

		const float gap = style.ItemSpacing.x;
		const float paletteWidth = showPalette ? theme.metrics.Scaled(250.0f) : 0.0f;
		const float inspectorWidth = showInspector ? theme.metrics.Scaled(310.0f) : 0.0f;
		if (showPalette)
		{
			if (ImGui::BeginChild("##palette", ImVec2(paletteWidth, 0.0f), ImGuiChildFlags_Borders))
			{
				if (ImGui::CollapsingHeader(ICON_FA_PLUS "  Steps", ImGuiTreeNodeFlags_DefaultOpen))
				{
					// A click adds the step in the middle of what the canvas shows.
					const ImVec2 middle(canvasSize.x * 0.5f / zoom - pan.x, canvasSize.y * 0.5f / zoom - pan.y);
					std::string about;
					DrawStepPalette(theme, middle, about);
					if (!about.empty())
						TextDisabledWrapped("%s", about.c_str());
				}
				if (ImGui::CollapsingHeader(ICON_FA_PLAY "  Run", ImGuiTreeNodeFlags_DefaultOpen))
				{
					if (!connected)
					{
						bool shown = RedSquirrelCapabilities::ModelFlows();
						if (SwitchRow(theme, "##modelFlows", "Model flows", "Show the flows that run once a model is connected.", &shown))
							RedSquirrelCapabilities::SetSetting("show_model_flows", shown ? "on" : "off");
					}
					DrawRun(theme, connected || !openNeedsModel);
				}
			}
			ImGui::EndChild();
			ImGui::SameLine(0.0f, gap);
		}
		ImGui::BeginChild("##canvas", ImVec2(showInspector ? -(inspectorWidth + gap) : 0.0f, 0.0f), ImGuiChildFlags_Borders,
			ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse | ImGuiWindowFlags_NoMove);
		DrawCanvas(theme);
		ImGui::EndChild();
		if (showInspector)
		{
			ImGui::SameLine(0.0f, gap);
			if (ImGui::BeginChild("##selected", ImVec2(0.0f, 0.0f), ImGuiChildFlags_Borders))
			{
				ImGui::TextDisabled("Flow");
				ImGui::SetNextItemWidth(-1.0f);
				dirty |= InputString("##name", flow->name);
				ImGui::SetNextItemWidth(-1.0f);
				dirty |= InputString("##description", flow->description);
				if (ImGui::IsItemHovered() && !flow->description.empty())
					ImGui::SetTooltip("%s", flow->description.c_str());
				ImGui::Separator();
				DrawSelected(theme);
			}
			ImGui::EndChild();
		}
	}

	void GUI_RedSquirrelFlowEditor::NewFlow()
	{
		if (!session.IsOpen())
			return;
		flow = std::make_unique<FlowGraph>(session.FlowFiles().Registry());
		flow->name = "New flow";
		openName.clear();
		presetId.clear();
		runKey.clear();
		ResetRun();
		breakpoints.clear();
		dirty = true;
		selected = dragging = linkFrom = 0;
		status.clear();
		// Start and End sit where the flow is drawn, not off-screen: tidy and fit the canvas to them.
		TidySideways(*flow);
		centerView = true;
		centerFrames = 0;
		page = View::Editor;
	}

	std::string GUI_RedSquirrelFlowEditor::OpenCard(const std::string& key, int runKind, const std::string& input)
	{
		if (key.rfind("preset:", 0) == 0)
		{
			if (!input.empty())
				runInput = input;
			const std::string problem = OpenPreset(key.substr(7), 0);
			if (!problem.empty() || runKind == 0)
				return problem;
			runInput = input.empty() ? runInput : input;
			return RunNow(runKind == 1);
		}
		if (key.rfind("flow:", 0) != 0)
			return ("No flow " + key);
		if (RunActive())
			return "A run is going; stop it or let it finish";
		Open(key.substr(5));
		if (!flow)
			return ("Could not read the flow " + key.substr(5));
		page = View::Editor;
		if (!input.empty())
			runInput = input;
		return (runKind == 0 ? std::string() : RunNow(runKind == 1));
	}

	void GUI_RedSquirrelFlowEditor::NoteRunEnd()
	{
		const std::string state = RunState();
		if (state == runStateSeen)
			return;
		const bool ended = state == "finished" || state == "cancelled";
		if (ended && !runKey.empty())   // a dry run can start and end between two frames
		{
			const bool failed = std::any_of(view.states.begin(), view.states.end(), [](const auto& entry) { return (entry.second == NodeState::Error); });
			library.NoteRun(runKey, state == "cancelled" ? "stopped" : failed ? "failed" : viewDry ? "dry run done" : "passed", failed || state == "cancelled");
		}
		runStateSeen = state;
	}

	void GUI_RedSquirrelFlowEditor::DrawToolbar(const RedSquirrelTheme& theme)
	{
		if (!flow)
			return;
		// The step palette without a right-click: Flow, Logic, Loop, AI, Tools and Agent steps, and ready-made flows.
		if (ImGui::Button(ICON_FA_PLUS "  Add step"))
			openAddMenu = true;
		ImGui::SameLine();
		// One click puts the nodes in columns from Start to End, links running to the right.
		if (ImGui::Button(ICON_FA_WAND_MAGIC_SPARKLES "  Tidy"))
		{
			TidySideways(*flow);
			centerView = true;
			dirty = true;
		}
		if (ImGui::IsItemHovered())
			ImGui::SetTooltip("Lay the nodes out in columns from Start to End");
		ImGui::SameLine();
		if (ImGui::Button(ICON_FA_FLOPPY_DISK "  Save for me"))
			Save(FlowOrigin::Personal);
		ImGui::SameLine();
		if (ImGui::Button(ICON_FA_USERS "  Save for the team"))
			Save(FlowOrigin::Team);
		(void)theme;
	}

	void GUI_RedSquirrelFlowEditor::DrawCanvas(const RedSquirrelTheme& theme)
	{
		ImDrawList* draw = ImGui::GetWindowDrawList();
		const ImVec2 corner = ImGui::GetCursorScreenPos();
		// The scroll bars keep a strip on the right and at the bottom, so the canvas never draws under them.
		const float bar = ImGui::GetStyle().ScrollbarSize;
		const ImVec2 room = ImGui::GetContentRegionAvail();
		const ImVec2 size((std::max)(room.x - bar, 50.0f), (std::max)(room.y - bar, 50.0f));
		canvasSize = size;
		ImGui::InvisibleButton("##canvasInput", size,
			ImGuiButtonFlags_MouseButtonLeft | ImGuiButtonFlags_MouseButtonRight | ImGuiButtonFlags_MouseButtonMiddle);
		const bool hovered = ImGui::IsItemHovered();
		const ImGuiIO& io = ImGui::GetIO();
		if (centerView && !flow->Nodes().empty() && size.x > 50.0f)
		{
			// After opening or tidying: the whole flow in the middle, or its start in the top-left when it is bigger.
			// Done again for a few frames, while a window that just opened still settles on its size.
			if (++centerFrames >= 4)
			{
				centerView = false;
				centerFrames = 0;
			}
			ImVec2 low(FLT_MAX, FLT_MAX);
			ImVec2 high(-FLT_MAX, -FLT_MAX);
			for (const auto& node : flow->Nodes())
			{
				low = ImVec2((std::min)(low.x, node->position.x), (std::min)(low.y, node->position.y));
				high = ImVec2((std::max)(high.x, node->position.x + kNodeWidth), (std::max)(high.y, node->position.y + NodeHeight(*node)));
			}
			const float margin = 40.0f;
			// Fit, but never so small the names cannot be read: a long flow then starts at Start and the rest is a pan away.
			zoom = std::clamp((std::min)(size.x / (high.x - low.x + margin * 2), size.y / (high.y - low.y + margin * 2)), kZoomReadable, 1.4f);
			const ImVec2 room(size.x / zoom, size.y / zoom);
			pan.x = high.x - low.x + margin * 2 < room.x ? (room.x - (high.x - low.x)) * 0.5f - low.x : margin - low.x;
			pan.y = high.y - low.y + margin * 2 < room.y ? (room.y - (high.y - low.y)) * 0.5f - low.y : margin - low.y;
		}
		// The wheel scrolls (Shift or a sideways wheel: left and right), Ctrl+wheel zooms around the mouse. The flow is
		// drawn at full size and its vertices scaled afterwards, so the mouse is turned back into full-size coordinates
		// for everything below.
		if (hovered)
		{
			ImGui::SetItemKeyOwner(ImGuiKey_MouseWheelY);   // the wheel moves the canvas, not the window around it
			ImGui::SetItemKeyOwner(ImGuiKey_MouseWheelX);
		}
		if (hovered && !io.KeyCtrl && (io.MouseWheel != 0.0f || io.MouseWheelH != 0.0f))
		{
			const bool sideways = io.KeyShift && io.MouseWheelH == 0.0f;
			const float step = theme.metrics.Scaled(60.0f);
			ScrollCanvas(-(sideways ? io.MouseWheel : io.MouseWheelH) * step, sideways ? 0.0f : -io.MouseWheel * step);
		}
		if (hovered && io.KeyCtrl && io.MouseWheel != 0.0f)
		{
			const ImVec2 pointed((io.MousePos.x - corner.x) / zoom - pan.x, (io.MousePos.y - corner.y) / zoom - pan.y);
			zoom = std::clamp(zoom * (io.MouseWheel > 0.0f ? 1.1f : 1.0f / 1.1f), kZoomLeast, kZoomMost);
			pan = ImVec2((io.MousePos.x - corner.x) / zoom - pointed.x, (io.MousePos.y - corner.y) / zoom - pointed.y);
		}
		const ImVec2 origin(corner.x + pan.x, corner.y + pan.y);
		const ImVec2 mouse(corner.x + (io.MousePos.x - corner.x) / zoom, corner.y + (io.MousePos.y - corner.y) / zoom);
		const auto nodeCorner = [&origin](const FlowNode& node) { return ImVec2(origin.x + node.position.x, origin.y + node.position.y); };

		draw->PushClipRect(corner, ImVec2(corner.x + size.x, corner.y + size.y), true);
		// A quiet dot grid, as in the design spec, instead of lines across the whole canvas.
		const ImU32 dot = ToU32(theme.Get(Token::Surface2));
		for (float x = std::fmod(pan.x, 20.0f); x < size.x; x += 20.0f)
			for (float y = std::fmod(pan.y, 20.0f); y < size.y; y += 20.0f)
				draw->AddRectFilled(ImVec2(corner.x + x, corner.y + y), ImVec2(corner.x + x + 1.5f, corner.y + y + 1.5f), dot);

		const int firstVertex = draw->VtxBuffer.Size;
		const int firstCommand = draw->CmdBuffer.Size;
		draw->PushClipRect(corner, ImVec2(corner.x + size.x / zoom, corner.y + size.y / zoom), false);

		// Links first, so nodes sit on top of them.
		const auto inputPoint = [&](NodeId target, PinId pin, ImVec2& point)
		{
			const FlowNode* node = flow->Find(target);
			if (node == nullptr)
				return false;
			const std::vector<PinInfo> pins = node->InputPins();
			for (size_t index = 0; index < pins.size(); ++index)
				if (pins[index].id == pin)
				{
					point = PinPoint(nodeCorner(*node), index, false);
					return true;
				}
			return false;
		};
		const auto curve = [draw](ImVec2 from, ImVec2 to, ImU32 color)
		{
			if (to.x < from.x + 20.0f)
			{
				// A link back (a rejection going round again): a loop under the boxes, not a line across them.
				const float drop = 90.0f + std::abs(to.x - from.x) * 0.15f;
				draw->AddBezierCubic(from, ImVec2(from.x + 70.0f, from.y + drop), ImVec2(to.x - 70.0f, to.y + drop), to, color, 2.0f);
				return;
			}
			const float bend = std::max(40.0f, std::abs(to.x - from.x) * 0.5f);
			draw->AddBezierCubic(from, ImVec2(from.x + bend, from.y), ImVec2(to.x - bend, to.y), to, color, 2.0f);
		};
		for (const auto& node : flow->Nodes())
		{
			// An on-error link: from the card's bottom edge, down and round to its target, in the error tone, so it never
			// reads as the normal way on.
			for (const NodeLink& link : node->connections)
			{
				ImVec2 to;
				if (link.outputPin != kErrorPin || !inputPoint(link.target, link.inputPin, to))
					continue;
				const ImVec2 from = ErrorPinPoint(nodeCorner(*node), *node);
				const bool taken = !view.states.empty() && StateOf(node->id) == NodeState::Error;
				const ImU32 tone = ToU32(theme.Get(Token::Error));
				draw->AddBezierCubic(from, ImVec2(from.x, from.y + 60.0f), ImVec2(to.x - 60.0f, to.y), to, (tone & 0x00FFFFFFu) | (taken ? 0xFF000000u : 0xB0000000u), taken ? 2.5f : 1.5f);
				draw->AddText(ImVec2(from.x + 6.0f, from.y + 2.0f), tone, "on error");
			}
			const std::vector<PinInfo> outputs = node->OutputPins();
			for (const NodeLink& link : node->connections)
				for (size_t index = 0; index < outputs.size(); ++index)
				{
					ImVec2 to;
					if (outputs[index].id == link.outputPin && inputPoint(link.target, link.inputPin, to))
					{
						const ImVec2 from = PinPoint(nodeCorner(*node), index, true);
						const NodeState sourceState = StateOf(node->id);
						const bool travelled = sourceState == NodeState::Done || sourceState == NodeState::DoneAlt;
						curve(from, to, travelled && !view.states.empty() ? StateColour(theme, sourceState) : ToU32(theme.Get(Token::TextMuted)));
						// The last value this step handed on, small on its link.
						const std::string last = travelled ? LastValueFrom(node->id) : std::string();
						if (!last.empty() && index == 0 && (outputs.size() == 1 || sourceState == NodeState::Done))
						{
							const bool back = to.x < from.x + 20.0f;
							const float drop = 90.0f + std::abs(to.x - from.x) * 0.15f;
							const ImVec2 middle((from.x + to.x) * 0.5f, back ? (from.y + to.y) * 0.5f + drop * 0.75f : (from.y + to.y) * 0.5f - 12.0f);
							const ImVec2 textSize = ImGui::CalcTextSize(last.c_str());
							const ImVec2 min(middle.x - textSize.x * 0.5f - 3.0f, middle.y - 1.0f);
							draw->AddRectFilled(min, ImVec2(min.x + textSize.x + 6.0f, min.y + textSize.y + 2.0f), ToU32(theme.Get(Token::Surface0)), 4.0f);
							draw->AddText(ImVec2(min.x + 3.0f, min.y + 1.0f), ToU32(theme.Get(Token::TextSecondary)), last.c_str());
						}
					}
				}
		}

		// What is under the mouse: an output pin, an input pin or a node (the topmost one).
		NodeId hoveredNode = 0;
		NodeId hoveredOutput = 0, hoveredInput = 0;
		PinId hoveredOutputPin = kPin1, hoveredInputPin = kPin1;
		for (const auto& node : flow->Nodes())
		{
			const ImVec2 at = nodeCorner(*node);
			const std::vector<PinInfo> outputs = node->OutputPins();
			const std::vector<PinInfo> inputs = node->InputPins();
			for (size_t index = 0; index < outputs.size(); ++index)
				if (Near(mouse, PinPoint(at, index, true), kPinRadius + 3.0f))
				{
					hoveredOutput = node->id;
					hoveredOutputPin = outputs[index].id;
				}
			for (size_t index = 0; index < inputs.size(); ++index)
				if (Near(mouse, PinPoint(at, index, false), kPinRadius + 3.0f))
				{
					hoveredInput = node->id;
					hoveredInputPin = inputs[index].id;
				}
			if (HasErrorPin(*node) && Near(mouse, ErrorPinPoint(at, *node), kPinRadius + 3.0f))
			{
				hoveredOutput = node->id;
				hoveredOutputPin = kErrorPin;
			}
			if (mouse.x >= at.x && mouse.x <= at.x + kNodeWidth && mouse.y >= at.y && mouse.y <= at.y + NodeHeight(*node))
				hoveredNode = node->id;
		}

		NodeId hoveredBreakpoint = 0;
		for (const auto& node : flow->Nodes())
			if (Near(mouse, BreakpointPoint(nodeCorner(*node)), 7.0f))
				hoveredBreakpoint = node->id;
		if (hovered && ImGui::IsMouseClicked(ImGuiMouseButton_Left) && io.KeyCtrl)
			panning = true;   // Ctrl+drag moves the view, wherever it starts
		else if (hovered && ImGui::IsMouseClicked(ImGuiMouseButton_Left) && hoveredBreakpoint != 0)
		{
			ToggleBreakpoint(hoveredBreakpoint);
			selected = hoveredBreakpoint;
		}
		else if (hovered && ImGui::IsMouseClicked(ImGuiMouseButton_Left))
		{
			if (hoveredOutput != 0)
			{
				linkFrom = hoveredOutput;
				linkPin = hoveredOutputPin;
			}
			else
			{
				selected = hoveredNode;
				dragging = hoveredNode;
			}
		}
		if (dragging != 0 && ImGui::IsMouseDown(ImGuiMouseButton_Left) && (io.MouseDelta.x != 0.0f || io.MouseDelta.y != 0.0f))
			if (FlowNode* node = flow->Find(dragging))
			{
				node->position.x += io.MouseDelta.x / zoom;
				node->position.y += io.MouseDelta.y / zoom;
				dirty = true;
			}
		if (ImGui::IsMouseReleased(ImGuiMouseButton_Left))
		{
			if (linkFrom != 0 && hoveredInput != 0)
			{
				const std::string problem = flow->Connect(linkFrom, linkPin, hoveredInput, hoveredInputPin);
				status = problem.empty() ? std::string() : "Not linked: " + problem;
				dirty |= problem.empty();
			}
			linkFrom = dragging = 0;
			panning = false;
		}
		if ((panning && ImGui::IsMouseDown(ImGuiMouseButton_Left)) || (ImGui::IsItemActive() && ImGui::IsMouseDragging(ImGuiMouseButton_Middle)))
		{
			pan.x += io.MouseDelta.x / zoom;
			pan.y += io.MouseDelta.y / zoom;
			ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeAll);
		}
		if (hovered && hoveredNode != 0 && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left))
			if (const FlowNode* node = flow->Find(hoveredNode); node != nullptr && node->Type() == "NodeSubflow" && !node->Text("flow").empty())
			{
				if (dirty)
					status = "Save this flow first; then a double-click opens " + node->Text("flow");
				else
					pendingOpen = node->Text("flow");
			}
		if (openAddMenu)
		{
			openAddMenu = false;
			menuCentre = ImVec2(corner.x + size.x * 0.5f, corner.y + size.y * 0.5f);
			menuNode = 0;
			addAt = ImVec2(size.x * 0.5f - pan.x, size.y * 0.5f - pan.y);
			ImGui::OpenPopup("##addMenu");
		}
		if (hovered && ImGui::IsMouseReleased(ImGuiMouseButton_Right))
		{
			menuNode = hoveredNode;
			addAt = ImVec2(mouse.x - origin.x, mouse.y - origin.y);
			ImGui::OpenPopup(menuNode != 0 ? "##nodeMenu" : "##addMenu");
		}
		if (ImGui::IsWindowFocused() && selected != 0 && ImGui::IsKeyPressed(ImGuiKey_F9))
			ToggleBreakpoint(selected);
		if (ImGui::IsWindowFocused() && selected != 0 && ImGui::IsKeyPressed(ImGuiKey_Delete) && flow->Remove(selected))
		{
			selected = 0;
			dirty = true;
		}

		if (linkFrom != 0 && linkPin == kErrorPin)
			if (const FlowNode* node = flow->Find(linkFrom))
				curve(ErrorPinPoint(nodeCorner(*node), *node), mouse, ToU32(theme.Get(Token::Error)));
		if (linkFrom != 0 && linkPin != kErrorPin)
			if (const FlowNode* node = flow->Find(linkFrom))
			{
				const std::vector<PinInfo> outputs = node->OutputPins();
				for (size_t index = 0; index < outputs.size(); ++index)
					if (outputs[index].id == linkPin)
						curve(PinPoint(nodeCorner(*node), index, true), mouse, ToU32(theme.Get(Token::Accent)));
			}

		const std::vector<std::string> problems = flow->Problems();
		if (ImGui::GetTime() - capsReadAt > 2.0 && session.IsOpen())
		{
			capsReadAt = ImGui::GetTime();
			capHeaders.clear();
			capFooters.clear();
			for (const PromptContext& context : session.Contexts().List())
				if (context.enabled)
				{
					std::string& names = context.place == ContextPlace::Footer ? capFooters : capHeaders;
					names += (names.empty() ? "" : ", ") + context.name;
				}
			// The context cards ride with the headers, between them and the step's own instructions.
			if (const std::size_t cards = WorkState::Instance().ContextCards().size(); cards > 0)
				capHeaders += (capHeaders.empty() ? std::to_string(cards) + " context" : " +" + std::to_string(cards));
		}
		for (const auto& node : flow->Nodes())
		{
			const ImVec2 at = nodeCorner(*node);
			const ImVec2 end(at.x + kNodeWidth, at.y + NodeHeight(*node));
			const bool isSelected = node->id == selected;
			// A step is a card: rounded, its kind in muted text on the right of the header, the selected one outlined in the accent.
			const float rounding = theme.metrics.Scaled(10.0f);
			if (node->Type() == "NodeAgent")
			{
				// What a model step really sends: the headers on top of it, the footers under it, as caps in their colours.
				const float cap = 22.0f;
				const auto drawCap = [&](const std::string& names, bool top)
				{
					if (names.empty())
						return;
					const Token tone = top ? HeaderTone() : FooterTone();
					const ImVec2 min(at.x + 10.0f, top ? at.y - cap : end.y - rounding);
					const ImVec2 max(end.x - 10.0f, top ? at.y + rounding : end.y + cap);
					draw->AddRectFilled(min, max, ToU32(Mix(theme.Get(Token::Surface1), theme.Get(tone), 0.25f)), rounding,
						top ? ImDrawFlags_RoundCornersTop : ImDrawFlags_RoundCornersBottom);
					draw->AddRect(min, max, ToU32(theme.Get(tone)), rounding, 1.5f, top ? ImDrawFlags_RoundCornersTop : ImDrawFlags_RoundCornersBottom);
					const std::string label = std::string(top ? ICON_FA_ARROW_UP "  " : ICON_FA_ARROW_DOWN "  ") + names;
					draw->PushClipRect(min, ImVec2(max.x - 6.0f, max.y), true);
					draw->AddText(ImVec2(min.x + 8.0f, top ? min.y + 3.0f : end.y + 3.0f), ToU32(theme.Get(tone)), label.c_str());
					draw->PopClipRect();
				};
				drawCap(capHeaders, true);
				drawCap(capFooters, false);
			}
			if (node->Type() == "NodeSubflow")
			{
				// A flow inside a step: a second card peeks out behind it.
				const ImVec2 offset(5.0f, 5.0f);
				draw->AddRectFilled(ImVec2(at.x + offset.x, at.y + offset.y), ImVec2(end.x + offset.x, end.y + offset.y), ToU32(theme.Get(Token::Surface2)), rounding);
				draw->AddRect(ImVec2(at.x + offset.x, at.y + offset.y), ImVec2(end.x + offset.x, end.y + offset.y), ToU32(theme.Get(Token::Info)), rounding, 1.0f);
			}
			draw->AddRectFilled(at, end, ToU32(theme.Get(Token::Surface1)), rounding);
			draw->AddRectFilled(at, ImVec2(end.x, at.y + kHeaderHeight), ToU32(theme.Get(Token::Surface2)), rounding, ImDrawFlags_RoundCornersTop);
			// As on the board: what a step is, by its edge. A model step in the accent, a person's approval in amber.
			const std::string type = node->Type();
			// Loops (ForEach, While, Repeat) in the info tone, Parallel and its Join in the success tone with a band on the
			// header, so where a flow fans out, comes back together or goes round reads at a glance.
			const bool loopNode = type == "NodeForEach" || type == "NodeWhile" || type == "NodeRepeat";
			const bool forkNode = type == "NodeParallel" || type == "NodeJoin";
			const Token edgeTone = isSelected ? Token::Accent : type == "NodeAgent" ? Token::Accent : type == "NodeApproval" ? Token::Warning
				: type == "NodeSubflow" || loopNode ? Token::Info : forkNode ? Token::Success : Token::Border;
			if (loopNode || forkNode)
				draw->AddRectFilled(at, ImVec2(end.x, at.y + kHeaderHeight), (ToU32(theme.Get(loopNode ? Token::Info : Token::Success)) & 0x00FFFFFFu) | 0x40000000u,
					rounding, ImDrawFlags_RoundCornersTop);
			const NodeState nodeState = StateOf(node->id);
			const bool hasState = !view.states.empty() && nodeState != NodeState::Idle;
			if (hasState)
				draw->AddRectFilled(at, ImVec2(end.x, at.y + kHeaderHeight), (StateColour(theme, nodeState) & 0x00FFFFFFu) | 0x59000000u, rounding, ImDrawFlags_RoundCornersTop);
			draw->AddRect(at, end, hasState ? StateColour(theme, nodeState) : ToU32(theme.Get(edgeTone)), rounding, hasState || isSelected ? 2.0f : edgeTone == Token::Border ? 1.0f : 1.5f);
			std::string kind = type.substr(type.rfind("Node", 0) == 0 ? 4 : 0);
			if (type == "NodeTool")
				kind = "Command";
			else if (type == "NodeAgent")
			{
				const std::string part = node->Text("provider");
				kind = part.empty() ? "Agent" : "Agent · " + std::string(1, static_cast<char>(std::toupper(static_cast<unsigned char>(part[0])))) + part.substr(1);
			}
			else if (type == "NodeApproval")
				kind = "A person";
			else if (type == "NodeSubflow")
				kind = ICON_FA_LAYER_GROUP "  " + (node->Text("flow").empty() ? std::string("Flow") : node->Text("flow"));
			else if (type == "NodeValue")
				kind = "Value " ICON_FA_ARROW_RIGHT " " + node->Text("output");
			else if (type == "NodeForEach")
				kind = ICON_FA_ARROWS_ROTATE "  For each" + (node->Text("split").empty() ? std::string() : " · " + node->Text("split"));
			else if (type == "NodeWhile" || type == "NodeRepeat")
				kind = std::string(ICON_FA_ARROWS_ROTATE "  ") + (type == "NodeWhile" ? "While" : "Repeat");
			else if (type == "NodeParallel")
				kind = ICON_FA_CODE_BRANCH "  Parallel · " + std::to_string(node->OutputPins().size()) + " branches";
			else if (type == "NodeJoin")
				kind = ICON_FA_CODE_MERGE "  Join";
			const std::string title = node->name.empty() ? kind : node->name;
			// The title in the header; what kind of step it is on the line under it, so the two never run into each other.
			DrawFittedText(draw, ImVec2(at.x + 10.0f, at.y + 5.0f), ImVec2(end.x - 6.0f, at.y + 5.0f + ImGui::GetTextLineHeight()), title, ToU32(theme.Get(Token::Text)));
			if (!node->name.empty())
				DrawFittedText(draw, ImVec2(at.x + 10.0f, end.y - 21.0f), ImVec2(end.x - 6.0f, end.y), kind,
					ToU32(theme.Get(edgeTone == Token::Border ? Token::TextMuted : edgeTone)));
			// Run view: a dot for the state, a counter on loops, "stub" where a dry run does not really run the step, the breakpoint.
			if (!view.states.empty() || viewDry)
			{
				const bool stubbed = view.stubbed.count(node->id) != 0 || (viewDry && !RunsInDryRun(type) && RunActive());
				float right = end.x - 14.0f;
				if (!view.states.empty())
				{
					draw->AddCircleFilled(ImVec2(right, at.y + kHeaderHeight * 0.5f), 5.0f, StateColour(theme, nodeState));
					right -= 14.0f;
				}
				if (node->Rounds() > 0 || type == "NodeCounter")
				{
					const int passes = VisitsOf(node->id);
					if (passes > 0)
					{
						const std::string badge = node->Rounds() > 0 ? std::to_string(passes) + "/" + std::to_string(node->Rounds()) : std::to_string(passes);
						const ImVec2 textSize = ImGui::CalcTextSize(badge.c_str());
						const ImVec2 min(right - textSize.x - 8.0f, at.y + 4.0f);
						draw->AddRectFilled(min, ImVec2(min.x + textSize.x + 8.0f, min.y + textSize.y + 2.0f), ToU32(theme.Get(Token::Accent)), 8.0f);
						draw->AddText(ImVec2(min.x + 4.0f, min.y + 1.0f), ToU32(theme.Get(Token::Surface0)), badge.c_str());
					}
				}
				if (stubbed)
					draw->AddText(ImVec2(end.x - 46.0f, end.y - 21.0f), ToU32(theme.Get(Token::Warning)), "stub");
			}
			if (breakpoints.count(node->id) != 0)
			{
				draw->AddCircleFilled(BreakpointPoint(at), 6.0f, ToU32(theme.Get(Token::Error)));
				draw->AddCircle(BreakpointPoint(at), 6.0f, ToU32(theme.Get(Token::Surface0)), 0, 1.5f);
			}
			else if (hoveredBreakpoint == node->id)
				draw->AddCircle(BreakpointPoint(at), 6.0f, ToU32(theme.Get(Token::Error)), 0, 1.5f);

			const std::vector<PinInfo> inputs = node->InputPins();
			const std::vector<PinInfo> outputs = node->OutputPins();
			for (size_t index = 0; index < inputs.size(); ++index)
			{
				const ImVec2 point = PinPoint(at, index, false);
				draw->AddCircleFilled(point, kPinRadius, ToU32(theme.Get(hoveredInput == node->id && hoveredInputPin == inputs[index].id ? Token::Accent : Token::Info)));
				draw->AddText(ImVec2(point.x + 10.0f, point.y - 7.0f), ToU32(theme.Get(Token::TextSecondary)), inputs[index].label.c_str());
			}
			for (size_t index = 0; index < outputs.size(); ++index)
			{
				const ImVec2 point = PinPoint(at, index, true);
				draw->AddCircleFilled(point, kPinRadius, ToU32(theme.Get(hoveredOutput == node->id && hoveredOutputPin == outputs[index].id ? Token::Accent : Token::Success)));
				const ImVec2 labelSize = ImGui::CalcTextSize(outputs[index].label.c_str());
				draw->AddText(ImVec2(point.x - 10.0f - labelSize.x, point.y - 7.0f), ToU32(theme.Get(Token::TextSecondary)), outputs[index].label.c_str());
			}
			if (HasErrorPin(*node))
			{
				// The on-error pin: filled when a link leaves it, a ring otherwise; drag from it like any output.
				const ImVec2 point = ErrorPinPoint(at, *node);
				const bool linked = std::any_of(node->connections.begin(), node->connections.end(), [](const NodeLink& link) { return (link.outputPin == kErrorPin); });
				const bool pinHovered = hoveredOutput == node->id && hoveredOutputPin == kErrorPin;
				const ImU32 tone = ToU32(theme.Get(pinHovered ? Token::Accent : Token::Error));
				if (linked || pinHovered)
					draw->AddCircleFilled(point, kPinRadius - 1.0f, tone);
				else
					draw->AddCircle(point, kPinRadius - 1.0f, (tone & 0x00FFFFFFu) | 0x90000000u, 0, 1.5f);
			}
		}
		draw->PopClipRect();
		if (zoom != 1.0f)
		{
			for (int index = firstVertex; index < draw->VtxBuffer.Size; ++index)
			{
				ImVec2& point = draw->VtxBuffer[index].pos;
				point = ImVec2(corner.x + (point.x - corner.x) * zoom, corner.y + (point.y - corner.y) * zoom);
			}
			const ImVec4 canvasClip(corner.x, corner.y, corner.x + size.x, corner.y + size.y);
			for (int index = firstCommand; index < draw->CmdBuffer.Size; ++index)
				draw->CmdBuffer[index].ClipRect = canvasClip;
			draw->_CmdHeader.ClipRect = canvasClip;
		}
		draw->PopClipRect();

		// Each node also as an invisible item over its drawn box, so it has a name the UI scripts and the screen state can
		// find. The canvas's own button above is under them and still takes every click.
		for (const auto& node : flow->Nodes())
		{
			const ImVec2 at = nodeCorner(*node);
			const ImVec2 min(corner.x + (at.x - corner.x) * zoom, corner.y + (at.y - corner.y) * zoom);
			const ImVec2 itemSize(kNodeWidth * zoom, NodeHeight(*node) * zoom);
			if (min.x > corner.x + size.x || min.y > corner.y + size.y || min.x + itemSize.x < corner.x || min.y + itemSize.y < corner.y)
				continue;
			const std::string kindName = node->Type().rfind("Node", 0) == 0 ? node->Type().substr(4) : node->Type();
			const std::string itemLabel = (node->name.empty() ? kindName : node->name) + "##canvasnode" + std::to_string(node->id);
			ImGui::SetCursorScreenPos(min);
			ImGui::InvisibleButton(itemLabel.c_str(), itemSize);
		}

		// Right-click on the canvas: a big menu shaped like a node, its title bar on top. Steps to add on the left, by kind;
		// every ready-made flow on the right, by section, added as one Subflow step (double-click it to open its steps).
		ImGui::SetNextWindowSize(ImVec2(theme.metrics.Scaled(testMode ? 340.0f : 600.0f), 0.0f));
		if (menuCentre.x > 0.0f)
		{
			ImGui::SetNextWindowPos(menuCentre, ImGuiCond_Always, ImVec2(0.5f, 0.5f));   // opened by a command: in the canvas's middle
			menuCentre = ImVec2(0.0f, 0.0f);
		}
		ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, theme.metrics.Scaled(14.0f));
		ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(theme.metrics.Space(3), theme.metrics.Space(3)));
		ImGui::PushStyleVar(ImGuiStyleVar_PopupBorderSize, 1.5f);
		ImGui::PushStyleColor(ImGuiCol_Border, ToVec4(theme.Get(Token::Accent)));
		if (ImGui::BeginPopup("##addMenu"))
		{
			const ImVec2 titleMin = ImGui::GetCursorScreenPos();
			const float titleWidth = ImGui::GetContentRegionAvail().x;
			const float titleHeight = ControlHeight(theme);
			ImGui::GetWindowDrawList()->AddRectFilled(titleMin, ImVec2(titleMin.x + titleWidth, titleMin.y + titleHeight),
				ToU32(theme.Get(Token::Surface2)), titleHeight * 0.5f);
			ImGui::SetCursorScreenPos(ImVec2(titleMin.x + theme.metrics.Space(3), titleMin.y + (titleHeight - ImGui::GetTextLineHeight()) * 0.5f));
			ImGui::TextUnformatted(ICON_FA_PLUS "  Add to this flow");
			ImGui::SameLine();
			ImGui::TextDisabled("a step, or a ready-made flow as one step");
			ImGui::SetCursorScreenPos(ImVec2(titleMin.x, titleMin.y + titleHeight + theme.metrics.Space(2)));
			const float columnWidth = testMode ? ImGui::GetContentRegionAvail().x : (ImGui::GetContentRegionAvail().x - ImGui::GetStyle().ItemSpacing.x) * 0.5f;
			// Tall enough that the main groups show without scrolling now that Flow has Parallel, Join and Subflow too.
			const float columnHeight = theme.metrics.Scaled(testMode ? 560.0f : 520.0f);
			std::string about;   // what the hovered entry does, shown under both columns
			ImGui::BeginChild("##steps", ImVec2(columnWidth, columnHeight));
			ImGui::SeparatorText("Steps");
			DrawStepPalette(theme, addAt, about);
			ImGui::EndChild();
			if (!testMode)
			{
			ImGui::SameLine();
			ImGui::BeginChild("##ready", ImVec2(0.0f, columnHeight));
			ImGui::SeparatorText("Ready-made flows");
			std::string section;
			bool sectionOpen = false;
			for (const FlowEntry& entry : session.Flows())
			{
				if (entry.name == openName)
					continue;
				if (entry.section != section)
				{
					section = entry.section;
					ImGui::SetNextItemOpen(section.rfind("Git", 0) == 0 || section == "Search", ImGuiCond_Appearing);
					sectionOpen = ImGui::TreeNodeEx(section.c_str(), ImGuiTreeNodeFlags_SpanAvailWidth | ImGuiTreeNodeFlags_NoTreePushOnOpen);
				}
				if (!sectionOpen)
					continue;
				ImGui::PushID(entry.name.c_str());
				ImGui::Indent(theme.metrics.Space(3));
				const std::string label = std::string(entry.needsModel ? ICON_FA_DIAGRAM_PROJECT : ICON_FA_BOLT) + "  " + entry.name;
				if (ImGui::Selectable(label.c_str(), false, ImGuiSelectableFlags_None, ImVec2(ImGui::GetContentRegionAvail().x - ChipHeight(theme) - 4.0f, 0.0f)))
					if (FlowNode* added = flow->Add("NodeSubflow", entry.name, { addAt.x, addAt.y }))
					{
						added->Property("flow")->value = entry.name;
						selected = added->id;
						dirty = true;
					}
				if (ImGui::IsItemHovered())
					about = entry.description + (entry.needsModel ? "  (has a model step)" : "");
				ImGui::SameLine();
				if (ChipButton(theme, ICON_FA_EYE, ChipHeight(theme)))
				{
					pendingOpen = entry.name;
					ImGui::CloseCurrentPopup();
				}
				if (ImGui::IsItemHovered())
					about = "Open " + entry.name + " to see its steps";
				ImGui::Unindent(theme.metrics.Space(3));
				ImGui::PopID();
			}
			ImGui::EndChild();
			}
			ImGui::Separator();
			TextDisabledWrapped("%s", about.empty() ? "Hover a step or a flow to see what it does. A ready-made flow goes in as one step; double-click it to open its steps."
				: about.c_str());
			ImGui::EndPopup();
		}
		ImGui::PopStyleColor();
		ImGui::PopStyleVar(3);
		if (ImGui::BeginPopup("##nodeMenu"))
		{
			FlowNode* node = flow->Find(menuNode);
			if (node != nullptr)
			{
				for (const NodeLink& link : std::vector<NodeLink>(node->connections))
				{
					const FlowNode* target = flow->Find(link.target);
					const std::string label = std::string(ICON_FA_LINK_SLASH "  Unlink from ") + (target && !target->name.empty() ? target->name : std::to_string(link.target));
					if (ImGui::MenuItem(label.c_str()))
					{
						flow->Disconnect(node->id, link.outputPin, link.target, link.inputPin);
						dirty = true;
					}
				}
				if (ImGui::MenuItem(ICON_FA_CIRCLE "  Toggle breakpoint", "F9"))
					ToggleBreakpoint(node->id);
				if (ImGui::MenuItem(ICON_FA_TRASH "  Remove node", "Del", false, node->id != kStartNodeId && node->id != kEndNodeId))
				{
					flow->Remove(menuNode);
					selected = 0;
					dirty = true;
				}
			}
			ImGui::EndPopup();
		}
		if (!problems.empty())
		{
			ImGui::SetCursorScreenPos(ImVec2(corner.x + 8.0f, corner.y + size.y - ImGui::GetTextLineHeightWithSpacing() * static_cast<float>(std::min<size_t>(problems.size(), 4)) - 8.0f));
			for (size_t index = 0; index < std::min<size_t>(problems.size(), 4); ++index)
				TextColoredWrapped(ToVec4(theme.Get(Token::Warning)), ICON_FA_TRIANGLE_EXCLAMATION "  %s", problems[index].c_str());
		}
		DrawScrollBars(theme, corner, size);
	}

	// The steps to add, grouped by what they do (in test mode Test, APACE and Human first); a click adds one at `at`
	// and selects it, hovering one says what it does in `about`. The add menu and the editor's palette panel share it.
	void GUI_RedSquirrelFlowEditor::DrawStepPalette(const RedSquirrelTheme& theme, ImVec2 at, std::string& about)
	{
		(void)theme;
		// Grouped by what the step does; hovering a step says what it does (its typeSummary).
		struct PaletteGroup { const char* path; const char* title; };
		const PaletteGroup groups[] = { { "Flow", "Flow" }, { "Logic", "Logic · decide by a value" }, { "Loop", "Loop · repeat a step" },
			{ "AI", "AI · a model answers" }, { "Tools", "Tools · a command or a script" }, { "Agent", "Agent · a tool, or a model with tools" },
			{ "PR", "PR · a pull request packet" }, { "Test", "Test · run, assert, read back" }, { "APACE", "APACE · drive the application" }, { "Human", "Human · ask or show a person" } };
		const std::set<std::string> testGroups = { "Flow", "Logic", "Loop", "Test", "APACE", "Human" };
		// A test flow is mostly Test, APACE and Human steps, so those come first in test mode.
		std::vector<PaletteGroup> ordered(std::begin(groups), std::end(groups));
		if (testMode)
			std::stable_partition(ordered.begin(), ordered.end(), [](const PaletteGroup& group)
				{
					const std::string path = group.path;
					return (path == "Test" || path == "APACE" || path == "Human");
				});
		for (const PaletteGroup& group : ordered)
		{
			if (testMode && testGroups.count(group.path) == 0)
				continue;
			bool titled = false;
			for (const NodeTypeEntry& type : session.FlowFiles().Registry().Types())
			{
				if (!type.forUser || type.path.rfind(std::string(group.path) + "/", 0) != 0)
					continue;
				if (!titled)
				{
					ImGui::TextDisabled("%s", group.title);
					titled = true;
				}
				const std::string group_ = group.path;
				const char* icon = type.type == "NodeAgent" ? ICON_FA_WAND_MAGIC_SPARKLES : type.type == "NodeTool" ? ICON_FA_TERMINAL
					: type.type == "NodeApproval" ? ICON_FA_USER_CHECK : type.type == "NodeBranch" ? ICON_FA_CODE_BRANCH
					: type.type == "NodeSubflow" ? ICON_FA_LAYER_GROUP : type.type == "NodeCommand" ? ICON_FA_TERMINAL
					: group_ == "Test" ? ICON_FA_FLASK : group_ == "APACE" ? ICON_FA_MICROCHIP : group_ == "Human" ? ICON_FA_USER_CHECK
					: group_ == "PR" ? ICON_FA_CODE_PULL_REQUEST
					: group_ == "AI" ? ICON_FA_ROBOT : group_ == "Loop" ? ICON_FA_ROTATE : group_ == "Logic" ? ICON_FA_CODE_BRANCH : ICON_FA_PEN;
				const std::string label = std::string(icon) + "  " + type.path.substr(type.path.rfind('/') + 1);
				if (ImGui::Selectable(label.c_str()))
					if (FlowNode* added = flow->Add(type.type, {}, { at.x, at.y }))
					{
						selected = added->id;
						dirty = true;
					}
				if (ImGui::IsItemHovered())
					about = type.summary;
			}
		}
	}

	bool GUI_RedSquirrelFlowEditor::FlowBounds(ImVec2& low, ImVec2& high) const
	{
		if (!flow || flow->Nodes().empty())
			return false;
		low = ImVec2(FLT_MAX, FLT_MAX);
		high = ImVec2(-FLT_MAX, -FLT_MAX);
		const float cap = 22.0f;   // the header and footer caps of a model step, and a subflow's second card
		for (const auto& node : flow->Nodes())
		{
			low = ImVec2((std::min)(low.x, node->position.x), (std::min)(low.y, node->position.y - cap));
			high = ImVec2((std::max)(high.x, node->position.x + kNodeWidth + cap), (std::max)(high.y, node->position.y + NodeHeight(*node) + cap));
		}
		const float margin = 40.0f;
		low = ImVec2(low.x - margin, low.y - margin);
		high = ImVec2(high.x + margin, high.y + margin);
		return true;
	}

	GUI_RedSquirrelFlowEditor::CanvasView GUI_RedSquirrelFlowEditor::CanvasViewNow() const
	{
		CanvasView shown;
		shown.zoom = zoom;
		ImVec2 low;
		ImVec2 high;
		if (!FlowBounds(low, high) || canvasSize.x <= 0.0f)
			return shown;
		// What the canvas shows, in flow coordinates; the margin around the flow may stay out of view.
		const ImVec2 first(-pan.x, -pan.y);
		const ImVec2 last(first.x + canvasSize.x / zoom, first.y + canvasSize.y / zoom);
		const float margin = 40.0f - 1.0f;
		shown.hiddenLeft = low.x + margin < first.x;
		shown.hiddenRight = high.x - margin > last.x;
		shown.hiddenTop = low.y + margin < first.y;
		shown.hiddenBottom = high.y - margin > last.y;
		return shown;
	}

	void GUI_RedSquirrelFlowEditor::ScrollCanvas(float x, float y)
	{
		pan.x -= x / zoom;
		pan.y -= y / zoom;
	}

	// A bar on the right and one at the bottom, each with a thumb for the part of the flow in view: drag the thumb, or
	// click the track to move a page. The tracks are always there so the canvas keeps its size; a thumb only when
	// part of the flow is out of view on that axis.
	void GUI_RedSquirrelFlowEditor::DrawScrollBars(const RedSquirrelTheme& theme, ImVec2 corner, ImVec2 size)
	{
		ImDrawList* draw = ImGui::GetWindowDrawList();
		const ImGuiIO& io = ImGui::GetIO();
		const float bar = ImGui::GetStyle().ScrollbarSize;
		ImVec2 low;
		ImVec2 high;
		const bool any = FlowBounds(low, high);
		for (int axis = 0; axis < 2; ++axis)
		{
			const bool across = axis == 0;
			const float length = across ? size.x : size.y;
			const ImVec2 trackMin = across ? ImVec2(corner.x, corner.y + size.y) : ImVec2(corner.x + size.x, corner.y);
			const ImVec2 trackSize = across ? ImVec2(length, bar) : ImVec2(bar, length);
			ImGui::SetCursorScreenPos(trackMin);
			ImGui::InvisibleButton(across ? "##canvasScrollX" : "##canvasScrollY", trackSize);
			const bool active = ImGui::IsItemActive();
			const bool hoveredBar = ImGui::IsItemHovered();
			const bool clicked = ImGui::IsItemClicked(ImGuiMouseButton_Left);
			const float view = length / zoom;
			const float first = across ? -pan.x : -pan.y;
			const float spanLow = any ? (std::min)(across ? low.x : low.y, first) : first;
			const float spanHigh = any ? (std::max)(across ? high.x : high.y, first + view) : first + view;
			const float span = spanHigh - spanLow;
			draw->AddRectFilled(trackMin, ImVec2(trackMin.x + trackSize.x, trackMin.y + trackSize.y), ToU32(theme.Get(Token::Surface0)));
			if (span <= view + 1.0f)
				continue;
			const float thumbLength = (std::max)(length * view / span, bar * 2.0f);
			const float travel = (std::max)(length - thumbLength, 1.0f);
			const float thumbAt = travel * (first - spanLow) / (span - view);
			const float mouseAt = (across ? io.MousePos.x - trackMin.x : io.MousePos.y - trackMin.y);
			const bool onThumb = mouseAt >= thumbAt && mouseAt <= thumbAt + thumbLength;
			float moved = 0.0f;   // flow units the view moves by
			if (active && ImGui::IsMouseDragging(ImGuiMouseButton_Left, 0.0f))
				moved = (across ? io.MouseDelta.x : io.MouseDelta.y) * (span - view) / travel;
			else if (clicked && !onThumb)
				moved = (mouseAt < thumbAt ? -view : view) * 0.9f;
			if (moved != 0.0f)
				(across ? pan.x : pan.y) -= moved;
			const float inset = 2.0f;
			const ImVec2 thumbMin = across ? ImVec2(trackMin.x + thumbAt, trackMin.y + inset) : ImVec2(trackMin.x + inset, trackMin.y + thumbAt);
			const ImVec2 thumbMax = across ? ImVec2(thumbMin.x + thumbLength, trackMin.y + bar - inset) : ImVec2(trackMin.x + bar - inset, thumbMin.y + thumbLength);
			const Token tone = active ? Token::Accent : hoveredBar && onThumb ? Token::TextMuted : Token::Surface2;
			draw->AddRectFilled(thumbMin, thumbMax, ToU32(theme.Get(tone)), bar * 0.5f);
		}
	}

	void GUI_RedSquirrelFlowEditor::DrawSelected(const RedSquirrelTheme& theme)
	{
		FlowNode* node = flow->Find(selected);
		if (node == nullptr)
		{
			TextColoredWrapped(ToVec4(theme.Get(Token::TextMuted)), "Select a node to change it.");
			ImGui::TextWrapped("Drag a node to move it, drag from a green pin to a blue one to link, right-click for more. Ctrl+drag or middle-drag to pan, the wheel or the scroll bars to scroll (Shift for sideways), Ctrl+wheel to zoom.");
			return;
		}
		const std::string& type = node->Type();
		const std::string kind = type.rfind("Node", 0) == 0 ? type.substr(4) : type;   // "NodeAgent" reads as "Agent"
		TitleText(theme, kind.c_str());
		ImGui::TextWrapped("%s", node->Description().c_str());
		DrawRounds(theme, node->id);
		ImGui::Separator();
		ImGui::TextUnformatted("Name");
		ImGui::SetNextItemWidth(-1.0f);
		dirty |= InputString("##nodeName", node->name);
		ImGui::TextUnformatted("Times one run may pass");
		ImGui::SetNextItemWidth(-1.0f);
		if (ImGui::InputInt("##visits", &node->maxVisits))
		{
			node->maxVisits = std::clamp(node->maxVisits, 1, 50);
			dirty = true;
		}
		// What the settings can offer instead of free text: the models, the tools and the values this flow uses.
		std::vector<std::string> models;
		std::vector<std::pair<std::string, std::string>> tools;
		if (session.IsOpen())
		{
			models = session.ProviderNames();
			for (const Command* command : session.Commands().List())
				tools.push_back({ command->name, command->tier == CommandTier::Navigate ? "" : "changes" });
		}
		std::vector<std::string> values = { "question", "context", "feedback", "plan", "diff", "answer", "tests" };
		for (const auto& other : flow->Nodes())
			for (const NodeProperty& otherProperty : other->properties)
				if ((otherProperty.key == "output" || otherProperty.key == "noteTo" || otherProperty.key == "key") && !otherProperty.value.empty()
					&& std::find(values.begin(), values.end(), otherProperty.value) == values.end())
					values.push_back(otherProperty.value);
		std::vector<std::pair<std::string, std::string>> valueRows;
		for (const std::string& name : values)
			valueRows.push_back({ name, "" });

		for (NodeProperty& property : node->properties)
		{
			ImGui::PushID(property.key.c_str());
			ImGui::Dummy(ImVec2(0.0f, theme.metrics.Space(1)));
			ImGui::TextUnformatted(property.label.empty() ? property.key.c_str() : property.label.c_str());
			if (!property.tooltip.empty() && ImGui::IsItemHovered())
				ImGui::SetTooltip("%s", property.tooltip.c_str());
			ImGui::SetNextItemWidth(-1.0f);
			if (property.key == "provider")
			{
				// The model: a part (which provider plays it is set in Settings > Models), or one provider by name.
				static const std::pair<const char*, const char*> kParts[] = { { "", "default model" }, { "small", "Small part" },
					{ "standard", "Standard part" }, { "strong", "Strong part" } };
				const char* shown = property.value.c_str();
				for (const auto& [value, label] : kParts)
					if (property.value == value)
						shown = label;
				if (ImGui::BeginCombo("##value", shown))
				{
					for (const auto& [value, label] : kParts)
						if (ImGui::Selectable(label, property.value == value))
						{
							property.value = value;
							dirty = true;
						}
					ImGui::Separator();
					for (const std::string& name : models)
						if (ImGui::Selectable(name.c_str(), name == property.value))
						{
							property.value = name;
							dirty = true;
						}
					ImGui::EndCombo();
				}
				ImGui::PopID();
				continue;
			}
			if (property.key == "flow" && type == "NodeSubflow")
			{
				// The flow it runs, from the library by section; Open shows its steps.
				if (ImGui::BeginCombo("##value", property.value.empty() ? "Choose a flow" : property.value.c_str(), ImGuiComboFlags_HeightLarge))
				{
					std::string section;
					for (const FlowEntry& entry : session.Flows())
					{
						if (entry.name == flow->name)
							continue;
						if (entry.section != section)
							ImGui::SeparatorText((section = entry.section).c_str());
						if (ImGui::Selectable(entry.name.c_str(), entry.name == property.value))
						{
							property.value = entry.name;
							if (node->name.empty() || node->name == "Subflow")
								node->name = entry.name;
							dirty = true;
						}
						if (ImGui::IsItemHovered())
							ImGui::SetTooltip("%s", entry.description.c_str());
					}
					ImGui::EndCombo();
				}
				ImGui::BeginDisabled(property.value.empty() || dirty);
				if (ChipButton(theme, ICON_FA_EYE "  Open its steps"))
					pendingOpen = property.value;
				ImGui::EndDisabled();
				if (dirty && ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
					ImGui::SetTooltip("Save this flow first");
				ImGui::PopID();
				continue;
			}
			if (property.key == "tool" && !tools.empty())
			{
				if (ImGui::BeginCombo("##value", property.value.c_str(), ImGuiComboFlags_HeightLarge))
				{
					for (const auto& [name, note] : tools)
						if (ImGui::Selectable((name + (note.empty() ? "" : "  (" + note + ")")).c_str(), name == property.value))
						{
							property.value = name;
							dirty = true;
						}
					ImGui::EndCombo();
				}
				ImGui::PopID();
				continue;
			}
			if (property.key == "tools" && !tools.empty())
			{
				if (ImGui::BeginChild("##tools", ImVec2(-1.0f, ImGui::GetFrameHeightWithSpacing() * 6.5f), ImGuiChildFlags_Borders))
					dirty |= TickList(property.value, tools, theme);
				ImGui::EndChild();
				ImGui::PopID();
				continue;
			}
			if (property.key == "inputs")
			{
				dirty |= TickList(property.value, valueRows, theme);
				ImGui::PopID();
				continue;
			}
			if (property.key == "output" || property.key == "value" || property.key == "noteTo" || property.key == "key")
			{
				dirty |= ValueName("##value", property.value, values);
				ImGui::PopID();
				continue;
			}
			switch (property.kind)
			{
			case PropertyKind::Text:
				dirty |= InputString("##value", property.value);
				break;
			case PropertyKind::MultilineText:
			case PropertyKind::List:   // one item per line
				dirty |= InputString("##value", property.value, true, property.kind == PropertyKind::List ? 70.0f : 120.0f);
				break;
			case PropertyKind::Number:
			{
				int number = std::atoi(property.value.c_str());
				if (ImGui::InputInt("##value", &number))
				{
					property.value = std::to_string(number);
					dirty = true;
				}
				break;
			}
			case PropertyKind::Toggle:
			{
				bool on = property.value == "true";
				if (ImGui::Checkbox("##value", &on))
				{
					property.value = on ? "true" : "false";
					dirty = true;
				}
				break;
			}
			case PropertyKind::Choice:
				if (property.choices.size() <= 3 && !property.choices.empty())
				{
					// A few choices read best side by side, as in the design (Small | Standard | Strong).
					std::vector<const char*> labels;
					int chosen = 0;
					for (size_t index = 0; index < property.choices.size(); ++index)
					{
						labels.push_back(property.choices[index].c_str());
						if (property.choices[index] == property.value)
							chosen = static_cast<int>(index);
					}
					if (SegmentedControl(theme, "##segmented", labels.data(), static_cast<int>(labels.size()), &chosen))
					{
						property.value = property.choices[static_cast<size_t>(chosen)];
						dirty = true;
					}
				}
				else if (ImGui::BeginCombo("##value", property.value.c_str()))
				{
					for (const std::string& choice : property.choices)
						if (ImGui::Selectable(choice.c_str(), choice == property.value))
						{
							property.value = choice;
							dirty = true;
						}
					ImGui::EndCombo();
				}
				break;
			}
			ImGui::PopID();
		}
		for (const std::string& problem : node->Problems())
			TextColoredWrapped(ToVec4(theme.Get(Token::Warning)), ICON_FA_TRIANGLE_EXCLAMATION "  %s", problem.c_str());
	}

	void GUI_RedSquirrelFlowEditor::DrawRun(const RedSquirrelTheme& theme, bool runnable)
	{
		// Runs the open flow with one line of input. The run is a conversation like any chat, so its result
		// is kept and shows in Memory › Chats (and in the chat when connected).
		if (!flow || openName.empty())
			return;
		ImGui::SeparatorText("Run");
		// What would stop or confuse a run, listed first: the same Problems() the canvas shows its first four of.
		const std::vector<std::string> beforeRun = flow->Problems();
		if (!beforeRun.empty())
		{
			ImGui::TextColored(ToVec4(theme.Get(Token::Warning)), ICON_FA_TRIANGLE_EXCLAMATION "  %d to look at before a run", static_cast<int>(beforeRun.size()));
			for (const std::string& problem : beforeRun)
				TextDisabledWrapped("%s", problem.c_str());
		}
		// What the flow asks for (its Start step): a branch from the list, a file, or a question.
		const FlowNode* start = flow->Find(kStartNodeId);
		const std::string asks = start != nullptr ? start->Text("asks") : std::string("question");
		if (asks == "branch" && branches)
		{
			const std::vector<std::string> names = branches();
			ImGui::SetNextItemWidth(-1.0f);
			if (ImGui::BeginCombo("##runBranch", runInput.empty() ? "Choose a branch" : runInput.c_str(), ImGuiComboFlags_HeightLarge))
			{
				for (const std::string& name : names)
					if (ImGui::Selectable(name.c_str(), name == runInput))
						runInput = name;
				ImGui::EndCombo();
			}
		}
		else
		{
			ImGui::SetNextItemWidth(-1.0f);
			InputString("##runInput", runInput);
			if (runInput.empty() && !ImGui::IsItemActive())
			{
				const ImVec2 at = ImGui::GetItemRectMin();
				ImGui::GetWindowDrawList()->AddText(ImVec2(at.x + ImGui::GetStyle().FramePadding.x, at.y + ImGui::GetStyle().FramePadding.y),
					ToU32(theme.Get(Token::TextMuted)), asks == "file" ? "A file, from the repository's root" : asks == "branch" ? "Branch (empty: this one)"
					: openNeedsModel ? "The question" : "The question, or a branch for the review flows");
			}
		}
		ImGui::BeginDisabled(!runnable || dirty);
		if (ImGui::Button(ICON_FA_PLAY "  Run"))
		{
			const std::string problem = RunNow(false);
			runStatus = problem.empty() ? (chatRun.empty() ? "Running here, with its breakpoints." : "Running; the result is kept in Memory, under Chats.") : problem;
		}
		ImGui::EndDisabled();
		ImGui::PushTextWrapPos(0.0f);
		if (!runnable)
			TextDisabledWrapped("This flow has a model step; it runs when connected.");
		else if (dirty)
			TextDisabledWrapped("Save the flow first.");
		else if (!runStatus.empty())
			TextDisabledWrapped("%s", runStatus.c_str());
		ImGui::PopTextWrapPos();
	}

	// ---- The run view ---------------------------------------------------------------------------------------------

	RunStatus GUI_RedSquirrelFlowEditor::CurrentStatus() const
	{
		if (localRun)
			return localRun->Run().Status();
		return (chatRun.empty() ? RunStatus::Idle : view.status);
	}

	bool GUI_RedSquirrelFlowEditor::RunActive() const
	{
		const RunStatus status = CurrentStatus();
		return (status == RunStatus::Running || status == RunStatus::Waiting || status == RunStatus::Paused);
	}

	bool GUI_RedSquirrelFlowEditor::RunFinished() const
	{
		const RunStatus status = CurrentStatus();
		return ((localRun || !chatRun.empty()) && (status == RunStatus::Finished || status == RunStatus::Cancelled));
	}

	std::string GUI_RedSquirrelFlowEditor::RunState() const
	{
		return ((localRun || !chatRun.empty()) ? RunStatusName(CurrentStatus()) : "idle");
	}

	NodeState GUI_RedSquirrelFlowEditor::StateOf(NodeId node) const
	{
		const auto found = view.states.find(node);
		return (found == view.states.end() ? NodeState::Idle : found->second);
	}

	std::string GUI_RedSquirrelFlowEditor::LastValueFrom(NodeId node) const
	{
		const auto found = view.outputs.find(node);
		return (found == view.outputs.end() ? std::string() : found->second);
	}

	int GUI_RedSquirrelFlowEditor::VisitsOf(NodeId node) const
	{
		const auto found = view.visits.find(node);
		return (found == view.visits.end() ? 0 : found->second);
	}

	void GUI_RedSquirrelFlowEditor::ResetRun()
	{
		localRun.reset();
		chatRun.clear();
		view = {};
		viewDry = false;
		runNote.clear();
		runLog.clear();
		shownCards.clear();
	}

	void GUI_RedSquirrelFlowEditor::PollRun()
	{
		if (localRun)
		{
			view = localRun->Run().Snapshot();
			session.Chat().SyncEditorRun(*localRun);   // a finished run is saved under Memory > Chats
			for (EditorRun::Card& card : localRun->TakeCards())
				shownCards.push_back(std::move(card));
			for (std::string& line : localRun->TakeLog())
				runLog.push_back(std::move(line));
			if (runLog.size() > 40)
				runLog.erase(runLog.begin(), runLog.end() - 40);
		}
		else if (!chatRun.empty() && session.IsOpen())
		{
			if (const std::optional<RunSnapshot> snapshot = session.Chat().RunOf(chatRun))
				view = *snapshot;
		}
	}

	std::string GUI_RedSquirrelFlowEditor::RunInputText() const
	{
		const FlowNode* start = flow ? flow->Find(kStartNodeId) : nullptr;
		const std::string asks = start != nullptr ? start->Text("asks") : std::string("question");
		return (runInput.empty() && asks == "branch" ? std::string("HEAD") : runInput);
	}

	std::string GUI_RedSquirrelFlowEditor::StartLocal(bool dry, bool stepFirst)
	{
		if (!flow)
			return "No flow is open";
		if (!session.IsOpen())
			return "Open a repository first";
		ResetRun();
		localRun = session.Chat().StartEditorRun(*flow, RunInputText(), dry, breakpoints, testMode);
		if (!localRun)
			return "Could not start this flow";
		viewDry = dry;
		if (stepFirst)
			localRun->Run().Step();
		else
			localRun->Run().Start();
		runNote = dry ? "Dry run: only the logic runs, the other steps are stubbed." : "Running here, with its breakpoints.";
		return {};
	}

	std::string GUI_RedSquirrelFlowEditor::RunNow(bool dry)
	{
		if (!flow)
			return "No flow is open";
		if (!session.IsOpen())
			return "Open a repository first";
		if (RunActive())
			return "A run is going; stop it or let it finish";
		const bool simulate = dry || testMode;
		if (!simulate && openNeedsModel && RedSquirrelCapabilities::Mode() != ModelMode::Connected)
			return "This flow has a model step; it runs when connected. A dry run works now.";
		if (simulate || !breakpoints.empty() || dirty || openName.empty())
			return StartLocal(simulate, false);
		// A plain run is a conversation like any chat, so its result is kept in Memory > Chats.
		ResetRun();
		const std::string input = RunInputText();
		const std::string conversation = session.Conversations().Create(session.RepositoryId(), openName + ": " + input).id;
		GUI_RedSquirrelSessions::RememberChat(conversation, sessionId);
		if (session.Chat().Send(conversation, openName, input) != SendOutcome::Started)
			return "Could not start this flow.";
		chatRun = conversation;
		runNote = "Running; the result is kept in Memory, under Chats.";
		return {};
	}

	std::string GUI_RedSquirrelFlowEditor::StepOnce()
	{
		if (!flow)
			return "No flow is open";
		if (localRun)
		{
			const RunStatus status = localRun->Run().Status();
			if (status == RunStatus::Paused)
			{
				localRun->Run().Step();
				return {};
			}
			if (status == RunStatus::Running || status == RunStatus::Idle)
				return "The run is working; wait for it to pause";
			if (status == RunStatus::Waiting)
				return "The run waits for a decision";
		}
		else if (!chatRun.empty() && RunActive())
			return "A run is going; stop it first";
		return StartLocal(dryOnly || testMode, true);
	}

	std::string GUI_RedSquirrelFlowEditor::ContinueRun()
	{
		if (localRun && localRun->Run().Status() == RunStatus::Paused)
		{
			localRun->Run().Continue();
			return {};
		}
		if (!chatRun.empty() && session.Chat().Continue(chatRun))
			return {};
		return "There is no paused run";
	}

	std::string GUI_RedSquirrelFlowEditor::StopRun()
	{
		if (localRun && RunActive())
		{
			localRun->Run().Cancel();
			return {};
		}
		if (!chatRun.empty() && session.Chat().Cancel(chatRun))
			return {};
		return "There is no run to stop";
	}

	std::string GUI_RedSquirrelFlowEditor::ToggleBreakpoint(NodeId node)
	{
		if (!flow)
			return "No flow is open";
		const NodeId target = node != 0 ? node : selected;
		if (target == 0 || flow->Find(target) == nullptr)
			return "Select a node first";
		if (breakpoints.erase(target) == 0)
			breakpoints.insert(target);
		if (localRun)
			localRun->Run().SetBreakpoints(breakpoints);
		return {};
	}

	void GUI_RedSquirrelFlowEditor::DrawRunBar(const RedSquirrelTheme& theme)
	{
		if (!flow)
			return;
		const bool active = RunActive();
		const std::string state = RunState();
		ImGui::BeginDisabled(active);
		if (ImGui::Button(ICON_FA_FLASK "  Dry run"))
			runNote = RunNow(true);
		ImGui::EndDisabled();
		if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
			ImGui::SetTooltip("Runs only the logic (Flow, Logic, Loop). Tools, models and APACE steps are stubbed and marked.");
		ImGui::SameLine();
		ImGui::BeginDisabled(state == "running" || state == "waiting");
		if (ImGui::Button(ICON_FA_FORWARD_STEP "  Step once"))
			runNote = StepOnce();
		ImGui::EndDisabled();
		ImGui::SameLine();
		ImGui::BeginDisabled(state != "paused");
		if (ImGui::Button(ICON_FA_PLAY "  Continue"))
			runNote = ContinueRun();
		ImGui::EndDisabled();
		ImGui::SameLine();
		ImGui::BeginDisabled(!active);
		if (ImGui::Button(ICON_FA_STOP "  Stop"))
			runNote = StopRun();
		ImGui::EndDisabled();
		ImGui::SameLine();
		ImGui::BeginDisabled(selected == 0);
		if (ImGui::Button(ICON_FA_CIRCLE "  Breakpoint"))
			runNote = ToggleBreakpoint();
		ImGui::EndDisabled();
		if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
			ImGui::SetTooltip("Pause before the selected node (F9, or click the corner of a node)");
		if (!testMode)
		{
			ImGui::SameLine();
			ImGui::Checkbox("Dry only##stepDry", &dryOnly);
			if (ImGui::IsItemHovered())
				ImGui::SetTooltip("Step once starts a dry run");
		}
		if (state == "waiting" && localRun)
		{
			ImGui::SameLine();
			if (ImGui::Button(ICON_FA_CHECK "  Approve"))
				localRun->Run().Decide(true);
			ImGui::SameLine();
			if (ImGui::Button(ICON_FA_XMARK "  Reject"))
				localRun->Run().Decide(false);
		}
		// What the run says, and the colours of the states.
		const bool simulated = viewDry || testMode;
		std::string line = state == "idle" ? std::string() : "Run " + state + (viewDry ? " (dry)" : "");
		if (!view.message.empty() && (state == "paused" || state == "waiting"))
			line += ": " + view.message;
		else if (!runNote.empty() && state == "idle")
			line = runNote;
		if (simulated && state == "idle" && runNote.empty())
			line = testMode ? "Sim: tools, models and APACE steps are stubbed; only the logic runs." : std::string();
		if (!line.empty())
			TextColoredWrapped(ToVec4(theme.Get(simulated ? Token::Warning : Token::TextMuted)), "%s", line.c_str());
		if (!view.states.empty())
		{
			const NodeState legend[] = { NodeState::Idle, NodeState::Ready, NodeState::Running, NodeState::Done, NodeState::DoneAlt, NodeState::Error };
			for (const NodeState entry : legend)
			{
				ImGui::TextColored(ImGui::ColorConvertU32ToFloat4(StateColour(theme, entry)), ICON_FA_CIRCLE);
				ImGui::SameLine(0.0f, 4.0f);
				ImGui::TextDisabled("%s", StateLabel(entry));
				ImGui::SameLine(0.0f, 14.0f);
			}
			ImGui::NewLine();
		}
		if (!shownCards.empty() || !runLog.empty())
		{
			ImGui::SeparatorText("Run log");
			const std::size_t firstCard = shownCards.size() > 3 ? shownCards.size() - 3 : 0;
			for (std::size_t index = firstCard; index < shownCards.size(); ++index)
			{
				const std::string text = shownCards[index].title + (shownCards[index].markdown.empty() ? "" : ": " + shownCards[index].markdown.substr(0, 240));
				TextColoredWrapped(ToVec4(theme.Get(Token::Text)), ICON_FA_CLIPBOARD "  %s", text.c_str());
			}
			const std::size_t firstLine = runLog.size() > 3 ? runLog.size() - 3 : 0;
			for (std::size_t index = firstLine; index < runLog.size(); ++index)
				TextDisabledWrapped("%s", runLog[index].substr(0, 200).c_str());
		}
	}

	std::string GUI_RedSquirrelFlowEditor::OpenPreset(const std::string& id, int runKind)
	{
		FlowPresetLibrary* presets = library.Library();
		const std::optional<PresetEntry> entry = presets != nullptr ? presets->Find(id) : std::nullopt;
		if (!entry)
			return ("No preset " + id);
		if (GUI_RedSquirrelFlowLibrary::IsFuture(*entry))
			return ("This preset is for later: it needs " + GUI_RedSquirrelFlowLibrary::NeedsOf(*entry));
		if (RunActive())
			return "A run is going; stop it or let it finish";
		std::vector<std::string> warnings;
		std::unique_ptr<FlowGraph> graph = presets->Load(id, &warnings);
		if (!graph)
			return ("Could not read the preset " + id);
		// A fresh copy, not saved under a name: runs are local (with the run view), Save keeps it as yours.
		LoadGraph(std::move(graph), std::string());
		presetId = id;
		runKey = "preset:" + id;
		presetNeedsModel = entry->needsModel;
		openNeedsModel = entry->needsModel;
		status = warnings.empty() ? "Preset " + entry->name + ": Save keeps a copy as yours." : warnings.front();
		page = View::Editor;
		if (runKind == 0)
			return {};
		return RunNow(runKind == 1);
	}

	// The rounds a loop made in the run on show: each one's item, the values it changed (not the run's own "_" values)
	// and an error it caught, newest last; the round still going is marked.
	void GUI_RedSquirrelFlowEditor::DrawRounds(const RedSquirrelTheme& theme, NodeId loop)
	{
		std::vector<const LoopRound*> rounds;
		for (const LoopRound& round : view.rounds)
			if (round.loop == loop)
				rounds.push_back(&round);
		if (rounds.empty())
			return;
		ImGui::Spacing();
		SectionTitle(theme, ("Rounds · " + std::to_string(rounds.size())).c_str());
		constexpr std::size_t kShown = 50;
		if (ImGui::BeginChild("##rounds", ImVec2(0.0f, theme.metrics.Scaled(180.0f)), ImGuiChildFlags_Borders))
		{
			const std::size_t first = rounds.size() > kShown ? rounds.size() - kShown : 0;
			if (first > 0)
				TextDisabledWrapped("The last %zu of %zu rounds.", kShown, rounds.size());
			for (std::size_t index = first; index < rounds.size(); ++index)
			{
				const LoopRound& round = *rounds[index];
				std::string line = "#" + std::to_string(round.index) + (round.item.empty() ? std::string() : "  " + round.item);
				if (round.open)
					line += "  (running)";
				ImGui::TextUnformatted(line.c_str());
				std::string changed;
				for (const auto& [name, value] : round.changed)
					if (!name.empty() && name[0] != '_')
						changed += (changed.empty() ? "" : ", ") + name + " = " + (value.size() > 40 ? value.substr(0, 37) + "..." : value);
				if (!changed.empty())
					TextColoredWrapped(ToVec4(theme.Get(Token::TextMuted)), "%s", changed.c_str());
				if (!round.error.empty())
					TextColoredWrapped(ToVec4(theme.Get(Token::Error)), ICON_FA_TRIANGLE_EXCLAMATION "  %s", round.error.c_str());
			}
		}
		ImGui::EndChild();
	}

	void GUI_RedSquirrelFlowEditor::LoadGraph(std::unique_ptr<FlowGraph> graph, const std::string& name)
	{
		flow = std::move(graph);
		openName = name;
		dirty = false;
		selected = dragging = linkFrom = 0;
		status.clear();
		ResetRun();
		breakpoints.clear();
		if (!flow)
			return;
		TidySideways(*flow);
		centerView = true;
		centerFrames = 0;
	}

	void GUI_RedSquirrelFlowEditor::DrawEmbedded(const RedSquirrelTheme& theme, ImVec2 size)
	{
		(void)size;
		if (!flow)
		{
			TextDisabledWrapped("No test flow is open.");
			return;
		}
		PollRun();
		if (ImGui::Button(ICON_FA_PLUS "  Add step"))
			openAddMenu = true;
		ImGui::SameLine();
		if (ImGui::Button(ICON_FA_WAND_MAGIC_SPARKLES "  Tidy"))
		{
			TidySideways(*flow);
			centerView = true;
			dirty = true;
		}
		ImGui::SameLine();
		TextColoredWrapped(ToVec4(theme.Get(dirty ? Token::Warning : Token::TextMuted)), "%s", dirty ? "edited, saving as a draft flow" : status.c_str());
		DrawRunBar(theme);
		// One line under the canvas stays free for the test's last run.
		ImGui::BeginChild("##testCanvas", ImVec2(0.0f, -ImGui::GetTextLineHeightWithSpacing()), ImGuiChildFlags_Borders, ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse | ImGuiWindowFlags_NoMove);
		DrawCanvas(theme);
		ImGui::EndChild();
	}
}

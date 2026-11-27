#include "GUI_RedSquirrelFlowEditor.h"
#include "GUI_RedSquirrelSessions.h"
#include "RedSquirrelUiBackground.h"

#include <algorithm>
#include <vector>
#include <cfloat>
#include <cctype>
#include <cmath>
#include <cstdlib>
#include <map>
#include <optional>
#include <set>

#include "GUI_RedSquirrelBlocks.h"
#include "GUI_RedSquirrelWidgets.h"
#include "RedSquirrelUtf8.h"
#include "RedSquirrelWorkState.h"
#include "imgui_internal.h"   // BringWindowToDisplayFront, for Flows over the chat and the reader
#include "RedSquirrelCapabilities.h"
#include "GUI_RedSquirrelGreyed.h"
#include "RedSquirrelAgentLoopNode.h"
#include "RedSquirrelModelNodes.h"
#include "RedSquirrelProcess.h"
#include "IconsFontAwesome7.h"
#include "GUI_RedSquirrelThemeRuntime.h"

namespace redsquirrel
{
	namespace
	{
		// Instead of ImGui::SameLine() before the next control of a row: it stays on the line when a control `nextWidth`
		// wide still fits in the window, and starts a new line when it does not. A narrow panel or a large scale then
		// wraps the row instead of cutting its last buttons off.
		void SameLineIfRoom(float nextWidth)
		{
			const float nextLeft = ImGui::GetItemRectMax().x + ImGui::GetStyle().ItemSpacing.x;
			if (nextLeft + nextWidth <= ImGui::GetWindowPos().x + ImGui::GetWindowContentRegionMax().x + 0.5f)
				ImGui::SameLine();
		}

		// As wide as ImGui draws a button with this label.
		float ButtonWidth(const char* label)
		{
			return (ImGui::CalcTextSize(label, nullptr, true).x + ImGui::GetStyle().FramePadding.x * 2.0f);
		}

		constexpr float kNodeWidth = 190.0f;
		constexpr float kZoomLeast = 0.4f;
		constexpr float kZoomReadable = 0.65f;   // fitting stops here, where names still read; a longer flow pans instead (wide gaps between steps need the room)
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
		// hint: grey text shown while a one-line field is empty, so an empty field never reads as a stray bar.
		bool InputString(const char* label, std::string& text, bool multiline = false, float height = 0.0f, const char* hint = nullptr)
		{
			const ImGuiInputTextFlags flags = ImGuiInputTextFlags_CallbackResize;
			if (!multiline && hint != nullptr)
				return ImGui::InputTextWithHint(label, hint, text.data(), text.capacity() + 1, flags, ResizeString, &text);
			return multiline
				? ImGui::InputTextMultiline(label, text.data(), text.capacity() + 1, ImVec2(-1.0f, height), flags, ResizeString, &text)
				: ImGui::InputText(label, text.data(), text.capacity() + 1, flags, ResizeString, &text);
		}

		const NodeSpec* SpecFor(const FlowNode& node)
		{
			return BuiltInNodeSpecs().Find(node.Type());
		}

		// The rows of control pins (inputs left, outputs right), and under them the rows of typed data ports.
		size_t ControlRows(const FlowNode& node)
		{
			return std::max<size_t>({ node.InputPins().size(), node.OutputPins().size(), 1 });
		}

		size_t DataRows(const FlowNode& node)
		{
			const NodeSpec* spec = SpecFor(node);
			return (spec == nullptr ? 0 : (std::max)(spec->inputs.size(), spec->outputs.size()));
		}

		float NodeHeight(const FlowNode& node)
		{
			const size_t rows = ControlRows(node) + DataRows(node);
			return (kHeaderHeight + static_cast<float>(rows) * kPinRow + 6.0f + (node.name.empty() ? 0.0f : 18.0f));   // + the kind's line
		}

		ImVec2 DataPortPoint(ImVec2 nodeCorner, const FlowNode& node, size_t index, bool output)
		{
			return ImVec2(nodeCorner.x + (output ? kNodeWidth : 0.0f),
				nodeCorner.y + kHeaderHeight + (static_cast<float>(ControlRows(node) + index) + 0.5f) * kPinRow);
		}

		// Port colours by type: fixed, readable on the light and the dark surface (each has the surface as its outline).
		ImU32 PortColour(PortType type)
		{
			switch (type)
			{
			case PortType::Text: return IM_COL32(74, 144, 226, 255);
			case PortType::Number: return IM_COL32(240, 150, 40, 255);
			case PortType::Bool: return IM_COL32(60, 175, 90, 255);
			case PortType::List:
			case PortType::Files: return IM_COL32(20, 170, 160, 255);
			case PortType::Diff: return IM_COL32(160, 110, 230, 255);
			case PortType::Findings: return IM_COL32(230, 80, 80, 255);
			case PortType::Json: return IM_COL32(215, 170, 40, 255);
			case PortType::Any: break;
			}
			return IM_COL32(140, 148, 160, 255);
		}

		std::string LowerText(std::string text)
		{
			std::transform(text.begin(), text.end(), text.begin(), [](unsigned char letter) { return static_cast<char>(std::tolower(letter)); });
			return text;
		}

		// A dashed Bezier: the curve in short strokes with gaps.
		void DashedCurve(ImDrawList* draw, ImVec2 from, ImVec2 first, ImVec2 second, ImVec2 to, ImU32 colour, float thickness)
		{
			constexpr int kSteps = 40;
			ImVec2 previous = from;
			for (int step = 1; step <= kSteps; ++step)
			{
				const ImVec2 point = ImBezierCubicCalc(from, first, second, to, static_cast<float>(step) / static_cast<float>(kSteps));
				if (step % 2 == 1)
					draw->AddLine(previous, point, colour, thickness);
				previous = point;
			}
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
			flow.Arrange(tallest, &NodeWidth, 64.0f, 120.0f);   // room between boxes for wires and their labels
			for (const auto& node : flow.Nodes())
				std::swap(node->position.x, node->position.y);
		}

		// Where a new node goes: at `at`, or the nearest free place around it (right, left, below, above, then further out),
		// so a second step added in the same place does not hide the first one and stays in view.
		Position FreeSpot(const FlowGraph& flow, ImVec2 at)
		{
			const auto free = [&flow](Position spot)
			{
				for (const auto& node : flow.Nodes())
					if (spot.x < node->position.x + kNodeWidth + 20.0f && spot.x + kNodeWidth + 20.0f > node->position.x
						&& spot.y < node->position.y + NodeHeight(*node) + 16.0f && spot.y + 110.0f > node->position.y)
						return false;
				return true;
			};
			const float across = kNodeWidth + 40.0f;
			const float down = 130.0f;
			for (int ring = 0; ring <= 4; ++ring)
				for (int row = -ring; row <= ring; ++row)
					for (int column = -ring; column <= ring; ++column)
					{
						if ((std::max)(std::abs(row), std::abs(column)) != ring)
							continue;
						const Position spot{ at.x + static_cast<float>(column) * across, at.y + static_cast<float>(row) * down };
						if (free(spot))
							return spot;
					}
			return { at.x, at.y };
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
				ImGui::SetTooltip("Values this playbook already uses");
			if (ImGui::BeginPopup("##knownValues"))
			{
				for (const std::string& name : known)
					if (MotionSelectable(name.c_str(), name == value))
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

	void GUI_RedSquirrelFlowEditor::Open(const std::string& requested)
	{
		const std::string name = requested;   // a copy: Reopen passes openName itself, which ForgetOpenFlow clears
		std::vector<std::string> warnings;
		ForgetOpenFlow();
		flow = session.FlowFiles().Load(name, &warnings);
		openName = flow ? name : std::string();
		presetId.clear();
		runKey = flow ? "flow:" + name : std::string();
		if (flow)
			library.Mark(runKey);   // its card stays highlighted in the list
		dirty = false;
		status = warnings.empty() ? std::string() : warnings.front();
		if (!flow)
			return;
		// Every flow opens tidied, Start to End in columns, so it reads the same way each time; Save keeps a layout
		// only when the person saves it, and the next open tidies it again.
		TidySideways(*flow);
		centerView = true;
		centerFrames = 0;
		ResetEdits();
	}

	// Everything that belonged to the chain that was open: the run, the breakpoints, what was chosen or being dragged, the
	// undo of its edits. One place, so a chain opened next (a card, a preset, a new one) never meets a left-over id.
	void GUI_RedSquirrelFlowEditor::ForgetOpenFlow()
	{
		canvasNote.clear();   // a note and a refusal belong to the flow they were said on
		refusalText.clear();
		ResetRun();
		breakpoints.clear();
		selected = dragging = linkFrom = 0;
		selection.clear();
		linkSelected = movingLink = false;
		dataDrag = false;
		editsPending = false;
		laidOut = false;
	}

	void GUI_RedSquirrelFlowEditor::ResetEdits()
	{
		selection.clear();
		linkSelected = movingLink = false;
		dataDrag = false;
		laidOut = false;
		editsPending = false;
		canvasNote.clear();
		refusalText.clear();
		if (flow)
			undo.Reset(*flow);
	}

	void GUI_RedSquirrelFlowEditor::Note(const std::string& text)
	{
		canvasNote = text;
		canvasNoteAt = ImGui::GetTime();
	}

	void GUI_RedSquirrelFlowEditor::CommitEdits()
	{
		if (!flow)
			return;
		if (editsPending)
			dirty = true;
		// One undo step per edit: a drag when the mouse is let go, a field when it is left.
		if (!editsPending || ImGui::IsAnyItemActive() || ImGui::IsMouseDown(ImGuiMouseButton_Left))
			return;
		editsPending = false;
		// Fewer inputs or branches: the links of the pins that went go too, so no link is left that the canvas cannot draw.
		for (const auto& node : flow->Nodes())
		{
			const std::vector<PinInfo> outputs = node->OutputPins();
			std::erase_if(node->connections, [&](const NodeLink& link)
				{
					const FlowNode* target = flow->Find(link.target);
					const std::vector<PinInfo> inputs = target != nullptr ? target->InputPins() : std::vector<PinInfo>();
					const bool outputThere = link.outputPin == kErrorPin ? !outputs.empty()
						: std::any_of(outputs.begin(), outputs.end(), [&](const PinInfo& pin) { return (pin.id == link.outputPin); });
					const bool inputThere = std::any_of(inputs.begin(), inputs.end(), [&](const PinInfo& pin) { return (pin.id == link.inputPin); });
					return (!outputThere || !inputThere);
				});
		}
		undo.Commit(*flow);
	}

	std::string GUI_RedSquirrelFlowEditor::UndoEdit()
	{
		if (!flow)
			return "No playbook is open";
		CommitEdits();
		if (!undo.Undo(*flow))
			return "Nothing to undo";
		std::erase_if(selection, [this](NodeId id) { return (flow->Find(id) == nullptr); });
		if (flow->Find(selected) == nullptr)
			selected = 0;
		linkSelected = movingLink = false;
		linkFrom = dragging = 0;
		dirty = true;
		return {};
	}

	std::string GUI_RedSquirrelFlowEditor::RedoEdit()
	{
		if (!flow)
			return "No playbook is open";
		if (!undo.Redo(*flow))
			return "Nothing to redo";
		std::erase_if(selection, [this](NodeId id) { return (flow->Find(id) == nullptr); });
		if (flow->Find(selected) == nullptr)
			selected = 0;
		linkSelected = movingLink = false;
		linkFrom = dragging = 0;
		dirty = true;
		return {};
	}

	std::string GUI_RedSquirrelFlowEditor::DeleteSelection()
	{
		if (!flow)
			return "No playbook is open";
		if (linkSelected)
		{
			linkSelected = false;
			if (!RemoveLink(*flow, selectedLink))
				return "That link is gone already";
			editsPending = true;
			Note("Removed the link " + NodeLabel(selectedLink.source) + " to " + NodeLabel(selectedLink.target));
			return {};
		}
		std::set<NodeId> going = selection;
		if (selected != 0)
			going.insert(selected);
		going.erase(kStartNodeId);
		going.erase(kEndNodeId);
		if (going.empty())
			return (selected == kStartNodeId || selected == kEndNodeId ? "Start and End stay in every playbook" : "Select a node or a link first");
		const std::size_t removed = RemoveNodes(*flow, going);
		for (const NodeId id : going)
			breakpoints.erase(id);
		selection.clear();
		selected = 0;
		editsPending = true;
		Note(removed == 1 ? "Removed 1 node and its links" : "Removed " + std::to_string(removed) + " nodes and their links");
		return {};
	}

	std::string GUI_RedSquirrelFlowEditor::NodeLabel(NodeId id) const
	{
		const FlowNode* node = flow ? flow->Find(id) : nullptr;
		if (node == nullptr)
			return std::to_string(id);
		if (!node->name.empty())
			return node->name;
		return (node->Type().rfind("Node", 0) == 0 ? node->Type().substr(4) : node->Type());
	}

	std::string GUI_RedSquirrelFlowEditor::PinLabel(NodeId id, PinId pin, bool output) const
	{
		if (output && pin == kErrorPin)
			return "on error";
		const FlowNode* node = flow ? flow->Find(id) : nullptr;
		if (node == nullptr)
			return std::to_string(pin);
		for (const PinInfo& info : output ? node->OutputPins() : node->InputPins())
			if (info.id == pin)
				return (info.label.empty() ? std::string(output ? "out" : "in") : info.label);
		return std::to_string(pin);
	}

	void GUI_RedSquirrelFlowEditor::Save(FlowOrigin where)
	{
		// The file text is made here (no IO); the file is written on the background queue and the status says how it went.
		FlowLibrary::SavePlan plan = session.FlowFiles().PlanSave(*flow, where);
		if (!plan.problem.empty())
		{
			status = plan.problem;
			return;
		}
		dirty = false;
		openName = flow->name;
		status = "Saving " + ToUtf8(plan.file.filename()) + "...";
		UiBackground::Instance().Post([this, plan = std::move(plan), where, savedName = openName]
		{
			const std::string problem = FlowLibrary::WriteSave(plan);
			UiBackground::Instance().ToUi([this, problem, file = plan.file, where, savedName]
			{
				if (!problem.empty())
				{
					dirty = true;   // not on disk
					status = problem;
					return;
				}
				library.Mark("flow:" + savedName);   // the saved playbook's card is found, highlighted, in the list
				status = "Saved " + ToUtf8(file.filename()) + (where == FlowOrigin::Team ? " in the repository; commit it for the team" : " for you");
			});
		});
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
		if (BeginFloatingWindow(theme, ICON_FA_DIAGRAM_PROJECT "  Playbooks###RedSquirrel/Flows", open, placement))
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
					else if (asked == GUI_RedSquirrelFlowLibrary::Request::NewFrom)
					{
						const std::string problem = NewFrom(askedKey, askedInput);
						if (!problem.empty())
							runNote = problem;
					}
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
			// A card chosen in the library shows its preview, even while a flow is in the editor.
			if (library.PreviewKey() != previewSeen)
			{
				previewSeen = library.PreviewKey();
				if (!previewSeen.empty() && page == View::Editor)
					page = View::Library;
			}
			DrawFlowsPage(theme);
			PollRun();
			NoteRunEnd();
		}
		ImGui::End();
	}

	// The Flows page: a header and a short card on what a playbook is; then the library at the left and the preview of the
	// card that was chosen at the right. A playbook opened in the editor takes the whole page, with "Library" to go back
	// (the list stays as it was: its groups, search and filters). On a narrow window the list or the preview takes the width.
	void GUI_RedSquirrelFlowEditor::DrawFlowsPage(const RedSquirrelTheme& theme)
	{
		const bool editing = (page == View::Editor && flow != nullptr);
		narrowLayout = (ImGui::GetContentRegionAvail().x < theme.metrics.Scaled(1000.0f));
		// While a flow is open the editor takes the room of the header: its own title row says what is open.
		if (!editing || !session.IsOpen())
			PageHeader(theme, ICON_FA_DIAGRAM_PROJECT, "Playbooks", "Playbooks of steps RedSquirrel runs for you: pick one, look inside, run it or change it.");
		if (!session.IsOpen())
		{
			EmptyState(theme, ICON_FA_FOLDER_OPEN, "Open a repository first: the playbooks come with it.");
			return;
		}
		const bool previewing = !library.PreviewKey().empty();
		if (!editing && !(narrowLayout && previewing))
		{
			const std::string count = std::to_string(library.PresetCount()) + (library.PresetCount() == 1 ? " playbook" : " playbooks");
			if (BeginSectionCard(theme, "##flowsWhat", "What is a playbook",
				{ { count, ChipState::Neutral }, { "Offline", ChipState::Ok }, { "Approval before posting", ChipState::Info } }))
			{
				TextColoredWrapped(ToVec4(theme.Get(Token::TextSecondary)),
					"A playbook is a series of steps RedSquirrel runs for you: gather context, run checks, ask for approval, hand a packet to an agent.");
				TextColoredWrapped(ToVec4(theme.Get(Token::TextMuted)), "Offline steps run here; model steps go to the agent you copy the packet to.");
				TextColoredWrapped(ToVec4(theme.Get(Token::TextMuted)), "Approval is required before any step that posts something.");
			}
			EndSectionCard();
			ImGui::Dummy(ImVec2(0.0f, theme.metrics.Space(1)));
		}
		const auto drawRight = [&]
		{
			if (editing)
				DrawEditorPage(theme);
			else
			{
				if (flow != nullptr)   // a flow is still open in the editor: the way back to it
				{
					// Which playbook, and whether it holds changes that are not saved, before the click.
					const std::string openTitle = flow->name.empty() ? std::string("Untitled playbook") : flow->name;
					const std::string resumeLabel = std::string(ICON_FA_PEN_TO_SQUARE "  Back to \"") + Utf8Fit(openTitle, theme.metrics.Scaled(200.0f), [](const std::string& part) { return (ImGui::CalcTextSize(part.c_str()).x); })
						+ "\"" + (dirty ? " (edited)" : "") + "##flowsResume";
					if (SecondaryButton(theme, resumeLabel.c_str()))
						page = View::Editor;
					ImGui::Dummy(ImVec2(0.0f, theme.metrics.Space(1)));
				}
				if (!library.DrawPreview(theme))
				{
					EmptyState(theme, ICON_FA_DIAGRAM_PROJECT, "Pick a playbook on the left to see what it does, or start a new one.");
					// The next step without looking for the button: a blank playbook, or a copy of one of these.
					if (PrimaryButton(theme, ICON_FA_PLUS "  New playbook##emptyPaneNew"))
						library.AskKey(GUI_RedSquirrelFlowLibrary::Request::New, std::string());
					ImGui::SameLine();
					if (SecondaryButton(theme, ICON_FA_COPY "  From a template##emptyPaneTemplate"))
						library.StartFromTemplate();
				}
			}
		};
		if (editing)
		{
			// The editor has the whole page, not a half beside the library; the way back is the arrow and "Library" on its first row.
			drawRight();
			return;
		}
		if (narrowLayout)
		{
			if (previewing)
			{
				if (SecondaryButton(theme, ICON_FA_CHEVRON_LEFT "  Back to library##flowsBack"))
					library.Preview(std::string());
				ImGui::Dummy(ImVec2(0.0f, theme.metrics.Space(1)));
				drawRight();
			}
			else
				library.DrawList(theme);
			return;
		}
		BeginSplitPane(theme, "##flowsSplit", theme.metrics.Scaled(ImGui::GetContentRegionAvail().x < theme.metrics.Scaled(1300.0f) ? 340.0f : 400.0f));
		library.DrawList(theme);
		SplitPaneNext(theme);
		drawRight();
		EndSplitPane();
	}

	// The editor as a page of its own: a way back to the library and the flow's name on top, the actions and the run
	// bar under it, then the canvas over the whole page between two side panels that fold away: the step palette with
	// the run on the left, the inspector (the flow's name and description, the step chosen) on the right.
	void GUI_RedSquirrelFlowEditor::DrawEditorPage(const RedSquirrelTheme& theme)
	{
		const std::vector<FlowEntry> entries = session.Flows();
		const bool connected = RedSquirrelCapabilities::Check(Feature::ModelChains).allowed;
		openNeedsModel = !presetId.empty() && openName.empty() ? presetNeedsModel
			: openName.empty() ? FlowNeedsModel(*flow)
			: std::any_of(entries.begin(), entries.end(), [&](const FlowEntry& entry) { return entry.name == openName && entry.needsModel; });

		if (SecondaryButton(theme, ICON_FA_ARROW_LEFT "  Library##flowsBack"))
		{
			page = View::Library;
			return;
		}
		if (ImGui::IsItemHovered())
			ImGui::SetTooltip("Back to the library; this playbook stays open here until you open another");
		ImGui::SameLine(0.0f, theme.metrics.Scaled(16.0f));
		if (titleEditing)
		{
			// The name, edited where it stands: Enter or a click elsewhere ends it.
			ImGui::SetNextItemWidth(theme.metrics.Scaled(280.0f));
			if (titleFocus)
				ImGui::SetKeyboardFocusHere();
			editsPending |= InputString("##titleName", flow->name);
			if (!titleFocus && (ImGui::IsItemDeactivated() || ImGui::IsKeyPressed(ImGuiKey_Enter) || ImGui::IsKeyPressed(ImGuiKey_KeypadEnter)))
				titleEditing = false;
			titleFocus = false;
		}
		else
		{
			TitleText(theme, flow->name.empty() ? "Untitled playbook" : flow->name.c_str());
			ImGui::SameLine(0.0f, theme.metrics.Space(1));
			if (ChipButton(theme, ICON_FA_PEN "##renameTitle"))
			{
				titleEditing = true;
				titleFocus = true;
			}
			if (ImGui::IsItemHovered())
				ImGui::SetTooltip("Rename this playbook");
		}
		// The playbooks run lately, to switch without going back to the library.
		ImGui::SameLine(0.0f, theme.metrics.Space(1));
		if (ChipButton(theme, ICON_FA_CLOCK_ROTATE_LEFT "##recentPlaybooks"))
		{
			recentArmed.clear();
			ImGui::OpenPopup("##recentPlaybooksPopup");
		}
		if (ImGui::IsItemHovered())
			ImGui::SetTooltip("Recent playbooks");
		if (ImGui::BeginPopup("##recentPlaybooksPopup"))
		{
			SectionLabel(theme, "Recent playbooks");
			const std::vector<FlowCardInfo> recent = library.RecentCards(8);
			if (recent.empty())
				TextDisabledWrapped("None run yet: a playbook shows here after its first run.");
			for (std::size_t index = 0; index < recent.size(); ++index)
			{
				const FlowCardInfo& card = recent[index];
				if (MotionSelectable((card.name + "##recent" + std::to_string(index)).c_str(), false, ImGuiSelectableFlags_NoAutoClosePopups))
				{
					// Edits that are not saved are not dropped by one click: the first click says so, the second switches.
					if (dirty && recentArmed != card.key)
						recentArmed = card.key;
					else
					{
						const std::string problem = OpenCard(card.key, 0);
						if (!problem.empty())
							runNote = problem;
						titleEditing = false;
						ImGui::CloseCurrentPopup();
					}
				}
			}
			if (!recentArmed.empty())
				TextColoredWrapped(ToVec4(theme.Get(Token::Warning)), "This playbook is not saved. Click again to switch and drop its changes.");
			ImGui::EndPopup();
		}
		if (!dirty && !openName.empty())
		{
			// Saved under its name and unchanged since: said in so many words, beside the amber "unsaved" of the other case.
			ImGui::SameLine(0.0f, theme.metrics.Space(1));
			ImGui::SetCursorPosY(ImGui::GetCursorPosY() + (ImGui::GetFrameHeight() - theme.metrics.Scaled(20.0f)) * 0.5f);
			StateChip(theme, "saved", ChipState::Ok);
		}
		ImGui::SameLine();
		ImGui::AlignTextToFramePadding();
		const std::string shownStatus = dirty ? (status.empty() ? std::string("unsaved") : "unsaved · " + status) : status;
		// The panels' switches at the right of the title; the status wraps before them, not under them.
		const char* paletteLabel = showPalette ? ICON_FA_CHECK "  Palette##togglePalette" : "Palette##togglePalette";
		const char* inspectorLabel = showInspector ? ICON_FA_CHECK "  Inspector##toggleInspector" : "Inspector##toggleInspector";
		const ImGuiStyle& style = ImGui::GetStyle();
		const float togglesWidth = ImGui::CalcTextSize(paletteLabel, nullptr, true).x + ImGui::CalcTextSize(inspectorLabel, nullptr, true).x
			+ style.FramePadding.x * 4.0f + style.ItemSpacing.x + theme.metrics.Scaled(8.0f);
		ImGui::PushTextWrapPos((std::max)(ImGui::GetCursorPosX() + theme.metrics.Scaled(80.0f), ImGui::GetContentRegionMax().x - togglesWidth - style.ItemSpacing.x));
		ImGui::TextColored(ToVec4(theme.Get(dirty ? Token::Warning : Token::TextMuted)), "%s", shownStatus.c_str());
		ImGui::PopTextWrapPos();
		ImGui::SameLine((std::max)(ImGui::GetCursorPosX(), ImGui::GetContentRegionMax().x - togglesWidth));
		if (ChipButton(theme, paletteLabel))
			showPalette = !showPalette;
		ImGui::SameLine();
		if (ChipButton(theme, inspectorLabel))
			showInspector = !showInspector;
		DrawToolbar(theme);
		DrawRunBar(theme);
		if (!ImGui::GetIO().WantTextInput && ImGui::IsKeyPressed(ImGuiKey_F1, false))
			shortcutsRequest = true;

		const float gap = style.ItemSpacing.x;
		const float paletteWidth = showPalette ? theme.metrics.Scaled(narrowLayout ? 250.0f : 220.0f) : 0.0f;
		const float inspectorWidth = showInspector ? theme.metrics.Scaled(narrowLayout ? 310.0f : 290.0f) : 0.0f;
		if (showPalette)
		{
			if (ImGui::BeginChild("##palette", ImVec2(paletteWidth, 0.0f), ImGuiChildFlags_Borders))
			{
				if (ImGui::CollapsingHeader(ICON_FA_PLUS "  Steps", ImGuiTreeNodeFlags_DefaultOpen))
				{
					// A click adds the step in the middle of what the canvas shows.
					const ImVec2 middle(canvasSize.x * 0.5f / zoom - pan.x, canvasSize.y * 0.5f / zoom - pan.y);
					std::string about;
					DrawStepPalette(theme, middle, about, true);
					if (!about.empty())
						TextDisabledWrapped("%s", about.c_str());
				}
				if (ImGui::CollapsingHeader(ICON_FA_PLAY "  Run", ImGuiTreeNodeFlags_DefaultOpen))
				{
					if (!connected)
					{
						bool shown = RedSquirrelCapabilities::ModelFlows();   // default shown: the chains stay visible, greyed
						if (SwitchRow(theme, "##modelFlows", "Model playbooks", "Show the playbooks that run once a model is connected.", &shown))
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
			if (ImGui::BeginChild("##selected", ImVec2(0.0f, 0.0f), ImGuiChildFlags_None))
			{
				ImGui::PushStyleColor(ImGuiCol_FrameBg, ToVec4(theme.Get(Token::Surface0)));   // fields stand out of the card
				// The flow's own name and description while nothing is chosen; a chosen step takes the room.
				if (selected == 0 && !linkSelected)
				{
					if (BeginSectionCard(theme, "##inspectFlow", "Playbook", { { std::to_string(flow->Nodes().size()) + " steps", ChipState::Neutral } }))
					{
						ImGui::SetNextItemWidth(-1.0f);
						editsPending |= InputString("##name", flow->name, false, 0.0f, "Playbook name");
						ImGui::SetNextItemWidth(-1.0f);
						editsPending |= InputString("##description", flow->description, false, 0.0f, "Description: what this playbook is for");
						if (ImGui::IsItemHovered() && !flow->description.empty())
							ImGui::SetTooltip("%s", flow->description.c_str());
					}
					EndSectionCard();
					ImGui::Dummy(ImVec2(0.0f, theme.metrics.Space(1)));
				}
				std::vector<HeaderChip> stepChips;
				if (const FlowNode* chosen = flow->Find(selected))
					stepChips.push_back({ chosen->Type().rfind("Node", 0) == 0 ? chosen->Type().substr(4) : chosen->Type(), ChipState::Info });
				if (BeginSectionCard(theme, "##inspectStep", selected != 0 || linkSelected ? (linkSelected && selected == 0 ? "Link" : "Step") : "Selection", stepChips))
					DrawSelected(theme);
				EndSectionCard();
				ImGui::PopStyleColor();
			}
			ImGui::EndChild();
		}
		CommitEdits();
	}

	void GUI_RedSquirrelFlowEditor::NewFlow()
	{
		if (!session.IsOpen())
			return;
		ForgetOpenFlow();
		flow = std::make_unique<FlowGraph>(session.FlowFiles().Registry());
		flow->name = "New playbook";
		openName.clear();
		presetId.clear();
		runKey.clear();
		dirty = true;
		status = "Add steps with + Add step, then link Start to End. The pen beside the name renames it.";   // the one hint of a blank playbook
		// Start and End sit where the flow is drawn, not off-screen: tidy and fit the canvas to them.
		TidySideways(*flow);
		centerView = true;
		centerFrames = 0;
		ResetEdits();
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
			return ("No playbook " + key);
		if (RunActive())
			return "A run is going; stop it or let it finish";
		Open(key.substr(5));
		if (!flow)
			return ("Could not read the playbook " + key.substr(5) + ". Check that its file is still in the playbooks folder.");
		page = View::Editor;
		if (!input.empty())
			runInput = input;
		return (runKind == 0 ? std::string() : RunNow(runKind == 1));
	}

	std::string GUI_RedSquirrelFlowEditor::NewFrom(const std::string& templateKey, const std::string& name)
	{
		if (templateKey.empty())
			NewFlow();
		else if (const std::string problem = OpenCard(templateKey, 0, std::string()); !problem.empty())
			return problem;
		if (!flow)
			return "No playbook to start from";
		// Its own playbook from here on: no file, no preset behind it, and Save keeps it under this name.
		flow->name = name.empty() ? std::string("New playbook") : name;
		openName.clear();
		presetId.clear();
		runKey.clear();
		dirty = true;
		if (!templateKey.empty())
			status = "A copy: Save keeps it under this name.";
		page = View::Editor;
		return {};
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
		if (MotionButton(ICON_FA_PLUS "  Add step"))
			openAddMenu = true;
		// The row wraps when the editor is narrow (the library open beside it, a large scale).
		SameLineIfRoom(ButtonWidth(ICON_FA_WAND_MAGIC_SPARKLES "  Auto layout"));
		// One click puts the nodes in columns from Start to End, links running to the right.
		if (MotionButton(ICON_FA_WAND_MAGIC_SPARKLES "  Auto layout"))
			AutoLayout();
		if (ImGui::IsItemHovered())
			ImGui::SetTooltip("Lay the nodes out in columns from Start to End (F)");
		// Fit shows the whole playbook; the zoom buttons step around the middle (the wheel zooms around the mouse).
		SameLineIfRoom(ButtonWidth(ICON_FA_EXPAND "  Fit##fitView"));
		if (MotionButton(ICON_FA_EXPAND "  Fit##fitView"))
			FitView();
		if (ImGui::IsItemHovered())
			ImGui::SetTooltip("Show the whole playbook in the canvas");
		SameLineIfRoom(ButtonWidth(ICON_FA_MINUS "##zoomOut") * 2.0f + theme.metrics.Scaled(48.0f));
		if (MotionButton(ICON_FA_MINUS "##zoomOut"))
			ZoomBy(1.0f / 1.25f);
		if (ImGui::IsItemHovered())
			ImGui::SetTooltip("Zoom out (the wheel zooms around the mouse)");
		ImGui::SameLine();
		ImGui::AlignTextToFramePadding();
		ImGui::TextDisabled("%d%%", ZoomPercent());
		ImGui::SameLine();
		if (MotionButton(ICON_FA_PLUS "##zoomIn"))
			ZoomBy(1.25f);
		if (ImGui::IsItemHovered())
			ImGui::SetTooltip("Zoom in");
		SameLineIfRoom(ButtonWidth(ICON_FA_OBJECT_GROUP "  Frame"));
		// A titled frame behind the selected nodes.
		if (MotionButton(ICON_FA_OBJECT_GROUP "  Frame"))
			Note(FrameSelection(std::string()));
		if (ImGui::IsItemHovered())
			ImGui::SetTooltip("Put a titled frame behind the selected nodes (G)");
		SameLineIfRoom(ButtonWidth(ICON_FA_ROTATE_LEFT "  Undo"));
		DrawEditButtons();
		SameLineIfRoom(ButtonWidth(ICON_FA_FLOPPY_DISK "  Save for me"));
		if (MotionButton(ICON_FA_FLOPPY_DISK "  Save for me"))
			Save(FlowOrigin::Personal);
		SameLineIfRoom(ButtonWidth(ICON_FA_USERS "  Save for the team"));
		if (MotionButton(ICON_FA_USERS "  Save for the team"))
			Save(FlowOrigin::Team);
		SameLineIfRoom(ButtonWidth(ICON_FA_CIRCLE_QUESTION "##shortcuts"));
		if (MotionButton(ICON_FA_CIRCLE_QUESTION "##shortcuts"))
			shortcutsRequest = true;
		if (ImGui::IsItemHovered())
			ImGui::SetTooltip("Keyboard shortcuts (F1)");
	}

	void GUI_RedSquirrelFlowEditor::DrawCanvas(const RedSquirrelTheme& theme)
	{
		ImDrawList* draw = ImGui::GetWindowDrawList();
		const ImVec2 corner = ImGui::GetCursorScreenPos();
		// The scroll bars keep a strip on the right and at the bottom, so the canvas never draws under them.
		const float bar = ImGui::GetStyle().ScrollbarSize;
		const ImVec2 room = ImGui::GetContentRegionAvail();
		// Problems of the flow get a bar of their own under the canvas, not words over the drawing: the count and the first
		// problem on one line, or every problem (to eight) one under the other; a click on one selects that step and centres it.
		const std::vector<std::string> problems = flow->Problems();
		const size_t problemLines = problemsOpen ? (std::min<size_t>)(problems.size(), 8) : 0;
		const float problemRow = ImGui::GetFrameHeight();
		const float stripHeight = problems.empty() ? 0.0f
			: (1.0f + static_cast<float>(problemLines) + (problemsOpen && problems.size() > problemLines ? 1.0f : 0.0f)) * problemRow + 10.0f;
		const ImVec2 size((std::max)(room.x - bar, 50.0f), (std::max)(room.y - bar - stripHeight, 50.0f));
		canvasSize = size;
		ImGui::InvisibleButton("##canvasInput", size,
			ImGuiButtonFlags_MouseButtonLeft | ImGuiButtonFlags_MouseButtonRight | ImGuiButtonFlags_MouseButtonMiddle);
		const bool hovered = ImGui::IsItemHovered();
		const ImGuiIO& io = ImGui::GetIO();
		if (centerView && !flow->Nodes().empty() && size.x > 50.0f)
		{
			// After opening or tidying: the whole flow in the middle, or its start in the top-left when it is bigger.
			// Done again for a few frames, while a window that just opened still settles on its size.
			const float lowestZoom = fitAll ? kZoomLeast : kZoomReadable;
			if (++centerFrames >= 4)
			{
				centerView = false;
				centerFrames = 0;
				fitAll = false;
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
			zoom = std::clamp((std::min)(size.x / (high.x - low.x + margin * 2), size.y / (high.y - low.y + margin * 2)), lowestZoom, 1.4f);
			const ImVec2 room(size.x / zoom, size.y / zoom);
			pan.x = high.x - low.x + margin * 2 < room.x ? (room.x - (high.x - low.x)) * 0.5f - low.x : margin - low.x;
			pan.y = high.y - low.y + margin * 2 < room.y ? (room.y - (high.y - low.y)) * 0.5f - low.y : margin - low.y;
		}
		// The wheel zooms around the mouse; Shift+wheel or a sideways wheel scrolls left and right, Alt+wheel up and down.
		// The flow is drawn at full size and its vertices scaled afterwards, so the mouse is turned back into full-size
		// coordinates for everything below.
		if (hovered)
		{
			ImGui::SetItemKeyOwner(ImGuiKey_MouseWheelY);   // the wheel moves the canvas, not the window around it
			ImGui::SetItemKeyOwner(ImGuiKey_MouseWheelX);
		}
		if (hovered && (io.KeyShift || io.KeyAlt || io.MouseWheelH != 0.0f) && (io.MouseWheel != 0.0f || io.MouseWheelH != 0.0f))
		{
			const bool sideways = io.KeyShift && io.MouseWheelH == 0.0f;
			const bool upDown = io.KeyAlt && !io.KeyShift && io.MouseWheelH == 0.0f;
			const float step = theme.metrics.Scaled(60.0f);
			ScrollCanvas(upDown ? 0.0f : -(sideways ? io.MouseWheel : io.MouseWheelH) * step, upDown ? -io.MouseWheel * step : 0.0f);
		}
		else if (hovered && io.MouseWheel != 0.0f)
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

		// Words drawn over the canvas as text items (so the UI scripts and the screen state find them): wire types, frame titles.
		struct CanvasLabel
		{
			ImVec2 at;
			std::string text;
			ImU32 colour;
			bool centred;
		};
		std::vector<CanvasLabel> labels;
		// Frames first, behind everything: a titled rectangle around its nodes.
		for (const FlowFrame& frame : flow->frames)
		{
			ImVec2 low(FLT_MAX, FLT_MAX);
			ImVec2 high(-FLT_MAX, -FLT_MAX);
			for (const NodeId id : frame.nodes)
				if (const FlowNode* member = flow->Find(id))
				{
					const ImVec2 at = nodeCorner(*member);
					low = ImVec2((std::min)(low.x, at.x), (std::min)(low.y, at.y));
					high = ImVec2((std::max)(high.x, at.x + kNodeWidth), (std::max)(high.y, at.y + NodeHeight(*member)));
				}
			if (low.x > high.x)
				continue;
			const ImVec2 min(low.x - 16.0f, low.y - 34.0f);
			const ImVec2 max(high.x + 16.0f, high.y + 16.0f);
			const ImU32 tone = ToU32(theme.Get(Token::Accent));
			draw->AddRectFilled(min, max, (tone & 0x00FFFFFFu) | 0x1C000000u, theme.metrics.Scaled(12.0f));
			draw->AddRect(min, max, (tone & 0x00FFFFFFu) | 0x80000000u, theme.metrics.Scaled(12.0f), 0, 1.5f);
			labels.push_back({ ImVec2(min.x + 10.0f, min.y + 7.0f), frame.title, ToU32(theme.Get(Token::Accent)), false });
		}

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
		// Every node's box, for routing wires round them and for keeping labels off them.
		struct CanvasBox
		{
			ImVec2 min, max;
		};
		std::vector<CanvasBox> boxes;
		for (const auto& node : flow->Nodes())
		{
			const ImVec2 at = nodeCorner(*node);
			boxes.push_back({ ImVec2(at.x, at.y - 22.0f), ImVec2(at.x + kNodeWidth, at.y + NodeHeight(*node) + 22.0f) });   // with the caps of a model step
		}
		const auto insideBox = [&boxes](ImVec2 point, float margin)
		{
			for (const CanvasBox& box : boxes)
				if (point.x > box.min.x - margin && point.x < box.max.x + margin && point.y > box.min.y - margin && point.y < box.max.y + margin)
					return true;
			return false;
		};
		// How many samples of a curve fall on a node (the first and last few belong to the pins and are left out).
		const auto crossings = [&insideBox](ImVec2 from, ImVec2 first, ImVec2 second, ImVec2 to)
		{
			int hits = 0;
			for (int step = 3; step <= 21; ++step)
				if (insideBox(ImBezierCubicCalc(from, first, second, to, static_cast<float>(step) / 24.0f), 4.0f))
					++hits;
			return hits;
		};
		int backLanes = 0;   // the wires that loop back, each a little lower than the one before
		// A link's curve: leaves an output and enters an input horizontally, sideways to the right. When the straight way
		// crosses a node it bends wider or goes over or under it. For a link back (a rejection going round again) a loop
		// under every box in its way. An on-error link leaves the card's bottom edge and goes down and round.
		const auto controls = [&](ImVec2 from, ImVec2 to, bool error, ImVec2& first, ImVec2& second, bool newLane = true)
		{
			if (error)
			{
				first = ImVec2(from.x, from.y + 60.0f);
				second = ImVec2(to.x - 60.0f, to.y);
				return;
			}
			if (to.x < from.x + 20.0f)
			{
				const float left = (std::min)(from.x, to.x) - 80.0f;
				const float right = (std::max)(from.x, to.x) + 80.0f;
				float lowest = (std::max)(from.y, to.y);
				for (const CanvasBox& box : boxes)
					if (box.max.x > left && box.min.x < right)
						lowest = (std::max)(lowest, box.max.y);
				const float lane = newLane ? static_cast<float>(backLanes++ % 6) * 12.0f : 0.0f;
				// The middle of the curve is at 3/4 of the control height plus 1/8 of each end: aim it 28 px under the lowest box.
				const float level = ((lowest + 28.0f + lane) - 0.125f * (from.y + to.y)) / 0.75f;
				first = ImVec2(from.x + 70.0f, level);
				second = ImVec2(to.x - 70.0f, level);
				return;
			}
			const float baseBend = (std::max)(40.0f, std::abs(to.x - from.x) * 0.5f);
			float bestCost = FLT_MAX;
			for (const float scale : { 1.0f, 1.5f, 2.2f })
				for (const float shift : { 0.0f, -50.0f, 50.0f, -100.0f, 100.0f, -160.0f, 160.0f, -240.0f, 240.0f })
				{
					const float bend = (scale == 1.0f) ? baseBend : (std::max)(baseBend, 60.0f) * scale;
					const ImVec2 tryFirst(from.x + bend, from.y + shift);
					const ImVec2 trySecond(to.x - bend, to.y + shift);
					const float cost = static_cast<float>(crossings(from, tryFirst, trySecond, to)) * 1000.0f + std::abs(shift) + (scale - 1.0f) * 20.0f;
					if (cost < bestCost)
					{
						bestCost = cost;
						first = tryFirst;
						second = trySecond;
					}
					if (bestCost == 0.0f)
						return;
				}
		};
		const auto curve = [draw, &controls](ImVec2 from, ImVec2 to, ImU32 color, float thickness = 2.0f)
		{
			ImVec2 first;
			ImVec2 second;
			controls(from, to, false, first, second, false);
			draw->AddBezierCubic(from, first, second, to, color, thickness);
		};
		const auto outputPoint = [&](const FlowNode& node, PinId pin, ImVec2& point)
		{
			if (pin == kErrorPin)
			{
				point = ErrorPinPoint(nodeCorner(node), node);
				return HasErrorPin(node);
			}
			const std::vector<PinInfo> pins = node.OutputPins();
			for (size_t index = 0; index < pins.size(); ++index)
				if (pins[index].id == pin)
				{
					point = PinPoint(nodeCorner(node), index, true);
					return true;
				}
			return false;
		};
		// Every link as drawn, so a click can find the one under the mouse.
		struct DrawnLink
		{
			LinkRef link;
			ImVec2 from, first, second, to;
			size_t outputIndex = 0;
		};
		std::vector<DrawnLink> drawnLinks;
		for (const auto& node : flow->Nodes())
		{
			const std::vector<PinInfo> outputs = node->OutputPins();
			for (const NodeLink& connection : node->connections)
			{
				DrawnLink drawn;
				drawn.link = { node->id, connection.outputPin, connection.target, connection.inputPin };
				if (movingLink && drawn.link == moving)
					continue;   // drawn to the mouse below while it is carried
				if (!outputPoint(*node, connection.outputPin, drawn.from) || !inputPoint(connection.target, connection.inputPin, drawn.to))
					continue;
				for (size_t index = 0; index < outputs.size(); ++index)
					if (outputs[index].id == connection.outputPin)
						drawn.outputIndex = index;
				controls(drawn.from, drawn.to, connection.outputPin == kErrorPin, drawn.first, drawn.second);
				drawnLinks.push_back(drawn);
			}
		}
		bool linkHovered = false;
		LinkRef hoveredLink{};
		{
			float nearest = 6.0f;
			for (const DrawnLink& drawn : drawnLinks)
			{
				ImVec2 previous = drawn.from;
				for (int step = 1; step <= 24; ++step)
				{
					const ImVec2 point = ImBezierCubicCalc(drawn.from, drawn.first, drawn.second, drawn.to, static_cast<float>(step) / 24.0f);
					const ImVec2 closest = ImLineClosestPoint(previous, point, mouse);
					const float distance = std::sqrt((closest.x - mouse.x) * (closest.x - mouse.x) + (closest.y - mouse.y) * (closest.y - mouse.y));
					if (distance < nearest)
					{
						nearest = distance;
						hoveredLink = drawn.link;
						linkHovered = true;
					}
					previous = point;
				}
			}
		}
		// Rectangles taken by labels so far: a new label goes only where it covers neither a node nor another label.
		std::vector<ImVec4> chipRects;
		const auto ChipRoom = [&](const ImVec4& rect)
		{
			for (const CanvasBox& box : boxes)
				if (rect.x < box.max.x + 4.0f && rect.z > box.min.x - 4.0f && rect.y < box.max.y + 4.0f && rect.w > box.min.y - 4.0f)
					return false;
			for (const ImVec4& other : chipRects)
				if (rect.x < other.z + 2.0f && rect.z > other.x - 2.0f && rect.y < other.w + 2.0f && rect.w > other.y - 2.0f)
					return false;
			return true;
		};
		for (const DrawnLink& drawn : drawnLinks)
		{
			const FlowNode* node = flow->Find(drawn.link.source);
			if (node == nullptr)
				continue;
			const bool chosen = linkSelected && drawn.link == selectedLink;
			const bool pointed = linkHovered && drawn.link == hoveredLink;
			if (drawn.link.outputPin == kErrorPin)
			{
				const bool taken = !view.states.empty() && StateOf(node->id) == NodeState::Error;
				const ImU32 tone = ToU32(theme.Get(chosen ? Token::Accent : Token::Error));
				draw->AddBezierCubic(drawn.from, drawn.first, drawn.second, drawn.to, (tone & 0x00FFFFFFu) | (taken || chosen || pointed ? 0xFF000000u : 0xB0000000u),
					chosen ? 3.5f : taken || pointed ? 2.5f : 1.5f);
				DrawLoggedText(draw, ImVec2(drawn.from.x + 6.0f, drawn.from.y + 2.0f), tone, "on error");
				continue;
			}
			const NodeState sourceState = StateOf(node->id);
			const bool travelled = sourceState == NodeState::Done || sourceState == NodeState::DoneAlt;
			const ImU32 tone = chosen ? ToU32(theme.Get(Token::Accent)) : travelled && !view.states.empty() ? StateColour(theme, sourceState)
				: ToU32(theme.Get(pointed ? Token::TextSecondary : Token::TextMuted));
			draw->AddBezierCubic(drawn.from, drawn.first, drawn.second, drawn.to, tone, chosen ? 3.5f : pointed ? 3.0f : 2.0f);
			// The last value this step handed on: a small chip on the link, on a spot clear of every node and of the other chips
			// (none when there is no such spot); the full words show while the mouse is on the link.
			const std::string last = travelled ? LastValueFrom(node->id) : std::string();
			if (!last.empty() && drawn.outputIndex == 0 && (node->OutputPins().size() == 1 || sourceState == NodeState::Done))
			{
				const std::string shownText = last.size() > 26 ? last.substr(0, 23) + "..." : last;
				const ImVec2 textSize = ImGui::CalcTextSize(shownText.c_str());
				if (pointed)
					ImGui::SetTooltip("%s", last.c_str());
				for (const float at : { 0.5f, 0.4f, 0.6f, 0.3f, 0.7f, 0.2f, 0.8f })
				{
					const ImVec2 middle = ImBezierCubicCalc(drawn.from, drawn.first, drawn.second, drawn.to, at);
					const ImVec4 rect(middle.x - textSize.x * 0.5f - 4.0f, middle.y - textSize.y * 0.5f - 2.0f, middle.x + textSize.x * 0.5f + 4.0f, middle.y + textSize.y * 0.5f + 2.0f);
					if (!ChipRoom(rect))
						continue;
					chipRects.push_back(rect);
					draw->AddRectFilled(ImVec2(rect.x, rect.y), ImVec2(rect.z, rect.w), ToU32(theme.Get(Token::Surface0)), 4.0f);
					DrawLoggedText(draw, ImVec2(rect.x + 4.0f, rect.y + 2.0f), ToU32(theme.Get(Token::TextSecondary)), shownText.c_str());
					break;
				}
			}
		}

		// Data wires: dashed, in the colour of the type they carry, the type's name in the middle.
		const auto dataPortIndex = [](const FlowNode& node, const std::string& port, bool output)
		{
			const NodeSpec* spec = SpecFor(node);
			if (spec == nullptr)
				return static_cast<size_t>(-1);
			const std::vector<DataPortSpec>& ports = output ? spec->outputs : spec->inputs;
			for (size_t index = 0; index < ports.size(); ++index)
				if (ports[index].name == port)
					return index;
			return static_cast<size_t>(-1);
		};
		for (const DataWire& wire : flow->Wires())
		{
			const FlowNode* fromNode = flow->Find(wire.fromNode);
			const FlowNode* toNode = flow->Find(wire.toNode);
			if (fromNode == nullptr || toNode == nullptr)
				continue;
			const size_t fromIndex = dataPortIndex(*fromNode, wire.fromPort, true);
			const size_t toIndex = dataPortIndex(*toNode, wire.toPort, false);
			if (fromIndex == static_cast<size_t>(-1) || toIndex == static_cast<size_t>(-1))
				continue;
			const ImVec2 from = DataPortPoint(nodeCorner(*fromNode), *fromNode, fromIndex, true);
			const ImVec2 to = DataPortPoint(nodeCorner(*toNode), *toNode, toIndex, false);
			ImVec2 first;
			ImVec2 second;
			controls(from, to, false, first, second);
			const PortType type = SpecFor(*fromNode)->outputs[fromIndex].type;
			DashedCurve(draw, from, first, second, to, PortColour(type), 2.0f);
			// The type's name on a free spot of the wire; none when every spot is under a node or another label.
			const std::string typeName = PortTypeName(type);
			const ImVec2 typeSize = ImGui::CalcTextSize(typeName.c_str());
			for (const float at : { 0.5f, 0.4f, 0.6f, 0.3f, 0.7f, 0.2f, 0.8f })
			{
				const ImVec2 middle = ImBezierCubicCalc(from, first, second, to, at);
				const ImVec4 rect(middle.x - typeSize.x * 0.5f - 3.0f, middle.y - typeSize.y * 0.5f - 2.0f, middle.x + typeSize.x * 0.5f + 3.0f, middle.y + typeSize.y * 0.5f + 2.0f);
				if (!ChipRoom(rect))
					continue;
				chipRects.push_back(rect);
				labels.push_back({ middle, typeName, PortColour(type), true });
				break;
			}
		}

		// What is under the mouse: an output pin, an input pin, a data port or a node (the topmost one).
		NodeId hoveredNode = 0;
		NodeId hoveredDataNode = 0;
		std::string hoveredDataPort;
		bool hoveredDataIsOutput = false;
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
			if (const NodeSpec* spec = SpecFor(*node))
			{
				for (size_t index = 0; index < spec->inputs.size(); ++index)
					if (Near(mouse, DataPortPoint(at, *node, index, false), kPinRadius + 3.0f))
					{
						hoveredDataNode = node->id;
						hoveredDataPort = spec->inputs[index].name;
						hoveredDataIsOutput = false;
					}
				for (size_t index = 0; index < spec->outputs.size(); ++index)
					if (Near(mouse, DataPortPoint(at, *node, index, true), kPinRadius + 3.0f))
					{
						hoveredDataNode = node->id;
						hoveredDataPort = spec->outputs[index].name;
						hoveredDataIsOutput = true;
					}
			}
			if (mouse.x >= at.x && mouse.x <= at.x + kNodeWidth && mouse.y >= at.y && mouse.y <= at.y + NodeHeight(*node))
				hoveredNode = node->id;
		}

		NodeId hoveredBreakpoint = 0;
		for (const auto& node : flow->Nodes())
			if (Near(mouse, BreakpointPoint(nodeCorner(*node)), 7.0f))
				hoveredBreakpoint = node->id;
		// Pins and nodes come before links: a link under a card is not what a click on the card means.
		if (hoveredNode != 0 || hoveredInput != 0 || hoveredOutput != 0 || hoveredDataNode != 0)
			linkHovered = false;
		const bool spaceHeld = (hovered && !io.WantTextInput && ImGui::IsKeyDown(ImGuiKey_Space));
		if (hovered && ImGui::IsMouseClicked(ImGuiMouseButton_Left) && (io.KeyCtrl || spaceHeld))
			panning = true;   // Ctrl+drag or Space+drag moves the view, wherever it starts
		else if (hovered && ImGui::IsMouseClicked(ImGuiMouseButton_Left) && hoveredBreakpoint != 0)
		{
			ToggleBreakpoint(hoveredBreakpoint);
			SelectNode(hoveredBreakpoint);
		}
		else if (hovered && ImGui::IsMouseClicked(ImGuiMouseButton_Left))
		{
			const std::vector<LinkRef> fromOutput = hoveredOutput != 0 ? LinksFrom(*flow, hoveredOutput, hoveredOutputPin) : std::vector<LinkRef>();
			const std::vector<LinkRef> intoInput = hoveredInput != 0 ? LinksInto(*flow, hoveredInput, hoveredInputPin) : std::vector<LinkRef>();
			dragStartMouse = mouse;
			if (hoveredDataNode != 0)
			{
				// A drag from a data port: onto a port of the other side it makes a wire, onto empty canvas it asks for a node.
				dataDrag = true;
				dataDragNode = hoveredDataNode;
				dataDragPort = hoveredDataPort;
				dataDragOutput = hoveredDataIsOutput;
			}
			else if (hoveredOutput != 0 && io.KeyShift && !fromOutput.empty())
			{
				// Shift+drag from a linked output: its (last) link's start moves to the output it is dropped on.
				moving = fromOutput.back();
				movingLink = movingSource = true;
			}
			else if (hoveredOutput != 0)
			{
				linkFrom = hoveredOutput;   // a new link from this output
				linkPin = hoveredOutputPin;
			}
			else if (hoveredInput != 0 && !intoInput.empty())
			{
				// A drag from a linked input picks the link's end up: dropped on another input it moves, elsewhere it goes.
				moving = intoInput.back();
				movingLink = true;
				movingSource = false;
			}
			else if (hoveredNode != 0)
			{
				if (io.KeyShift)
				{
					// Shift+click adds a node to the selection, or takes it out.
					if (selection.count(hoveredNode) != 0)
						selection.erase(hoveredNode);
					else
						selection.insert(hoveredNode);
					selected = selection.count(hoveredNode) != 0 ? hoveredNode : (selection.empty() ? 0 : *selection.begin());
					linkSelected = false;
				}
				else if (selection.count(hoveredNode) == 0)
					SelectNode(hoveredNode);
				else
					selected = hoveredNode;   // a drag of one of several selected nodes moves them all
				dragging = hoveredNode;
			}
			else if (linkHovered)
			{
				selection.clear();
				selected = 0;
				selectedLink = hoveredLink;
				linkSelected = true;
			}
			else
			{
				selection.clear();
				selected = 0;
				linkSelected = false;
			}
		}
		if (dragging != 0 && ImGui::IsMouseDown(ImGuiMouseButton_Left) && (io.MouseDelta.x != 0.0f || io.MouseDelta.y != 0.0f))
		{
			std::set<NodeId> moved = selection;
			moved.insert(dragging);
			for (const NodeId id : moved)
				if (FlowNode* node = flow->Find(id))
				{
					node->position.x += io.MouseDelta.x / zoom;
					node->position.y += io.MouseDelta.y / zoom;
					editsPending = true;
					laidOut = false;
				}
		}
		if (ImGui::IsMouseReleased(ImGuiMouseButton_Left))
		{
			const bool movedFar = !Near(mouse, dragStartMouse, 12.0f);
			const bool onNothing = hoveredNode == 0 && hoveredInput == 0 && hoveredOutput == 0 && hoveredDataNode == 0;
			if (dataDrag)
			{
				if (hoveredDataNode != 0 && hoveredDataNode != dataDragNode && hoveredDataIsOutput != dataDragOutput)
				{
					const std::string problem = dataDragOutput ? flow->ConnectData(dataDragNode, dataDragPort, hoveredDataNode, hoveredDataPort)
						: flow->ConnectData(hoveredDataNode, hoveredDataPort, dataDragNode, dataDragPort);
					if (!problem.empty())
						RefuseWire(problem);
					else if (const std::string order = OrderBefore(*flow, dataDragOutput ? dataDragNode : hoveredDataNode,
						dataDragOutput ? hoveredDataNode : dataDragNode); !order.empty())
						Note(order);
					editsPending |= problem.empty();
				}
				else if (hovered && onNothing && movedFar)
				{
					// Let go on empty canvas: the quick-add popup, filtered to the nodes that fit this port.
					const FlowNode* fromNode = flow->Find(dataDragNode);
					const NodeSpec* spec = fromNode != nullptr ? SpecFor(*fromNode) : nullptr;
					const DataPortSpec* port = spec == nullptr ? nullptr : (dataDragOutput ? spec->Output(dataDragPort) : spec->Input(dataDragPort));
					if (port != nullptr)
					{
						quickFrom = { dataDragOutput ? 2 : 3, dataDragNode, kPin1, dataDragPort, port->type };
						quickRequest = true;
						quickAtCentre = false;
						quickQuery.clear();
						quickScreen = io.MousePos;
						quickFlowAt = ImVec2(mouse.x - origin.x, mouse.y - origin.y);
					}
				}
			}
			else if (linkFrom != 0 && hovered && onNothing && movedFar)
			{
				// A link let go of on empty canvas: the quick-add popup, filtered to the nodes that take a link.
				quickFrom = { 1, linkFrom, linkPin, std::string(), PortType::Any };
				quickRequest = true;
				quickAtCentre = false;
				quickQuery.clear();
				quickScreen = io.MousePos;
				quickFlowAt = ImVec2(mouse.x - origin.x, mouse.y - origin.y);
			}
			else if (linkFrom != 0 && hoveredInput != 0)
			{
				// Dropped on a Join's or a Merge's taken input, the link takes the next free one.
				const PinId input = FreeInput(*flow, hoveredInput, hoveredInputPin);
				const std::string problem = input == kNoPin ? "every input of " + NodeLabel(hoveredInput) + " has a link; add an input"
					: AddLink(*flow, { linkFrom, linkPin, hoveredInput, input });
				if (!problem.empty())
					Note("Not linked: " + problem);
				editsPending |= problem.empty();
			}
			else if (movingLink)
			{
				LinkRef to = moving;
				const bool dropped = movingSource ? hoveredOutput != 0 : hoveredInput != 0;
				if (movingSource)
				{
					to.source = hoveredOutput;
					to.outputPin = hoveredOutputPin;
				}
				else
				{
					to.target = hoveredInput;
					to.inputPin = hoveredInputPin;
				}
				if (!dropped)
				{
					// Let go of on the empty canvas: the link goes.
					RemoveLink(*flow, moving);
					if (linkSelected && selectedLink == moving)
						linkSelected = false;
					Note("Removed the link " + NodeLabel(moving.source) + " to " + NodeLabel(moving.target));
					editsPending = true;
				}
				else if (!(to == moving))
				{
					const std::string problem = MoveLink(*flow, moving, to);
					if (!problem.empty())
						Note("Not moved: " + problem);
					else
					{
						if (linkSelected && selectedLink == moving)
							selectedLink = to;
						editsPending = true;
					}
				}
			}
			linkFrom = dragging = 0;
			dataDrag = false;
			movingLink = false;
			panning = false;
		}
		if ((panning && ImGui::IsMouseDown(ImGuiMouseButton_Left)) || (ImGui::IsItemActive() && ImGui::IsMouseDragging(ImGuiMouseButton_Middle)))
		{
			pan.x += io.MouseDelta.x / zoom;
			pan.y += io.MouseDelta.y / zoom;
			ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeAll);
		}
		if (spaceHeld && !panning)
			ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);   // Space is held: a drag will move the view
		if (hovered && hoveredNode != 0 && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left))
			if (const FlowNode* node = flow->Find(hoveredNode); node != nullptr && node->Type() == "NodeSubflow" && !node->Text("flow").empty())
			{
				if (dirty || editsPending)
					status = "Save this playbook first; then a double-click opens " + node->Text("flow");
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
			if (menuNode != 0)
			{
				if (selection.count(menuNode) == 0)
					SelectNode(menuNode);
				ImGui::OpenPopup("##nodeMenu");
			}
			else if (linkHovered)
			{
				menuLink = hoveredLink;
				selection.clear();
				selected = 0;
				selectedLink = hoveredLink;
				linkSelected = true;
				ImGui::OpenPopup("##linkMenu");
			}
			else
				ImGui::OpenPopup("##addMenu");
		}
		// Keys, while the canvas is in front and no text field takes them: F9 a breakpoint, Del deletes, Ctrl+Z / Ctrl+Y
		// (or Ctrl+Shift+Z) undo and redo, Esc lets go of a selection.
		const bool keysHere = (ImGui::IsWindowFocused() || hovered) && !io.WantTextInput && !ImGui::IsPopupOpen("", ImGuiPopupFlags_AnyPopupId);
		if (keysHere && selected != 0 && ImGui::IsKeyPressed(ImGuiKey_F9))
			ToggleBreakpoint(selected);
		if (keysHere && (linkSelected || selected != 0 || !selection.empty()) && ImGui::IsKeyPressed(ImGuiKey_Delete, false))
		{
			const std::string problem = DeleteSelection();
			if (!problem.empty())
				Note(problem);
		}
		if (keysHere && io.KeyCtrl && ImGui::IsKeyPressed(ImGuiKey_Z, false))
			Note(io.KeyShift ? RedoEdit() : UndoEdit());
		if (keysHere && io.KeyCtrl && ImGui::IsKeyPressed(ImGuiKey_Y, false))
			Note(RedoEdit());
		if (keysHere && ImGui::IsKeyPressed(ImGuiKey_Escape, false) && linkFrom == 0 && !movingLink)
		{
			selection.clear();
			selected = 0;
			linkSelected = false;
		}
		// Building keys: Tab quick add, F auto layout, G frame, Ctrl+C / Ctrl+V / Ctrl+D copy, paste, duplicate, Ctrl+S save.
		if (keysHere && !io.KeyCtrl && ImGui::IsKeyPressed(ImGuiKey_Tab, false))
		{
			quickFrom = {};
			quickRequest = true;
			quickAtCentre = !hovered;
			quickQuery.clear();
			quickScreen = io.MousePos;
			quickFlowAt = ImVec2(mouse.x - origin.x, mouse.y - origin.y);
		}
		if (keysHere && !io.KeyCtrl && ImGui::IsKeyPressed(ImGuiKey_F, false))
			AutoLayout();
		if (keysHere && !io.KeyCtrl && ImGui::IsKeyPressed(ImGuiKey_G, false))
			Note(FrameSelection(std::string()));
		if (keysHere && io.KeyCtrl && ImGui::IsKeyPressed(ImGuiKey_C, false))
			Note(CopySelection());
		if (keysHere && io.KeyCtrl && ImGui::IsKeyPressed(ImGuiKey_V, false))
			Note(PasteCopied());
		if (keysHere && io.KeyCtrl && ImGui::IsKeyPressed(ImGuiKey_D, false))
			Note(DuplicateSelection());
		if (keysHere && io.KeyCtrl && ImGui::IsKeyPressed(ImGuiKey_S, false) && !testMode)
			Save(FlowOrigin::Personal);
		if (hovered && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left) && hoveredNode == 0 && hoveredInput == 0 && hoveredOutput == 0
			&& hoveredDataNode == 0 && !linkHovered)
		{
			quickFrom = {};
			quickRequest = true;
			quickAtCentre = false;
			quickQuery.clear();
			quickScreen = io.MousePos;
			quickFlowAt = ImVec2(mouse.x - origin.x, mouse.y - origin.y);
		}
		if (quickRequest && quickAtCentre)
		{
			quickScreen = ImVec2(corner.x + size.x * 0.5f - 160.0f, corner.y + size.y * 0.3f);
			quickFlowAt = ImVec2(size.x * 0.5f / zoom - pan.x, size.y * 0.5f / zoom - pan.y);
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
		if (dataDrag)
			if (const FlowNode* fromNode = flow->Find(dataDragNode))
				if (const NodeSpec* spec = SpecFor(*fromNode))
				{
					const std::vector<DataPortSpec>& ports = dataDragOutput ? spec->outputs : spec->inputs;
					for (size_t index = 0; index < ports.size(); ++index)
						if (ports[index].name == dataDragPort)
						{
							const ImVec2 start = DataPortPoint(nodeCorner(*fromNode), *fromNode, index, dataDragOutput);
							ImVec2 first;
							ImVec2 second;
							if (dataDragOutput)
								controls(start, mouse, false, first, second);
							else
								controls(mouse, start, false, first, second);
							DashedCurve(draw, dataDragOutput ? start : mouse, first, second, dataDragOutput ? mouse : start, PortColour(ports[index].type), 2.5f);
						}
				}
		if (movingLink)
		{
			// The carried link: its fixed end on its pin, the other at the mouse.
			ImVec2 fixed;
			const FlowNode* source = flow->Find(moving.source);
			if (movingSource && inputPoint(moving.target, moving.inputPin, fixed))
				curve(mouse, fixed, ToU32(theme.Get(Token::Accent)), 2.5f);
			else if (!movingSource && source != nullptr && outputPoint(*source, moving.outputPin, fixed))
				curve(fixed, mouse, ToU32(theme.Get(Token::Accent)), 2.5f);
		}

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
			const bool isSelected = node->id == selected || selection.count(node->id) != 0;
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
					DrawLoggedText(draw, ImVec2(min.x + 8.0f, top ? min.y + 3.0f : end.y + 3.0f), ToU32(theme.Get(tone)), label.c_str());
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
			const bool forkNode = type == "NodeParallel" || type == "NodeJoin" || type == "NodeMerge";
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
				kind = ICON_FA_LAYER_GROUP "  " + (node->Text("flow").empty() ? std::string("Playbook") : node->Text("flow"));
			else if (type == "NodeValue")
				kind = "Value " ICON_FA_ARROW_RIGHT " " + node->Text("output");
			else if (type == "NodeForEach")
				kind = ICON_FA_ARROWS_ROTATE "  For each" + (node->Text("split").empty() ? std::string() : " · " + node->Text("split"));
			else if (type == "NodeWhile" || type == "NodeRepeat")
				kind = std::string(ICON_FA_ARROWS_ROTATE "  ") + (type == "NodeWhile" ? "While" : "Repeat");
			else if (type == "NodeParallel")
				kind = ICON_FA_CODE_BRANCH "  Parallel · " + std::to_string(node->OutputPins().size()) + " branches";
			else if (type == "NodeJoin")
				kind = ICON_FA_CODE_MERGE "  Join · waits for " + std::to_string(node->InputPins().size());
			else if (type == "NodeMerge")
				kind = ICON_FA_CODE_MERGE "  Merge · " + std::to_string(node->InputPins().size()) + " ways in";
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
						DrawLoggedText(draw, ImVec2(min.x + 4.0f, min.y + 1.0f), ToU32(theme.Get(Token::Surface0)), badge.c_str());
					}
				}
				if (stubbed)
					DrawLoggedText(draw, ImVec2(end.x - 46.0f, end.y - 21.0f), ToU32(theme.Get(Token::Warning)), "stub");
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
				DrawLoggedText(draw, ImVec2(point.x + 10.0f, point.y - 7.0f), ToU32(theme.Get(Token::TextSecondary)), inputs[index].label.c_str());
			}
			for (size_t index = 0; index < outputs.size(); ++index)
			{
				const ImVec2 point = PinPoint(at, index, true);
				draw->AddCircleFilled(point, kPinRadius, ToU32(theme.Get(hoveredOutput == node->id && hoveredOutputPin == outputs[index].id ? Token::Accent : Token::Success)));
				const ImVec2 labelSize = ImGui::CalcTextSize(outputs[index].label.c_str());
				DrawLoggedText(draw, ImVec2(point.x - 10.0f - labelSize.x, point.y - 7.0f), ToU32(theme.Get(Token::TextSecondary)), outputs[index].label.c_str());
			}
			if (const NodeSpec* spec = SpecFor(*node))
			{
				// Typed data ports under the control pins: inputs left, outputs right, a small circle in the type's colour.
				const auto drawPort = [&](const DataPortSpec& port, size_t index, bool output)
				{
					const ImVec2 point = DataPortPoint(at, *node, index, output);
					const bool wired = std::any_of(flow->Wires().begin(), flow->Wires().end(), [&](const DataWire& wire)
						{ return output ? (wire.fromNode == node->id && wire.fromPort == port.name) : (wire.toNode == node->id && wire.toPort == port.name); });
					const bool pointed = hoveredDataNode == node->id && hoveredDataPort == port.name && hoveredDataIsOutput == output;
					const float radius = pointed ? 5.5f : 4.5f;
					draw->AddCircleFilled(point, radius + 1.5f, ToU32(theme.Get(Token::Surface0)));
					if (wired || pointed)
						draw->AddCircleFilled(point, radius, PortColour(port.type));
					else
						draw->AddCircle(point, radius, PortColour(port.type), 0, 2.0f);
					if (pointed)
						draw->AddCircle(point, radius + 2.0f, ToU32(theme.Get(Token::Accent)), 0, 1.5f);
					const ImVec2 labelSize = ImGui::CalcTextSize(port.label.c_str());
					DrawLoggedText(draw, ImVec2(output ? point.x - 10.0f - labelSize.x : point.x + 10.0f, point.y - 7.0f), ToU32(theme.Get(Token::TextMuted)), port.label.c_str());
				};
				for (size_t index = 0; index < spec->inputs.size(); ++index)
					drawPort(spec->inputs[index], index, false);
				for (size_t index = 0; index < spec->outputs.size(); ++index)
					drawPort(spec->outputs[index], index, true);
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

		// Wire types and frame titles as text items at the scaled positions.
		for (const CanvasLabel& label : labels)
		{
			const ImVec2 textSize = ImGui::CalcTextSize(label.text.c_str());
			const ImVec2 at(corner.x + (label.at.x - corner.x) * zoom - (label.centred ? textSize.x * 0.5f : 0.0f),
				corner.y + (label.at.y - corner.y) * zoom - (label.centred ? textSize.y * 0.5f : 0.0f));
			if (at.x < corner.x || at.y < corner.y || at.x + textSize.x > corner.x + size.x || at.y + textSize.y > corner.y + size.y)
				continue;
			ImGui::SetCursorScreenPos(at);
			ImGui::PushStyleColor(ImGuiCol_Text, ImGui::ColorConvertU32ToFloat4(label.colour));
			ImGui::TextUnformatted(label.text.c_str());
			ImGui::PopStyleColor();
		}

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
			ImGui::TextUnformatted(ICON_FA_PLUS "  Add to this playbook");
			ImGui::SameLine();
			ImGui::TextDisabled("a step, or a ready-made playbook as one step");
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
			ImGui::SeparatorText("Ready-made playbooks");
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
				if (MotionSelectable(label.c_str(), false, ImGuiSelectableFlags_None, ImVec2(ImGui::GetContentRegionAvail().x - ChipHeight(theme) - 4.0f, 0.0f)))
					if (FlowNode* added = flow->Add("NodeSubflow", entry.name, { addAt.x, addAt.y }))
					{
						added->Property("flow")->value = entry.name;
						SelectNode(added->id);
						editsPending = true;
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
			TextDisabledWrapped("%s", about.empty() ? "Hover a step or a playbook to see what it does. A ready-made playbook goes in as one step; double-click it to open its steps."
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
				ImGui::TextDisabled("%s", NodeLabel(node->id).c_str());
				for (const NodeLink& link : std::vector<NodeLink>(node->connections))
				{
					const std::string label = std::string(ICON_FA_LINK_SLASH "  Unlink ") + PinLabel(node->id, link.outputPin, true) + " to " + NodeLabel(link.target)
						+ "##unlink" + std::to_string(link.outputPin) + "_" + std::to_string(link.target) + "_" + std::to_string(link.inputPin);
					if (ImGui::MenuItem(label.c_str()))
					{
						flow->Disconnect(node->id, link.outputPin, link.target, link.inputPin);
						editsPending = true;
					}
				}
				for (const LinkRef& link : Links(*flow))
					if (link.target == node->id)
					{
						const std::string label = std::string(ICON_FA_LINK_SLASH "  Unlink from ") + NodeLabel(link.source) + " (" + PinLabel(link.source, link.outputPin, true) + ")"
							+ "##unlinkin" + std::to_string(link.source) + "_" + std::to_string(link.outputPin) + "_" + std::to_string(link.inputPin);
						if (ImGui::MenuItem(label.c_str()))
						{
							RemoveLink(*flow, link);
							editsPending = true;
						}
					}
				if (std::any_of(flow->frames.begin(), flow->frames.end(), [&](const FlowFrame& frame)
					{ return (std::find(frame.nodes.begin(), frame.nodes.end(), node->id) != frame.nodes.end()); }))
					if (ImGui::MenuItem(ICON_FA_BORDER_NONE "  Remove its frame"))
					{
						std::erase_if(flow->frames, [&](const FlowFrame& frame)
							{ return (std::find(frame.nodes.begin(), frame.nodes.end(), node->id) != frame.nodes.end()); });
						editsPending = true;
					}
				if (ImGui::MenuItem(ICON_FA_CIRCLE "  Toggle breakpoint", "F9"))
					ToggleBreakpoint(node->id);
				std::set<NodeId> going = selection;
				going.insert(node->id);
				going.erase(kStartNodeId);
				going.erase(kEndNodeId);
				const std::string removeLabel = going.size() > 1 ? ICON_FA_TRASH "  Remove " + std::to_string(going.size()) + " nodes" : std::string(ICON_FA_TRASH "  Remove node");
				if (ImGui::MenuItem(removeLabel.c_str(), "Del", false, !going.empty()))
				{
					selection = going;
					selected = node->id;
					linkSelected = false;
					const std::string problem = DeleteSelection();
					if (!problem.empty())
						Note(problem);
				}
			}
			ImGui::EndPopup();
		}
		if (ImGui::BeginPopup("##linkMenu"))
		{
			ImGui::TextDisabled("%s", (NodeLabel(menuLink.source) + " (" + PinLabel(menuLink.source, menuLink.outputPin, true) + ") to " + NodeLabel(menuLink.target)
				+ " (" + PinLabel(menuLink.target, menuLink.inputPin, false) + ")").c_str());
			if (ImGui::MenuItem(ICON_FA_TRASH "  Remove link", "Del"))
			{
				selectedLink = menuLink;
				linkSelected = true;
				const std::string problem = DeleteSelection();
				if (!problem.empty())
					Note(problem);
			}
			ImGui::EndPopup();
		}
		DrawQuickAdd(theme);
		DrawShortcuts();
		// A refused wire, in red near the mouse for three seconds.
		if (!refusalText.empty() && ImGui::GetTime() - refusalAt >= 3.0)
			refusalText.clear();
		if (!refusalText.empty())
		{
			ImGui::PushStyleColor(ImGuiCol_Text, ToVec4(theme.Get(Token::Error)));
			ImGui::PushStyleColor(ImGuiCol_Border, ToVec4(theme.Get(Token::Error)));
			ImGui::BeginTooltip();
			ImGui::TextUnformatted(refusalText.c_str());
			ImGui::EndTooltip();
			ImGui::PopStyleColor(2);
		}
		// What an edit said (a refused link and why, a removed one), for a few seconds at the canvas's top.
		if (!canvasNote.empty() && ImGui::GetTime() - canvasNoteAt >= 5.0)
			canvasNote.clear();
		if (!canvasNote.empty())
		{
			const ImVec2 textSize = ImGui::CalcTextSize(canvasNote.c_str());
			const ImVec2 min(corner.x + 10.0f, corner.y + 10.0f);
			ImDrawList* front = ImGui::GetWindowDrawList();
			const bool refused = canvasNote.rfind("Not ", 0) == 0 || canvasNote.rfind("Nothing", 0) == 0 || canvasNote.find("first") != std::string::npos
				|| canvasNote.find("stay") != std::string::npos;
			front->AddRectFilled(min, ImVec2(min.x + textSize.x + 20.0f, min.y + textSize.y + 10.0f), ToU32(theme.Get(Token::Surface2)), 6.0f);
			front->AddRect(min, ImVec2(min.x + textSize.x + 20.0f, min.y + textSize.y + 10.0f), ToU32(theme.Get(refused ? Token::Warning : Token::Border)), 6.0f);
			// As a text item, so the UI scripts and the screen state find it.
			ImGui::SetCursorScreenPos(ImVec2(min.x + 10.0f, min.y + 5.0f));
			ImGui::PushStyleColor(ImGuiCol_Text, ToVec4(theme.Get(refused ? Token::Warning : Token::Text)));
			ImGui::TextUnformatted(canvasNote.c_str());
			ImGui::PopStyleColor();
		}
		DrawScrollBars(theme, corner, size);
		if (!problems.empty())
		{
			// The bar under the canvas and its scroll bar.
			const ImVec2 stripMin(corner.x, corner.y + size.y + bar);
			const ImVec2 stripMax(corner.x + size.x + bar, stripMin.y + stripHeight);
			ImDrawList* front = ImGui::GetWindowDrawList();
			front->AddRectFilled(stripMin, stripMax, ToU32(theme.Get(Token::Surface1)));
			front->AddLine(stripMin, ImVec2(stripMax.x, stripMin.y), ToU32(theme.Get(Token::Border)));
			ImGui::PushID("##problemsBar");
			const float left = stripMin.x + 8.0f;
			const float rowsWidth = stripMax.x - stripMin.x - 16.0f;
			const float top = stripMin.y + 5.0f;
			// The first row: the count, then the first problem (closed) and the switch at the right.
			const std::string countText = std::string(ICON_FA_TRIANGLE_EXCLAMATION "  ") + std::to_string(problems.size()) + (problems.size() == 1 ? " problem" : " problems");
			const std::string moreText = problemsOpen ? std::string("Show less##problemsMore") : (problems.size() > 1 ? "Show all \xC2\xB7 " + std::to_string(problems.size()) + "##problemsMore" : std::string("Show all##problemsMore"));
			const float moreWidth = ImGui::CalcTextSize(moreText.c_str(), nullptr, true).x + ImGui::GetStyle().FramePadding.x * 2.0f + 8.0f;
			ImGui::SetCursorScreenPos(ImVec2(left, top));
			ImGui::AlignTextToFramePadding();
			ImGui::PushStyleColor(ImGuiCol_Text, ToVec4(theme.Get(Token::Warning)));
			ImGui::TextUnformatted(countText.c_str());
			ImGui::PopStyleColor();
			const float countWidth = ImGui::CalcTextSize(countText.c_str()).x;
			const auto problemRowAt = [&](size_t index, float x, float y, float width)
			{
				const std::string shown = Utf8Fit(problems[index], width - ImGui::GetStyle().FramePadding.x * 2.0f, [](const std::string& part) { return (ImGui::CalcTextSize(part.c_str()).x); });
				ImGui::SetCursorScreenPos(ImVec2(x, y));
				ImGui::PushStyleColor(ImGuiCol_Text, ToVec4(theme.Get(Token::TextSecondary)));
				const bool clicked = ImGui::Selectable((shown + "##problem" + std::to_string(index)).c_str(), false, 0, ImVec2(width, problemRow));
				ImGui::PopStyleColor();
				if (ImGui::IsItemHovered())
					ImGui::SetTooltip("%s\nClick to select this step and put it in the middle", problems[index].c_str());
				if (clicked)
				{
					if (const NodeId target = NodeOfProblem(problems[index]); target != 0)
						JumpToNode(target);
					else
						Note("This problem is about the whole playbook, not one step");
				}
			};
			if (!problemsOpen)
			{
				const float firstLeft = left + countWidth + theme.metrics.Scaled(14.0f);
				const float firstWidth = stripMax.x - 8.0f - moreWidth - ImGui::GetStyle().ItemSpacing.x - firstLeft;
				if (firstWidth > theme.metrics.Scaled(80.0f))
					problemRowAt(0, firstLeft, top, firstWidth);
			}
			ImGui::SetCursorScreenPos(ImVec2(stripMax.x - 8.0f - moreWidth, top));
			if (ChipButton(theme, moreText.c_str()))
				problemsOpen = !problemsOpen;
			for (size_t index = 0; index < problemLines; ++index)
				problemRowAt(index, left, top + problemRow * static_cast<float>(index + 1), rowsWidth);
			if (problemsOpen && problems.size() > problemLines)
			{
				ImGui::SetCursorScreenPos(ImVec2(left, top + problemRow * static_cast<float>(problemLines + 1)));
				ImGui::AlignTextToFramePadding();
				ImGui::TextDisabled("+%zu more", problems.size() - problemLines);
			}
			ImGui::PopID();
			ImGui::SetCursorScreenPos(stripMin);
			ImGui::Dummy(ImVec2(stripMax.x - stripMin.x, stripMax.y - stripMin.y));
		}
	}

	// The node types a person may add, grouped by the category of their spec in the registry's order (in test mode only
	// Flow, Logic, Loop, Tests, APACE and Human, with Tests, APACE and Human first), then by title.
	std::vector<const NodeSpec*> GUI_RedSquirrelFlowEditor::AddableSpecs() const
	{
		std::set<std::string> registered;
		for (const NodeTypeEntry& type : session.FlowFiles().Registry().Types())
			if (type.forUser)
				registered.insert(type.type);
		const std::set<std::string> testCategories = { "Flow", "Logic", "Loop", "Tests", "APACE", "Human" };
		std::vector<std::string> categories = BuiltInNodeSpecs().Categories();
		if (testMode)
			std::stable_partition(categories.begin(), categories.end(), [](const std::string& category)
				{ return (category == "Tests" || category == "APACE" || category == "Human"); });
		std::vector<const NodeSpec*> specs;
		for (const std::string& category : categories)
		{
			if (testMode && testCategories.count(category) == 0)
				continue;
			for (const NodeSpec* spec : BuiltInNodeSpecs().All())
				if (spec->category == category && spec->forUser && registered.count(spec->type) != 0)
					specs.push_back(spec);
		}
		return specs;
	}

	namespace
	{
		// The heading of a palette group: what the category does.
		std::string CategoryTitle(const std::string& category)
		{
			static const std::pair<const char*, const char*> kTitles[] = { { "Logic", "Logic · decide by a value" }, { "Loop", "Loop · repeat a step" },
				{ "AI", "AI · a model answers" }, { "Tools", "Tools · a command or a script" }, { "Agent", "Agent · a tool, or a model with tools" },
				{ "PR", "PR · a pull request packet" }, { "Tests", "Test · run, assert, read back" }, { "APACE", "APACE · drive the application" },
				{ "Human", "Human · ask or show a person" } };
			for (const auto& [name, title] : kTitles)
				if (category == name)
					return title;
			return category;
		}

		const char* SpecIcon(const NodeSpec& spec)
		{
			const std::string& type = spec.type;
			const std::string& group = spec.category;
			return type == "NodeAgent" ? ICON_FA_WAND_MAGIC_SPARKLES : type == "NodeTool" ? ICON_FA_TERMINAL
				: type == "NodeApproval" ? ICON_FA_USER_CHECK : type == "NodeBranch" || type == "NodeParallel" ? ICON_FA_CODE_BRANCH
				: type == "NodeJoin" || type == "NodeMerge" ? ICON_FA_CODE_MERGE
				: type == "NodeSubflow" ? ICON_FA_LAYER_GROUP : type == "NodeCommand" ? ICON_FA_TERMINAL
				: group == "Tests" ? ICON_FA_FLASK : group == "APACE" ? ICON_FA_MICROCHIP : group == "Human" ? ICON_FA_USER_CHECK
				: group == "PR" ? ICON_FA_CODE_PULL_REQUEST
				: group == "AI" ? ICON_FA_ROBOT : group == "Loop" ? ICON_FA_ROTATE : group == "Logic" ? ICON_FA_CODE_BRANCH : ICON_FA_PEN;
		}

		bool SpecMatches(const NodeSpec& spec, const std::string& query)
		{
			if (query.empty())
				return true;
			const std::string wanted = LowerText(query);
			return (LowerText(spec.title).find(wanted) != std::string::npos || LowerText(spec.summary).find(wanted) != std::string::npos
				|| LowerText(spec.id).find(wanted) != std::string::npos);
		}

		// The hover card of a node type: title and id, summary, the docs paragraph and its ports with their types.
		void SpecCard(const NodeSpec& spec)
		{
			ImGui::BeginTooltip();
			ImGui::PushTextWrapPos(ImGui::GetFontSize() * 24.0f);
			ImGui::TextUnformatted(spec.title.c_str());
			ImGui::SameLine();
			ImGui::TextDisabled("%s", spec.id.c_str());
			ImGui::TextUnformatted(spec.summary.c_str());
			if (!spec.docs.empty() && spec.docs != spec.summary)
				ImGui::TextDisabled("%s", spec.docs.c_str());
			const auto ports = [](const char* heading, const std::vector<DataPortSpec>& list)
			{
				if (list.empty())
					return;
				ImGui::Separator();
				ImGui::TextDisabled("%s", heading);
				for (const DataPortSpec& port : list)
				{
					ImGui::PushStyleColor(ImGuiCol_Text, ImGui::ColorConvertU32ToFloat4(PortColour(port.type)));
					ImGui::TextUnformatted(ICON_FA_CIRCLE);
					ImGui::PopStyleColor();
					ImGui::SameLine();
					ImGui::Text("%s (%s)%s%s", port.label.c_str(), PortTypeName(port.type), port.tooltip.empty() ? "" : ": ", port.tooltip.c_str());
				}
			};
			ports("Data in", spec.inputs);
			ports("Data out", spec.outputs);
			ImGui::PopTextWrapPos();
			ImGui::EndTooltip();
		}
	}

	// The steps to add, grouped by category (from the node specs); a click adds one at `at` and selects it, hovering one
	// says what it does in `about` and shows its card. A search box filters by title, summary and id. The add menu and the
	// editor's palette panel share it.
	void GUI_RedSquirrelFlowEditor::DrawStepPalette(const RedSquirrelTheme& theme, ImVec2 at, std::string& about, bool groups)
	{
		ImGui::SetNextItemWidth(-1.0f);
		ImGui::InputTextWithHint("##paletteSearch", ICON_FA_MAGNIFYING_GLASS "  Search steps", paletteFilter.data(), paletteFilter.capacity() + 1,
			ImGuiInputTextFlags_CallbackResize, ResizeString, &paletteFilter);
		bool openAll = false;
		bool closeAll = false;
		if (groups)
		{
			openAll = ChipButton(theme, "Open all##paletteOpenAll");
			ImGui::SameLine();
			closeAll = ChipButton(theme, "Close all##paletteCloseAll");
		}
		// The matching steps by group, in the registry's order.
		std::vector<std::pair<std::string, std::vector<const NodeSpec*>>> grouped;
		for (const NodeSpec* spec : AddableSpecs())
		{
			if (!SpecMatches(*spec, paletteFilter))
				continue;
			if (grouped.empty() || grouped.back().first != spec->category)
				grouped.push_back({ spec->category, {} });
			grouped.back().second.push_back(spec);
		}
		for (const auto& [heading, specs] : grouped)
		{
			if (groups)
			{
				// Closed until opened; a search opens the groups that have a match, Open all and Close all do what they say.
				if (!paletteFilter.empty() || openAll)
					ImGui::SetNextItemOpen(true, ImGuiCond_Always);
				else if (closeAll)
					ImGui::SetNextItemOpen(false, ImGuiCond_Always);
				const bool groupOpen = ImGui::TreeNodeEx((heading + "  " + std::to_string(specs.size()) + "##palgroup" + heading).c_str(), ImGuiTreeNodeFlags_SpanAvailWidth);
				if (ImGui::IsItemHovered())
					ImGui::SetTooltip("%s", CategoryTitle(heading).c_str());
				if (!groupOpen)
					continue;
			}
			else
				ImGui::TextDisabled("%s", CategoryTitle(heading).c_str());
			for (const NodeSpec* spec : specs)
			{
				const std::string label = std::string(SpecIcon(*spec)) + "  " + spec->title;
				// Run script is greyed while Allow scripts is off, with the reason on hover.
				const bool scriptsOff = (spec->type == "NodeScript" && !ScriptsAllowed());
				ImGui::BeginDisabled(scriptsOff);
				if (MotionSelectable(label.c_str()))
					AddFromSpec(*spec, at);
				ImGui::EndDisabled();
				if (ImGui::IsItemHovered(scriptsOff ? ImGuiHoveredFlags_AllowWhenDisabled : ImGuiHoveredFlags_None))
				{
					about = scriptsOff ? ScriptsOffReason() : spec->summary;
					if (scriptsOff)
						ImGui::SetTooltip("%s", ScriptsOffReason().c_str());
					else if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayShort))
						SpecCard(*spec);
				}
			}
			if (groups)
				ImGui::TreePop();
		}
	}

	FlowNode* GUI_RedSquirrelFlowEditor::AddFromSpec(const NodeSpec& spec, ImVec2 at)
	{
		FlowNode* added = flow->Add(spec.type, {}, FreeSpot(*flow, at));
		if (added != nullptr)
		{
			SelectNode(added->id);
			editsPending = true;
			laidOut = false;
		}
		return added;
	}

	// Whether a node type suits the pin the quick add came from: a node with an input for a control link, a compatible
	// input for a data output, a compatible output for a data input.
	bool GUI_RedSquirrelFlowEditor::QuickFits(const NodeSpec& spec) const
	{
		switch (quickFrom.kind)
		{
		case 1:
		{
			const std::unique_ptr<FlowNode> sample = session.FlowFiles().Registry().Create(spec.type);
			return (sample != nullptr && !sample->InputPins().empty());
		}
		case 2:
			return std::any_of(spec.inputs.begin(), spec.inputs.end(), [&](const DataPortSpec& port) { return PortsCompatible(quickFrom.type, port.type); });
		case 3:
			return std::any_of(spec.outputs.begin(), spec.outputs.end(), [&](const DataPortSpec& port) { return PortsCompatible(port.type, quickFrom.type); });
		default:
			break;
		}
		return true;
	}

	void GUI_RedSquirrelFlowEditor::OpenQuickAdd(const std::string& query)
	{
		quickFrom = {};
		quickRequest = true;
		quickAtCentre = true;
		quickQuery = query;
	}

	// Adds the chosen type where the popup was asked and links it to the pin it came from.
	void GUI_RedSquirrelFlowEditor::QuickAddChosen(const NodeSpec& spec)
	{
		FlowNode* added = AddFromSpec(spec, quickFlowAt);
		if (added == nullptr)
			return;
		std::string problem;
		if (quickFrom.kind == 1)
		{
			const std::vector<PinInfo> inputs = added->InputPins();
			problem = inputs.empty() ? "the node has no input" : AddLink(*flow, { quickFrom.node, quickFrom.pin, added->id, inputs.front().id });
		}
		else if (quickFrom.kind == 2)
		{
			problem = "no input fits";
			for (const DataPortSpec& port : spec.inputs)
				if (PortsCompatible(quickFrom.type, port.type))
				{
					problem = flow->ConnectData(quickFrom.node, quickFrom.port, added->id, port.name);
					break;
				}
		}
		else if (quickFrom.kind == 3)
		{
			problem = "no output fits";
			for (const DataPortSpec& port : spec.outputs)
				if (PortsCompatible(port.type, quickFrom.type))
				{
					problem = flow->ConnectData(added->id, port.name, quickFrom.node, quickFrom.port);
					break;
				}
		}
		else if (quickFrom.kind == 0)
			problem = AppendBeforeEnd(*flow, added->id);   // a step added on its own joins the main path, so a run reaches it
		if (!problem.empty())
			Note("Not linked: " + problem);
		quickFrom = {};
	}

	// The quick-add popup: a search box and the matching types; arrows move, Enter adds the chosen one, Esc closes.
	void GUI_RedSquirrelFlowEditor::DrawQuickAdd(const RedSquirrelTheme& theme)
	{
		if (quickRequest)
		{
			quickRequest = false;
			quickIndex = 0;
			quickFocus = true;
			ImGui::SetNextWindowPos(quickScreen);
			ImGui::OpenPopup("##quickAdd");
		}
		ImGui::SetNextWindowSize(ImVec2(theme.metrics.Scaled(360.0f), 0.0f));
		if (!ImGui::BeginPopup("##quickAdd"))
			return;
		ImGui::TextDisabled(ICON_FA_PLUS "  Quick add");
		if (quickFocus)
		{
			ImGui::SetKeyboardFocusHere();
			quickFocus = false;
		}
		ImGui::SetNextItemWidth(-1.0f);
		const bool entered = ImGui::InputTextWithHint("##quickSearch", "Type a step name", quickQuery.data(), quickQuery.capacity() + 1,
			ImGuiInputTextFlags_CallbackResize | ImGuiInputTextFlags_EnterReturnsTrue, ResizeString, &quickQuery);
		std::vector<const NodeSpec*> matches;
		for (const NodeSpec* spec : AddableSpecs())
			if (SpecMatches(*spec, quickQuery) && QuickFits(*spec))
				matches.push_back(spec);
		// Titles that start with the text first, then titles that hold it, then the rest.
		const std::string wanted = LowerText(quickQuery);
		std::stable_sort(matches.begin(), matches.end(), [&wanted](const NodeSpec* left, const NodeSpec* right)
			{
				const auto rank = [&wanted](const NodeSpec* spec)
				{
					const std::string title = LowerText(spec->title);
					return (wanted.empty() ? 0 : title.rfind(wanted, 0) == 0 ? 0 : title.find(wanted) != std::string::npos ? 1 : 2);
				};
				return (rank(left) < rank(right));
			});
		bool moved = false;
		if (ImGui::IsKeyPressed(ImGuiKey_DownArrow))
		{
			++quickIndex;
			moved = true;
		}
		if (ImGui::IsKeyPressed(ImGuiKey_UpArrow))
		{
			--quickIndex;
			moved = true;
		}
		quickIndex = matches.empty() ? 0 : std::clamp(quickIndex, 0, static_cast<int>(matches.size()) - 1);
		const NodeSpec* chosen = nullptr;
		if (entered || ImGui::IsKeyPressed(ImGuiKey_Enter) || ImGui::IsKeyPressed(ImGuiKey_KeypadEnter))
			chosen = matches.empty() ? nullptr : matches[static_cast<size_t>(quickIndex)];
		if (matches.empty())
			ImGui::TextDisabled("Nothing matches");
		if (ImGui::BeginChild("##quickRows", ImVec2(0.0f, theme.metrics.Scaled(260.0f))))
			for (size_t index = 0; index < matches.size(); ++index)
			{
				const NodeSpec& spec = *matches[index];
				const bool current = static_cast<int>(index) == quickIndex;
				if (MotionSelectable((std::string(SpecIcon(spec)) + "  " + spec.title + "##quick" + spec.type).c_str(), current))
					chosen = &spec;
				if (current && moved)
					ImGui::SetScrollHereY();
				ImGui::SameLine();
				ImGui::TextDisabled("%s", spec.category.c_str());
			}
		ImGui::EndChild();
		if (!matches.empty() && quickIndex < static_cast<int>(matches.size()))
			TextDisabledWrapped("%s", matches[static_cast<size_t>(quickIndex)]->summary.c_str());
		if (chosen != nullptr)
		{
			if (chosen->type == "NodeScript" && !ScriptsAllowed())
				Note(ScriptsOffReason());   // greyed in the palette: not added while Allow scripts is off
			else
				QuickAddChosen(*chosen);
			ImGui::CloseCurrentPopup();
		}
		ImGui::EndPopup();
	}

	// The shortcuts card (F1, the ? button, flows.shortcuts).
	void GUI_RedSquirrelFlowEditor::DrawShortcuts()
	{
		if (shortcutsRequest)
		{
			shortcutsRequest = false;
			const ImGuiViewport* viewport = ImGui::GetMainViewport();
			ImGui::SetNextWindowPos(ImVec2(viewport->GetCenter().x, viewport->GetCenter().y), ImGuiCond_Always, ImVec2(0.5f, 0.5f));
			ImGui::OpenPopup("##shortcutsCard");
		}
		if (!ImGui::BeginPopup("##shortcutsCard"))
			return;
		ImGui::TextUnformatted(ICON_FA_KEYBOARD "  Shortcuts");
		ImGui::Separator();
		static const std::pair<const char*, const char*> kRows[] = {
			{ "Quick add", "Tab, or double-click on empty canvas" }, { "Link to a new node", "Drag from a pin into empty canvas" },
			{ "Delete", "Del" }, { "Undo, redo", "Ctrl+Z, Ctrl+Y" }, { "Copy, paste", "Ctrl+C, Ctrl+V" }, { "Duplicate", "Ctrl+D" },
			{ "Auto layout", "F" }, { "Frame the selection", "G" }, { "Breakpoint", "F9" }, { "Save", "Ctrl+S" }, { "This card", "F1" } };
		if (ImGui::BeginTable("##shortcutRows", 2))
		{
			for (const auto& [action, keys] : kRows)
			{
				ImGui::TableNextRow();
				ImGui::TableNextColumn();
				ImGui::TextUnformatted(action);
				ImGui::TableNextColumn();
				ImGui::TextDisabled("%s", keys);
			}
			ImGui::EndTable();
		}
		ImGui::EndPopup();
	}

	void GUI_RedSquirrelFlowEditor::RefuseWire(const std::string& reason)
	{
		refusalText = "Not wired: " + reason;
		refusalAt = ImGui::GetTime();
		Note(refusalText);
	}

	void GUI_RedSquirrelFlowEditor::AutoLayout()
	{
		if (!flow)
			return;
		TidySideways(*flow);
		centerView = true;
		centerFrames = 0;
		editsPending = true;
		laidOut = true;
	}

	std::string GUI_RedSquirrelFlowEditor::WireByName(const std::string& fromNode, const std::string& fromPort, const std::string& toNode, const std::string& toPort)
	{
		if (!flow)
			return "Open a playbook first";
		// A node by the name it carries, its title or its type; the first one in the flow.
		const auto find = [this](const std::string& wanted) -> NodeId
		{
			for (const auto& node : flow->Nodes())
			{
				const NodeSpec* spec = SpecFor(*node);
				if (LowerText(node->name) == LowerText(wanted) || (spec != nullptr && LowerText(spec->title) == LowerText(wanted)) || node->Type() == "Node" + wanted)
					return node->id;
			}
			return 0;
		};
		const auto portName = [this](NodeId id, const std::string& wanted, bool output) -> std::string
		{
			const NodeSpec* spec = flow->SpecOf(id);
			if (spec == nullptr)
				return wanted;
			for (const DataPortSpec& port : output ? spec->outputs : spec->inputs)
				if (LowerText(port.name) == LowerText(wanted) || LowerText(port.label) == LowerText(wanted))
					return port.name;
			if (output && LowerText(wanted) == "output" && !spec->outputs.empty())
				return spec->outputs.front().name;   // "its output" for a node with one
			return wanted;
		};
		const NodeId from = find(fromNode);
		const NodeId to = find(toNode);
		if (from == 0 || to == 0)
		{
			const std::string reason = "No node called " + (from == 0 ? fromNode : toNode);
			RefuseWire(reason);
			return reason;
		}
		const std::string problem = flow->ConnectData(from, portName(from, fromPort, true), to, portName(to, toPort, false));
		if (!problem.empty())
			RefuseWire(problem);
		else
		{
			// A value must exist before the step that reads it: the producer runs first.
			const std::string order = OrderBefore(*flow, from, to);
			if (!order.empty())
				Note(order);
			editsPending = true;
		}
		return problem;
	}

	std::string GUI_RedSquirrelFlowEditor::FrameSelection(const std::string& title)
	{
		if (!flow)
			return "Open a playbook first";
		std::set<NodeId> members = selection;
		if (selected != 0)
			members.insert(selected);
		if (members.empty())
			return "Nothing to frame: select the nodes first";
		for (FlowFrame& frame : flow->frames)
			std::erase_if(frame.nodes, [&](NodeId id) { return (members.count(id) != 0); });
		std::erase_if(flow->frames, [](const FlowFrame& frame) { return frame.nodes.empty(); });
		FlowFrame frame;
		frame.title = title.empty() ? "Frame" : title;
		frame.nodes.assign(members.begin(), members.end());
		flow->frames.push_back(std::move(frame));
		editsPending = true;
		return ("Framed " + std::to_string(members.size()) + (members.size() == 1 ? " node" : " nodes"));
	}

	std::string GUI_RedSquirrelFlowEditor::Reopen()
	{
		if (!flow || openName.empty())
			return "Save the playbook first";
		Open(openName);
		page = View::Editor;
		return (flow ? std::string() : "The playbook could not be read");
	}

	std::string GUI_RedSquirrelFlowEditor::CopySelection()
	{
		copied.clear();
		for (const NodeId id : selection)
			if (id != kStartNodeId && id != kEndNodeId)
				copied.push_back(id);
		if (copied.empty() && selected > kEndNodeId)
			copied.push_back(selected);
		return (copied.empty() ? "Nothing to copy" : "Copied " + std::to_string(copied.size()) + (copied.size() == 1 ? " node" : " nodes"));
	}

	std::string GUI_RedSquirrelFlowEditor::DuplicateSelection()
	{
		const std::string said = CopySelection();
		return (copied.empty() ? said : PasteCopied());
	}

	// Copies of the copied nodes, a little down and right, with the links and wires between them; a wire to or from a node
	// that was not copied is not copied, and the setting it held is cleared.
	std::string GUI_RedSquirrelFlowEditor::PasteCopied()
	{
		if (!flow || copied.empty())
			return "Nothing copied";
		std::map<NodeId, NodeId> made;
		for (const NodeId id : copied)
		{
			const FlowNode* source = flow->Find(id);
			if (source == nullptr)
				continue;
			FlowNode* added = flow->Add(source->Type(), source->name, { source->position.x + 40.0f, source->position.y + 40.0f });
			if (added == nullptr)
				continue;
			added->maxVisits = source->maxVisits;
			for (const NodeProperty& property : source->properties)
				if (NodeProperty* target = added->Property(property.key))
					target->value = property.value;
			made[id] = added->id;
		}
		if (made.empty())
			return "Nothing copied";
		// The settings a wire controls are not the copy's: the wires between copies are made again below.
		for (const DataWire& wire : flow->Wires())
		{
			const auto reset = [&](NodeId original, const std::string& portName, bool output)
			{
				const auto copy = made.find(original);
				const NodeSpec* spec = flow->SpecOf(original);
				if (copy == made.end() || spec == nullptr)
					return;
				const DataPortSpec* port = output ? spec->Output(portName) : spec->Input(portName);
				if (port != nullptr && !port->settingKey.empty())
					if (NodeProperty* property = flow->Find(copy->second)->Property(port->settingKey))
						property->value.clear();
			};
			reset(wire.fromNode, wire.fromPort, true);
			reset(wire.toNode, wire.toPort, false);
		}
		for (const auto& [original, copy] : made)
		{
			const FlowNode* source = flow->Find(original);
			for (const NodeLink& link : std::vector<NodeLink>(source->connections))
				if (made.count(link.target) != 0)
					AddLink(*flow, { copy, link.outputPin, made[link.target], link.inputPin });
		}
		for (const DataWire& wire : std::vector<DataWire>(flow->Wires()))
			if (made.count(wire.fromNode) != 0 && made.count(wire.toNode) != 0)
				flow->ConnectData(made[wire.fromNode], wire.fromPort, made[wire.toNode], wire.toPort);
		selection.clear();
		for (const auto& [original, copy] : made)
			selection.insert(copy);
		selected = *selection.begin();
		linkSelected = false;
		editsPending = true;
		laidOut = false;
		return ("Pasted " + std::to_string(made.size()) + (made.size() == 1 ? " node" : " nodes"));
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

	void GUI_RedSquirrelFlowEditor::ZoomBy(float factor)
	{
		if (canvasSize.x <= 0.0f)
			return;
		const ImVec2 middle(canvasSize.x * 0.5f / zoom - pan.x, canvasSize.y * 0.5f / zoom - pan.y);
		zoom = std::clamp(zoom * factor, kZoomLeast, kZoomMost);
		pan = ImVec2(canvasSize.x * 0.5f / zoom - middle.x, canvasSize.y * 0.5f / zoom - middle.y);
	}

	NodeId GUI_RedSquirrelFlowEditor::NodeOfProblem(const std::string& problem) const
	{
		if (!flow)
			return 0;
		NodeId best = 0;
		std::size_t bestScore = 0;
		for (const auto& node : flow->Nodes())
		{
			if (node->name.empty())
				continue;
			const std::string quoted = "\"" + node->name + "\"";
			const bool mentions = problem.find(quoted) != std::string::npos || problem.rfind(node->name + ": ", 0) == 0 || problem.rfind(node->name + " -> ", 0) == 0;
			if (!mentions)
				continue;
			// Two steps with one name: the problem says which by its #id; the longest name wins otherwise (a pin's label can be a name too).
			const bool numbered = problem.find(quoted + " (#" + std::to_string(node->id) + ")") != std::string::npos;
			const std::size_t score = node->name.size() + (numbered ? 1000 : 0);
			if (best == 0 || score > bestScore)
			{
				best = node->id;
				bestScore = score;
			}
		}
		return best;
	}

	void GUI_RedSquirrelFlowEditor::JumpToNode(NodeId target)
	{
		const FlowNode* node = flow ? flow->Find(target) : nullptr;
		if (node == nullptr)
			return;
		SelectNode(target);
		if (canvasSize.x > 0.0f)
			pan = ImVec2(canvasSize.x * 0.5f / zoom - (node->position.x + kNodeWidth * 0.5f), canvasSize.y * 0.5f / zoom - (node->position.y + NodeHeight(*node) * 0.5f));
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
		if (node == nullptr && linkSelected)
		{
			DrawSelectedLink(theme);
			return;
		}
		if (node == nullptr)
		{
			TextColoredWrapped(ToVec4(theme.Get(Token::TextMuted)), "Select a node or a link to change it.");
			ImGui::TextWrapped("Drag a node to move it (Shift+click picks more), drag from a green pin to a blue one to link. Drag a link's end off a "
				"blue pin to move it to another one, or let go of it on the canvas to remove it (Shift+drag from a green pin moves its start). "
				"Click a link to select it; Del removes what is selected, Ctrl+Z and Ctrl+Y undo and redo. Right-click for more. Ctrl+drag or "
				"Space+drag or middle-drag to pan, the wheel to zoom (Shift+wheel scrolls sideways, Alt+wheel up and down), Fit shows it all. Tab or a double-click on empty "
				"canvas adds a step by name; drag between two small data ports to wire a value; F1 lists the shortcuts.");
			return;
		}
		const std::string& type = node->Type();
		const std::string kind = type.rfind("Node", 0) == 0 ? type.substr(4) : type;   // "NodeAgent" reads as "Agent"
		TitleText(theme, kind.c_str());
		ImGui::TextWrapped("%s", node->Description().c_str());
		DrawRounds(theme, node->id);
		if (type == "NodeAgentLoop")
			DrawAgentLoopRun(theme, *node);
		ImGui::Separator();
		ImGui::TextUnformatted("Name");
		ImGui::SetNextItemWidth(-1.0f);
		editsPending |= InputString("##nodeName", node->name);
		ImGui::TextUnformatted("Times one run may pass");
		ImGui::SetNextItemWidth(-1.0f);
		if (ImGui::InputInt("##visits", &node->maxVisits))
		{
			node->maxVisits = std::clamp(node->maxVisits, 1, 50);
			editsPending = true;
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

		const NodeSpec* nodeSpec = flow->SpecOf(node->id);
		for (NodeProperty& property : node->properties)
		{
			ImGui::PushID(property.key.c_str());
			ImGui::Dummy(ImVec2(0.0f, theme.metrics.Space(1)));
			ImGui::TextUnformatted(property.label.empty() ? property.key.c_str() : property.label.c_str());
			if (!property.tooltip.empty() && ImGui::IsItemHovered())
				ImGui::SetTooltip("%s", property.tooltip.c_str());
			// A setting a wire controls: read-only, with where the value comes from.
			if (nodeSpec != nullptr)
			{
				const DataWire* controlling = nullptr;
				for (const DataWire& wire : flow->Wires())
				{
					const DataPortSpec* port = wire.toNode == node->id ? nodeSpec->Input(wire.toPort) : nullptr;
					if (port != nullptr && (port->settingKey.empty() ? port->name : port->settingKey) == property.key)
						controlling = &wire;
				}
				if (controlling != nullptr)
				{
					const NodeSpec* fromSpec = flow->SpecOf(controlling->fromNode);
					const DataPortSpec* fromPort = fromSpec != nullptr ? fromSpec->Output(controlling->fromPort) : nullptr;
					TextColoredWrapped(ToVec4(theme.Get(Token::TextMuted)), ICON_FA_LINK "  from %s.%s", NodeLabel(controlling->fromNode).c_str(),
						fromPort != nullptr ? fromPort->label.c_str() : controlling->fromPort.c_str());
					ImGui::PopID();
					continue;
				}
			}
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
						if (MotionSelectable(label, property.value == value))
						{
							property.value = value;
							editsPending = true;
						}
					ImGui::Separator();
					for (const std::string& name : models)
						if (MotionSelectable(name.c_str(), name == property.value))
						{
							property.value = name;
							editsPending = true;
						}
					ImGui::EndCombo();
				}
				ImGui::PopID();
				continue;
			}
			if (property.key == "flow" && type == "NodeSubflow")
			{
				// The flow it runs, from the library by section; Open shows its steps.
				if (ImGui::BeginCombo("##value", property.value.empty() ? "Choose a playbook" : property.value.c_str(), ImGuiComboFlags_HeightLarge))
				{
					std::string section;
					for (const FlowEntry& entry : session.Flows())
					{
						if (entry.name == flow->name)
							continue;
						if (entry.section != section)
							ImGui::SeparatorText((section = entry.section).c_str());
						if (MotionSelectable(entry.name.c_str(), entry.name == property.value))
						{
							property.value = entry.name;
							if (node->name.empty() || node->name == "Subflow")
								node->name = entry.name;
							editsPending = true;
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
					ImGui::SetTooltip("Save this playbook first");
				ImGui::PopID();
				continue;
			}
			if (property.key == "tool" && !tools.empty())
			{
				if (ImGui::BeginCombo("##value", property.value.c_str(), ImGuiComboFlags_HeightLarge))
				{
					for (const auto& [name, note] : tools)
						if (MotionSelectable((name + (note.empty() ? "" : "  (" + note + ")")).c_str(), name == property.value))
						{
							property.value = name;
							editsPending = true;
						}
					ImGui::EndCombo();
				}
				ImGui::PopID();
				continue;
			}
			if (property.key == "tools" && !tools.empty())
			{
				if (ImGui::BeginChild("##tools", ImVec2(-1.0f, ImGui::GetFrameHeightWithSpacing() * 6.5f), ImGuiChildFlags_Borders))
					editsPending |= TickList(property.value, tools, theme);
				ImGui::EndChild();
				ImGui::PopID();
				continue;
			}
			if (property.key == "inputs")
			{
				editsPending |= TickList(property.value, valueRows, theme);
				ImGui::PopID();
				continue;
			}
			if (property.key == "output" || property.key == "value" || property.key == "noteTo" || property.key == "key")
			{
				editsPending |= ValueName("##value", property.value, values);
				ImGui::PopID();
				continue;
			}
			switch (property.kind)
			{
			case PropertyKind::Text:
				editsPending |= InputString("##value", property.value);
				break;
			case PropertyKind::MultilineText:
			case PropertyKind::List:   // one item per line
				editsPending |= InputString("##value", property.value, true, property.kind == PropertyKind::List ? 70.0f : 120.0f);
				break;
			case PropertyKind::Number:
			{
				int number = std::atoi(property.value.c_str());
				if (ImGui::InputInt("##value", &number))
				{
					property.value = std::to_string(number);
					editsPending = true;
				}
				break;
			}
			case PropertyKind::Toggle:
			{
				bool on = property.value == "true";
				if (ImGui::Checkbox("##value", &on))
				{
					property.value = on ? "true" : "false";
					editsPending = true;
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
						editsPending = true;
					}
				}
				else if (ImGui::BeginCombo("##value", property.value.c_str()))
				{
					for (const std::string& choice : property.choices)
						if (MotionSelectable(choice.c_str(), choice == property.value))
						{
							property.value = choice;
							editsPending = true;
						}
					ImGui::EndCombo();
				}
				break;
			}
			ImGui::PopID();
		}
		for (const std::string& problem : node->Problems())
			TextColoredWrapped(ToVec4(theme.Get(Token::Warning)), ICON_FA_TRIANGLE_EXCLAMATION "  %s", problem.c_str());
		DrawWiresOf(theme, *node);   // before the links: a node with many links pushes the data wires below the fold, where their text is not drawn
		DrawLinksOf(theme, *node);
	}

	// The data wires of the selected node, by its ports: where each input gets its value from, where each output goes, an
	// unlink button for each.
	void GUI_RedSquirrelFlowEditor::DrawWiresOf(const RedSquirrelTheme& theme, FlowNode& node)
	{
		const NodeSpec* spec = flow->SpecOf(node.id);
		if (spec == nullptr || (spec->inputs.empty() && spec->outputs.empty()))
			return;
		ImGui::Dummy(ImVec2(0.0f, theme.metrics.Space(1)));
		ImGui::SeparatorText("Wires");
		bool any = false;
		std::optional<DataWire> unlink;
		int row = 0;
		for (const DataWire& wire : flow->Wires())
		{
			const bool into = wire.toNode == node.id;
			if (!into && wire.fromNode != node.id)
				continue;
			any = true;
			const NodeId otherNode = into ? wire.fromNode : wire.toNode;
			const std::string& otherPort = into ? wire.fromPort : wire.toPort;
			const std::string& ownPort = into ? wire.toPort : wire.fromPort;
			const DataPortSpec* own = into ? spec->Input(ownPort) : spec->Output(ownPort);
			const NodeSpec* otherSpec = flow->SpecOf(otherNode);
			const DataPortSpec* other = otherSpec == nullptr ? nullptr : (into ? otherSpec->Output(otherPort) : otherSpec->Input(otherPort));
			// The type the wire carries is its source output's, the same one the wire's label on the canvas shows.
			const DataPortSpec* source = into ? other : own;
			const PortType wireType = (source != nullptr ? source->type : PortType::Any);
			ImGui::PushID(row++);
			ImGui::PushStyleColor(ImGuiCol_Text, ImGui::ColorConvertU32ToFloat4(PortColour(wireType)));
			ImGui::TextUnformatted(ICON_FA_CIRCLE);
			ImGui::PopStyleColor();
			ImGui::SameLine();
			ImGui::Text("%s %s %s.%s (%s)", own != nullptr ? own->label.c_str() : ownPort.c_str(), into ? "from" : "to", NodeLabel(otherNode).c_str(),
				other != nullptr ? other->label.c_str() : otherPort.c_str(), PortTypeName(wireType));
			ImGui::SameLine();
			if (ImGui::SmallButton((ICON_FA_LINK_SLASH "##unwire" + std::to_string(otherNode) + "_" + ownPort + (into ? "_in" : "_out")).c_str()))
				unlink = wire;
			if (ImGui::IsItemHovered())
				ImGui::SetTooltip("Remove this wire");
			ImGui::PopID();
		}
		if (!any)
			ImGui::TextDisabled("no data wires; drag from one port to another");
		if (unlink)
		{
			flow->DisconnectData(*unlink);
			editsPending = true;
		}
	}

	namespace
	{
		// One end of a link to pick: a node and one of its pins, from every node of the flow but `skip`. A button that drops
		// the list down, so the UI scripts can click it and each entry (a combo reports neither). `width` 0: the whole row.
		bool PickPin(const char* id, const std::string& preview, const FlowGraph& flow, NodeId skip, bool outputs, NodeId& node, PinId& pin, float width = 0.0f)
		{
			bool picked = false;
			const std::string popup = std::string(id) + "Popup";
			if (width <= 0.0f)
				width = ImGui::GetContentRegionAvail().x;
			ImGui::PushStyleVar(ImGuiStyleVar_ButtonTextAlign, ImVec2(0.0f, 0.5f));
			if (MotionButton((preview + "  " ICON_FA_CHEVRON_DOWN + id).c_str(), ImVec2(width, 0.0f)))
				ImGui::OpenPopup(popup.c_str());
			ImGui::PopStyleVar();
			if (ImGui::BeginPopup(popup.c_str()))
			{
				for (const auto& candidate : flow.Nodes())
				{
					if (candidate->id == skip)
						continue;
					std::vector<PinInfo> pins = outputs ? candidate->OutputPins() : candidate->InputPins();
					if (outputs && HasErrorPin(*candidate))
						pins.push_back({ kErrorPin, "on error" });
					const std::string kind = candidate->Type().rfind("Node", 0) == 0 ? candidate->Type().substr(4) : candidate->Type();
					const std::string name = candidate->name.empty() ? kind : candidate->name;
					for (const PinInfo& option : pins)
					{
						const std::string label = (pins.size() == 1 || option.label.empty() ? name : name + " · " + option.label)
							+ "##pick" + std::to_string(candidate->id) + "_" + std::to_string(option.id);
						if (MotionSelectable(label.c_str(), candidate->id == node && option.id == pin))
						{
							node = candidate->id;
							pin = option.id;
							picked = true;
						}
					}
				}
				ImGui::EndPopup();
			}
			return picked;
		}
	}

	// The links of the selected node, by its pins: where each output goes (pick another step to move the link there),
	// what comes into each input, a way to unlink each and to add a link.
	void GUI_RedSquirrelFlowEditor::DrawLinksOf(const RedSquirrelTheme& theme, FlowNode& node)
	{
		const std::vector<PinInfo> inputs = node.InputPins();
		std::vector<PinInfo> outputs = node.OutputPins();
		if (HasErrorPin(node))
			outputs.push_back({ kErrorPin, "on error" });
		if (inputs.empty() && outputs.empty())
			return;
		ImGui::Dummy(ImVec2(0.0f, theme.metrics.Space(1)));
		ImGui::SeparatorText("Links");
		std::string problem;
		for (const PinInfo& pin : inputs)
		{
			const std::vector<LinkRef> into = LinksInto(*flow, node.id, pin.id);
			ImGui::TextDisabled("%s %s", ICON_FA_ARROW_RIGHT, pin.label.empty() ? "In" : pin.label.c_str());
			if (into.empty())
			{
				ImGui::SameLine();
				ImGui::TextDisabled("nothing comes in");
			}
			for (const LinkRef& link : into)
			{
				ImGui::PushID(static_cast<int>(link.source * 1024u + link.outputPin * 8u + link.inputPin));
				ImGui::Indent(theme.metrics.Space(3));
				ImGui::TextUnformatted(("from " + NodeLabel(link.source) + " (" + PinLabel(link.source, link.outputPin, true) + ")").c_str());
				ImGui::SameLine();
				if (ImGui::SmallButton((ICON_FA_LINK_SLASH "##unlinkIn" + std::to_string(pin.id) + "_" + std::to_string(link.source)).c_str()))
				{
					RemoveLink(*flow, link);
					editsPending = true;
				}
				if (ImGui::IsItemHovered())
					ImGui::SetTooltip("Remove this link");
				ImGui::Unindent(theme.metrics.Space(3));
				ImGui::PopID();
			}
		}
		for (const PinInfo& pin : outputs)
		{
			ImGui::PushID(1000 + pin.id);
			const std::vector<LinkRef> from = LinksFrom(*flow, node.id, pin.id);
			ImGui::TextDisabled("%s %s", pin.label.empty() ? "Out" : pin.label.c_str(), ICON_FA_ARROW_RIGHT);
			int row = 0;
			for (const LinkRef& link : from)
			{
				ImGui::PushID(row);
				ImGui::Indent(theme.metrics.Space(3));
				NodeId target = link.target;
				PinId input = link.inputPin;
				const float unlinkWidth = ImGui::CalcTextSize(ICON_FA_LINK_SLASH).x + ImGui::GetStyle().FramePadding.x * 2.0f + ImGui::GetStyle().ItemSpacing.x;

				const FlowNode* targetNode = flow->Find(target);
				const std::string preview = NodeLabel(target) + (targetNode == nullptr || targetNode->InputPins().size() <= 1 ? std::string()
					: " · " + PinLabel(target, input, false));
				ImGui::BeginGroup();
				const std::string rowId = std::to_string(pin.id) + "_" + std::to_string(row);
				const bool moved = PickPin(("##moveTo" + rowId).c_str(), preview, *flow, node.id, false, target, input, ImGui::GetContentRegionAvail().x - unlinkWidth);
				ImGui::EndGroup();
				if (moved)
				{
					const std::string refused = MoveLink(*flow, link, { link.source, link.outputPin, target, input });
					if (refused.empty())
						editsPending = true;
					else
						problem = "Not moved: " + refused;
				}
				ImGui::SameLine();
				if (ImGui::SmallButton((ICON_FA_LINK_SLASH "##unlinkOut" + rowId).c_str()))
				{
					RemoveLink(*flow, link);
					editsPending = true;
				}
				if (ImGui::IsItemHovered())
					ImGui::SetTooltip("Remove this link");
				ImGui::Unindent(theme.metrics.Space(3));
				ImGui::PopID();
				++row;
			}
			ImGui::Indent(theme.metrics.Space(3));
			NodeId target = 0;
			PinId input = kPin1;
			if (PickPin(("##addLink" + std::to_string(pin.id)).c_str(), from.empty() ? "Link to..." : "Also link to...", *flow, node.id, false, target, input))
			{
				const PinId free = FreeInput(*flow, target, input);
				const std::string refused = free == kNoPin ? "every input of " + NodeLabel(target) + " has a link; add an input"
					: AddLink(*flow, { node.id, pin.id, target, free });
				if (refused.empty())
					editsPending = true;
				else
					problem = "Not linked: " + refused;
			}
			ImGui::Unindent(theme.metrics.Space(3));
			ImGui::PopID();
		}
		if (!problem.empty())
			Note(problem);
		if (!canvasNote.empty() && ImGui::GetTime() - canvasNoteAt < 5.0 && canvasNote.rfind("Not ", 0) == 0)
			TextColoredWrapped(ToVec4(theme.Get(Token::Warning)), ICON_FA_TRIANGLE_EXCLAMATION "  %s", canvasNote.c_str());
	}

	// A link chosen on the canvas: its two ends, each can be moved to another pin, and a way to remove it.
	void GUI_RedSquirrelFlowEditor::DrawSelectedLink(const RedSquirrelTheme& theme)
	{
		const std::vector<LinkRef> all = Links(*flow);
		if (std::find(all.begin(), all.end(), selectedLink) == all.end())
		{
			linkSelected = false;
			return;
		}
		TitleText(theme, "Link");
		std::string problem;
		ImGui::TextDisabled("From");
		NodeId source = selectedLink.source;
		PinId output = selectedLink.outputPin;
		if (PickPin("##linkFrom", NodeLabel(source) + " · " + PinLabel(source, output, true), *flow, selectedLink.target, true, source, output))
		{
			const LinkRef to{ source, output, selectedLink.target, selectedLink.inputPin };
			problem = MoveLink(*flow, selectedLink, to);
			if (problem.empty())
			{
				selectedLink = to;
				editsPending = true;
			}
		}
		ImGui::TextDisabled("To");
		NodeId target = selectedLink.target;
		PinId input = selectedLink.inputPin;
		if (PickPin("##linkTo", NodeLabel(target) + " · " + PinLabel(target, input, false), *flow, selectedLink.source, false, target, input))
		{
			const LinkRef to{ selectedLink.source, selectedLink.outputPin, target, input };
			problem = MoveLink(*flow, selectedLink, to);
			if (problem.empty())
			{
				selectedLink = to;
				editsPending = true;
			}
		}
		if (!problem.empty())
			Note("Not moved: " + problem);
		ImGui::Dummy(ImVec2(0.0f, theme.metrics.Space(1)));
		if (ChipButton(theme, ICON_FA_TRASH "  Remove link"))
			DeleteSelection();
		if (!canvasNote.empty() && ImGui::GetTime() - canvasNoteAt < 5.0 && canvasNote.rfind("Not ", 0) == 0)
			TextColoredWrapped(ToVec4(theme.Get(Token::Warning)), ICON_FA_TRIANGLE_EXCLAMATION "  %s", canvasNote.c_str());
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
					if (MotionSelectable(name.c_str(), name == runInput))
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
				DrawLoggedText(ImGui::GetWindowDrawList(), ImVec2(at.x + ImGui::GetStyle().FramePadding.x, at.y + ImGui::GetStyle().FramePadding.y),
					ToU32(theme.Get(Token::TextMuted)), asks == "file" ? "A file, from the repository's root" : asks == "branch" ? "Branch (empty: this one)"
					: openNeedsModel ? "The question" : "The question, or a branch for the review playbooks");
			}
		}
		ImGui::BeginDisabled(!runnable || dirty);
		if (MotionButton(ICON_FA_PLAY "  Run"))
		{
			const std::string problem = RunNow(false);
			runStatus = problem.empty() ? (chatRun.empty() ? "Running here, with its breakpoints." : "Running; the result is kept in Memory, under Chats.") : problem;
		}
		ImGui::EndDisabled();
		if (!runnable && ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
			ImGui::SetTooltip("%s", RedSquirrelCapabilities::Check(Feature::ModelChains).reason);
		ImGui::PushTextWrapPos(0.0f);
		if (!runnable)
			TextDisabledWrapped("This playbook has a model step. %s.", RedSquirrelCapabilities::Check(Feature::ModelChains).reason);
		else if (dirty)
			TextDisabledWrapped("Save the playbook first.");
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
			return "No playbook is open";
		if (!session.IsOpen())
			return "Open a repository first";
		ResetRun();
		localRun = session.Chat().StartEditorRun(*flow, RunInputText(), dry, breakpoints, testMode);
		if (!localRun)
			return "Could not start this playbook. Try again.";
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
			return "No playbook is open";
		if (!session.IsOpen())
			return "Open a repository first";
		if (RunActive())
			return "A run is going; stop it or let it finish";
		const bool simulate = dry || testMode;
		if (const FeatureState chains = RedSquirrelCapabilities::Check(Feature::ModelChains); !simulate && openNeedsModel && !chains.allowed)
			return (std::string(chains.reason) + ". A dry run works now.");
		if (simulate || !breakpoints.empty() || dirty || openName.empty())
			return StartLocal(simulate, false);
		// A plain run is a conversation like any chat, so its result is kept in Memory > Chats.
		ResetRun();
		const std::string input = RunInputText();
		const std::string conversation = session.Conversations().Create(session.RepositoryId(), openName + ": " + input).id;
		GUI_RedSquirrelSessions::RememberChat(conversation, sessionId);
		if (session.Chat().Send(conversation, openName, input) != SendOutcome::Started)
			return "Could not start this playbook. Try again.";
		chatRun = conversation;
		runNote = "Running; the result is kept in Memory, under Chats.";
		return {};
	}

	std::string GUI_RedSquirrelFlowEditor::StepOnce()
	{
		if (!flow)
			return "No playbook is open";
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
		if (EscalationPending())
			return AnswerEscalation(false);   // the run waits for the person: Stop is the banner's Stop
		if (localRun && RunActive())
		{
			localRun->Run().Cancel();
			return {};
		}
		if (!chatRun.empty() && session.Chat().Cancel(chatRun))
			return {};
		return "There is no run to stop";
	}

	// ---- The Agent loop node -------------------------------------------------------------------------------------

	const FlowNode* GUI_RedSquirrelFlowEditor::FirstAgentLoop() const
	{
		if (!flow)
			return nullptr;
		for (const auto& node : flow->Nodes())
			if (node->Type() == "NodeAgentLoop")
				return node.get();
		return nullptr;
	}

	std::optional<AgentLoopState> GUI_RedSquirrelFlowEditor::AgentLoopOf(NodeId node) const
	{
		const auto found = view.values.find(AgentLoopStateKey(node));
		return (found == view.values.end() ? std::nullopt : AgentLoopState::Decode(found->second));
	}

	bool GUI_RedSquirrelFlowEditor::EscalationPending() const
	{
		if (!flow || CurrentStatus() != RunStatus::Waiting)
			return false;
		return std::any_of(flow->Nodes().begin(), flow->Nodes().end(), [&](const auto& node)
			{
				const std::optional<AgentLoopState> state = node->Type() == "NodeAgentLoop" ? AgentLoopOf(node->id) : std::nullopt;
				return (state && state->status == AgentLoopStatus::WaitingForPerson);
			});
	}

	std::string GUI_RedSquirrelFlowEditor::AnswerEscalation(bool carryOn)
	{
		if (!EscalationPending())
			return "No Agent loop waits for an answer";
		if (localRun)
		{
			localRun->Run().Decide(carryOn);
			return {};
		}
		if (!chatRun.empty() && session.Chat().Decide(chatRun, carryOn))
			return {};
		return "Could not answer the run. Try again.";
	}

	std::vector<std::pair<std::string, std::string>> GUI_RedSquirrelFlowEditor::AgentState() const
	{
		const FlowNode* node = FirstAgentLoop();
		if (node == nullptr)
			return {};
		const std::optional<AgentLoopState> state = AgentLoopOf(node->id);
		const std::string model = node->Text("model");
		return { { "agent_status", state ? AgentLoopStatusName(state->status) : "Idle" }, { "agent_model", model },
			{ "agent_network", model == "stub" ? "no" : "yes" }, { "agent_escalated", state && state->Escalated() ? "yes" : "no" } };
	}

	std::string GUI_RedSquirrelFlowEditor::SetNodeSetting(const std::string& node, const std::string& setting, const std::string& value)
	{
		if (!flow)
			return "No playbook is open";
		FlowNode* target = nullptr;
		for (const auto& candidate : flow->Nodes())
		{
			const NodeSpec* spec = SpecFor(*candidate);
			if (target == nullptr && (LowerText(candidate->name) == LowerText(node) || (spec != nullptr && LowerText(spec->title) == LowerText(node))
				|| candidate->Type() == "Node" + node))
				target = candidate.get();
		}
		if (target == nullptr)
			return "No node called " + node;
		const std::string wanted = LowerText(setting);
		NodeProperty* property = nullptr;
		for (NodeProperty& candidate : target->properties)
			if (property == nullptr && LowerText(candidate.key) == wanted)
				property = &candidate;
		for (NodeProperty& candidate : target->properties)
			if (property == nullptr && LowerText(candidate.label) == wanted)
				property = &candidate;
		if (property == nullptr && (wanted == "text" || wanted == "prompt" || wanted == "content"))
			for (NodeProperty& candidate : target->properties)
				if (property == nullptr && candidate.kind == PropertyKind::MultilineText)
					property = &candidate;   // the node's main text, whatever it is called
		if (property == nullptr)
			return node + " has no setting " + setting;
		std::string stored = value;
		if (property->kind == PropertyKind::Toggle)
		{
			const std::string word = LowerText(value);
			stored = (word == "on" || word == "true" || word == "yes" || word == "1") ? "true" : "false";
		}
		else if (property->kind == PropertyKind::Number)
		{
			if (value.empty() || value.find_first_not_of("0123456789") != std::string::npos)
				return setting + " takes a whole number";
		}
		else if (property->kind == PropertyKind::Choice && !property->choices.empty()
			&& std::find(property->choices.begin(), property->choices.end(), value) == property->choices.end())
			return value + " is not a choice of " + setting;
		property->value = stored;
		editsPending = true;
		return {};
	}

	// The inspector of a chosen Agent loop after a run: the plan's steps with their states, the tokens used against the budget,
	// the status, and the Journal one try per line. Only steps that were reached are listed.
	void GUI_RedSquirrelFlowEditor::DrawAgentLoopRun(const RedSquirrelTheme& theme, const FlowNode& node)
	{
		const std::optional<AgentLoopState> state = AgentLoopOf(node.id);
		if (!state)
			return;
		ImGui::Separator();
		ImGui::TextUnformatted("Plan");
		if (!state->steps.empty())
			TextDisabledWrapped("%d steps planned", static_cast<int>(state->steps.size()));
		int lastStep = 0;
		for (const AgentJournalEntry& entry : state->journal)
			lastStep = (std::max)(lastStep, entry.step);
		for (int number = 1; number <= lastStep; ++number)
		{
			const AgentJournalEntry* latest = nullptr;
			for (const AgentJournalEntry& entry : state->journal)
				if (entry.step == number)
					latest = &entry;
			if (latest == nullptr)
				continue;
			const Token tone = latest->state == AgentStepState::Done ? Token::Success : latest->state == AgentStepState::Escalated ? Token::Warning : Token::Info;
			const std::string text = (number <= static_cast<int>(state->steps.size()) ? state->steps[static_cast<std::size_t>(number - 1)] : std::string());
			TextColoredWrapped(ToVec4(theme.Get(tone)), "Step %d  %s  %s", number, AgentStepStateName(latest->state), text.c_str());
		}
		TextDisabledWrapped("%d of %d tokens", state->tokensUsed, state->budgetLimit);
		TextDisabledWrapped("Status: %s", AgentLoopStatusName(state->status));
		if (MotionButton("Journal##agentJournal"))
			ImGui::OpenPopup("##agentJournalPopup");
		ImGui::SetNextWindowSize(ImVec2(theme.metrics.Scaled(460.0f), 0.0f));
		if (ImGui::BeginPopup("##agentJournalPopup"))
		{
			TitleText(theme, "Journal");
			if (state->journal.empty())
				TextDisabledWrapped("Nothing yet.");
			for (const AgentJournalEntry& entry : state->journal)
			{
				ImGui::PushTextWrapPos(0.0f);
				ImGui::Text("Step %d, try %d  %s  %d tokens  %s", entry.step, entry.attempt, AgentStepStateName(entry.state), entry.tokens, entry.note.c_str());
				ImGui::PopTextWrapPos();
			}
			ImGui::EndPopup();
		}
	}

	// Under the run bar while an Agent loop waits: it says why and asks to go on or to stop; nothing runs on until answered.
	void GUI_RedSquirrelFlowEditor::DrawEscalationBanner(const RedSquirrelTheme& theme)
	{
		if (!EscalationPending())
			return;
		std::string why;
		for (const auto& node : flow->Nodes())
			if (const std::optional<AgentLoopState> state = node->Type() == "NodeAgentLoop" ? AgentLoopOf(node->id) : std::nullopt;
				state && state->status == AgentLoopStatus::WaitingForPerson)
				why = node->name + " needs you: " + state->escalation;
		TextColoredWrapped(ToVec4(theme.Get(Token::Warning)), ICON_FA_TRIANGLE_EXCLAMATION "  %s", why.c_str());
		if (MotionButton("Continue##agentContinue"))
			runNote = AnswerEscalation(true);
		if (ImGui::IsItemHovered())
			ImGui::SetTooltip("One more try of this step, with a fresh budget if the tokens ran out");
		ImGui::SameLine();
		if (MotionButton("Stop##agentStop"))
			runNote = AnswerEscalation(false);
		if (ImGui::IsItemHovered())
			ImGui::SetTooltip("End the loop here; the journal keeps what was done");
	}

	std::string GUI_RedSquirrelFlowEditor::ToggleBreakpoint(NodeId node)
	{
		if (!flow)
			return "No playbook is open";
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
		if (MotionButton(ICON_FA_FLASK "  Dry run"))
			runNote = RunNow(true);
		ImGui::EndDisabled();
		if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
			ImGui::SetTooltip("Runs only the logic (Flow, Logic, Loop). Tools, models and APACE steps are stubbed and marked.");
		SameLineIfRoom(ButtonWidth(ICON_FA_FORWARD_STEP "  Step once"));
		ImGui::BeginDisabled(state == "running" || state == "waiting");
		if (MotionButton(ICON_FA_FORWARD_STEP "  Step once"))
			runNote = StepOnce();
		ImGui::EndDisabled();
		// Continue and Stop are there only when they can be used, so the run bar never offers what the banner asks for twice.
		if (state == "paused")
		{
			ImGui::SameLine();
			if (MotionButton(ICON_FA_PLAY "  Continue"))
				runNote = ContinueRun();
		}
		if (active)
		{
			ImGui::SameLine();
			if (MotionButton(ICON_FA_STOP "  Stop"))
				runNote = StopRun();
		}
		SameLineIfRoom(ButtonWidth(ICON_FA_CIRCLE "  Breakpoint"));
		ImGui::BeginDisabled(selected == 0);
		if (MotionButton(ICON_FA_CIRCLE "  Breakpoint"))
			runNote = ToggleBreakpoint();
		ImGui::EndDisabled();
		if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
			ImGui::SetTooltip("Pause before the selected node (F9, or click the corner of a node)");
		if (!testMode)
		{
			SameLineIfRoom(ImGui::GetFrameHeight() + ImGui::GetStyle().ItemInnerSpacing.x + ImGui::CalcTextSize("Dry only").x);
			ImGui::Checkbox("Dry only##stepDry", &dryOnly);
			if (ImGui::IsItemHovered())
				ImGui::SetTooltip("Step once starts a dry run");
		}
		if (state == "waiting" && localRun && !EscalationPending())
		{
			ImGui::SameLine();
			if (MotionButton(ICON_FA_CHECK "  Approve"))
				localRun->Run().Decide(true);
			ImGui::SameLine();
			if (MotionButton(ICON_FA_XMARK "  Reject"))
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
		DrawEscalationBanner(theme);
	}

	std::string GUI_RedSquirrelFlowEditor::OpenPreset(const std::string& id, int runKind)
	{
		FlowPresetLibrary* presets = library.LibraryNow();
		const std::optional<PresetEntry> entry = presets != nullptr ? presets->Find(id) : std::nullopt;
		if (!entry)
			return ("No playbook " + id);
		if (GUI_RedSquirrelFlowLibrary::IsFuture(*entry))
			return ("This playbook is for later: it needs " + GUI_RedSquirrelFlowLibrary::NeedsOf(*entry));
		if (!entry->unavailable.empty())
			return entry->unavailable;
		if (RunActive())
			return "A run is going; stop it or let it finish";
		std::vector<std::string> warnings;
		std::unique_ptr<FlowGraph> graph = presets->Load(id, &warnings);
		if (!graph)
			return ("Could not read the playbook " + id + ". Pick another one.");
		// A fresh copy, not saved under a name: runs are local (with the run view), Save keeps it as yours.
		LoadGraph(std::move(graph), std::string());
		presetId = id;
		runKey = "preset:" + id;
		library.Mark(runKey);
		presetNeedsModel = entry->needsModel;
		openNeedsModel = entry->needsModel;
		status = warnings.empty() ? "Playbook " + entry->name + ": Save keeps a copy as yours." : warnings.front();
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
		ForgetOpenFlow();
		flow = std::move(graph);
		openName = name;
		dirty = false;
		status.clear();
		ResetEdits();
		if (!flow)
			return;
		TidySideways(*flow);
		centerView = true;
		centerFrames = 0;
		ResetEdits();
	}

	void GUI_RedSquirrelFlowEditor::DrawEmbedded(const RedSquirrelTheme& theme, ImVec2 size)
	{
		(void)size;
		if (!flow)
		{
			TextDisabledWrapped("No test playbook is open.");
			return;
		}
		PollRun();
		if (MotionButton(ICON_FA_PLUS "  Add step"))
			openAddMenu = true;
		SameLineIfRoom(ButtonWidth(ICON_FA_WAND_MAGIC_SPARKLES "  Tidy"));
		if (MotionButton(ICON_FA_WAND_MAGIC_SPARKLES "  Tidy"))
		{
			TidySideways(*flow);
			centerView = true;
			editsPending = true;
		}
		SameLineIfRoom(ButtonWidth(ICON_FA_ROTATE_LEFT "  Undo"));
		DrawEditButtons();
		ImGui::SameLine();
		TextColoredWrapped(ToVec4(theme.Get(dirty ? Token::Warning : Token::TextMuted)), "%s", dirty ? "edited, saving as a draft playbook" : status.c_str());
		DrawRunBar(theme);
		// One line under the canvas stays free for the test's last run.
		// The canvas takes the room that is left, but never less than a readable box: when the tool rows above wrap to
		// several lines in a narrow card, the canvas keeps its height and the card scrolls instead.
		const float canvasRoom = ImGui::GetContentRegionAvail().y - ImGui::GetTextLineHeightWithSpacing();
		// What the panel has to be high for the rows above and the smallest canvas (the caller adds its line under it).
		embeddedMinHeight = ImGui::GetCursorPosY() + theme.metrics.Scaled(140.0f) + ImGui::GetStyle().ItemSpacing.y;
		ImGui::BeginChild("##testCanvas", ImVec2(0.0f, (std::max)(canvasRoom, theme.metrics.Scaled(140.0f))), ImGuiChildFlags_Borders, ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse | ImGuiWindowFlags_NoMove);
		DrawCanvas(theme);
		ImGui::EndChild();
		CommitEdits();
	}

	void GUI_RedSquirrelFlowEditor::DrawEditButtons()
	{
		ImGui::BeginDisabled(!undo.CanUndo() && !editsPending);
		if (MotionButton(ICON_FA_ROTATE_LEFT "  Undo"))
			Note(UndoEdit());
		ImGui::EndDisabled();
		if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
			ImGui::SetTooltip("Undo the last edit (Ctrl+Z)");
		SameLineIfRoom(ButtonWidth(ICON_FA_ROTATE_RIGHT "  Redo"));
		ImGui::BeginDisabled(!undo.CanRedo());
		if (MotionButton(ICON_FA_ROTATE_RIGHT "  Redo"))
			Note(RedoEdit());
		ImGui::EndDisabled();
		if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
			ImGui::SetTooltip("Redo (Ctrl+Y)");
		SameLineIfRoom(ButtonWidth(ICON_FA_TRASH "  Delete"));
		const bool nodesToGo = std::any_of(selection.begin(), selection.end(), [](NodeId id) { return (id != kStartNodeId && id != kEndNodeId); })
			|| (selected != 0 && selected != kStartNodeId && selected != kEndNodeId);
		ImGui::BeginDisabled(!linkSelected && !nodesToGo);
		if (MotionButton(ICON_FA_TRASH "  Delete"))
		{
			const std::string problem = DeleteSelection();
			if (!problem.empty())
				Note(problem);
		}
		ImGui::EndDisabled();
		if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
			ImGui::SetTooltip("Delete the selected link, or the selected nodes and their links (Del)");
	}
}

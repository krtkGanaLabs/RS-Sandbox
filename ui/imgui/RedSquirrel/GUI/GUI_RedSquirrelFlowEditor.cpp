#include "GUI_RedSquirrelFlowEditor.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>

#include "GUI_RedSquirrelWidgets.h"
#include "IconsFontAwesome7.h"
#include "GUI_RedSquirrelThemeRuntime.h"

namespace redsquirrel
{
	namespace
	{
		constexpr float kNodeWidth = 190.0f;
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
			return (kHeaderHeight + static_cast<float>(rows) * kPinRow + 6.0f);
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

		std::string OriginName(FlowOrigin origin)
		{
			return origin == FlowOrigin::Team ? "team" : origin == FlowOrigin::Personal ? "yours" : "built-in";
		}
	}

	void GUI_RedSquirrelFlowEditor::Open(const std::string& name)
	{
		std::vector<std::string> warnings;
		flow = session.FlowFiles().Load(name, &warnings);
		openName = flow ? name : std::string();
		dirty = false;
		selected = dragging = linkFrom = 0;
		status = warnings.empty() ? std::string() : warnings.front();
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
		// Each time it opens: centred and large, never a small window over the side bar (a docked one stays docked).
		const ImGuiViewport* viewport = ImGui::GetMainViewport();
		ImGui::SetNextWindowPos(ImVec2(viewport->WorkPos.x + viewport->WorkSize.x * 0.5f, viewport->WorkPos.y + viewport->WorkSize.y * 0.5f),
			ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
		ImGui::SetNextWindowSize(ImVec2(viewport->WorkSize.x * 0.75f, viewport->WorkSize.y * 0.8f), ImGuiCond_Appearing);
		if (ImGui::Begin(ICON_FA_DIAGRAM_PROJECT "  Flows###RedSquirrel/Flows", open))
		{
			if (!session.IsOpen())
				ImGui::TextColored(ToVec4(theme.Get(Token::TextMuted)), "Open a repository first.");
			else
			{
				// As in the design: the flows on the left, the open one in the middle, the chosen step on the right.
				const std::vector<FlowEntry> entries = session.Flows();
				if (!flow && !entries.empty())
					Open(entries.front().name);
				ImGui::BeginChild("##flowList", ImVec2(220.0f, 0.0f), ImGuiChildFlags_Borders);
				ImGui::TextUnformatted("Flows");
				ImGui::SameLine(ImGui::GetContentRegionMax().x - ImGui::CalcTextSize(ICON_FA_PLUS "  New").x - ImGui::GetStyle().FramePadding.x * 2.0f);
				if (ImGui::SmallButton(ICON_FA_PLUS "  New"))
				{
					flow = std::make_unique<FlowGraph>(session.FlowFiles().Registry());
					flow->name = "New flow";
					openName.clear();
					dirty = true;
					selected = 0;
					status.clear();
				}
				ImGui::Spacing();
				for (const FlowEntry& entry : entries)
				{
					ImGui::PushID(entry.name.c_str());
					if (NavRow(theme, "##flowRow", ICON_FA_DIAGRAM_PROJECT, entry.name.c_str(), OriginName(entry.origin).c_str(), entry.name == openName))
						Open(entry.name);
					ImGui::PopID();
				}
				ImGui::Spacing();
				ImGui::PushTextWrapPos(0.0f);
				ImGui::TextDisabled("Every flow is also a command: an LLM or rs mcp can run it as run_flow.");
				ImGui::PopTextWrapPos();
				ImGui::EndChild();
				ImGui::SameLine();
				ImGui::BeginGroup();
				DrawToolbar(theme);
				if (flow)
				{
					const float panelWidth = 300.0f;
					ImGui::BeginChild("##canvas", ImVec2(-panelWidth, 0.0f), ImGuiChildFlags_Borders, ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoMove);
					DrawCanvas(theme);
					ImGui::EndChild();
					ImGui::SameLine();
					ImGui::BeginChild("##selected", ImVec2(0.0f, 0.0f), ImGuiChildFlags_Borders);
					DrawSelected(theme);
					ImGui::EndChild();
				}
				ImGui::EndGroup();
			}
		}
		ImGui::End();
	}

	void GUI_RedSquirrelFlowEditor::DrawToolbar(const RedSquirrelTheme& theme)
	{
		if (!flow)
			return;
		ImGui::SetNextItemWidth(180.0f);
		dirty |= InputString("##name", flow->name);
		ImGui::SameLine();
		ImGui::SetNextItemWidth(240.0f);
		dirty |= InputString("##description", flow->description);
		ImGui::SameLine();
		// One click puts the nodes in rows from Start to End, links running downwards.
		if (ImGui::Button(ICON_FA_WAND_MAGIC_SPARKLES "  Tidy"))
		{
			flow->Arrange(kNodeWidth, &NodeHeight);
			dirty = true;
		}
		if (ImGui::IsItemHovered())
			ImGui::SetTooltip("Lay the nodes out in rows from Start to End");
		ImGui::SameLine();
		if (ImGui::Button(ICON_FA_FLOPPY_DISK "  Save for me"))
			Save(FlowOrigin::Personal);
		ImGui::SameLine();
		if (ImGui::Button(ICON_FA_USERS "  Save for the team"))
			Save(FlowOrigin::Team);
		ImGui::SameLine();
		ImGui::TextColored(ToVec4(theme.Get(dirty ? Token::Warning : Token::TextMuted)), "%s", dirty ? "unsaved" : status.c_str());
	}

	void GUI_RedSquirrelFlowEditor::DrawCanvas(const RedSquirrelTheme& theme)
	{
		ImDrawList* draw = ImGui::GetWindowDrawList();
		const ImVec2 corner = ImGui::GetCursorScreenPos();
		const ImVec2 size = ImGui::GetContentRegionAvail();
		ImGui::InvisibleButton("##canvasInput", ImVec2(std::max(size.x, 50.0f), std::max(size.y, 50.0f)),
			ImGuiButtonFlags_MouseButtonLeft | ImGuiButtonFlags_MouseButtonRight | ImGuiButtonFlags_MouseButtonMiddle);
		const bool hovered = ImGui::IsItemHovered();
		const ImGuiIO& io = ImGui::GetIO();
		const ImVec2 origin(corner.x + pan.x, corner.y + pan.y);
		const ImVec2 mouse = io.MousePos;
		const auto nodeCorner = [&origin](const FlowNode& node) { return ImVec2(origin.x + node.position.x, origin.y + node.position.y); };

		draw->PushClipRect(corner, ImVec2(corner.x + size.x, corner.y + size.y), true);
		// A quiet dot grid, as in the design spec, instead of lines across the whole canvas.
		const ImU32 dot = ToU32(theme.Get(Token::Surface2));
		for (float x = std::fmod(pan.x, 20.0f); x < size.x; x += 20.0f)
			for (float y = std::fmod(pan.y, 20.0f); y < size.y; y += 20.0f)
				draw->AddRectFilled(ImVec2(corner.x + x, corner.y + y), ImVec2(corner.x + x + 1.5f, corner.y + y + 1.5f), dot);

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
			const float bend = std::max(40.0f, std::abs(to.x - from.x) * 0.5f);
			draw->AddBezierCubic(from, ImVec2(from.x + bend, from.y), ImVec2(to.x - bend, to.y), to, color, 2.0f);
		};
		for (const auto& node : flow->Nodes())
		{
			const std::vector<PinInfo> outputs = node->OutputPins();
			for (const NodeLink& link : node->connections)
				for (size_t index = 0; index < outputs.size(); ++index)
				{
					ImVec2 to;
					if (outputs[index].id == link.outputPin && inputPoint(link.target, link.inputPin, to))
						curve(PinPoint(nodeCorner(*node), index, true), to, ToU32(theme.Get(Token::TextMuted)));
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
			if (mouse.x >= at.x && mouse.x <= at.x + kNodeWidth && mouse.y >= at.y && mouse.y <= at.y + NodeHeight(*node))
				hoveredNode = node->id;
		}

		if (hovered && ImGui::IsMouseClicked(ImGuiMouseButton_Left))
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
				node->position.x += io.MouseDelta.x;
				node->position.y += io.MouseDelta.y;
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
		}
		if (ImGui::IsItemActive() && ImGui::IsMouseDragging(ImGuiMouseButton_Middle))
		{
			pan.x += io.MouseDelta.x;
			pan.y += io.MouseDelta.y;
		}
		if (hovered && ImGui::IsMouseReleased(ImGuiMouseButton_Right))
		{
			menuNode = hoveredNode;
			addAt = ImVec2(mouse.x - origin.x, mouse.y - origin.y);
			ImGui::OpenPopup(menuNode != 0 ? "##nodeMenu" : "##addMenu");
		}
		if (ImGui::IsWindowFocused() && selected != 0 && ImGui::IsKeyPressed(ImGuiKey_Delete) && flow->Remove(selected))
		{
			selected = 0;
			dirty = true;
		}

		if (linkFrom != 0)
			if (const FlowNode* node = flow->Find(linkFrom))
			{
				const std::vector<PinInfo> outputs = node->OutputPins();
				for (size_t index = 0; index < outputs.size(); ++index)
					if (outputs[index].id == linkPin)
						curve(PinPoint(nodeCorner(*node), index, true), mouse, ToU32(theme.Get(Token::Accent)));
			}

		const std::vector<std::string> problems = flow->Problems();
		for (const auto& node : flow->Nodes())
		{
			const ImVec2 at = nodeCorner(*node);
			const ImVec2 end(at.x + kNodeWidth, at.y + NodeHeight(*node));
			const bool isSelected = node->id == selected;
			// A step is a card: rounded, its kind in muted text on the right of the header, the selected one outlined in the accent.
			const float rounding = theme.metrics.Scaled(10.0f);
			draw->AddRectFilled(at, end, ToU32(theme.Get(Token::Surface1)), rounding);
			draw->AddRectFilled(at, ImVec2(end.x, at.y + kHeaderHeight), ToU32(theme.Get(Token::Surface2)), rounding, ImDrawFlags_RoundCornersTop);
			draw->AddRect(at, end, ToU32(theme.Get(isSelected ? Token::Accent : Token::Border)), rounding, 0, isSelected ? 2.0f : 1.0f);
			const std::string kind = node->Type().substr(node->Type().rfind("Node", 0) == 0 ? 4 : 0);
			const std::string title = node->name.empty() ? kind : node->name;
			draw->AddText(ImVec2(at.x + 10.0f, at.y + 5.0f), ToU32(theme.Get(Token::Text)), title.c_str());
			if (!node->name.empty())
			{
				const float kindWidth = ImGui::CalcTextSize(kind.c_str()).x;
				draw->AddText(ImVec2(end.x - 10.0f - kindWidth, at.y + 5.0f), ToU32(theme.Get(Token::TextMuted)), kind.c_str());
			}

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
		}
		draw->PopClipRect();

		if (ImGui::BeginPopup("##addMenu"))
		{
			ImGui::TextColored(ToVec4(theme.Get(Token::TextMuted)), "Add a node");
			for (const NodeTypeEntry& type : session.FlowFiles().Registry().Types())
				if (type.forUser && ImGui::MenuItem(type.path.c_str()))
				{
					if (FlowNode* added = flow->Add(type.type, {}, { addAt.x, addAt.y }))
					{
						selected = added->id;
						dirty = true;
					}
				}
				else if (type.forUser && ImGui::IsItemHovered())
					ImGui::SetTooltip("%s", type.summary.c_str());
			ImGui::EndPopup();
		}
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
				ImGui::TextColored(ToVec4(theme.Get(Token::Warning)), ICON_FA_TRIANGLE_EXCLAMATION "  %s", problems[index].c_str());
		}
	}

	void GUI_RedSquirrelFlowEditor::DrawSelected(const RedSquirrelTheme& theme)
	{
		FlowNode* node = flow->Find(selected);
		if (node == nullptr)
		{
			ImGui::TextColored(ToVec4(theme.Get(Token::TextMuted)), "Select a node to change it.");
			ImGui::TextWrapped("Drag a node to move it, drag from a green pin to a blue one to link, right-click for more, middle-drag to pan.");
			return;
		}
		ImGui::TextColored(ToVec4(theme.Get(Token::TextSecondary)), "%s", node->Type().c_str());
		ImGui::TextWrapped("%s", node->Description().c_str());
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
		for (NodeProperty& property : node->properties)
		{
			ImGui::PushID(property.key.c_str());
			ImGui::TextUnformatted(property.label.empty() ? property.key.c_str() : property.label.c_str());
			if (!property.tooltip.empty() && ImGui::IsItemHovered())
				ImGui::SetTooltip("%s", property.tooltip.c_str());
			ImGui::SetNextItemWidth(-1.0f);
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
			ImGui::TextColored(ToVec4(theme.Get(Token::Warning)), ICON_FA_TRIANGLE_EXCLAMATION "  %s", problem.c_str());
	}
}

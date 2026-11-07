#include "GUI_RedSquirrelAtlas.h"

#include <cstdio>
#include <filesystem>
#include <fstream>
#include <sstream>

#include "GUI_RedSquirrelThemeRuntime.h"
#include "IconsFontAwesome7.h"
#include "RedSquirrelShare.h"

namespace redsquirrel
{
	namespace
	{
		std::string Text(const Json& value, const char* key)
		{
			return (value.contains(key) && value[key].is_string() ? value[key].get<std::string>() : std::string());
		}

		std::vector<AtlasEntry> Entries(const Json& list, const char* countKey)
		{
			std::vector<AtlasEntry> entries;
			if (!list.is_array())
				return entries;
			for (const Json& item : list)
				entries.push_back({ Text(item, "name"), Text(item, "rel_path"), item.value("line", 0), item.value(countKey, 0) });
			return entries;
		}

		// The picker's entries after "Modules", in the order of ExplainKinds() minus the module map.
		const char* const kExplainKinds[] = { "call_flow", "impact", "class_tree", "include_cycles", "file_impact" };
		const char* const kPictureNames[] = { "Modules", "Call flow", "Impact (who calls it)", "Class tree", "Include cycles", "File impact" };
		const char* const kTargetHints[] = { "", "Function, e.g. Axis::Home", "Function, e.g. Axis::Move", "Class, e.g. Axis", "", "File, e.g. motion/Axis.h" };

		std::string Hex(const Rgba& color)
		{
			char text[8];
			std::snprintf(text, sizeof(text), "#%02X%02X%02X", static_cast<int>(color.red * 255.0f + 0.5f),
				static_cast<int>(color.green * 255.0f + 0.5f), static_cast<int>(color.blue * 255.0f + 0.5f));
			return text;
		}
	}

	GUI_RedSquirrelAtlas::GUI_RedSquirrelAtlas(RedSquirrelBridge& bridgeToUse, GUI_RedSquirrelChat& chatToUse)
		: bridge(bridgeToUse), chat(chatToUse)
	{
	}

	void GUI_RedSquirrelAtlas::SetRepository(const std::string& newRepoId)
	{
		if (newRepoId == repoId)
			return;
		repoId = newRepoId;
		modules = {};
		view = {};
		loaded = false;
		message.clear();
		if (!repoId.empty())
			bridge.GetAtlas(repoId);
	}

	std::string GUI_RedSquirrelAtlas::LayoutPath() const
	{
		return "atlas_" + repoId + ".layout";
	}

	void GUI_RedSquirrelAtlas::SaveLayoutFile() const
	{
		std::ofstream file(LayoutPath(), std::ios::trunc);
		file << SaveLayout(modules);
	}

	void GUI_RedSquirrelAtlas::Load(const Json& atlas)
	{
		modules = {};
		for (const Json& module : atlas.value("modules", Json::array()))
		{
			char detail[128];
			std::snprintf(detail, sizeof(detail), "%d files, %d symbols, %d classes", module.value("files", 0),
				module.value("symbols", 0), module.value("classes", 0));
			modules.nodes.push_back({ Text(module, "name"), Text(module, "name"), "module", detail,
				static_cast<float>(module.value("symbols", 1)) });
		}
		for (const Json& module : atlas.value("modules", Json::array()))
			if (module.contains("includes") && module["includes"].is_object())
				for (const auto& [includedModule, count] : module["includes"].items())
					modules.Connect(Text(module, "name"), includedModule, static_cast<float>(count.get<int>()));

		std::ifstream file(LayoutPath());
		std::stringstream saved;
		saved << file.rdbuf();
		LoadLayout(modules, saved.str());
		LayoutGraph(modules);
		view = {};

		mostCalled = Entries(atlas.value("most_called", Json::array()), "count");
		mostCalling = Entries(atlas.value("most_calling", Json::array()), "count");
		hierarchies = Entries(atlas.value("hierarchies", Json::array()), "derived");
		entryPoints = Entries(atlas.value("entry_points", Json::array()), "count");
		loaded = true;
	}

	void GUI_RedSquirrelAtlas::OnEvent(const Event& event)
	{
		if (event.type == EventType::Explain && event.ctxRepo == repoId && event.text == "atlas")
		{
			explaining = false;
			if (!event.ok)
			{
				message = event.error;
				return;
			}
			explained = ExplainFromJson(event.payload);
			mermaid = event.payload.value("mermaid", "");
			explainFigure = FigureOf(explained);
			explainCanvas = {};
			message.clear();
		}
		else if (event.type == EventType::Atlas && event.ctxRepo == repoId)
		{
			if (event.ok)
				Load(event.payload);
			else
				message = event.error;
		}
		else if (event.type == EventType::IndexStatus && event.ctxRepo == repoId && event.ok && !event.payload.value("running", false))
		{
			bridge.GetAtlas(repoId);   // the core rebuilds the atlas after each index run
		}
	}

	void GUI_RedSquirrelAtlas::DrawList(const char* id, const std::vector<AtlasEntry>& entries, const char* countLabel, const char* explainKind)
	{
		if (entries.empty())
		{
			ImGui::TextDisabled("Nothing found yet.");
			return;
		}
		if (!ImGui::BeginTable(id, 4, ImGuiTableFlags_RowBg | ImGuiTableFlags_SizingStretchProp | ImGuiTableFlags_ScrollY))
			return;
		ImGui::TableSetupColumn("Name");
		ImGui::TableSetupColumn("File");
		ImGui::TableSetupColumn(countLabel, ImGuiTableColumnFlags_WidthFixed);
		ImGui::TableSetupColumn("##ask", ImGuiTableColumnFlags_WidthFixed);
		ImGui::TableHeadersRow();
		for (const AtlasEntry& entry : entries)
		{
			ImGui::PushID(&entry);
			ImGui::TableNextRow();
			ImGui::TableNextColumn();
			ImGui::TextUnformatted(entry.name.c_str());
			ImGui::TableNextColumn();
			if (entry.line > 0)
				ImGui::TextDisabled("%s:%d", entry.relPath.c_str(), entry.line);
			else
				ImGui::TextDisabled("%s", entry.relPath.c_str());
			ImGui::TableNextColumn();
			if (entry.count > 0)
				ImGui::Text("%d", entry.count);
			ImGui::TableNextColumn();
			if (explainKind != nullptr && ImGui::SmallButton(ICON_FA_DIAGRAM_PROJECT " Show"))
				Explain(explainKind, entry.name);
			ImGui::SameLine();
			if (ImGui::SmallButton(ICON_FA_COMMENTS " Ask"))
				chat.Prefill("What does `" + entry.name + "` in " + entry.relPath + " do, and who relies on it?");
			ImGui::PopID();
		}
		ImGui::EndTable();
	}

	void GUI_RedSquirrelAtlas::Draw(const RedSquirrelTheme& theme)
	{
		if (!ImGui::Begin(ICON_FA_MAP "  Atlas###RedSquirrel/Atlas"))
		{
			ImGui::End();
			return;
		}
		if (repoId.empty())
		{
			ImGui::TextDisabled("Open a repository to see its atlas.");
			ImGui::End();
			return;
		}
		if (!loaded)
		{
			ImGui::TextDisabled("%s", message.empty() ? "Loading the atlas..." : message.c_str());
			ImGui::End();
			return;
		}

		DrawExplainControls();
		if (pictureKind != 0)
		{
			DrawExplained(theme);
			ImGui::End();
			return;
		}
		if (ImGui::SmallButton(ICON_FA_WAND_MAGIC_SPARKLES "  Arrange again"))
		{
			for (GraphNode& node : modules.nodes)
				node.pinned = false;
			LayoutGraph(modules);
			view = {};
			std::error_code ignored;
			std::filesystem::remove(LayoutPath(), ignored);
		}
		ImGui::SameLine();
		if (ImGui::SmallButton(ICON_FA_FILE_EXPORT "  Export SVG"))
		{
			SvgColors colors;
			colors.background = Hex(theme.Get(Token::Surface1));
			colors.node = Hex(theme.Get(Token::Surface2));
			colors.border = Hex(theme.Get(Token::Border));
			colors.text = Hex(theme.Get(Token::Text));
			colors.edge = Hex(theme.Get(Token::TextMuted));
			const std::string path = "atlas_" + repoId + ".svg";
			std::ofstream file(path, std::ios::trunc);
			file << ExportSvg(modules, colors);
			message = file ? "Saved " + std::filesystem::absolute(path).string() : "Could not write " + path;
		}
		ImGui::SameLine();
		ImGui::TextDisabled("Drag modules to arrange; wheel zooms, right-drag pans.");
		if (!message.empty())
			ImGui::TextColored(ToVec4(theme.Get(Token::TextSecondary)), "%s", message.c_str());

		const ImVec2 available = ImGui::GetContentRegionAvail();
		if (modules.nodes.empty())
			ImGui::TextDisabled("No modules yet. Index the repository first.");
		else if (DrawGraphCanvas(theme, modules, view, ImVec2(available.x, available.y * 0.6f), true))
			SaveLayoutFile();

		if (ImGui::BeginTabBar("##atlasLists"))
		{
			if (ImGui::BeginTabItem("Most called"))
			{
				DrawList("##called", mostCalled, "Callers", "impact");
				ImGui::EndTabItem();
			}
			if (ImGui::BeginTabItem("Most calling"))
			{
				DrawList("##calling", mostCalling, "Calls", "call_flow");
				ImGui::EndTabItem();
			}
			if (ImGui::BeginTabItem("Class hierarchies"))
			{
				DrawList("##hierarchies", hierarchies, "Derived", "class_tree");
				ImGui::EndTabItem();
			}
			if (ImGui::BeginTabItem("Entry points"))
			{
				DrawList("##entries", entryPoints, "##count", "call_flow");
				ImGui::EndTabItem();
			}
			ImGui::EndTabBar();
		}
		ImGui::End();
	}
	void GUI_RedSquirrelAtlas::Explain(const std::string& kind, const std::string& targetName)
	{
		pictureKind = 0;   // the module map, unless the kind names another picture
		for (int index = 0; index < static_cast<int>(std::size(kExplainKinds)); ++index)
			if (kind == kExplainKinds[index])
				pictureKind = index + 1;
		std::snprintf(target.data(), target.size(), "%s", targetName.c_str());
		ImGui::SetWindowFocus("###RedSquirrel/Atlas");
		if (repoId.empty() || pictureKind == 0)
			return;
		explaining = true;
		bridge.Explain(repoId, kind, targetName, depth);
	}

	void GUI_RedSquirrelAtlas::DrawExplainControls()
	{
		ImGui::SetNextItemWidth(180.0f);
		ImGui::Combo("##picture", &pictureKind, kPictureNames, static_cast<int>(std::size(kPictureNames)));
		if (pictureKind == 0)
			return;
		const char* kind = kExplainKinds[pictureKind - 1];
		const bool needsTarget = kTargetHints[pictureKind][0] != '\0';
		bool show = false;
		if (needsTarget)
		{
			ImGui::SameLine();
			ImGui::SetNextItemWidth(260.0f);
			show = ImGui::InputTextWithHint("##target", kTargetHints[pictureKind], target.data(), target.size(), ImGuiInputTextFlags_EnterReturnsTrue);
		}
		if (std::string(kind) == "call_flow" || std::string(kind) == "impact" || std::string(kind) == "class_tree")
		{
			ImGui::SameLine();
			ImGui::SetNextItemWidth(90.0f);
			ImGui::SliderInt("##depth", &depth, 1, 5, "%d steps");
		}
		ImGui::SameLine();
		ImGui::BeginDisabled(explaining || (needsTarget && target[0] == '\0'));
		show = ImGui::Button(ICON_FA_DIAGRAM_PROJECT "  Show") || show;
		ImGui::EndDisabled();
		if (show && !explaining && (!needsTarget || target[0] != '\0'))
			Explain(kind, target.data());
	}

	void GUI_RedSquirrelAtlas::DrawExplained(const RedSquirrelTheme& theme)
	{
		if (!message.empty())
			ImGui::TextColored(ToVec4(theme.Get(Token::TextSecondary)), "%s", message.c_str());
		if (explaining)
		{
			ImGui::TextDisabled("Reading the index...");
			return;
		}
		if (explained.nodes.empty())
		{
			ImGui::TextDisabled("Pick a picture and a target, then Show. Or use Show on a row of the lists.");
			return;
		}
		ImGui::TextUnformatted(explained.summary.c_str());
		for (const std::string& note : explained.notes)
			ImGui::TextDisabled("%s", note.c_str());
		if (ImGui::SmallButton(ICON_FA_COPY "  Copy Mermaid"))
			ImGui::SetClipboardText(mermaid.c_str());
		ImGui::SameLine();
		if (ImGui::SmallButton(ICON_FA_GLOBE "  Open in browser"))
			OpenInBrowser(theme, false);
		ImGui::SameLine();
		if (ImGui::SmallButton(ICON_FA_SHARE_NODES "  Save for sharing"))
			OpenInBrowser(theme, true);
		ImGui::SameLine();
		ImGui::TextDisabled("Click a box to open its code. Dashed arrows are inferred.");

		const ImVec2 available = ImGui::GetContentRegionAvail();
		DrawGraphCanvas(theme, explainFigure, explainCanvas, ImVec2(available.x, available.y * 0.62f), true);
		const auto open = [&](const ExplainNode& node) {
			if (openFile && !node.relPath.empty())
				openFile(node.relPath, node.line);
		};
		if (explainCanvas.clicked >= 0 && explainCanvas.clicked < static_cast<int>(explained.nodes.size()))
			open(explained.nodes[static_cast<std::size_t>(explainCanvas.clicked)]);

		explainCanvas.highlighted = -1;
		if (!ImGui::BeginTable("##explained", 3, ImGuiTableFlags_RowBg | ImGuiTableFlags_SizingStretchProp | ImGuiTableFlags_ScrollY))
			return;
		ImGui::TableSetupColumn("Name");
		ImGui::TableSetupColumn("Where");
		ImGui::TableSetupColumn("Steps", ImGuiTableColumnFlags_WidthFixed);
		ImGui::TableHeadersRow();
		for (std::size_t index = 0; index < explained.nodes.size(); ++index)
		{
			const ExplainNode& node = explained.nodes[index];
			ImGui::PushID(static_cast<int>(index));
			ImGui::TableNextRow();
			ImGui::TableNextColumn();
			if (ImGui::Selectable(node.label.c_str(), node.focus, ImGuiSelectableFlags_SpanAllColumns))
				open(node);
			if (ImGui::IsItemHovered())
				explainCanvas.highlighted = static_cast<int>(index);   // the row lights its box in the picture
			ImGui::TableNextColumn();
			if (node.line > 0)
				ImGui::TextDisabled("%s:%d", node.relPath.c_str(), node.line);
			else
				ImGui::TextDisabled("%s", node.relPath.c_str());
			ImGui::TableNextColumn();
			ImGui::Text("%d", node.depth < 0 ? -node.depth : node.depth);
			ImGui::PopID();
		}
		ImGui::EndTable();
	}

	void GUI_RedSquirrelAtlas::OpenInBrowser(const RedSquirrelTheme& theme, bool sharing)
	{
		SvgColors colors;
		colors.background = Hex(theme.Get(Token::Surface1));
		colors.node = Hex(theme.Get(Token::Surface2));
		colors.border = Hex(theme.Get(Token::Border));
		colors.text = Hex(theme.Get(Token::Text));
		colors.edge = Hex(theme.Get(Token::TextMuted));
		std::error_code ignored;
		const std::filesystem::path folder = sharing ? ShareFolder() : std::filesystem::temp_directory_path(ignored) / "RedSquirrel";
		std::filesystem::create_directories(folder, ignored);
		std::string focus;
		for (const ExplainNode& node : explained.nodes)
			if (node.focus)
				focus = node.id;
		const std::filesystem::path page = folder / (FileNamePart(explained.kind + (focus.empty() ? "" : "-" + focus)) + ".html");
		std::ofstream file(page, std::ios::binary | std::ios::trunc);
		file << ExplainToHtml(explained, colors);
		file.close();
		if (!file)
		{
			message = "Could not write " + page.string();
			return;
		}
		std::string error;
		if (!OpenWithSystem(sharing ? folder : page, error))   // sharing: the folder, to drag the page from
			message = error;
		else
			message = sharing ? "Saved " + page.filename().string() + " in " + folder.string() + " for sharing" : std::string();
	}
}

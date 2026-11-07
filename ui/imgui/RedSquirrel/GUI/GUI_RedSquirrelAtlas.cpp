#include "GUI_RedSquirrelAtlas.h"

#include <cstdio>
#include <filesystem>
#include <fstream>
#include <sstream>

#include "GUI_RedSquirrelThemeRuntime.h"
#include "IconsFontAwesome7.h"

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
				for (const auto& [target, count] : module["includes"].items())
					modules.Connect(Text(module, "name"), target, static_cast<float>(count.get<int>()));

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
		if (event.type == EventType::Atlas && event.ctxRepo == repoId)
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

	void GUI_RedSquirrelAtlas::DrawList(const char* id, const std::vector<AtlasEntry>& entries, const char* countLabel)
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
				DrawList("##called", mostCalled, "Callers");
				ImGui::EndTabItem();
			}
			if (ImGui::BeginTabItem("Most calling"))
			{
				DrawList("##calling", mostCalling, "Calls");
				ImGui::EndTabItem();
			}
			if (ImGui::BeginTabItem("Class hierarchies"))
			{
				DrawList("##hierarchies", hierarchies, "Derived");
				ImGui::EndTabItem();
			}
			if (ImGui::BeginTabItem("Entry points"))
			{
				DrawList("##entries", entryPoints, "##count");
				ImGui::EndTabItem();
			}
			ImGui::EndTabBar();
		}
		ImGui::End();
	}
}

#include "GUI_RedSquirrelAtlas.h"

#include <algorithm>
#include <cstdio>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <sstream>

#include "GUI_RedSquirrelThemeRuntime.h"
#include "IconsFontAwesome7.h"
#include "imgui.h"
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

		const char* IconOf(const std::string& kind)
		{
			if (kind == "repository")
				return ICON_FA_BOOK;
			if (kind == "module")
				return ICON_FA_FOLDER;
			if (kind == "class")
				return ICON_FA_CUBE;
			if (kind == "field")
				return ICON_FA_DATABASE;
			return ICON_FA_CODE;
		}

		// The last two parts of a qualified name: Colony::Update, not aco::Colony::Update.
		std::string ShortName(const std::string& name, int parts = 2)
		{
			std::size_t at = name.size();
			for (int part = 0; part < parts; ++part)
			{
				const std::size_t found = at == 0 ? std::string::npos : name.rfind("::", at - 1);
				if (found == std::string::npos)
					return name;
				at = found;
			}
			return name.substr(at + 2);
		}

		std::string LastPart(const std::string& name)
		{
			const std::size_t found = name.rfind("::");
			return found == std::string::npos ? name : name.substr(found + 2);
		}

		std::string Display(const AtlasItem& item)
		{
			if (item.kind == "repository")
				return "Repository";
			if (item.kind == "module" || item.kind == "class")
				return item.name;
			return ShortName(item.name);
		}

		bool IsIdentifier(char character)
		{
			return std::isalnum(static_cast<unsigned char>(character)) || character == '_';
		}

		std::string WithoutTabs(const std::string& line)
		{
			std::string text;
			for (const char character : line)
				if (character == '\t')
					text += "    ";
				else
					text += character;
			return text;
		}

		// The pictures the Picture tab offers per kind of node, as explain kinds and their names.
		std::vector<std::pair<const char*, const char*>> PicturesFor(const std::string& kind)
		{
			if (kind == "class")
				return { { "class_tree", "Class tree" } };
			if (kind == "field")
				return { { "impact", "Who depends on it" } };
			return { { "flowchart", "Flowchart" }, { "sequence", "Sequence" }, { "call_flow", "Call flow" }, { "impact", "Who depends on it" } };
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
		nodes.clear();
		asked.clear();
		trail = { Key("repository", "") };
		trailAt = 0;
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
		if (event.type == EventType::AtlasNode && event.ctxRepo == repoId)
		{
			const std::size_t split = event.ctxStr.find('\n');
			const std::string kind = event.ctxStr.substr(0, split);
			const std::string name = split == std::string::npos ? std::string() : event.ctxStr.substr(split + 1);
			const std::string key = Key(kind, name);
			asked.erase(key);
			AtlasNode node = event.ok ? AtlasNodeFromJson(event.payload) : AtlasNode{};
			if (!event.ok)
				node.error = event.error;
			if (event.ok && node.item.kind != "repository" && node.item.kind != "module" && node.item.name != name)
				nodes[Key("symbol", node.item.name)] = node;   // a short name found its qualified one
			nodes[key] = std::move(node);
			return;
		}
		if (event.type == EventType::Sequence && event.ctxRepo == repoId)
		{
			if (event.ctxStr + "\n" + std::to_string(depth) != sequenceFor)
				return;   // an older question
			sequenceAsked = false;
			sequence = event.ok ? SequenceFromJson(event.payload) : Sequence{};
			sequenceMermaid = event.ok ? event.payload.value("mermaid", "") : std::string();
			sequenceError = event.ok ? std::string() : event.error;
			return;
		}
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
			nodes.clear();             // and the tree reads again, one opened node at a time
			asked.clear();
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

	std::string GUI_RedSquirrelAtlas::Key(const std::string& kind, const std::string& name)
	{
		return (kind == "repository" || kind == "module" ? kind + ":" + name : "symbol:" + name);
	}

	const AtlasNode* GUI_RedSquirrelAtlas::Node(const std::string& key)
	{
		if (const auto found = nodes.find(key); found != nodes.end())
			return &found->second;
		if (!repoId.empty() && asked.insert(key).second)
		{
			const std::size_t colon = key.find(':');
			bridge.ReadAtlasNode(repoId, key.substr(0, colon), key.substr(colon + 1));
		}
		return nullptr;
	}

	void GUI_RedSquirrelAtlas::Navigate(const std::string& key)
	{
		if (!trail.empty() && trail[trailAt] == key)
			return;
		trail.resize(trail.empty() ? 0 : trailAt + 1);
		trail.push_back(key);
		trailAt = trail.size() - 1;
		if (tab == Tab::Picture)
			explainedFor.clear();   // the picture follows the open node
	}

	void GUI_RedSquirrelAtlas::Open(const std::string& kind, const std::string& name)
	{
		Navigate(Key(kind, name));
		ImGui::SetWindowFocus("###RedSquirrel/Atlas");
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
		DrawToolbar(theme);
		if (ImGui::BeginTable("##atlasSplit", 2, ImGuiTableFlags_Resizable | ImGuiTableFlags_BordersInnerV, ImGui::GetContentRegionAvail()))
		{
			ImGui::TableSetupColumn("tree", ImGuiTableColumnFlags_WidthStretch, 0.3f);
			ImGui::TableSetupColumn("reader", ImGuiTableColumnFlags_WidthStretch, 0.7f);
			ImGui::TableNextRow();
			ImGui::TableNextColumn();
			if (ImGui::BeginChild("##atlasTree"))
				DrawTree(theme);
			ImGui::EndChild();
			ImGui::TableNextColumn();
			if (ImGui::BeginChild("##atlasReader"))
				DrawReader(theme);
			ImGui::EndChild();
			ImGui::EndTable();
		}
		ImGui::End();
	}

	void GUI_RedSquirrelAtlas::DrawToolbar(const RedSquirrelTheme& theme)
	{
		ImGui::BeginDisabled(trailAt == 0);
		if (ImGui::SmallButton(ICON_FA_ARROW_LEFT))
			--trailAt;
		ImGui::EndDisabled();
		ImGui::SameLine();
		ImGui::BeginDisabled(trailAt + 1 >= trail.size());
		if (ImGui::SmallButton(ICON_FA_ARROW_RIGHT))
			++trailAt;
		ImGui::EndDisabled();
		ImGui::SameLine();
		ImGui::SetNextItemWidth(220.0f);
		const bool typed = ImGui::InputTextWithHint("##atlasFind", ICON_FA_MAGNIFYING_GLASS " Open a class or function", find.data(), find.size(),
			ImGuiInputTextFlags_EnterReturnsTrue);
		if (typed && find[0] != '\0')
			Navigate(Key("symbol", find.data()));
		// The path followed: the last steps, each one a way back.
		const std::size_t first = trailAt > 5 ? trailAt - 5 : 0;
		for (std::size_t index = first; index <= trailAt && index < trail.size(); ++index)
		{
			const std::string& key = trail[index];
			const std::string name = key.substr(key.find(':') + 1);
			const std::string label = key.rfind("repository:", 0) == 0 ? std::string("Repository") : ShortName(name);
			ImGui::SameLine();
			if (index > first)
			{
				ImGui::TextDisabled(ICON_FA_CHEVRON_RIGHT);
				ImGui::SameLine();
			}
			ImGui::PushID(static_cast<int>(index));
			if (index == trailAt)
				ImGui::TextColored(ToVec4(theme.Get(Token::Accent)), "%s", label.c_str());
			else if (ImGui::SmallButton(label.c_str()))
				trailAt = index;
			ImGui::PopID();
		}
	}

	void GUI_RedSquirrelAtlas::DrawTree(const RedSquirrelTheme& theme)
	{
		DrawTreeItem(theme, { "repository", "", "", 0, "", "" }, 0);
	}

	void GUI_RedSquirrelAtlas::DrawTreeItem(const RedSquirrelTheme& theme, const AtlasItem& item, int level)
	{
		const std::string key = Key(item.kind, item.name);
		const bool leaf = item.kind == "field";
		ImGuiTreeNodeFlags flags = ImGuiTreeNodeFlags_OpenOnArrow | ImGuiTreeNodeFlags_OpenOnDoubleClick | ImGuiTreeNodeFlags_SpanAvailWidth;
		if (leaf)
			flags |= ImGuiTreeNodeFlags_Leaf | ImGuiTreeNodeFlags_NoTreePushOnOpen;
		if (level == 0)
			flags |= ImGuiTreeNodeFlags_DefaultOpen;
		if (!trail.empty() && trail[trailAt] == key)
			flags |= ImGuiTreeNodeFlags_Selected;
		const std::string label = std::string(IconOf(item.kind)) + "  " + Display(item);
		const bool open = ImGui::TreeNodeEx("##node", flags, "%s", label.c_str());
		if (ImGui::IsItemClicked() && !ImGui::IsItemToggledOpen())
			Navigate(key);
		if (ImGui::IsItemHovered() && !item.relPath.empty())
			ImGui::SetTooltip("%s\n%s:%d", item.name.c_str(), item.relPath.c_str(), item.line);
		if (!item.how.empty() || (item.kind == "module" && !item.detail.empty()))
		{
			ImGui::SameLine();
			ImGui::TextDisabled("%s", item.how.empty() ? item.detail.c_str() : item.how.c_str());
		}
		if (!open || leaf)
			return;
		if (level >= 24)
			ImGui::TextDisabled("...");
		else if (const AtlasNode* node = Node(key))
		{
			if (!node->error.empty())
				ImGui::TextDisabled("%s", node->error.c_str());
			else if (node->children.empty())
				ImGui::TextDisabled(item.kind == "function" ? "calls nothing in the index" : "nothing below");
			for (std::size_t index = 0; index < node->children.size(); ++index)
			{
				ImGui::PushID(static_cast<int>(index));
				DrawTreeItem(theme, node->children[index], level + 1);
				ImGui::PopID();
			}
			if (node->more)
				ImGui::TextDisabled("more: open it in the reader or search");
		}
		else
			ImGui::TextDisabled("loading...");
		ImGui::TreePop();
	}

	void GUI_RedSquirrelAtlas::DrawReader(const RedSquirrelTheme& theme)
	{
		const std::string key = trail.empty() ? Key("repository", "") : trail[trailAt];
		if (key.rfind("repository:", 0) == 0)
		{
			DrawOverview(theme);
			return;
		}
		const AtlasNode* node = Node(key);
		if (node == nullptr)
		{
			ImGui::TextDisabled("Reading the index...");
			return;
		}
		if (!node->error.empty())
		{
			ImGui::TextColored(ToVec4(theme.Get(Token::Warning)), "%s", node->error.c_str());
			return;
		}
		const AtlasItem& item = node->item;
		ImGui::TextUnformatted((std::string(IconOf(item.kind)) + "  " + item.name).c_str());
		for (const std::string& fact : node->facts)
			ImGui::TextDisabled("%s", fact.c_str());
		if (!item.relPath.empty() && ImGui::SmallButton(ICON_FA_FILE_CODE "  Open file") && openFile)
			openFile(item.relPath, item.line);
		if (item.kind != "module")
		{
			ImGui::SameLine();
			if (ImGui::SmallButton(ICON_FA_COMMENTS "  Ask"))
				chat.Prefill("Explain `" + item.name + "` (" + item.relPath + ":" + std::to_string(item.line) + "): what it does, who relies on it and what to watch out for.");
		}
		if (item.kind == "module")
		{
			ImGui::Separator();
			ImGui::TextDisabled("Open a class or function in the tree to read it.");
			return;
		}
		if (ImGui::BeginTabBar("##readerTabs"))
		{
			const auto tabFlags = [&](Tab which) { return (selectTab && tab == which) ? ImGuiTabItemFlags_SetSelected : ImGuiTabItemFlags_None; };
			if (ImGui::BeginTabItem("Code", nullptr, tabFlags(Tab::Code)))
			{
				if (!selectTab)
					tab = Tab::Code;
				DrawCode(theme, *node);
				ImGui::EndTabItem();
			}
			const std::string usedBy = (item.kind == "field" ? "Used by (" : "Called by (") + std::to_string(node->usedBy.size()) + ")###usedBy";
			if (item.kind != "class" && ImGui::BeginTabItem(usedBy.c_str(), nullptr, tabFlags(Tab::UsedBy)))
			{
				if (!selectTab)
					tab = Tab::UsedBy;
				DrawUsedBy(theme, *node);
				ImGui::EndTabItem();
			}
			if (ImGui::BeginTabItem("Picture", nullptr, tabFlags(Tab::Picture)))
			{
				if (!selectTab)
					tab = Tab::Picture;
				DrawPicture(theme, *node);
				ImGui::EndTabItem();
			}
			selectTab = false;
			ImGui::EndTabBar();
		}
	}

	void GUI_RedSquirrelAtlas::DrawCode(const RedSquirrelTheme& theme, const AtlasNode& node)
	{
		// Names this code calls or uses are links: a click opens them, and the path grows.
		std::map<std::string, std::pair<std::string, std::string>> links;   // short name -> key, how
		for (const AtlasItem& child : node.children)
			if (child.kind == "function" || child.kind == "field")
				links.emplace(LastPart(child.name), std::make_pair(Key("symbol", child.name), child.how));
		if (node.code.empty())
		{
			ImGui::TextDisabled("No code to show.");
			return;
		}
		if (!ImGui::BeginChild("##atlasCode", ImVec2(0, 0), ImGuiChildFlags_None, ImGuiWindowFlags_HorizontalScrollbar))
		{
			ImGui::EndChild();
			return;
		}
		if (codeFont != nullptr)
		{
#if IMGUI_VERSION_NUM >= 19200
			ImGui::PushFont(codeFont, 0.0f);
#else
			ImGui::PushFont(codeFont);
#endif
		}
		const ImVec4 linkColor = ToVec4(theme.Get(Token::SynFunction));
		std::string openKey;
		ImGuiListClipper clipper;
		clipper.Begin(static_cast<int>(node.code.size()));
		while (clipper.Step())
			for (int row = clipper.DisplayStart; row < clipper.DisplayEnd; ++row)
			{
				const std::string line = WithoutTabs(node.code[static_cast<std::size_t>(row)]);
				ImGui::TextDisabled("%5d  ", node.codeFirstLine + row);
				std::size_t plainFrom = 0;
				std::size_t at = 0;
				while (at < line.size())
				{
					if (!IsIdentifier(line[at]) || (at > 0 && IsIdentifier(line[at - 1])))
					{
						++at;
						continue;
					}
					std::size_t end = at;
					while (end < line.size() && IsIdentifier(line[end]))
						++end;
					const auto link = links.find(line.substr(at, end - at));
					if (link != links.end())
					{
						ImGui::SameLine(0.0f, 0.0f);
						ImGui::TextUnformatted(line.data() + plainFrom, line.data() + at);
						ImGui::SameLine(0.0f, 0.0f);
						ImGui::TextColored(linkColor, "%s", link->first.c_str());
						if (ImGui::IsItemHovered())
						{
							ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
							const ImVec2 min = ImGui::GetItemRectMin();
							const ImVec2 max = ImGui::GetItemRectMax();
							ImGui::GetWindowDrawList()->AddLine(ImVec2(min.x, max.y), max, ImGui::GetColorU32(linkColor));
							const std::string& linkKey = link->second.first;
							ImGui::SetTooltip("%s%s", linkKey.substr(linkKey.find(':') + 1).c_str(),
								link->second.second.empty() ? "" : ("  (" + link->second.second + ")").c_str());
						}
						if (ImGui::IsItemClicked())
							openKey = link->second.first;
						plainFrom = end;
					}
					at = end;
				}
				ImGui::SameLine(0.0f, 0.0f);
				ImGui::TextUnformatted(line.data() + plainFrom, line.data() + line.size());
			}
		if (node.codeCut)
			ImGui::TextDisabled("... the rest is in the file");
		if (codeFont != nullptr)
			ImGui::PopFont();
		ImGui::EndChild();
		if (!openKey.empty())
			Navigate(openKey);
	}

	void GUI_RedSquirrelAtlas::DrawUsedBy(const RedSquirrelTheme& theme, const AtlasNode& node)
	{
		if (node.usedBy.empty())
		{
			ImGui::TextDisabled(node.item.kind == "field" ? "Nothing in the index reads or writes it." : "Nothing in the index calls it.");
			return;
		}
		if (!ImGui::BeginChild("##atlasUses", ImVec2(0, 0), ImGuiChildFlags_None, ImGuiWindowFlags_HorizontalScrollbar))
		{
			ImGui::EndChild();
			return;
		}
		std::string openKey;
		for (std::size_t index = 0; index < node.usedBy.size(); ++index)
		{
			const AtlasUse& use = node.usedBy[index];
			ImGui::PushID(static_cast<int>(index));
			const std::string header = std::string(ICON_FA_CODE) + "  " + ShortName(use.user) + "   " + use.relPath + ":" + std::to_string(use.line)
				+ (use.how.empty() ? "" : "   (" + use.how + ")");
			if (ImGui::Selectable(header.c_str()))
				openKey = Key("symbol", use.user);
			if (ImGui::IsItemHovered())
				ImGui::SetTooltip("Open %s; double-click opens the file", use.user.c_str());
			if (ImGui::IsItemHovered() && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left) && openFile)
				openFile(use.relPath, use.line);
			if (codeFont != nullptr)
			{
#if IMGUI_VERSION_NUM >= 19200
				ImGui::PushFont(codeFont, 0.0f);
#else
				ImGui::PushFont(codeFont);
#endif
			}
			for (std::size_t offset = 0; offset < use.lines.size(); ++offset)
			{
				const int number = use.firstLine + static_cast<int>(offset);
				const std::string text = WithoutTabs(use.lines[offset]);
				if (number == use.line)
					ImGui::TextColored(ToVec4(theme.Get(Token::Accent)), "%5d  %s", number, text.c_str());
				else
					ImGui::TextDisabled("%5d  %s", number, text.c_str());
			}
			if (codeFont != nullptr)
				ImGui::PopFont();
			ImGui::Spacing();
			ImGui::PopID();
		}
		ImGui::EndChild();
		if (!openKey.empty())
			Navigate(openKey);
	}

	void GUI_RedSquirrelAtlas::DrawPicture(const RedSquirrelTheme& theme, const AtlasNode& node)
	{
		const auto pictures = PicturesFor(node.item.kind);
		nodePicture = (std::min)(nodePicture, static_cast<int>(pictures.size()) - 1);
		for (int index = 0; index < static_cast<int>(pictures.size()); ++index)
		{
			if (index > 0)
				ImGui::SameLine();
			if (ImGui::RadioButton(pictures[static_cast<std::size_t>(index)].second, nodePicture == index))
			{
				nodePicture = index;
				explainedFor.clear();
			}
		}
		ImGui::SameLine();
		ImGui::SetNextItemWidth(90.0f);
		if (ImGui::SliderInt("##pictureDepth", &depth, 1, 5, "%d steps"))
			explainedFor.clear();
		const char* kind = pictures[static_cast<std::size_t>(nodePicture)].first;
		if (std::string(kind) == "flowchart")
		{
			// From the code the reader already has: no request, the same picture every time.
			const std::string key = Key("symbol", node.item.name);
			if (flowFor != key)
			{
				std::string code;
				for (const std::string& line : node.code)
					code += line + "\n";
				const FunctionFlow flow = BuildFunctionFlow(code, node.codeFirstLine);
				flowFigure = FigureOfFlow(flow);
				flowCanvas = {};
				flowCut = flow.cut || node.codeCut;
				flowFor = key;
			}
			ImGui::TextDisabled("Read top to bottom; branches step right, dashed lines go back to a loop. Click a box to open its line.%s",
				flowCut ? " Long function: the first part is drawn." : "");
			DrawGraphCanvas(theme, flowFigure, flowCanvas, ImGui::GetContentRegionAvail(), true);
			if (flowCanvas.clicked >= 0 && flowCanvas.clicked < static_cast<int>(flowFigure.nodes.size()) && openFile)
			{
				const std::string& detail = flowFigure.nodes[static_cast<std::size_t>(flowCanvas.clicked)].detail;   // "line N"
				openFile(node.item.relPath, std::atoi(detail.c_str() + 5));
			}
			return;
		}
		if (std::string(kind) == "sequence")
		{
			DrawSequence(theme, node);
			return;
		}
		const std::string wanted = std::string(kind) + "\n" + node.item.name;
		if (explainedFor != wanted && !explaining)
		{
			explainedFor = wanted;
			explaining = true;
			bridge.Explain(repoId, kind, node.item.name, depth);
		}
		DrawExplained(theme, 0.7f);
	}

	void GUI_RedSquirrelAtlas::DrawSequence(const RedSquirrelTheme& theme, const AtlasNode& node)
	{
		const std::string wanted = node.item.name + "\n" + std::to_string(depth);
		if (sequenceFor != wanted)
		{
			sequenceFor = wanted;
			sequenceAsked = true;
			sequence = {};
			sequenceError.clear();
			bridge.ReadSequence(repoId, node.item.name, depth);
		}
		if (!sequenceError.empty())
		{
			ImGui::TextColored(ToVec4(theme.Get(Token::Warning)), "%s", sequenceError.c_str());
			return;
		}
		if (sequenceAsked)
		{
			ImGui::TextDisabled("Reading the calls...");
			return;
		}
		if (sequence.messages.empty())
		{
			ImGui::TextDisabled("It calls nothing in the index.");
			return;
		}
		if (ImGui::SmallButton(ICON_FA_COPY "  Copy Mermaid"))
			ImGui::SetClipboardText(sequenceMermaid.c_str());
		ImGui::SameLine();
		ImGui::TextDisabled("Calls in the order the code makes them. Dashed: another thread, a callback or one of several overrides.%s",
			sequence.cut ? " Cut at 60 calls." : "");

		constexpr float laneWidth = 210.0f;
		constexpr float headerHeight = 40.0f;
		constexpr float rowHeight = 26.0f;
		const float width = laneWidth * static_cast<float>(sequence.lanes.size());
		const float height = headerHeight + rowHeight * static_cast<float>(sequence.messages.size() + 1);
		if (!ImGui::BeginChild("##sequence", ImVec2(0, 0), ImGuiChildFlags_Borders, ImGuiWindowFlags_HorizontalScrollbar))
		{
			ImGui::EndChild();
			return;
		}
		const ImVec2 origin = ImGui::GetCursorScreenPos();
		ImDrawList* drawList = ImGui::GetWindowDrawList();
		const ImU32 text = ImGui::GetColorU32(ToVec4(theme.Get(Token::Text)));
		const ImU32 muted = ImGui::GetColorU32(ToVec4(theme.Get(Token::TextMuted)));
		const ImU32 border = ImGui::GetColorU32(ToVec4(theme.Get(Token::Border)));
		const ImU32 fill = ImGui::GetColorU32(ToVec4(theme.Get(Token::Surface2)));
		const ImU32 threadColor = ImGui::GetColorU32(ToVec4(theme.Get(Token::Info)));
		const ImU32 accent = ImGui::GetColorU32(ToVec4(theme.Get(Token::Accent)));
		const auto center = [&](int lane) { return origin.x + laneWidth * (static_cast<float>(lane) + 0.5f); };

		for (std::size_t lane = 0; lane < sequence.lanes.size(); ++lane)
		{
			const SequenceLane& column = sequence.lanes[lane];
			const float left = origin.x + laneWidth * static_cast<float>(lane) + 8.0f;
			drawList->AddRectFilled(ImVec2(left, origin.y), ImVec2(left + laneWidth - 16.0f, origin.y + headerHeight - 10.0f), fill, 4.0f);
			drawList->AddRect(ImVec2(left, origin.y), ImVec2(left + laneWidth - 16.0f, origin.y + headerHeight - 10.0f),
				column.thread ? threadColor : border, 4.0f, 0, column.thread ? 2.0f : 1.0f);
			const std::string label = ShortName(column.name);
			drawList->PushClipRect(ImVec2(left + 4.0f, origin.y), ImVec2(left + laneWidth - 20.0f, origin.y + headerHeight), true);
			drawList->AddText(ImVec2(left + 6.0f, origin.y + 6.0f), column.thread ? threadColor : text, label.c_str());
			drawList->PopClipRect();
			const float x = center(static_cast<int>(lane));
			for (float y = origin.y + headerHeight - 10.0f; y < origin.y + height; y += 8.0f)   // dashed lifeline
				drawList->AddLine(ImVec2(x, y), ImVec2(x, (std::min)(y + 4.0f, origin.y + height)), border);
		}

		std::string openKey;
		for (std::size_t index = 0; index < sequence.messages.size(); ++index)
		{
			const SequenceMessage& message = sequence.messages[index];
			const float y = origin.y + headerHeight + rowHeight * (static_cast<float>(index) + 0.75f);
			const float from = center(message.from);
			const float to = center(message.to);
			const bool dashed = !message.how.empty();
			const ImU32 color = dashed ? threadColor : muted;
			const auto line = [&](ImVec2 start, ImVec2 end)
			{
				if (!dashed)
				{
					drawList->AddLine(start, end, color, 1.5f);
					return;
				}
				const float length = std::sqrt((end.x - start.x) * (end.x - start.x) + (end.y - start.y) * (end.y - start.y));
				for (float at = 0.0f; at < length; at += 9.0f)
				{
					const float stop = (std::min)(at + 5.0f, length);
					drawList->AddLine(ImVec2(start.x + (end.x - start.x) * at / length, start.y + (end.y - start.y) * at / length),
						ImVec2(start.x + (end.x - start.x) * stop / length, start.y + (end.y - start.y) * stop / length), color, 1.5f);
				}
			};
			float labelX = (std::min)(from, to) + 6.0f;
			if (message.from == message.to)
			{
				// A call on the same lane: a small loop to the right.
				line(ImVec2(from, y - 6.0f), ImVec2(from + 26.0f, y - 6.0f));
				line(ImVec2(from + 26.0f, y - 6.0f), ImVec2(from + 26.0f, y + 6.0f));
				line(ImVec2(from + 26.0f, y + 6.0f), ImVec2(from + 4.0f, y + 6.0f));
				drawList->AddTriangleFilled(ImVec2(from, y + 6.0f), ImVec2(from + 7.0f, y + 2.0f), ImVec2(from + 7.0f, y + 10.0f), color);
				labelX = from + 32.0f;
			}
			else
			{
				line(ImVec2(from, y), ImVec2(to, y));
				const float direction = to > from ? -1.0f : 1.0f;
				drawList->AddTriangleFilled(ImVec2(to, y), ImVec2(to + direction * 8.0f, y - 4.0f), ImVec2(to + direction * 8.0f, y + 4.0f), color);
			}
			const std::string label = std::string(static_cast<std::size_t>((message.depth - 1) * 2), ' ') + LastPart(message.target)
				+ (message.how.empty() ? "" : "  (" + message.how + ")");
			const ImVec2 labelSize = ImGui::CalcTextSize(label.c_str());
			const ImVec2 labelAt(labelX, y - labelSize.y - 2.0f);
			ImGui::SetCursorScreenPos(labelAt);
			ImGui::PushID(static_cast<int>(index));
			ImGui::InvisibleButton("##call", ImVec2((std::max)(labelSize.x, 8.0f), labelSize.y));
			const bool hovered = ImGui::IsItemHovered();
			if (ImGui::IsItemClicked())
				openKey = Key("symbol", message.target);
			if (hovered)
			{
				ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
				ImGui::SetTooltip("%s\ncalled at %s:%d\nclick: read it, double-click: open the call", message.target.c_str(),
					message.relPath.c_str(), message.line);
				if (ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left) && openFile)
					openFile(message.relPath, message.line);
			}
			ImGui::PopID();
			drawList->AddText(labelAt, hovered ? accent : text, label.c_str());
		}
		ImGui::SetCursorScreenPos(origin);
		ImGui::Dummy(ImVec2(width, height));
		ImGui::EndChild();
		if (!openKey.empty())
			Navigate(openKey);
	}

	void GUI_RedSquirrelAtlas::DrawOverview(const RedSquirrelTheme& theme)
	{
		if (!loaded)
		{
			ImGui::TextDisabled("%s", message.empty() ? "Loading the atlas..." : message.c_str());
			return;
		}
		if (const AtlasNode* root = Node(Key("repository", "")))
			for (const std::string& fact : root->facts)
				ImGui::TextDisabled("%s", fact.c_str());
		DrawExplainControls();
		if (pictureKind != 0)
		{
			DrawExplained(theme, 0.62f);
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
	}
	void GUI_RedSquirrelAtlas::Explain(const std::string& kind, const std::string& targetName)
	{
		ImGui::SetWindowFocus("###RedSquirrel/Atlas");
		if (kind == "call_flow" || kind == "impact" || kind == "class_tree")
		{
			// A picture of one symbol opens that symbol, on its Picture tab.
			Navigate(Key("symbol", targetName));
			const auto pictures = PicturesFor(kind == "class_tree" ? "class" : "function");
			nodePicture = 0;
			for (int index = 0; index < static_cast<int>(pictures.size()); ++index)
				if (kind == pictures[static_cast<std::size_t>(index)].first)
					nodePicture = index;
			tab = Tab::Picture;
			selectTab = true;
			explainedFor = kind + std::string("\n") + targetName;
			explaining = true;
			bridge.Explain(repoId, kind, targetName, depth);
			return;
		}
		trailAt = 0;   // the other pictures live on the repository's page
		pictureKind = 0;   // the module map, unless the kind names another picture
		for (int index = 0; index < static_cast<int>(std::size(kExplainKinds)); ++index)
			if (kind == kExplainKinds[index])
				pictureKind = index + 1;
		std::snprintf(target.data(), target.size(), "%s", targetName.c_str());
		if (repoId.empty() || pictureKind == 0)
			return;
		explaining = true;
		explainedFor = kind + std::string("\n") + targetName;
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

	void GUI_RedSquirrelAtlas::DrawExplained(const RedSquirrelTheme& theme, float canvasShare)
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
			ImGui::TextDisabled("Pick a picture and a target, then Show. Or open a class or function in the tree.");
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
		ImGui::TextDisabled("Click a box to read it. Dashed arrows are inferred.");

		const ImVec2 available = ImGui::GetContentRegionAvail();
		DrawGraphCanvas(theme, explainFigure, explainCanvas, ImVec2(available.x, available.y * canvasShare), true);
		// Boxes of functions and classes open in the reader; files open in the code viewer.
		const bool symbols = explained.kind == "call_flow" || explained.kind == "impact" || explained.kind == "class_tree";
		const auto open = [&](const ExplainNode& node) {
			if (symbols && !node.id.empty())
				Navigate(Key("symbol", node.id));
			else if (openFile && !node.relPath.empty())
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

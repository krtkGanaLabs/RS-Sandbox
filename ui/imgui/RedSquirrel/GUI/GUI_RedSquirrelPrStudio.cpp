#include "RedSquirrelSlowScope.h"
#include "RedSquirrelUiBackground.h"
#include "GUI_RedSquirrelPrStudio.h"
#include <chrono>

#include <algorithm>
#include <fstream>
#include <sstream>

#include "GUI_RedSquirrelBlocks.h"
#include "GUI_RedSquirrelMarkdown.h"
#include "GUI_RedSquirrelThemeRuntime.h"
#include "GUI_RedSquirrelWidgets.h"
#include "GUI_RedSquirrelIcons.h"
#include "IconsFontAwesome7.h"
#include "RedSquirrelMarkdown.h"
#include "RedSquirrelGuidelines.h"
#include "RedSquirrelPaths.h"
#include "RedSquirrelReportFiles.h"
#include "RedSquirrelPrNodes.h"
#include "RedSquirrelUserData.h"
#include "imgui.h"

namespace redsquirrel
{
	// A small icon in a tone drawn as its own text; the paragraph that follows stays on its line.
	static void LeadIcon(const RedSquirrelTheme& theme, const char* icon, Token tone)
	{
		ImGui::PushStyleColor(ImGuiCol_Text, ToVec4(theme.Get(tone)));
		ImGui::TextUnformatted(icon);
		ImGui::PopStyleColor();
		ImGui::SameLine(0.0f, theme.metrics.Space(2));
	}

	namespace
	{
		constexpr int kWindowTokens = 32000;   // the meter's full bar: a comfortable prompt for the models in use

		int Resize(ImGuiInputTextCallbackData* data)
		{
			if (data->EventFlag == ImGuiInputTextFlags_CallbackResize)
			{
				auto* text = static_cast<std::string*>(data->UserData);
				text->resize(static_cast<std::size_t>(data->BufTextLen));
				data->Buf = text->data();
			}
			return 0;
		}

		bool TextBox(const char* id, std::string& text, float height)
		{
			return ImGui::InputTextMultiline(id, text.data(), text.capacity() + 1, ImVec2(-1.0f, height), ImGuiInputTextFlags_CallbackResize, Resize, &text);
		}

		// The packet's cards without a copy of their text: the cards can hold the whole diff and its callers, and several
		// functions read them every frame.
		const nlohmann::json& CardsOf(const nlohmann::json& packet)
		{
			static const nlohmann::json none = nlohmann::json::array();
			const auto found = packet.is_object() ? packet.find("cards") : packet.end();
			return ((packet.is_object() && found != packet.end() && found->is_array()) ? *found : none);
		}

		std::string ReadAll(const std::filesystem::path& file)
		{
			std::ifstream stream(file, std::ios::binary);
			std::ostringstream text;
			text << stream.rdbuf();
			return text.str();
		}

		std::string Grouped(int number)
		{
			std::string text = std::to_string(number);
			for (int at = static_cast<int>(text.size()) - 3; at > 0; at -= 3)
				text.insert(static_cast<std::size_t>(at), ",");
			return text;
		}
	}

	void GUI_RedSquirrelPrStudio::SetRoot(const std::filesystem::path& folder)
	{
		if (root == folder)
			return;
		root = folder;
		flowsLoaded = false;
		requestedKey.clear();
		guideRules = DefaultRules();   // the new repository's cards are read at the next Draw
		guideWatch.Reset();
	}

	void GUI_RedSquirrelPrStudio::LoadFlows()
	{
		TakeFlows(LoadPrFlows(root));
	}

	// The flows are read on the background queue by the first Draw (LoadPrFlows also writes the built-in flow files).
	void GUI_RedSquirrelPrStudio::StartLoadFlows()
	{
		if (flowsLoading)
			return;
		flowsLoading = true;
		UiBackground::Instance().Post([this, folder = root]
		{
			std::vector<PrFlow> loaded = LoadPrFlows(folder);
			UiBackground::Instance().ToUi([this, folder, loaded = std::move(loaded)]() mutable
			{
				flowsLoading = false;
				if (folder == root && !flowsLoaded)   // another repository meanwhile: the next Draw asks again
					TakeFlows(std::move(loaded));
			});
		});
	}

	void GUI_RedSquirrelPrStudio::TakeFlows(std::vector<PrFlow> loaded)
	{
		flows = std::move(loaded);
		for (const PrFlow& taken : presetFlows)   // presets picked as packet flows stay in the list
		{
			const auto same = std::find_if(flows.begin(), flows.end(), [&](const PrFlow& other) { return (other.name == taken.name); });
			if (same == flows.end())
				flows.push_back(taken);
		}
		flowsLoaded = true;
		flowIndex = (std::min)(flowIndex, static_cast<int>(flows.size()) - 1);
	}

	void GUI_RedSquirrelPrStudio::Request(const std::string& branch, int prId)
	{
		const PrFlow& flow = flows[static_cast<std::size_t>(flowIndex)];
		const std::string tags = JoinTagList(edit.guidelineTags);
		const std::string key = branch + "|" + std::to_string(prId) + "|" + flow.name + "|" + std::to_string(depth) + "|" + tags;
		if (key == requestedKey)
			return;
		requestedKey = key;
		waiting = true;
		waitingSince = std::chrono::steady_clock::now();
		error.clear();
		Json arguments = { { "branch", branch }, { "pr", prId }, { "flow", flow.name }, { "depth", depth == 1 ? "full" : "small" }, { "with_cards", true } };
		if (!edit.guidelineTags.empty())
			arguments["guideline_tags"] = edit.guidelineTags;   // the tags as the person picked them, saved or not
		bridge.RunCommand("pr_context", arguments, "prctx:" + key);
	}

	void GUI_RedSquirrelPrStudio::OnEvent(const Event& event)
	{
		if (event.type != EventType::CommandRun || event.ctxStr.rfind("prctx:", 0) != 0)
			return;
		if (event.ctxStr.substr(6) != requestedKey)
			return;   // an answer to an older ask
		waiting = false;
		if (!event.ok)
		{
			error = event.error;
			packet = nullptr;
			return;
		}
		packet = event.payload;
		cardOn.clear();
		for (const Json& card : CardsOf(packet))
			cardOn[card.value("id", std::string())] = card.value("on", false);
	}

	std::string GUI_RedSquirrelPrStudio::PacketTextNow() const
	{
		std::vector<PacketCard> cards;
		for (const Json& entry : CardsOf(packet))
		{
			PacketCard card;
			card.id = entry.value("id", std::string());
			card.title = entry.value("title", std::string());
			card.text = card.id == "header" ? edit.header : entry.value("text", std::string());
			const auto on = cardOn.find(card.id);
			card.on = on != cardOn.end() && on->second;
			cards.push_back(std::move(card));
		}
		return PacketText(edit, cards);
	}

	int GUI_RedSquirrelPrStudio::TokensNow() const
	{
		int tokens = EstimateTokens(edit.footer);
		for (const Json& entry : CardsOf(packet))
		{
			const std::string id = entry.value("id", std::string());
			const auto on = cardOn.find(id);
			if (on == cardOn.end() || !on->second)
				continue;
			tokens += id == "header" ? EstimateTokens(edit.header) : id == "extra" ? EstimateTokens(edit.extra) : entry.value("tokens", 0);
		}
		return tokens;
	}

	nlohmann::json GUI_RedSquirrelPrStudio::ExportJson(const std::string& branch, const std::string& base, const std::string& made) const
	{
		std::vector<std::pair<std::string, std::string>> sections;
		std::string header;
		for (const Json& entry : CardsOf(packet))
		{
			const std::string id = entry.value("id", std::string());
			const auto on = cardOn.find(id);
			if (on == cardOn.end() || !on->second)
				continue;
			if (id == "header")
				header = edit.header;
			else if (id == "extra")
			{
				if (!edit.extra.empty())
					sections.emplace_back(entry.value("title", std::string()), edit.extra);
			}
			else
				sections.emplace_back(entry.value("title", std::string()), entry.value("text", std::string()));
		}
		Json out = PacketDocument(branch, base, edit.name, header, sections, edit.footer, made);
		out["version"] = 2;
		out["depth"] = packet.value("depth", std::string("small"));
		out["tokens"] = TokensNow();
		for (const char* key : { "contents", "notIncluded", "nameOnly" })
			if (packet.contains(key))
				out[key] = packet[key];
		return out;
	}

	// The files are written on the UiBackground worker (folders, the atomic write, .git/info/exclude): never in the frame of the click.
	// The notice says "Writing ..." until the result comes back.
	void GUI_RedSquirrelPrStudio::Deliver(const std::string& branch, int prId, bool promptFile, bool contextFile)
	{
		const std::string id = packet.value("id", PacketId(prId, branch));
		notice = "Writing the packet ...";
		UiBackground::Instance().Post([this, folder = root, id, text = PacketTextNow(), promptFile, contextFile]
		{
			std::string problem;
			const std::vector<std::filesystem::path> written = DeliverFiles(folder, id, text, promptFile, contextFile, problem);
			UiBackground::Instance().ToUi([this, folder, notice = DeliverNotice(written, problem, promptFile)]
			{
				if (folder == root)   // another repository meanwhile: its notice is not this one's
					this->notice = notice;
			});
		});
	}

	std::string GUI_RedSquirrelPrStudio::SelectFlow(const std::string& name)
	{
		if (!flowsLoaded)
			LoadFlows();
		for (std::size_t at = 0; at < flows.size(); ++at)
			if (flows[at].name.size() == name.size() && std::equal(name.begin(), name.end(), flows[at].name.begin(), [](char left, char right) { return (std::tolower(static_cast<unsigned char>(left)) == std::tolower(static_cast<unsigned char>(right))); }))
			{
				flowIndex = static_cast<int>(at);
				return {};
			}
		return "No playbook called " + name;
	}

	void GUI_RedSquirrelPrStudio::SetDepth(bool full)
	{
		depth = full ? 1 : 0;
		requestedKey.clear();
	}

	// The four deliveries, for the buttons and for the ui action alike.
	std::string GUI_RedSquirrelPrStudio::DeliverNow(const std::string& how)
	{
		if (!packet.is_object())
			return "There is no packet to deliver yet";
		if (how == "mcp")
			showMcp = !showMcp;
		else if (how == "prompt_file")
			Deliver(shownBranch, shownPr, true, false);
		else if (how == "context_file")
			Deliver(shownBranch, shownPr, false, true);
		else if (how == "clipboard")
		{
			ImGui::SetClipboardText(PacketTextNow().c_str());
			notice = "Copied the packet to the clipboard.";
		}
		else
			return "Unknown delivery " + how;
		return {};
	}

	std::vector<std::string> GUI_RedSquirrelPrStudio::FlowNames()
	{
		if (!flowsLoaded)   // the UI state asks every frame: read on the background queue, never here (LoadPrFlows writes files)
		{
			StartLoadFlows();
			return {};
		}
		std::vector<std::string> names;
		for (const PrFlow& flow : flows)
			names.push_back(flow.name);
		return names;
	}

	void GUI_RedSquirrelPrStudio::Draw(const RedSquirrelTheme& theme, const std::string& branch, int prId)
	{
		shownBranch = branch;
		shownPr = prId;
		if (!flowsLoaded)
		{
			StartLoadFlows();
			EmptyState(theme, ICON_FA_SPINNER, "Reading the packet playbooks...");
			return;
		}
		BeginCardColumns(theme, "##packetTop");
		NextCardCell();
		const bool flowCard = BeginSectionCard(theme, "##packetFlow", "Packet playbook",
			{ HeaderChip{ depth == 1 ? "Full depth" : "Small depth", ChipState::Info } }, icons::Parts);
		if (flowCard)
		{
			DrawFlowPicker(theme);
			DrawPresetPicker(theme);
		}
		const PrFlow& picked = flows[static_cast<std::size_t>(flowIndex)];
		if (editFor != picked.name)
		{
			edit = picked;
			editFor = picked.name;
			requestedKey.clear();
		}
		if (flowCard)
		{
			GroupSeparator(theme);
			DrawGuidelineTags(theme);
		}
		EndSectionCard();
		Request(branch, prId);
		NextCardCell();
		if (packet.is_object())
		{
			const SlowScope slowDeliver("studio: deliver");
			DrawDeliver(theme, branch, prId);   // beside the flow, above the cards, so it stays in reach
		}
		EndCardColumns();
		ImGui::Dummy(ImVec2(0.0f, theme.metrics.Space(2)));
		if (waiting)
			EmptyState(theme, ICON_FA_SPINNER, "Gathering context: the diff, both sides of each changed function, callers, callees...");
		if (waiting && std::chrono::steady_clock::now() - waitingSince > std::chrono::seconds(30))
		{
			LeadIcon(theme, icons::Warning, Token::Warning);
			TextColoredWrapped(ToVec4(theme.Get(Token::Warning)), "This is a big change and takes longer; the page stays usable and shows what was read if the time runs out.");
		}
		if (!error.empty())
		{
			LeadIcon(theme, icons::Failed, Token::Warning);
			TextColoredWrapped(ToVec4(theme.Get(Token::Warning)), "%s", error.c_str());
		}
		if (packet.is_object() && packet.value("partial", false))
		{
			LeadIcon(theme, icons::Warning, Token::Warning);
			TextColoredWrapped(ToVec4(theme.Get(Token::Warning)), "Partial context: %d of %d changed files were read in the time allowed.",
				packet.value("filesRead", 0), packet.value("filesTotal", 0));
		}
		if (!packet.is_object())
			return;
		{
			const SlowScope slowCards("studio: cards");
			DrawCards(theme);
		}
		ImGui::Dummy(ImVec2(0.0f, theme.metrics.Space(4)));
	}

	void GUI_RedSquirrelPrStudio::SetGuidelineTags(const std::vector<std::string>& tags)
	{
		if (flows.empty())
			LoadFlows();
		if (editFor.empty() && !flows.empty())
		{
			edit = flows[static_cast<std::size_t>(flowIndex)];
			editFor = edit.name;
		}
		edit.guidelineTags = ParseTagList(JoinTagList(tags));
		requestedKey.clear();
	}

	// Which guideline cards the packet's Guidelines card takes: a chip per tag of the team's cards, none picked for all.
	void GUI_RedSquirrelPrStudio::DrawGuidelineTags(const RedSquirrelTheme& theme)
	{
		// The rules are read on the background queue when a rules file changed; the chips show the last ones meanwhile.
		if (!root.empty() && !guideLoading && guideWatch.Changed(root))
		{
			guideLoading = true;
			UiBackground::Instance().Post([this, folder = root]
			{
				RuleSet loaded = LoadRules(folder, UserDataFolder());
				UiBackground::Instance().ToUi([this, folder, loaded = std::move(loaded)]() mutable
				{
					guideLoading = false;
					if (folder == root)
						guideRules = std::move(loaded);
					else
						guideWatch.Reset();   // another repository meanwhile: read again
				});
			});
		}
		const std::vector<std::string> tags = GuidelineTags(guideRules);
		KeyLabel(theme, "Guideline tags");
		if (tags.empty())
		{
			ImGui::AlignTextToFramePadding();
			LeadIcon(theme, icons::Note, Token::TextMuted);
			TextDisabledWrapped("no guideline cards yet: the Guidelines card has the pinned page alone (.redsquirrel/rules.json, docs/rules/Guidelines.md)");
			return;
		}
		std::vector<std::string> picked = edit.guidelineTags;
		for (const std::string& tag : tags)
		{
			const bool on = std::find(picked.begin(), picked.end(), tag) != picked.end();
			if (SecondaryButton(theme, ((on ? ICON_FA_CHECK "  " : "") + tag + "##guidelineTag").c_str()))
			{
				if (on)
					picked.erase(std::remove(picked.begin(), picked.end(), tag), picked.end());
				else
					picked.push_back(tag);
				SetGuidelineTags(picked);
			}
			ImGui::SameLine();
		}
		const char* hint = picked.empty() ? "none picked: every card" : "Export playbook keeps them";
		if (ImGui::GetContentRegionAvail().x < ImGui::CalcTextSize(hint).x)
			ImGui::NewLine();   // no room beside the chips: the hint goes under them, whole
		ImGui::AlignTextToFramePadding();
		TextDisabledWrapped("%s", hint);
	}

	FlowPresetLibrary* GUI_RedSquirrelPrStudio::Presets()
	{
		return presetLoader.Library(bridge.Session());   // read on a worker: null until it is done
	}

	std::string GUI_RedSquirrelPrStudio::PickPreset(const std::string& id)
	{
		FlowPresetLibrary* library = presetLoader.LibraryNow(bridge.Session());   // a pick waits for the presets
		const std::optional<PresetEntry> entry = library != nullptr ? library->Find(id) : std::nullopt;
		if (!entry)
			return ("No preset " + id);
		if (entry->stage == "future")
			return "This preset is for later; it is not ready to run";
		presetPicked = id;
		// A preset built on a PR prompt step is a packet flow: the cards, depth and deliveries below work with it.
		const std::unique_ptr<FlowGraph> graph = library->Load(id);
		std::optional<PrFlow> packetFlow = graph ? PrFlowFromGraph(*graph) : std::nullopt;
		if (packetFlow)
		{
			packetFlow->name = "Preset · " + entry->name;
			const auto same = std::find_if(presetFlows.begin(), presetFlows.end(), [&](const PrFlow& other) { return (other.name == packetFlow->name); });
			if (same == presetFlows.end())
				presetFlows.push_back(*packetFlow);
			LoadFlows();
			const std::string problem = SelectFlow(packetFlow->name);
			notice = problem.empty() ? "Packet playbook from the preset " + entry->name : problem;
			return problem;
		}
		if (!openPreset)
			return "This preset is not a packet playbook; open it in Playbooks";
		openPreset(id);
		notice = "Opened " + entry->name + " in Playbooks";
		return {};
	}

	// Beside the packet flows, the beta presets by section (PR first): a pick takes a packet flow, or opens it in Flows.
	void GUI_RedSquirrelPrStudio::DrawPresetPicker(const RedSquirrelTheme& theme)
	{
		FlowPresetLibrary* library = Presets();
		if (library == nullptr)
			return;
		std::vector<PresetEntry> ready;
		for (const PresetEntry& entry : library->List())
			if (entry.stage != "future")
				ready.push_back(entry);
		if (ready.empty())
			return;
		// PR presets first, then the other sections as the library has them.
		std::stable_sort(ready.begin(), ready.end(), [](const PresetEntry& left, const PresetEntry& right)
		{
			return ((left.section == "PR" ? 0 : 1) < (right.section == "PR" ? 0 : 1));
		});
		const auto picked = std::find_if(ready.begin(), ready.end(), [&](const PresetEntry& entry) { return (entry.id == presetPicked); });
		KeyLabel(theme, "Presets");
		ImGui::SetNextItemWidth(theme.metrics.Scaled(360.0f));
		if (ImGui::BeginCombo("##prPreset", picked != ready.end() ? picked->name.c_str() : "Pick a beta preset"))
		{
			std::string section;
			for (const PresetEntry& entry : ready)
			{
				if (entry.section != section)
				{
					section = entry.section;
					ImGui::SeparatorText(section.c_str());
				}
				const std::string label = entry.name + (entry.needsModel ? "  (needs a model)" : "") + "##preset" + entry.id;
				if (MotionSelectable(label.c_str(), entry.id == presetPicked))
					PickPreset(entry.id);
				if (ImGui::IsItemHovered() && !entry.purpose.empty())
					ImGui::SetTooltip("%s", entry.purpose.c_str());
			}
			ImGui::EndCombo();
		}
		if (picked != ready.end() && openPreset)
		{
			ImGui::SameLine();
			if (SecondaryButton(theme, ICON_FA_DIAGRAM_PROJECT "  Open in Playbooks##prPresetOpen"))
				openPreset(picked->id);
		}
	}

	void GUI_RedSquirrelPrStudio::DrawFlowPicker(const RedSquirrelTheme& theme)
	{
		std::vector<std::string> names;
		for (const PrFlow& flow : flows)
			names.push_back(flow.name);
		std::vector<const char*> labels;
		for (const std::string& name : names)
			labels.push_back(name.c_str());
		KeyLabel(theme, "Playbook");
		SegmentedControl(theme, "##prFlow", labels.data(), static_cast<int>(labels.size()), &flowIndex);
		KeyLabel(theme, "Depth");
		static const char* const depths[] = { "Small", "Full" };
		int pickedDepth = depth;
		if (SegmentedControl(theme, "##prDepth", depths, 2, &pickedDepth, theme.metrics.Scaled(180.0f)))
			SetDepth(pickedDepth == 1);
		KeyLabel(theme, "Playbook file");
		if (SecondaryButton(theme, ICON_FA_FILE_EXPORT "  Export playbook"))
		{
			std::string problem;
			if (SavePrFlow(root, edit.name.empty() ? flows[static_cast<std::size_t>(flowIndex)] : edit, problem))
			{
				notice = "Saved " + ToUtf8(PrFlowsFolder(root)) + " (shared with the team once committed)";
				const std::string keep = edit.name;
				LoadFlows();
				for (std::size_t at = 0; at < flows.size(); ++at)
					if (flows[at].name == keep)
						flowIndex = static_cast<int>(at);
			}
			else
				notice = problem;
		}
		ImGui::SameLine();
		if (SecondaryButton(theme, ICON_FA_FILE_IMPORT "  Import playbook"))
			importOpen = !importOpen;
		if (importOpen)
		{
			ImGui::SetNextItemWidth(theme.metrics.Scaled(420.0f));
			ImGui::InputTextWithHint("##importFlowPath", "Path of a playbook .xml file", importPath.data(), importPath.capacity() + 1, ImGuiInputTextFlags_CallbackResize, Resize, &importPath);
			ImGui::SameLine();
			if (SecondaryButton(theme, "Import##flowfile"))
			{
				std::string problem;
				const std::string text = ReadAll(FromUtf8(importPath));
				if (const std::optional<PrFlow> flow = PrFlowFromXml(text, problem))
				{
					if (SavePrFlow(root, *flow, problem))
					{
						notice = "Imported " + flow->name + " into " + ToUtf8(PrFlowsFolder(root));
						LoadFlows();
						importOpen = false;
					}
					else
						notice = problem;
				}
				else
					notice = problem;
			}
		}
		if (!notice.empty() && (notice.rfind("Saved", 0) == 0 || notice.rfind("Imported", 0) == 0 || notice.rfind("Not a", 0) == 0))
			TextDisabledWrapped("%s", notice.c_str());
	}

	void GUI_RedSquirrelPrStudio::DrawCards(const RedSquirrelTheme& theme)
	{
		const Json& cards = CardsOf(packet);
		int switchedOn = 0;
		for (const Json& entry : cards)
			switchedOn += cardOn[entry.value("id", std::string())] ? 1 : 0;
		// One tidy list: switch and title at the left, the token count in a fixed column, Show/Hide at the right edge.
		if (BeginSectionCard(theme, "##packetCards", "Cards",
			{ HeaderChip{ std::to_string(switchedOn) + " of " + std::to_string(cards.size()) + " on", ChipState::Info } }, icons::Rules))
		{
			const float buttonWidth = ImGui::CalcTextSize("Show").x + theme.metrics.Scaled(24.0f);
			bool first = true;
			for (const Json& entry : cards)
			{
				const std::string id = entry.value("id", std::string());
				ImGui::PushID(id.c_str());
				if (!first)
					GroupSeparator(theme, true);
				first = false;
				bool on = cardOn[id];
				if (ImGui::Checkbox((entry.value("title", std::string()) + "##on").c_str(), &on))
					cardOn[id] = on;
				const int cardTokens = id == "header" ? EstimateTokens(edit.header) : id == "extra" ? EstimateTokens(edit.extra) : entry.value("tokens", 0);
				const float rowRight = ImGui::GetWindowContentRegionMax().x;
				const std::string count = Grouped(cardTokens) + " tokens";
				ImGui::SameLine();
				ImGui::SetCursorPosX(rowRight - buttonWidth - theme.metrics.Space(2) - ImGui::CalcTextSize(count.c_str()).x);
				ImGui::AlignTextToFramePadding();
				ImGui::PushStyleColor(ImGuiCol_Text, ToVec4(theme.Get(on ? Token::TextSecondary : Token::TextMuted)));
				ImGui::TextUnformatted(count.c_str());
				ImGui::PopStyleColor();
				ImGui::SameLine();
				ImGui::SetCursorPosX(rowRight - buttonWidth);
				bool& open = cardOpen[id];
				if (SecondaryButton(theme, open ? "Hide##card" : "Show##card"))
					open = !open;
				if (open)
				{
					ImGui::Dummy(ImVec2(0.0f, theme.metrics.Space(1)));
					if (id == "header")
						TextBox("##editHeader", edit.header, ImGui::GetTextLineHeight() * 3.4f);
					else if (id == "extra")
					{
						TextBox("##editExtra", edit.extra, ImGui::GetTextLineHeight() * 3.4f);
						SectionLabel(theme, "Footer prompt, always last");
						TextBox("##editFooter", edit.footer, ImGui::GetTextLineHeight() * 3.4f);
					}
					else
					{
						std::string text = entry.value("text", std::string());
						if (text.size() > 9000)
							text = text.substr(0, 9000) + "\n\n... (shown cut; the packet has all of it)";
						if (ImGui::BeginChild("##cardText", ImVec2(0.0f, theme.metrics.Scaled(240.0f)), ImGuiChildFlags_Borders))
							DrawMarkdown(theme, ParseMarkdown(text), ImGui::GetContentRegionAvail().x, codeFont);
						ImGui::EndChild();
					}
				}
				ImGui::PopID();
			}
		}
		EndSectionCard();
		// The table of contents and what the budget cut, from the packet's own data.
		const int cut = static_cast<int>(packet.value("notIncluded", Json::array()).size());
		const int items = static_cast<int>(packet.value("contents", Json::array()).size());
		ImGui::Dummy(ImVec2(0.0f, theme.metrics.Space(1)));
		LeadIcon(theme, icons::Note, Token::TextMuted);
		TextDisabledWrapped("Gather Context: %d %s with path:line, %d left out for the token budget, %d name-only hits.", items, (items == 1 ? "item" : "items"), cut,
			static_cast<int>(packet.value("nameOnly", Json::array()).size()));
	}

	void GUI_RedSquirrelPrStudio::DrawDeliver(const RedSquirrelTheme& theme, const std::string& branch, int prId)
	{
		if (BeginSectionCard(theme, "##deliver", "Deliver", { HeaderChip{ "about " + Grouped(TokensNow()) + " tokens", ChipState::Info } }, icons::Run))
		{
			const int tokens = TokensNow();
			ThinProgress(theme, static_cast<float>(tokens) / static_cast<float>(kWindowTokens),
				("about " + Grouped(tokens) + " tokens of " + Grouped(kWindowTokens)).c_str());
			ImGui::Spacing();
			LeadIcon(theme, icons::Tip, Token::Info);
			TextDisabledWrapped("All four carry the same text: the cards that are switched on, between the prompts.");
			if (SecondaryButton(theme, ICON_FA_PLUG "  MCP"))
				DeliverNow("mcp");
			ImGui::SameLine();
			if (SecondaryButton(theme, ICON_FA_FILE_CODE "  Prompt file"))
				DeliverNow("prompt_file");
			ImGui::SameLine();
			if (SecondaryButton(theme, ICON_FA_FILE_LINES "  Context file"))
				DeliverNow("context_file");
			ImGui::SameLine();
			if (SecondaryButton(theme, ICON_FA_CLIPBOARD "  Clipboard"))
				DeliverNow("clipboard");
			const std::string id = packet.value("id", PacketId(prId, branch));
			GroupSeparator(theme);
			KeyValue(theme, "Prompt path", PromptFileRelPath(id), codeFont);
			KeyValue(theme, "Context path", ContextFileRelPath(id), codeFont);
			if (showMcp)
			{
				const Json args = { { "branch", branch }, { "flow", edit.name }, { "depth", depth == 1 ? "full" : "small" } };
				const std::string call = "pr_context " + args.dump();
				ImGui::Spacing();
				LeadIcon(theme, icons::Tip, Token::Info);
				TextDisabledWrapped("Ask your agent (Copilot agent mode, Claude) to call this tool of the RedSquirrel MCP server:");
				ImGui::TextUnformatted("Tool: pr_context");
				ImGui::TextUnformatted(("Args: " + args.dump()).c_str());
				if (SecondaryButton(theme, ICON_FA_COPY "  Copy tool call"))
				{
					ImGui::SetClipboardText(call.c_str());
					notice = "Copied the tool call.";
				}
				LeadIcon(theme, icons::Note, Token::TextMuted);
				TextDisabledWrapped("It returns this packet with the prompts of the playbook as saved in .redsquirrel/flows/pr (the card switches here are not sent).");
			}
			if (!notice.empty() && notice.rfind("Saved", 0) != 0 && notice.rfind("Imported", 0) != 0 && notice.rfind("Not a", 0) != 0)
			{
				LeadIcon(theme, icons::Note, Token::TextMuted);
				TextDisabledWrapped("%s", notice.c_str());
			}
		}
		EndSectionCard();
	}
}

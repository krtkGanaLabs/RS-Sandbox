#include "RedSquirrelSlowScope.h"
#include "GUI_RedSquirrelAtlas.h"
#include "RedSquirrelReadingOrder.h"

#include <algorithm>
#include <cstdio>
#include <fstream>
#include <map>
#include <set>
#include <sstream>

#include "GUI_RedSquirrelMarkdown.h"
#include "RedSquirrelUiBackground.h"
#include "GUI_RedSquirrelBlocks.h"
#include "GUI_RedSquirrelWidgets.h"
#include "GUI_RedSquirrelThemeRuntime.h"
#include "IconsFontAwesome7.h"
#include "RedSquirrelCapabilities.h"
#include "RedSquirrelPaths.h"
#include "RedSquirrelStaticChecks.h"
#include "RedSquirrelUserData.h"
#include "RedSquirrelWalkTree.h"
#include "RedSquirrelWorkState.h"
#include "imgui.h"

namespace redsquirrel
{
	namespace
	{
		std::vector<std::string> SplitList(const std::string& text)
		{
			// "A, B, C" as names; the key classes of a part come this way.
			std::vector<std::string> names;
			std::stringstream stream(text);
			std::string name;
			while (std::getline(stream, name, ','))
			{
				const std::size_t first = name.find_first_not_of(' ');
				const std::size_t last = name.find_last_not_of(' ');
				if (first != std::string::npos)
					names.push_back(name.substr(first, last - first + 1));
			}
			return names;
		}

		std::string ReadText(const std::filesystem::path& file)
		{
			std::ifstream stream(file, std::ios::binary);
			std::stringstream buffer;
			buffer << stream.rdbuf();
			return buffer.str();
		}

		std::vector<std::pair<std::string, int>> MostFirst(const std::map<std::string, int>& counts, std::size_t most)
		{
			std::vector<std::pair<std::string, int>> sorted(counts.begin(), counts.end());
			std::stable_sort(sorted.begin(), sorted.end(), [](const auto& left, const auto& right) { return left.second > right.second; });
			if (sorted.size() > most)
				sorted.resize(most);
			return sorted;
		}

		// A count with a bar after its label, the bar as long as its share of the largest.
		void CountBar(const RedSquirrelTheme& theme, const std::string& label, int count, int largest, Token tone, float labelWidth)
		{
			const ImVec2 origin = ImGui::GetCursorScreenPos();
			const float lineHeight = ImGui::GetTextLineHeight();
			ImGui::TextUnformatted(label.c_str());
			ImGui::SameLine(labelWidth);
			const float barSpace = (std::max)(ImGui::GetContentRegionAvail().x - theme.metrics.Scaled(60.0f), theme.metrics.Scaled(40.0f));
			const float share = largest > 0 ? static_cast<float>(count) / static_cast<float>(largest) : 0.0f;
			const ImVec2 barMin(ImGui::GetCursorScreenPos().x, origin.y + lineHeight * 0.25f);
			ImDrawList* drawList = ImGui::GetWindowDrawList();
			drawList->AddRectFilled(barMin, ImVec2(barMin.x + barSpace, barMin.y + lineHeight * 0.5f), ToU32(theme.Get(Token::Surface2)), lineHeight * 0.25f);
			drawList->AddRectFilled(barMin, ImVec2(barMin.x + (std::max)(barSpace * share, 2.0f), barMin.y + lineHeight * 0.5f), ToU32(theme.Get(tone)), lineHeight * 0.25f);
			ImGui::Dummy(ImVec2(barSpace, lineHeight));
			ImGui::SameLine();
			ImGui::Text("%d", count);
		}

		[[maybe_unused]] Token SeverityTone(const std::string& severity)
		{
			if (severity == "error")
				return Token::Error;
			if (severity == "warning")
				return Token::Warning;
			return Token::Info;
		}
	}

	void GUI_RedSquirrelAtlas::DrawSectionSwitch(const RedSquirrelTheme& theme)
	{
		static const char* const labels[] = { ICON_FA_MAP "  Atlas", ICON_FA_ROUTE "  Walkthrough", ICON_FA_CODE "  Code view",
			ICON_FA_CHART_COLUMN "  Survey", ICON_FA_BOOK_OPEN "  Wiki" };
		const float wanted = theme.metrics.Scaled(560.0f);
		static const char* const names[] = { "atlas", "walkthrough", "code", "survey", "wiki" };
		// Walkthrough and Wiki are Labs pages: shown with Settings > "Show Labs pages" (show_labs), or while one of them is the page shown
		// (code.section section=walkthrough|wiki lands there without the setting).
		const bool labsOn = RedSquirrelCapabilities::Setting("show_labs") == "yes" || section == SectionWalkthrough || section == SectionWiki;
		const char* shownLabels[SectionCount] = {};
		int shownSections[SectionCount] = {};
		int shownCount = 0;
		int shownSelected = 0;
		for (int which = 0; which < SectionCount; ++which)
		{
			if (!labsOn && (which == SectionWalkthrough || which == SectionWiki))
				continue;
			if (which == section)
				shownSelected = shownCount;
			shownLabels[shownCount] = labels[which];
			shownSections[shownCount] = which;
			++shownCount;
		}
		const float tabsWanted = shownCount < SectionCount ? wanted * static_cast<float>(shownCount) / static_cast<float>(SectionCount) : wanted;
		int picked = shownSelected;
		if (SegmentedControl(theme, "##codeSections", shownLabels, shownCount, &picked, (std::min)(tabsWanted, ImGui::GetContentRegionAvail().x)) &&
			picked != shownSelected)
		{
			const int target = shownSections[picked];
			ChooseVia(uiCall, "code.section", { { "section", names[target] } }, [&] { section = target; });
		}
		ImGui::Dummy(ImVec2(0.0f, theme.metrics.Space(1)));
	}

	// Walkthrough: a reading path through the repository, one main part per step, in the overview's order.

	void GUI_RedSquirrelAtlas::LoadWalk()
	{
		if (walkFor == repoId)
			return;
		walkFor = repoId;
		walkDone.clear();
		walkStep = 0;
		// UserData/walkthrough.json per repository; the autosave held it before, so it is read from there once.
		Json saved = UserDataStore::Instance().At("walkthrough", { "repositories", repoId });
		if (!saved.is_object())
			saved = WorkState::Instance().Get("walkthrough");
		if (!saved.is_object())
			return;
		if (const auto done = saved.find("done"); done != saved.end() && done->is_array())
			for (const Json& name : *done)
				if (name.is_string())
					walkDone.insert(name.get<std::string>());
		walkStep = static_cast<std::size_t>((std::max)(0, saved.value("at", 0)));
	}

	void GUI_RedSquirrelAtlas::KeepWalk()
	{
		Json done = Json::array();
		for (const std::string& name : walkDone)
			done.push_back(name);
		const Json kept = { { "done", done }, { "at", static_cast<int>(walkStep) } };
		UserDataStore::Instance().SetAt("walkthrough", { "repositories", repoId }, kept);
	}

	void GUI_RedSquirrelAtlas::DrawWalkthrough(const RedSquirrelTheme& theme)
	{
		LoadWalk();
		const AtlasPage* overview = Page(Key("overview", ""));
		if (overview == nullptr)
		{
			WaitingSpec waiting;
			waiting.key = "atlasWalkWait";
			waiting.needsIndex = true;
			waiting.what = "Reading the index";
			waiting.lines = 6;
			waiting.retry = false;   // the index answers by itself; nothing here to start again
			WaitingBlock(theme, waiting);
			return;
		}
		const auto partsSection = std::find_if(overview->sections.begin(), overview->sections.end(), [](const AtlasSection& candidate) { return candidate.id == "parts"; });
		if (partsSection == overview->sections.end() || partsSection->rows.empty())
		{
			if (BeginSectionCard(theme, "##walkEmpty", "No walkthrough yet"))
				EmptyState(theme, ICON_FA_ROUTE, "The walkthrough follows the main parts of the repository, and the index has none yet. "
					"Index the repository (the files count in the header), then come back here.");
			EndSectionCard();
			return;
		}
		// A tour, not the index: the same parts in the same order as the Next and Previous of every module page (ReadingOrder).
		std::vector<TourCandidate> candidates;
		for (const AtlasRow& candidate : partsSection->rows)
			candidates.push_back({ candidate.name, TourMain(candidate.label, candidate.meta) });
		std::vector<AtlasRow> steps;
		for (const std::size_t index : SelectTourSteps(candidates))
			steps.push_back(partsSection->rows[index]);
		if (walkDelta != 0)   // walkthrough.next / walkthrough.previous, and the two buttons below
		{
			if (walkDelta > 0)
				walkDone.insert(steps[(std::min)(walkStep, steps.size() - 1)].name);   // Next marks the step as read
			const int moved = static_cast<int>(walkStep) + walkDelta;
			walkStep = static_cast<std::size_t>((std::clamp)(moved, 0, static_cast<int>(steps.size()) - 1));
			walkDelta = 0;
			KeepWalk();
		}
		walkStep = (std::min)(walkStep, steps.size() - 1);
		walkCount = steps.size();
		std::size_t read = 0;
		for (const AtlasRow& step : steps)
			read += walkDone.count(step.name);

		const std::string heading = "A first tour of " + (overview->title.empty() ? std::string("the repository") : overview->title)
			+ " · " + std::to_string(steps.size()) + (steps.size() == 1 ? " step" : " steps");
		ImGui::TextDisabled("%s", heading.c_str());
		ThinProgress(theme, static_cast<float>(read) / static_cast<float>(steps.size()),
			(std::to_string(read) + " of " + std::to_string(steps.size()) + " read · step " + std::to_string(walkStep + 1)).c_str());
		ImGui::Spacing();

		// The tree is rebuilt every frame from the overview (a dozen parts) and the module pages already read; what
		// the person opened and picked lives here, per repository.
		struct WalkView
		{
			std::string repo;
			std::set<std::string> opened;
			std::string picked;
			std::size_t seenStep = static_cast<std::size_t>(-1);
			bool shown = false;   // the tree has been drawn once with the part it opens on read: only the first draw waits for it
		};
		static WalkView view;
		if (view.repo != repoId)
			view = WalkView{ repoId, {}, std::string(), static_cast<std::size_t>(-1), false };
		if (view.seenStep != walkStep)   // Next / Previous / the script moved the step: the tree follows it
		{
			view.seenStep = walkStep;
			view.picked = steps[walkStep].name;
			view.opened.insert(view.picked);
		}
		std::vector<WalkPart> parts;
		for (const AtlasRow& step : steps)
			parts.push_back({ step.name, step.label, step.meta, step.detail, step.extra });
		WalkTree tree = BuildWalkTree(overview->title, parts);
		bool reading = false;
		for (const std::string& name : view.opened)
		{
			const AtlasPage* page = tree.Find(name) < tree.nodes.size() ? Page(Key("module", name)) : nullptr;   // read once, off the UI thread
			if (page == nullptr)
			{
				reading = reading || tree.Find(name) < tree.nodes.size();
				continue;
			}
			std::vector<WalkFile> files;
			for (const AtlasSection& section : page->sections)
				if (section.id == "files")
					for (const AtlasRow& file : section.rows)
						files.push_back({ file.relPath.empty() ? file.name : file.relPath, file.detail });
			AddWalkFolders(tree, name, files);
		}
		// The first draw waits for the part the tour opens on: its folders come with its page, and a tree drawn without them
		// then grows under the pointer (a click aimed at the last node lands on another one). Later opens do not wait.
		if (!view.shown)
		{
			if (reading)
			{
				WaitingSpec waiting;
				waiting.key = "atlasWalkPartWait";
				waiting.what = "Reading the first part";
				waiting.lines = 6;
				waiting.retry = false;   // the index answers by itself; nothing here to start again
				WaitingBlock(theme, waiting);
				return;
			}
			view.shown = true;
		}
		std::size_t picked = tree.Find(view.picked);
		if (picked >= tree.nodes.size())
			picked = 0;

		const float treeWidth = ImGui::GetContentRegionAvail().x * 0.6f - ImGui::GetStyle().ItemSpacing.x;
		if (ImGui::BeginChild("##walkSteps", ImVec2(treeWidth, 0.0f), ImGuiChildFlags_Borders))
		{
			const std::vector<WalkRow> rows = LayoutWalk(tree, view.opened);
			const float nodeHeight = theme.metrics.Scaled(46.0f);
			const float rowPitch = nodeHeight + theme.metrics.Scaled(14.0f);
			const float indent = theme.metrics.Scaled(30.0f);
			const float rounding = theme.metrics.Scaled(8.0f);
			const ImVec2 origin = ImGui::GetCursorScreenPos();
			ImDrawList* drawList = ImGui::GetWindowDrawList();
			const float room = ImGui::GetContentRegionAvail().x;
			std::map<std::size_t, ImVec2> corner;   // node -> top left
			std::map<std::size_t, float> width;
			for (const WalkRow& entry : rows)
			{
				const float left = static_cast<float>(entry.depth) * indent;
				corner[entry.node] = ImVec2(origin.x + left, origin.y + static_cast<float>(entry.row) * rowPitch);
				width[entry.node] = (std::clamp)(room - left - theme.metrics.Scaled(8.0f), theme.metrics.Scaled(150.0f), theme.metrics.Scaled(320.0f));
			}
			// Elbows first, under the nodes: down from the parent, then across to each child.
			const ImU32 lineColor = ToU32(theme.Get(Token::TextMuted));
			for (const WalkRow& entry : rows)
			{
				if (entry.node == 0)
					continue;
				const std::size_t parent = tree.nodes[entry.node].parent;
				const float trunk = corner[parent].x + theme.metrics.Scaled(16.0f);
				const float middle = corner[entry.node].y + nodeHeight * 0.5f;
				drawList->AddLine(ImVec2(trunk, corner[parent].y + nodeHeight), ImVec2(trunk, middle), lineColor, 1.5f);
				drawList->AddLine(ImVec2(trunk, middle), ImVec2(corner[entry.node].x, middle), lineColor, 1.5f);
			}
			for (const WalkRow& entry : rows)
			{
				const WalkNode& node = tree.nodes[entry.node];
				const ImVec2 min = corner[entry.node];
				const ImVec2 max(min.x + width[entry.node], min.y + nodeHeight);
				ImGui::SetCursorScreenPos(min);
				ImGui::PushID(static_cast<int>(entry.node));
				const bool clicked = ImGui::InvisibleButton("##walkNode", ImVec2(max.x - min.x, nodeHeight));
				ImGui::PopID();
				const bool chosen = entry.node == picked;
				const bool done = walkDone.count(node.id) > 0;
				drawList->AddRectFilled(min, max, ToU32(theme.Get(chosen || ImGui::IsItemHovered() ? Token::Surface2 : Token::Surface1)), rounding);
				drawList->AddRect(min, max, ToU32(theme.Get(chosen ? Token::Accent : Token::Border)), rounding, 0, chosen ? 2.0f : 1.0f);
				const float pad = theme.metrics.Scaled(10.0f);
				const bool open = view.opened.count(node.id) > 0;
				std::string title = (entry.node == 0 ? std::string(ICON_FA_FOLDER_TREE) : done ? std::string(ICON_FA_CIRCLE_CHECK) : node.expandable ? std::string(open ? ICON_FA_CHEVRON_DOWN : ICON_FA_CHEVRON_RIGHT) : std::string(ICON_FA_FOLDER))
					+ "  " + node.label;
				const float lineHeight = ImGui::GetTextLineHeight();
				DrawFittedText(drawList, ImVec2(min.x + pad, min.y + theme.metrics.Scaled(6.0f)), ImVec2(max.x - pad, min.y + theme.metrics.Scaled(6.0f) + lineHeight), title,
					ToU32(theme.Get(chosen ? Token::Accent : Token::Text)));   // a long part name is cut with its tooltip, not run out of the node
				std::string facts = std::to_string(node.files) + (node.files == 1 ? " file" : " files") + (node.role.empty() ? std::string() : " \xC2\xB7 " + node.role);
				DrawFittedText(drawList, ImVec2(min.x + pad, min.y + nodeHeight * 0.5f + theme.metrics.Scaled(1.0f)),
					ImVec2(max.x - pad, min.y + nodeHeight * 0.5f + theme.metrics.Scaled(1.0f) + lineHeight), facts, ToU32(theme.Get(Token::TextMuted)));
				if (!clicked)
					continue;
				view.picked = node.id;
				if (entry.node != 0 && node.expandable)
				{
					if (!view.opened.erase(node.id))
						view.opened.insert(node.id);
				}
				if (const auto step = std::find_if(steps.begin(), steps.end(), [&](const AtlasRow& candidate) { return candidate.name == node.id; }); step != steps.end())
				{
					walkStep = static_cast<std::size_t>(step - steps.begin());
					view.seenStep = walkStep;
					KeepWalk();
				}
			}
			ImGui::SetCursorScreenPos(ImVec2(origin.x, origin.y + static_cast<float>(rows.size()) * rowPitch));
			ImGui::Dummy(ImVec2(1.0f, 1.0f));
			TextDisabledWrapped("Built from the index: the main parts in dependency order, libraries and programs first. Click a part to open it.");
			if (read > 0 && ImGui::SmallButton("Start over"))
			{
				walkDone.clear();
				walkStep = 0;
				KeepWalk();
			}
		}
		ImGui::EndChild();
		ImGui::SameLine();

		const WalkNode& chosen = tree.nodes[picked];
		const bool isPart = picked != 0 && chosen.parent == 0;
		if (ImGui::BeginChild("##walkStep", ImVec2(0.0f, 0.0f), ImGuiChildFlags_None))
		{
			ImGui::TextDisabled("Step %d of %d", static_cast<int>(walkStep + 1), static_cast<int>(steps.size()));
			SectionTitle(theme, ("Selected \xC2\xB7 " + chosen.label).c_str());
			ImGui::TextDisabled("%s", (std::to_string(chosen.files) + (chosen.files == 1 ? " file" : " files") + (chosen.role.empty() ? std::string() : " \xC2\xB7 " + chosen.role)).c_str());
			ImGui::Spacing();
			// What it is: the model's line for a part when one was written, else the index's; names in code font, as on its page.
			const std::string* line = isPart ? PartLine(chosen.id) : nullptr;
			const std::string role = line != nullptr ? *line : chosen.description;
			if (role.empty())
				TextDisabledWrapped("No description in the index for this one yet.");
			else
				DrawSentences(theme, { role }, ImGui::GetContentRegionAvail().x);

			SectionTitle(theme, "Key symbols");
			if (chosen.keySymbols.empty())
				TextDisabledWrapped(isPart ? "No class here is used much by the rest of the code." : "Open the part in the Atlas for its classes.");
			for (std::size_t index = 0; index < chosen.keySymbols.size(); ++index)
			{
				if (index > 0 && ImGui::GetContentRegionAvail().x > ImGui::CalcTextSize(chosen.keySymbols[index].c_str()).x + theme.metrics.Scaled(40.0f))
					ImGui::SameLine();
				ImGui::PushID(static_cast<int>(index));
				if (ChipButton(theme, chosen.keySymbols[index].c_str()))
					OpenTab(Key("symbol", chosen.keySymbols[index]));
				ImGui::PopID();
				if (ImGui::IsItemHovered())
					ImGui::SetTooltip("Open %s in the Atlas", chosen.keySymbols[index].c_str());
			}

			SectionTitle(theme, "Read next");
			const std::vector<std::size_t> next = ReadNext(tree, picked);
			if (next.empty())
				TextDisabledWrapped("Nothing after this one: it is the end of the tour.");
			for (std::size_t index = 0; index < next.size(); ++index)
			{
				if (index > 0 && ImGui::GetContentRegionAvail().x > ImGui::CalcTextSize(tree.nodes[next[index]].label.c_str()).x + theme.metrics.Scaled(40.0f))
					ImGui::SameLine();
				ImGui::PushID(static_cast<int>(index));
				if (ChipButton(theme, tree.nodes[next[index]].label.c_str()))
				{
					view.picked = tree.nodes[next[index]].id;
					if (const auto step = std::find_if(steps.begin(), steps.end(), [&](const AtlasRow& candidate) { return candidate.name == view.picked; }); step != steps.end())
					{
						walkStep = static_cast<std::size_t>(step - steps.begin());
						view.seenStep = walkStep;
						view.opened.insert(view.picked);
						KeepWalk();
					}
				}
				ImGui::PopID();
			}

			ImGui::Spacing();
			const std::string atlasPart = isPart ? chosen.id : chosen.parent != 0 ? tree.nodes[chosen.parent].id : steps[walkStep].name;
			if (MotionButton(ICON_FA_MAP "  Open in Atlas"))
				OpenTab(Key("module", atlasPart));
			ImGui::SameLine();
			bool done = walkDone.count(steps[walkStep].name) > 0;
			if (ImGui::Checkbox("Mark as read", &done))
			{
				if (done)
					walkDone.insert(steps[walkStep].name);
				else
					walkDone.erase(steps[walkStep].name);
				KeepWalk();
			}

			ImGui::Spacing();
			ImGui::Separator();
			ImGui::Spacing();
			ImGui::BeginDisabled(walkStep == 0);
			if (MotionButton(ICON_FA_ARROW_LEFT "  Previous step"))
				WalkMove(-1);
			ImGui::EndDisabled();
			ImGui::SameLine();
			const bool last = walkStep + 1 >= steps.size();
			// Next marks this step as read: going on is the usual way of saying so.
			if (MotionButton(last ? ICON_FA_CIRCLE_CHECK "  Finish the tour" : "Next step  " ICON_FA_ARROW_RIGHT))
				WalkMove(1);
			if (walkStep + 1 < steps.size())   // asked again: Next may have just moved to the last step
			{
				ImGui::SameLine();
				ImGui::TextDisabled("%s", ("Next: " + steps[walkStep + 1].label).c_str());
			}
		}
		ImGui::EndChild();
	}

	// Code view: the file opened last, as code, with its path as a breadcrumb. Diffs stay in the PR place.

	void GUI_RedSquirrelAtlas::DrawCodeView(const RedSquirrelTheme& theme)
	{
		if (lastFile.empty())
		{
			const std::vector<RecentItem> files = WorkState::Instance().Recent("file", 1);
			if (!files.empty() && files.front().key.rfind("file:", 0) == 0)
				lastFile = files.front().key.substr(5);
		}
		if (lastFile.empty() || !fileRenderer)
		{
			if (BeginSectionCard(theme, "##codeEmpty", "No file open yet"))
			{
				EmptyState(theme, ICON_FA_CODE, "The code view shows the file you opened last: pick one in the Explorer, click a path in the chat, "
					"or open a file page in the Atlas.");
				ImGui::Spacing();
				if (PrimaryButton(theme, ICON_FA_MAP "  Go to the Atlas"))
					section = SectionAtlas;
			}
			EndSectionCard();
			return;
		}
		// The breadcrumb: each folder of the path, then the file.
		std::vector<std::string> parts;
		{
			std::stringstream stream(lastFile);
			std::string part;
			while (std::getline(stream, part, '/'))
				if (!part.empty())
					parts.push_back(part);
		}
		ImGui::AlignTextToFramePadding();
		ImGui::TextDisabled(ICON_FA_FOLDER_OPEN);
		for (std::size_t index = 0; index < parts.size(); ++index)
		{
			ImGui::SameLine();
			if (index + 1 < parts.size())
			{
				ImGui::TextDisabled("%s", parts[index].c_str());
				ImGui::SameLine();
				ImGui::TextDisabled(ICON_FA_CHEVRON_RIGHT);
			}
			else
				ImGui::TextUnformatted(parts[index].c_str());
		}
		if (lastLine > 0)
		{
			ImGui::SameLine();
			ImGui::TextDisabled("· line %d", lastLine);
		}
		const char* atlasLabel = ICON_FA_MAP "  Open in Atlas##codeViewAtlas";
		const float buttonWidth = ImGui::CalcTextSize(atlasLabel, nullptr, true).x + ImGui::GetStyle().FramePadding.x * 2.0f;
		ImGui::SameLine((std::max)(ImGui::GetCursorPosX(), ImGui::GetContentRegionMax().x - buttonWidth));
		if (MotionButton(atlasLabel))
			OpenFile(lastFile, lastLine);
		ImGui::Separator();
		if (ImGui::BeginChild("##codeViewBody", ImVec2(0.0f, 0.0f), ImGuiChildFlags_None))
		{
			const SlowScope slowCode("atlas code view file");
			fileRenderer(theme, lastFile, "code:" + std::to_string(lastLine));
		}
		ImGui::EndChild();
	}

	// Survey: the newest static run over the whole repository, from the Tests place's reports.

	void GUI_RedSquirrelAtlas::ReadSurvey()
	{
		// The reports folder is listed and the newest whole run parsed on the background queue (a run holds thousands of
		// findings); the frame only asks every 3 s and takes the answer when it is there.
		if (surveyReading || ImGui::GetTime() - surveyReadAt < 3.0)
			return;
		surveyReadAt = ImGui::GetTime();
		const std::filesystem::path folder = reportsFolder ? reportsFolder() : std::filesystem::path();
		if (folder != surveyFolder)
		{
			// Other reports than the ones shown (another repository): show none until these are read.
			survey = SurveySummary();
			surveyNotWhole.clear();
			surveyFolder = folder;
		}
		surveyReading = true;
		const std::uint64_t generation = surveyGeneration;
		const std::string shownFile = survey.found ? survey.file : std::string();
		UiBackground::Instance().Post([this, generation, folder, shownFile, notWhole = surveyNotWhole]() mutable
		{
			std::vector<std::pair<std::filesystem::file_time_type, std::filesystem::path>> runs;
			std::error_code error;
			if (!folder.empty() && std::filesystem::is_directory(folder, error))
				for (const auto& entry : std::filesystem::directory_iterator(folder, error))
				{
					const std::string name = ToUtf8(entry.path().filename());
					if (name.rfind("static-", 0) == 0 && entry.path().extension() == ".json")
						runs.push_back({ entry.last_write_time(error), entry.path() });
				}
			std::sort(runs.begin(), runs.end(), [](const auto& left, const auto& right) { return left.first > right.first; });
			bool unchanged = false;
			SurveySummary summary;
			for (const auto& [when, file] : runs)
			{
				const std::string fileName = ToUtf8(file);
				if (!shownFile.empty() && shownFile == fileName)
				{
					unchanged = true;   // the newest whole run is the one shown
					break;
				}
				const std::string stamp = fileName + "@" + std::to_string(when.time_since_epoch().count());
				if (notWhole.count(stamp) > 0)
					continue;   // a branch or folder run seen before: not parsed again
				StaticRun run;
				if (!StaticRunFromJson(ReadText(file), run) || run.scope.rfind("Repository", 0) != 0)
				{
					notWhole.insert(stamp);
					continue;   // a branch or a folder: not the whole repository
				}
				summary.found = true;
				summary.file = fileName;
				summary.scope = run.scope;
				summary.started = run.started;
				summary.files = run.files;
				summary.lines = run.lines;
				summary.seconds = run.seconds;
				summary.findings = static_cast<int>(run.findings.size());
				std::map<std::string, int> categories;
				std::map<std::string, int> severities;
				std::map<std::string, int> files;
				for (const StaticFinding& finding : run.findings)
				{
					const StaticCheck* check = FindStaticCheck(finding.check);
					++categories[check != nullptr ? check->category : finding.check];
					++severities[check != nullptr ? check->severity : std::string("note")];
					++files[finding.path];
				}
				summary.categories = MostFirst(categories, 12);
				summary.severities = MostFirst(severities, 3);
				summary.topFiles = MostFirst(files, 6);
				break;
			}
			UiBackground::Instance().ToUi([this, generation, folder, unchanged, summary = std::move(summary), notWhole = std::move(notWhole)]() mutable
			{
				if (generation != surveyGeneration)
					return;   // read for another repository: not shown (surveyReading was reset with the switch)
				surveyReading = false;
				if (folder != surveyFolder)
					return;   // the reports moved on while it was read: the next look reads the new folder
				surveyNotWhole = std::move(notWhole);
				if (!unchanged)
					survey = std::move(summary);
			});
		});
	}

	void GUI_RedSquirrelAtlas::DrawSurvey(const RedSquirrelTheme& theme)
	{
		ReadSurvey();
		if (!survey.found)
		{
			if (BeginSectionCard(theme, "##surveyEmpty", "No survey yet"))
			{
				EmptyState(theme, ICON_FA_CHART_COLUMN, "The survey sums up the newest static checks run over the whole repository: findings by category, "
					"by severity and the files with the most. Runs are made in the Tests place and kept with its reports; "
					"nothing leaves this PC.");
				ImGui::Spacing();
				if (PrimaryButton(theme, ICON_FA_PLAY "  Run in Tests") && openTests)
					openTests(true);
			}
			EndSectionCard();
			return;
		}
		if (ImGui::BeginChild("##surveyBody", ImVec2(0.0f, 0.0f), ImGuiChildFlags_None))
		{
			char facts[256];
			std::snprintf(facts, sizeof(facts), "%s · run %s · %d %s · %d %s · %.1f s", survey.scope.c_str(), survey.started.c_str(),
				survey.files, survey.files == 1 ? "file" : "files", survey.lines, survey.lines == 1 ? "line" : "lines", survey.seconds);
			if (BeginSectionCard(theme, "##surveyRun", "Survey",
				{ HeaderChip{ std::to_string(survey.findings) + (survey.findings == 1 ? " finding" : " findings"), survey.findings == 0 ? ChipState::Ok : ChipState::Warn } }))
			{
				TextDisabledWrapped("%s", facts);
				ImGui::Spacing();
				if (SecondaryButton(theme, ICON_FA_FLASK "  Open in Tests") && openTests)
					openTests(false);
				ImGui::SameLine();
				if (SecondaryButton(theme, ICON_FA_ROTATE "  Run again") && openTests)
					openTests(true);
			}
			EndSectionCard();

			const float labelWidth = theme.metrics.Scaled(190.0f);
			BeginCardColumns(theme, "##surveyCards");
			NextCardCell();
			std::vector<HeaderChip> severityChips;
			for (const auto& [severity, count] : survey.severities)
				severityChips.push_back({ std::to_string(count) + " " + severity, severity == "error" ? ChipState::Bad : severity == "warning" ? ChipState::Warn : ChipState::Info });
			if (BeginSectionCard(theme, "##surveyCategories", "By category", severityChips))
			{
				if (survey.categories.empty())
					EmptyState(theme, ICON_FA_CHECK, "No findings: every check passed.");
				const int largest = survey.categories.empty() ? 0 : survey.categories.front().second;
				for (const auto& [category, count] : survey.categories)
					CountBar(theme, category, count, largest, Token::Accent, labelWidth);
			}
			EndSectionCard();
			NextCardCell();
			if (BeginSectionCard(theme, "##surveyFiles", "Files with the most findings"))
			{
				if (survey.topFiles.empty())
					EmptyState(theme, ICON_FA_FILE_CODE, "None.");
				for (std::size_t index = 0; index < survey.topFiles.size(); ++index)
				{
					const auto& [path, count] = survey.topFiles[index];
					ImGui::PushID(static_cast<int>(index));
					const std::string label = std::to_string(count) + "  " + path + "##surveyFile" + std::to_string(index);
					if (MotionSelectable(label.c_str()))
						OpenFile(path, 0);
					if (ImGui::IsItemHovered())
						ImGui::SetTooltip("Open %s", path.c_str());
					ImGui::PopID();
				}
			}
			EndSectionCard();
			EndCardColumns();
			ImGui::Spacing();
			TextDisabledWrapped("From the newest whole-repository run in the Tests place's reports. Branch and folder runs are left out.");
		}
		ImGui::EndChild();
	}

	// Wiki: the Markdown pages of a folder (a setting), as a tree, with the guidelines page pinned.

	std::filesystem::path GUI_RedSquirrelAtlas::WikiRoot() const
	{
		const std::string folder = RedSquirrelCapabilities::Setting("wiki_folder");
		if (folder.empty())
			return {};
		std::filesystem::path path = FromUtf8(folder);
		if (path.is_relative() && bridge.Session().IsOpen())
			path = bridge.Session().Root() / path;
		return path;
	}

	void GUI_RedSquirrelAtlas::ScanWiki()
	{
		const std::filesystem::path root = WikiRoot();
		wikiScannedFor = ToUtf8(root);
		wikiFiles.clear();
		wikiMessage.clear();
		std::error_code error;
		if (root.empty())
			return;
		if (!std::filesystem::is_directory(root, error))
		{
			wikiMessage = "No folder at " + ToUtf8(root) + ". Pick another folder.";
			return;
		}
		constexpr std::size_t kMostFiles = 2000;
		for (auto walker = std::filesystem::recursive_directory_iterator(root, std::filesystem::directory_options::skip_permission_denied, error);
			walker != std::filesystem::recursive_directory_iterator() && wikiFiles.size() < kMostFiles; walker.increment(error))
		{
			if (error)
				break;
			const std::string name = ToUtf8(walker->path().filename());
			if (walker->is_directory(error))
			{
				// Hidden folders and build output hold no pages people wrote.
				if (name.empty() || name[0] == '.' || name == "node_modules" || name == "build" || name == "out")
					walker.disable_recursion_pending();
				continue;
			}
			std::string extension = ToUtf8(walker->path().extension());
			std::transform(extension.begin(), extension.end(), extension.begin(), [](unsigned char letter) { return static_cast<char>(std::tolower(letter)); });
			if (extension == ".md" || extension == ".markdown")
				wikiFiles.push_back(ToUtf8(walker->path().lexically_relative(root)));
		}
		std::sort(wikiFiles.begin(), wikiFiles.end());
		if (wikiFiles.empty())
			wikiMessage = "No Markdown files in this folder. Add .md files or pick another folder.";
		if (!wikiShown.empty() && std::find(wikiFiles.begin(), wikiFiles.end(), wikiShown) == wikiFiles.end())
			wikiShown.clear();
		wikiBlocksFor.clear();   // read the shown page again: Fetch means the files may have changed
	}

	void GUI_RedSquirrelAtlas::DrawWiki(const RedSquirrelTheme& theme)
	{
		// The page shown and the folders closed come back after a restart (UserData/wiki.json, per repository).
		if (wikiRestoredFor != repoId)
		{
			wikiRestoredFor = repoId;
			const Json saved = UserDataStore::Instance().At("wiki", { "repositories", repoId });
			wikiShown = saved.is_object() ? saved.value("shown", std::string()) : std::string();
			wikiClosedFolders.clear();
			if (saved.is_object())
				for (const Json& folder : saved.value("closedFolders", Json::array()))
					if (folder.is_string())
						wikiClosedFolders.insert(folder.get<std::string>());
		}
		else if (!repoId.empty())
		{
			const Json kept = { { "shown", wikiShown }, { "closedFolders", Json(std::vector<std::string>(wikiClosedFolders.begin(), wikiClosedFolders.end())) } };
			UserDataStore::Instance().SetAt("wiki", { "repositories", repoId }, kept);
		}
		if (!wikiInputLoaded)
		{
			wikiInputLoaded = true;
			const std::string folder = RedSquirrelCapabilities::Setting("wiki_folder");
			std::snprintf(wikiFolderInput.data(), wikiFolderInput.size(), "%s", folder.c_str());
		}
		const auto setFolder = [this](const std::string& folder)
		{
			if (folder.size() > 200)
			{
				wikiMessage = "That path is too long for the setting (200 characters at most).";
				return;
			}
			RedSquirrelCapabilities::SetSetting("wiki_folder", folder);
			std::snprintf(wikiFolderInput.data(), wikiFolderInput.size(), "%s", folder.c_str());
			wikiShown.clear();
			ScanWiki();
		};

		// The folder: typed or picked, then Set; Fetch reads it again.
		ImGui::AlignTextToFramePadding();
		ImGui::TextUnformatted(ICON_FA_FOLDER "  Wiki folder");
		ImGui::SameLine();
		const float buttons = ImGui::CalcTextSize("Set").x + ImGui::CalcTextSize(ICON_FA_ROTATE "  Fetch").x + ImGui::CalcTextSize("Clear").x
			+ ImGui::GetStyle().FramePadding.x * 6.0f + ImGui::GetStyle().ItemSpacing.x * 3.0f;
		ImGui::SetNextItemWidth((std::max)(ImGui::GetContentRegionAvail().x - buttons, theme.metrics.Scaled(120.0f)));
		const bool entered = ImGui::InputTextWithHint("##wikiFolder", "A folder of Markdown pages: absolute, or inside the repository (docs)",
			wikiFolderInput.data(), wikiFolderInput.size(), ImGuiInputTextFlags_EnterReturnsTrue);
		ImGui::SameLine();
		if (MotionButton("Set") || entered)
			setFolder(wikiFolderInput.data());
		ImGui::SameLine();
		if (MotionButton(ICON_FA_ROTATE "  Fetch"))
			ScanWiki();
		if (ImGui::IsItemHovered())
			ImGui::SetTooltip("Read the folder again");
		ImGui::SameLine();
		if (MotionButton("Clear"))
		{
			setFolder("");
			RedSquirrelCapabilities::SetSetting("wiki_guidelines", "");   // the guidelines are a page of that folder
		}

		const std::filesystem::path root = WikiRoot();
		if (ToUtf8(root) != wikiScannedFor)
			ScanWiki();
		if (root.empty())
		{
			ImGui::Spacing();
			if (BeginSectionCard(theme, "##wikiEmpty", "No wiki folder yet"))
			{
				EmptyState(theme, ICON_FA_BOOK_OPEN, "The wiki lists the Markdown pages of one folder, such as the docs of this repository or a cloned team wiki, "
					"and shows them here, offline. Type its path above and choose Set.");
				// Folders of this repository that look like documentation, one click away.
				if (bridge.Session().IsOpen())
				{
					bool first = true;
					std::error_code error;
					for (const char* candidate : { "docs", "doc", "wiki", "docs/wiki", "documentation" })
						if (std::filesystem::is_directory(bridge.Session().Root() / candidate, error))
						{
							if (first)
							{
								ImGui::Spacing();
								TextDisabledWrapped("Found in this repository:");
							}
							else
								ImGui::SameLine();
							first = false;
							if (ChipButton(theme, (std::string("Use ") + candidate).c_str()))
								setFolder(candidate);
						}
				}
			}
			EndSectionCard();
			return;
		}
		if (!wikiMessage.empty())
			Banner(theme, Token::Warning, "Wiki", wikiMessage.c_str());
		ImGui::Spacing();

		const std::string guidelines = RedSquirrelCapabilities::Setting("wiki_guidelines");
		const bool guidelinesFound = !guidelines.empty() && std::find(wikiFiles.begin(), wikiFiles.end(), guidelines) != wikiFiles.end();
		if (wikiShown.empty() && !wikiFiles.empty())
		{
			// The first page: the guidelines, else a README or an index, else the first file.
			wikiShown = guidelinesFound ? guidelines : wikiFiles.front();
			for (const std::string& file : wikiFiles)
				if (!guidelinesFound && (file == "README.md" || file == "index.md" || file == "Home.md"))
					wikiShown = file;
		}

		const float treeWidth = (std::min)(theme.metrics.Scaled(300.0f), ImGui::GetContentRegionAvail().x * 0.4f);
		if (ImGui::BeginChild("##wikiTree", ImVec2(treeWidth, 0.0f), ImGuiChildFlags_Borders))
		{
			// The guidelines, pinned over the tree.
			if (BeginSectionCard(theme, "##wikiGuidelines", "Guidelines"))
			{
				if (guidelinesFound)
				{
					TextDisabledWrapped("%s", guidelines.c_str());
					if (ImGui::SmallButton("Open guidelines"))
						wikiShown = guidelines;
					ImGui::SameLine();
					if (ImGui::SmallButton("Unpin"))
						RedSquirrelCapabilities::SetSetting("wiki_guidelines", "");
				}
				else if (!guidelines.empty())
					TextDisabledWrapped("%s is not in this folder. Open a page and choose Use as guidelines.", guidelines.c_str());
				else
					TextDisabledWrapped("None pinned. Open the team's guidelines page and choose Use as guidelines.");
			}
			EndSectionCard();
			ImGui::Spacing();
			ImGui::TextDisabled("%d %s", static_cast<int>(wikiFiles.size()), wikiFiles.size() == 1 ? "page" : "pages");
			// The files as a tree: a folder opens and closes, a file shows on the right.
			std::vector<std::string> openFolders;
			for (std::size_t index = 0; index < wikiFiles.size(); ++index)
			{
				const std::string& file = wikiFiles[index];
				std::vector<std::string> folders;
				std::stringstream stream(file);
				std::string part;
				while (std::getline(stream, part, '/'))
					folders.push_back(part);
				const std::string name = folders.back();
				folders.pop_back();
				// The folders shared with the file before are drawn already; the new ones get a header, unless a folder
				// above them is closed.
				std::size_t common = 0;
				while (common < openFolders.size() && common < folders.size() && openFolders[common] == folders[common])
					++common;
				bool hidden = false;
				std::string prefix;
				for (std::size_t depth = 0; depth < folders.size(); ++depth)
				{
					prefix += folders[depth] + "/";
					const bool closed = wikiClosedFolders.count(prefix) > 0;
					if (!hidden && depth >= common)
					{
						const float indent = theme.metrics.Scaled(14.0f) * static_cast<float>(depth);
						if (indent > 0.0f)
							ImGui::Indent(indent);
						const std::string label = std::string(closed ? ICON_FA_FOLDER : ICON_FA_FOLDER_OPEN) + "  " + folders[depth] + "##wikiFolder" + prefix;
						if (MotionSelectable(label.c_str(), false))
						{
							if (closed)
								wikiClosedFolders.erase(prefix);
							else
								wikiClosedFolders.insert(prefix);
						}
						if (indent > 0.0f)
							ImGui::Unindent(indent);
					}
					hidden = hidden || closed;
				}
				openFolders = folders;
				if (hidden)
					continue;
				const float indent = theme.metrics.Scaled(14.0f) * static_cast<float>(folders.size());
				if (indent > 0.0f)
					ImGui::Indent(indent);
				const bool pinned = file == guidelines;
				const std::string label = std::string(pinned ? ICON_FA_THUMBTACK : ICON_FA_FILE_LINES) + "  " + name + "##wikiFile" + file;
				if (MotionSelectable(label.c_str(), file == wikiShown))
					wikiShown = file;
				if (ImGui::IsItemHovered())
					ImGui::SetTooltip("%s", file.c_str());
				if (indent > 0.0f)
					ImGui::Unindent(indent);
			}
		}
		ImGui::EndChild();
		ImGui::SameLine();

		if (ImGui::BeginChild("##wikiPage", ImVec2(0.0f, 0.0f), ImGuiChildFlags_None))
		{
			if (wikiShown.empty())
				TextDisabledWrapped("Pick a page on the left.");
			else
			{
				if (wikiBlocksFor != wikiShown)
				{
					wikiBlocksFor = wikiShown;
					wikiBlocks = ParseMarkdown(ReadText(root / FromUtf8(wikiShown)));
				}
				ImGui::AlignTextToFramePadding();
				ImGui::TextDisabled("%s", wikiShown.c_str());
				ImGui::SameLine();
				if (wikiShown != guidelines)
				{
					if (ImGui::SmallButton(ICON_FA_THUMBTACK "  Use as guidelines"))
						RedSquirrelCapabilities::SetSetting("wiki_guidelines", wikiShown);
				}
				else
					StatusChip(theme, ICON_FA_THUMBTACK "  Guidelines", Token::Accent);
				ImGui::Separator();
				ImGui::Spacing();
				const float width = ImGui::GetContentRegionAvail().x;
				ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + width);
				if (wikiBlocks.empty())
					TextDisabledWrapped("This page is empty.");
				else
					DrawMarkdown(theme, wikiBlocks, width, codeFont);
				ImGui::PopTextWrapPos();
			}
		}
		ImGui::EndChild();
	}
}

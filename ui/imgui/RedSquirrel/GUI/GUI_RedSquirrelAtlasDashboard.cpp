#include "GUI_RedSquirrelAtlas.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <map>

#include "GUI_RedSquirrelBlocks.h"
#include "GUI_RedSquirrelCharts.h"
#include "GUI_RedSquirrelWidgets.h"
#include "IconsFontAwesome7.h"
#include "imgui.h"
#include "RedSquirrelChartMath.h"

// The Atlas pages as dashboards: the overview's numbers, module map, entry points, hotspots and recent changes, and a
// module's numbers, how it connects and its main classes. Drawn from the page the core read; nothing asked again.
namespace redsquirrel
{
	namespace
	{
		std::vector<bool> sizedCardOpen;

		constexpr const char* kDot = " \xC2\xB7 ";

		// "367 files with code · 456 classes · 29 parts": the numbers and what each counts.
		std::map<std::string, std::string> CountsOf(const std::string& subtitle)
		{
			std::map<std::string, std::string> counts;   // first word after the number -> the number
			for (std::size_t at = 0; at <= subtitle.size();)
			{
				const std::size_t end = subtitle.find(kDot, at);
				const std::string part = subtitle.substr(at, end == std::string::npos ? std::string::npos : end - at);
				at = end == std::string::npos ? subtitle.size() + 1 : end + 4;
				const std::size_t space = part.find(' ');
				if (space == std::string::npos || space == 0 || !std::isdigit(static_cast<unsigned char>(part[0])))
					continue;
				std::string word = part.substr(space + 1);
				word = word.substr(0, word.find(' '));
				counts[word] = part.substr(0, space);
			}
			return counts;
		}

		std::string Grouped(int value)
		{
			std::string digits = std::to_string(value);
			for (int at = static_cast<int>(digits.size()) - 3; at > 0; at -= 3)
				digits.insert(static_cast<std::size_t>(at), ",");
			return digits;
		}

		// A section card of a given width (the dashboards lay two columns out themselves): a child of that width holding the card.
		bool BeginSizedCard(const RedSquirrelTheme& theme, const char* id, const char* title, float width, const char* note)
		{
			const bool wrap = ImGui::BeginChild((std::string(id) + "Wrap").c_str(), ImVec2(width, 0.0f), ImGuiChildFlags_AutoResizeY,
				ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoBackground);
			sizedCardOpen.push_back(wrap);
			std::vector<HeaderChip> chips;
			if (note != nullptr && note[0] != '\0')
				chips.push_back({ note, ChipState::Neutral });
			if (!wrap || !BeginSectionCard(theme, id, title, chips))
				return false;
			return true;
		}

		void EndSizedCard()
		{
			if (!sizedCardOpen.empty() && sizedCardOpen.back())
				EndSectionCard();
			ImGui::EndChild();
			if (!sizedCardOpen.empty())
				sizedCardOpen.pop_back();
		}

		// A card's heading (real text, so it can be found), drawn a second time a hair to the right for weight, and a
		// muted note at its right when there is room.
		void CardHeading(const RedSquirrelTheme& theme, const char* title, const char* note = nullptr)
		{
			const ImVec2 at = ImGui::GetCursorScreenPos();
			PushTextRole(theme, TextRole::Section);
			ImGui::TextUnformatted(title);
			ImGui::GetWindowDrawList()->AddText(nullptr, ImGui::GetFontSize(), ImVec2(at.x + 0.6f, at.y), ToU32(theme.Get(Token::Text)), title);
			PopTextRole();
			if (note != nullptr && note[0] != '\0')
			{
				const float noteWidth = ImGui::CalcTextSize(note).x;
				const float right = ImGui::GetWindowPos().x + ImGui::GetWindowContentRegionMax().x;
				if (right - noteWidth > ImGui::GetItemRectMax().x + theme.metrics.Space(4))
				{
					ImGui::SameLine(right - ImGui::GetWindowPos().x - noteWidth);
					ImGui::TextDisabled("%s", note);
				}
			}
			ImGui::Dummy(ImVec2(0.0f, theme.metrics.Scaled(2.0f)));
		}

		// A thin line of the weekly numbers, oldest first, in the accent.
		void Sparkline(ImDrawList* drawList, const RedSquirrelTheme& theme, ImVec2 min, ImVec2 max, const std::vector<int>& values)
		{
			if (values.size() < 2)
				return;
			const int highest = (std::max)(1, *std::max_element(values.begin(), values.end()));
			std::vector<ImVec2> points;
			for (std::size_t index = 0; index < values.size(); ++index)
			{
				const float x = min.x + (max.x - min.x) * static_cast<float>(index) / static_cast<float>(values.size() - 1);
				const float y = max.y - (max.y - min.y) * static_cast<float>(values[index]) / static_cast<float>(highest);
				points.push_back(ImVec2(x, y));
			}
			drawList->AddPolyline(points.data(), static_cast<int>(points.size()), ToU32(theme.Get(Token::Accent)), ImDrawFlags_None,
				theme.metrics.Scaled(1.6f));
		}

		struct StatTile
		{
			std::string label;
			std::string value;
			Token tone = Token::Text;
			std::string note;              // muted, under the number
			const std::vector<int>* spark = nullptr;
			// The crisp look's small graphic between the number and the note: a bar in parts, or thin bars.
			std::vector<int> split;
			std::vector<Rgba> splitColours;
			std::vector<int> bars;
		};

		// A row of number tiles as wide as the page: the label small on top, the number large under it.
		void StatTiles(const RedSquirrelTheme& theme, const std::vector<StatTile>& tiles, float width)
		{
			if (tiles.empty())
				return;
			const float gap = theme.metrics.Space(3);
			const float tileWidth = (std::max)(1.0f, (width - gap * static_cast<float>(tiles.size() - 1)) / static_cast<float>(tiles.size()));
			const float numberSize = RoleSize(theme, TextRole::Display);
			const float pad = theme.metrics.Scaled(14.0f);
			// Room for the graphics, in every tile of the row when one has any, so the notes stay on one line.
			bool graphics = false;
			for (const StatTile& tile : tiles)
				graphics = graphics || (theme.Crisp() && (!tile.split.empty() || !tile.bars.empty()));
			const float extra = graphics ? theme.metrics.Scaled(14.0f) : 0.0f;
			const float tileHeight = pad * 2.0f + ImGui::GetTextLineHeight() + numberSize + theme.metrics.Scaled(22.0f) + extra;
			const float rounding = theme.metrics.Scaled(theme.metrics.radiusMedium);
			ImDrawList* drawList = ImGui::GetWindowDrawList();
			for (std::size_t index = 0; index < tiles.size(); ++index)
			{
				const StatTile& tile = tiles[index];
				if (index > 0)
					ImGui::SameLine(0.0f, gap);
				const ImVec2 min = ImGui::GetCursorScreenPos();
				const ImVec2 max(min.x + tileWidth, min.y + tileHeight);
				drawList->AddRectFilled(min, max, ToU32(theme.Get(Token::Surface1)), rounding);
				if (!theme.Crisp())   // the crisp look's tiles are flat, like its cards
					drawList->AddRect(min, max, ToU32(theme.Get(Token::Border)), rounding);
				// Label, number and note each cut to the tile with an ellipsis (the whole text on hover).
				const float right = max.x - pad;
				DrawFittedText(drawList, ImVec2(min.x + pad, min.y + pad), ImVec2(right, min.y + pad + ImGui::GetTextLineHeight()), tile.label,
					ToU32(theme.Get(Token::TextSecondary)));
				const float numberTop = min.y + pad + ImGui::GetTextLineHeight() + theme.metrics.Scaled(6.0f);
				FittedStyle number;
				number.size = numberSize;
				number.bold = true;
				DrawFittedText(drawList, ImVec2(min.x + pad, numberTop), ImVec2(right, numberTop + numberSize + 2.0f), tile.value, ToU32(theme.Get(tile.tone)), number);
				const float below = numberTop + numberSize + theme.metrics.Scaled(6.0f);
				if (tile.spark != nullptr && tile.spark->size() >= 2 && theme.Crisp())
					AreaSparkline(drawList, theme, ImVec2(min.x + pad, below), ImVec2((std::max)(min.x + pad, right), below + theme.metrics.Scaled(14.0f) + extra), *tile.spark);
				else if (tile.spark != nullptr && tile.spark->size() >= 2)
					Sparkline(drawList, theme, ImVec2(min.x + pad, below), ImVec2((std::max)(min.x + pad, right), below + theme.metrics.Scaled(14.0f)), *tile.spark);
				else
				{
					if (extra > 0.0f && !tile.split.empty())
						SplitBar(drawList, ImVec2(min.x + pad, below + theme.metrics.Scaled(2.0f)), ImVec2((std::max)(min.x + pad, right), below + theme.metrics.Scaled(8.0f)),
							tile.split, tile.splitColours);
					else if (extra > 0.0f && !tile.bars.empty())
						MiniBars(drawList, theme, ImVec2(min.x + pad, below - theme.metrics.Scaled(2.0f)), ImVec2((std::max)(min.x + pad, right), below + theme.metrics.Scaled(10.0f)),
							tile.bars);
					if (!tile.note.empty())
						DrawFittedText(drawList, ImVec2(min.x + pad, below + extra), ImVec2(right, max.y - 2.0f), tile.note, ToU32(theme.Get(Token::TextMuted)));
				}
				ImGui::Dummy(ImVec2(tileWidth, tileHeight));
			}
		}

		// The squarified treemap: rectangles for the values (largest first) close to square, filling the area.
		std::vector<ImVec4> Squarify(const std::vector<float>& values, ImVec2 min, ImVec2 max)
		{
			std::vector<ImVec4> rects(values.size(), ImVec4(0, 0, 0, 0));
			float total = 0.0f;
			for (const float value : values)
				total += value;
			if (values.empty() || total <= 0.0f)
				return rects;
			float x = min.x;
			float y = min.y;
			float width = max.x - min.x;
			float height = max.y - min.y;
			const float scale = width * height / total;
			const auto worst = [](float sum, float smallest, float largest, float side) {
				const float sideSquared = side * side;
				const float sumSquared = sum * sum;
				return ((std::max)(sideSquared * largest / sumSquared, sumSquared / (sideSquared * smallest)));
			};
			std::size_t start = 0;
			while (start < values.size())
			{
				const float side = (std::min)(width, height);
				float sum = values[start] * scale;
				float smallest = sum;
				float largest = sum;
				std::size_t end = start + 1;
				while (end < values.size())
				{
					const float area = values[end] * scale;
					const float nextSum = sum + area;
					if (worst(nextSum, (std::min)(smallest, area), (std::max)(largest, area), side) > worst(sum, smallest, largest, side))
						break;
					sum = nextSum;
					smallest = (std::min)(smallest, area);
					largest = (std::max)(largest, area);
					++end;
				}
				// The row along the short side: a column at the left when wide, a row on top when tall.
				if (width >= height)
				{
					const float columnWidth = height > 0.0f ? sum / height : 0.0f;
					float top = y;
					for (std::size_t index = start; index < end; ++index)
					{
						const float itemHeight = columnWidth > 0.0f ? values[index] * scale / columnWidth : 0.0f;
						rects[index] = ImVec4(x, top, x + columnWidth, top + itemHeight);
						top += itemHeight;
					}
					x += columnWidth;
					width -= columnWidth;
				}
				else
				{
					const float rowHeight = width > 0.0f ? sum / width : 0.0f;
					float left = x;
					for (std::size_t index = start; index < end; ++index)
					{
						const float itemWidth = rowHeight > 0.0f ? values[index] * scale / rowHeight : 0.0f;
						rects[index] = ImVec4(left, y, left + itemWidth, y + rowHeight);
						left += itemWidth;
					}
					y += rowHeight;
					height -= rowHeight;
				}
				start = end;
			}
			return rects;
		}
	}

	void GUI_RedSquirrelAtlas::DrawOverviewDashboard(const RedSquirrelTheme& theme, const AtlasPage& page, float width)
	{
		ReadSurvey();
		const std::map<std::string, std::string> counts = CountsOf(page.subtitle);
		const auto count = [&counts](const char* word) {
			const auto found = counts.find(word);
			return (found == counts.end() ? std::string("-") : found->second);
		};
		std::vector<StatTile> tiles;
		tiles.push_back({ "Files", count("files"), Token::Text, "with code" });
		tiles.push_back({ "Classes", count("classes"), Token::Text, "" });
		tiles.push_back({ "Modules", count("parts"), Token::Text, "main parts" });
		if (survey.found)
			tiles.push_back({ "Findings", Grouped(survey.findings), survey.findings > 0 ? Token::Warning : Token::Success, "from the last Survey" });
		else
			tiles.push_back({ "Findings", "-", Token::TextMuted, "no Survey run yet" });
		if (page.history.commits > 0 || !page.history.recent.empty())
			tiles.push_back({ "Changed, 30 days", (page.history.capped ? "\xE2\x89\xA5" : "") + Grouped(page.history.lastThirtyDays), Token::Text,
				page.history.capped ? "more than were read" : "", &page.history.weekly });
		else
			tiles.push_back({ "Changed, 30 days", "-", Token::TextMuted, "no git history" });
		if (theme.Crisp())
		{
			// What the numbers are made of: the kinds of file, the parts that hold the most classes, the parts by role.
			const std::vector<Rgba> partColours = { theme.Get(Token::Info), chart::Heat(0.66f), theme.Get(Token::Warning),
				Mix(theme.Get(Token::Surface2), theme.Get(Token::Text), 0.30f), Mix(theme.Get(Token::Surface2), theme.Get(Token::Text), 0.14f) };
			for (const auto& [kind, files] : page.languageMix)
				tiles[0].split.push_back(files);
			tiles[0].splitColours = partColours;
			std::vector<int> classes;
			std::map<std::string, int> roles;
			for (const AtlasModuleTile& tile : page.moduleMap)
			{
				if (tile.classes > 0)
					classes.push_back(tile.classes);
				++roles[tile.role.empty() ? std::string("other") : tile.role];
			}
			std::sort(classes.begin(), classes.end(), [](int first, int second) { return (first > second); });
			classes.resize((std::min)(classes.size(), static_cast<std::size_t>(8)));
			if (classes.size() >= 2)
			{
				tiles[1].bars = classes;
				tiles[1].note = "the parts with the most";
			}
			std::string roleNote;
			for (const char* role : { "library", "program", "tooling", "tests", "other" })
			{
				const auto found = roles.find(role);
				if (found == roles.end())
					continue;
				tiles[2].split.push_back(found->second);
				roleNote += (roleNote.empty() ? "" : kDot) + std::string(role) + " " + std::to_string(found->second);
			}
			if (tiles[2].split.size() >= 2)
			{
				tiles[2].splitColours = partColours;
				tiles[2].note = roleNote;
			}
			else
				tiles[2].split.clear();
		}
		ImGui::Spacing();
		StatTiles(theme, tiles, width);
		ImGui::Dummy(ImVec2(0.0f, theme.metrics.Space(2)));

		// The map on the left, the ways in and what moves on the right.
		const float gap = theme.metrics.Space(3);
		const bool twoColumns = width > theme.metrics.Scaled(760.0f);
		const float leftWidth = (std::max)(1.0f, twoColumns ? std::floor((width - gap) * 0.58f) : width);
		const float rightWidth = (std::max)(1.0f, twoColumns ? width - leftWidth - gap : width);
		ImGui::BeginGroup();
		if (BeginSizedCard(theme, "##moduleMap", "Module map", leftWidth, "size: files" " \xC2\xB7 " "colour: changes lately"))
		{
			DrawModuleMap(theme, page, theme.metrics.Scaled(twoColumns ? 420.0f : 300.0f));
		}
		EndSizedCard();
		if (theme.Crisp() && page.history.weekly.size() >= 2)
		{
			// The weekly counts the "Changed" tile shows as a line, as bars with their numbers. A fixed height: nothing
			// under it moves while the mouse is over a week.
			ImGui::Dummy(ImVec2(0.0f, gap - ImGui::GetStyle().ItemSpacing.y));
			if (BeginSizedCard(theme, "##changeTimeline", "Change timeline", leftWidth, "commits per week"))
			{
				WeekBars(theme, page.history.weekly, theme.metrics.Scaled(150.0f));
			}
			EndSizedCard();
		}
		ImGui::EndGroup();
		if (twoColumns)
			ImGui::SameLine(0.0f, gap);
		ImGui::BeginGroup();
		const AtlasSection* start = nullptr;
		for (const AtlasSection& section : page.sections)
			if (section.id == "start")
				start = &section;
		if (BeginSizedCard(theme, "##entryPoints", "Entry points", rightWidth, ""))
		{
			if (start == nullptr || start->rows.empty())
				TextDisabledWrapped("No main() or central function in the index yet.");
			else
				for (std::size_t index = 0; index < start->rows.size() && index < 3; ++index)
				{
					const AtlasRow& row = start->rows[index];
					ImGui::PushID(static_cast<int>(index));
					PushCode();
					// The name gets up to two thirds of the row; the file takes what is left; both cut with an ellipsis.
					const std::string label = FitToWidth(row.kind == "file" ? std::string("main()") : row.label + "()", ImGui::GetContentRegionAvail().x * 0.66f);
					if (Link(theme, "##entry", label.c_str()))
						Follow(row);
					if (ImGui::IsItemHovered() && row.kind != "file")
						ImGui::SetTooltip("%s", row.label.c_str());
					PopCode();
					ImGui::SameLine(0.0f, theme.metrics.Space(1));
					const ImVec4 muted = ToVec4(theme.Get(Token::TextMuted));
					FittedText(std::string("\xC2\xB7 ") + row.relPath.substr(row.relPath.find_last_of('/') == std::string::npos ? 0 : row.relPath.find_last_of('/') + 1),
						ImGui::GetContentRegionAvail().x, &muted);
					ImGui::PopID();
				}
		}
		EndSizedCard();
		ImGui::Dummy(ImVec2(0.0f, gap - ImGui::GetStyle().ItemSpacing.y));
		if (BeginSizedCard(theme, "##hotspots", "Hotspots", rightWidth, survey.found ? "changes \xC3\x97 findings" : "changes lately"))
		{
			DrawHotspots(theme, page);
		}
		EndSizedCard();
		ImGui::Dummy(ImVec2(0.0f, gap - ImGui::GetStyle().ItemSpacing.y));
		if (BeginSizedCard(theme, "##recentChanges", "Recent changes", rightWidth, ""))
		{
			if (page.history.recent.empty())
				TextDisabledWrapped("No git history here.");
			for (std::size_t index = 0; index < page.history.recent.size() && index < 3; ++index)
			{
				const AtlasCommit& commit = page.history.recent[index];
				ImGui::PushID(static_cast<int>(index) + 100);
				const float room = ImGui::GetContentRegionAvail().x - ImGui::CalcTextSize(commit.when.c_str()).x - theme.metrics.Scaled(24.0f);
				const std::string subject = FitToWidth(commit.subject, room);
				// The first file it changed opens; a commit of no indexed file shows only.
				std::string firstFile;
				for (const std::string& file : commit.files)
					if (file.find('.') != std::string::npos)
					{
						firstFile = file;
						break;
					}
				if (!firstFile.empty())
				{
					if (Link(theme, "##commit", subject.c_str()))
						OpenFile(firstFile, 0);
					if (ImGui::IsItemHovered())
						ImGui::SetTooltip("%s  %s\n%d %s, the first opens", commit.hash.c_str(), commit.subject.c_str(), commit.filesTotal, commit.filesTotal == 1 ? "file" : "files");
				}
				else
					ImGui::TextUnformatted(subject.c_str());
				ImGui::SameLine(0.0f, theme.metrics.Space(1));
				ImGui::TextDisabled("\xC2\xB7 %s", commit.when.c_str());
				ImGui::PopID();
			}
		}
		EndSizedCard();
		ImGui::EndGroup();
		ImGui::Dummy(ImVec2(0.0f, theme.metrics.Space(2)));
	}

	void GUI_RedSquirrelAtlas::DrawModuleMap(const RedSquirrelTheme& theme, const AtlasPage& page, float height)
	{
		if (page.moduleMap.empty())
		{
			TextDisabledWrapped("One part only: nothing to map.");
			return;
		}
		// The biggest parts get their own tile (up to 24; beyond that the rest share one at the end).
		constexpr std::size_t kTiles = 24;   // the biggest parts get a box with their name (cut to fit); the rest share one at the end
		std::vector<const AtlasModuleTile*> sorted;
		for (const AtlasModuleTile& tile : page.moduleMap)
			sorted.push_back(&tile);
		std::stable_sort(sorted.begin(), sorted.end(), [](const AtlasModuleTile* left, const AtlasModuleTile* right) { return left->files > right->files; });
		std::vector<float> values;
		int restFiles = 0;
		int restCount = 0;
		for (std::size_t index = 0; index < sorted.size(); ++index)
		{
			if (index < kTiles)
				values.push_back(static_cast<float>((std::max)(1, sorted[index]->files)));
			else
			{
				restFiles += sorted[index]->files;
				++restCount;
			}
		}
		// The rest goes where its size puts it, so the layout stays square (its index is kTiles, the last value).
		if (restCount > 0)
			values.push_back(static_cast<float>((std::max)(1, restFiles)));
		std::vector<int> order;   // value index in drawing order, biggest first
		for (std::size_t index = 0; index < values.size(); ++index)
			order.push_back(static_cast<int>(index));
		std::stable_sort(order.begin(), order.end(), [&values](int left, int right) {
			return (values[static_cast<std::size_t>(left)] > values[static_cast<std::size_t>(right)]);
		});
		std::vector<float> ordered;
		for (const int which : order)
			ordered.push_back(values[static_cast<std::size_t>(which)]);
		int mostChanges = 1;
		for (const AtlasModuleTile& tile : page.moduleMap)
			mostChanges = (std::max)(mostChanges, tile.changes);

		const ImVec2 origin = ImGui::GetCursorScreenPos();
		const float width = ImGui::GetContentRegionAvail().x;
		const std::vector<ImVec4> rects = Squarify(ordered, origin, ImVec2(origin.x + width, origin.y + height));
		const float gap = theme.metrics.Scaled(3.0f);
		const float rounding = theme.metrics.Scaled(8.0f);
		const float pad = theme.metrics.Scaled(10.0f);
		ImDrawList* drawList = ImGui::GetWindowDrawList();
		for (std::size_t place = 0; place < rects.size(); ++place)
		{
			const std::size_t index = static_cast<std::size_t>(order[place]);
			const bool rest = index >= kTiles;
			const ImVec2 min(rects[place].x + gap, rects[place].y + gap);
			const ImVec2 max(rects[place].z - gap, rects[place].w - gap);
			if (max.x - min.x < 4.0f || max.y - min.y < 4.0f)
				continue;
			const AtlasModuleTile* tile = rest ? nullptr : sorted[index];
			const std::string name = rest ? std::to_string(restCount) + " more" : tile->module;
			ImGui::SetCursorScreenPos(min);
			ImGui::PushID(static_cast<int>(index));
			const bool clicked = ImGui::InvisibleButton((name + "##mapTile" + std::to_string(index)).c_str(), ImVec2(max.x - min.x, max.y - min.y));
			const bool hovered = ImGui::IsItemHovered();
			ImGui::PopID();
			// Tinted by how often it changed lately: the hottest part in the accent, quiet ones in the surface.
			const float heat = tile == nullptr ? 0.0f : std::sqrt(static_cast<float>(tile->changes) / static_cast<float>(mostChanges));
			const Rgba surface = theme.Get(hovered ? Token::Surface2 : Token::Surface0);
			// Crisp: the charts' own scale (slate to amber) instead of the accent, the same colours as the timeline and
			// the hotspot plot. Copper stays for what can be pressed.
			const Rgba hot = theme.Crisp() ? chart::Heat(heat) : theme.Get(Token::Accent);
			// Quiet enough that the name and the numbers on the tile stay easy to read: the tile is tinted, not filled.
			const float tint = theme.Crisp() ? (heat > 0.0f ? 0.10f + heat * 0.20f : 0.0f) : heat * 0.28f;
			drawList->AddRectFilled(min, max, ToU32(Mix(surface, hot, tint)), rounding);
			drawList->AddRect(min, max, ToU32(Mix(theme.Get(Token::Border), hot, heat * 0.55f)), rounding, 0,
				hovered ? theme.metrics.Scaled(1.5f) : 1.0f);
			// What fits the tile: the name and its numbers when there is room, the name alone (cut, or on two lines) when
			// small, nothing when tiny (the tooltip has it all). Never outside the tile.
			const std::string facts = rest ? Grouped(restFiles) + (restFiles == 1 ? " file" : " files")
				: Grouped(tile->files) + (tile->files == 1 ? " file" : " files") + (tile->changes > 0 ? kDot + std::to_string(tile->changes) + (tile->changes == 1 ? " change" : " changes") : std::string());
			const std::string shortFacts = rest ? facts : Grouped(tile->files) + (tile->files == 1 ? " file" : " files");
			const float tileWidth = max.x - min.x;
			const float tileHeight = max.y - min.y;
			const float line = ImGui::GetTextLineHeight();
			const float inset = (std::min)(pad, (std::max)(theme.metrics.Scaled(4.0f), tileWidth * 0.08f));
			const ImVec2 textMin(min.x + inset, min.y + inset * 0.8f);
			const ImVec2 textMax(max.x - inset, max.y - inset * 0.8f);
			// A tile smaller than its own name shows no text at all (cut-off stubs are noise): the tooltip has the name.
			const int nameLines = tileHeight >= line * 3.0f + inset * 2.4f ? 2 : 1;
			const float nameWidth = ImGui::CalcTextSize(name.c_str()).x * 1.1f;   // bold is a little wider
			const bool nameFits = nameWidth <= (textMax.x - textMin.x) * (nameLines == 2 ? 1.8f : 1.0f);
			(void)nameFits;   // a name wider than its tile is cut to fit (the tooltip has it whole)
			const bool fitsName = tileWidth >= theme.metrics.Scaled(34.0f) && tileHeight >= line + inset * 1.6f;
			const bool fitsFacts = tileHeight >= line * 2.0f + inset * 2.4f;
			if (fitsName)
			{
				FittedStyle nameStyle;
				nameStyle.bold = true;
				nameStyle.lines = nameLines;
				nameStyle.tooltip = false;   // the tile's own tooltip says it all
				DrawFittedText(drawList, textMin, ImVec2(textMax.x, fitsFacts ? textMax.y - line : textMax.y), name, ToU32(theme.Get(Token::Text)), nameStyle);
			}
			if (fitsName && fitsFacts)
			{
				FittedStyle factsStyle;
				factsStyle.tooltip = false;
				const std::string shownFacts = FitToWidth(facts, textMax.x - textMin.x) == facts ? facts : shortFacts;
				DrawFittedText(drawList, ImVec2(textMin.x, textMax.y - line), textMax, shownFacts, ToU32(theme.Get(Token::TextMuted)), factsStyle);
			}
			if (hovered)
			{
				ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
				std::string tip = name + "\n" + facts;
				if (tile != nullptr && !tile->role.empty())
					tip += kDot + tile->role;
				ImGui::SetTooltip("%s", tip.c_str());
			}
			if (clicked && tile != nullptr)
				Navigate(Key("module", tile->module));
			else if (clicked)
				expandedSections.insert(Current() + "#parts");   // the rest: every part card below
		}
		ImGui::SetCursorScreenPos(ImVec2(origin.x, origin.y + height));
		ImGui::Dummy(ImVec2(width, 0.0f));
	}

	void GUI_RedSquirrelAtlas::DrawHotspots(const RedSquirrelTheme& theme, const AtlasPage& page)
	{
		// Where change and findings meet: the files changed most lately, weighted by the Survey's findings in them.
		std::map<std::string, int> findings;
		for (const auto& [file, found] : survey.topFiles)
			findings[file] = found;
		std::vector<std::pair<double, std::string>> ranked;
		for (const auto& [path, changes] : page.history.hotFiles)
		{
			if (path.find('.') == std::string::npos || changes < 2)
				continue;
			const auto found = findings.find(path);
			ranked.emplace_back(-static_cast<double>(changes) * (1.0 + (found == findings.end() ? 0.0 : std::log2(1.0 + found->second))), path);
		}
		std::sort(ranked.begin(), ranked.end());
		if (ranked.empty())
		{
			TextDisabledWrapped(page.history.commits == 0 ? "No git history here, so nothing to weigh." : "No file changed often lately.");
			return;
		}
		if (theme.Crisp() && page.history.hotLines.size() == page.history.hotFiles.size())
		{
			// Size against change: a large file that changes often sits top right. The ranked list under it stays, with
			// its links.
			std::vector<Bubble> bubbles;
			std::vector<std::string> paths;
			for (std::size_t index = 0; index < page.history.hotFiles.size() && bubbles.size() < 40; ++index)
			{
				const std::string& path = page.history.hotFiles[index].first;
				if (path.find('.') == std::string::npos)
					continue;
				const int changes = page.history.hotFiles[index].second;
				const int lines = page.history.hotLines[index];
				Bubble bubble;
				bubble.x = static_cast<float>(lines);
				bubble.y = static_cast<float>(changes);
				bubble.label = path.substr(path.find_last_of('/') == std::string::npos ? 0 : path.find_last_of('/') + 1);
				bubble.detail = std::to_string(changes) + (changes == 1 ? " commit" : " commits")
					+ (lines > 0 ? kDot + Grouped(lines) + (lines == 1 ? " line" : " lines") : std::string());   // a file that is gone has no lines to name
				bubbles.push_back(bubble);
				paths.push_back(path);
			}
			if (bubbles.size() >= 2)
			{
				const int picked = BubblePlot(theme, bubbles, "lines", "commits, 8 weeks", theme.metrics.Scaled(170.0f));
				if (picked >= 0)
					OpenFile(paths[static_cast<std::size_t>(picked)], 0);
				ImGui::Dummy(ImVec2(0.0f, theme.metrics.Space(1)));
			}
		}
		const double top = -ranked.front().first;
		const float barWidth = (std::max)(1.0f, ImGui::GetContentRegionAvail().x * 0.42f);
		const float barHeight = theme.metrics.Scaled(6.0f);
		for (std::size_t index = 0; index < ranked.size() && index < 4; ++index)
		{
			const std::string& path = ranked[index].second;
			const std::string name = path.substr(path.find_last_of('/') == std::string::npos ? 0 : path.find_last_of('/') + 1);
			ImGui::PushID(static_cast<int>(index) + 200);
			const float rowTop = ImGui::GetCursorScreenPos().y;
			if (Link(theme, "##hot", FitToWidth(name, ImGui::GetContentRegionAvail().x - barWidth - theme.metrics.Space(3)).c_str()))
				OpenFile(path, 0);
			if (ImGui::IsItemHovered())
			{
				const auto found = findings.find(path);
				ImGui::SetTooltip("%s\n%s", path.c_str(), found == findings.end() ? "no findings in the last Survey"
					: (std::to_string(found->second) + (found->second == 1 ? " finding" : " findings") + " in the last Survey").c_str());
			}
			const float right = ImGui::GetWindowPos().x + ImGui::GetWindowContentRegionMax().x;
			const ImVec2 barMin(right - barWidth, rowTop + (ImGui::GetTextLineHeight() - barHeight) * 0.5f);
			ImDrawList* drawList = ImGui::GetWindowDrawList();
			drawList->AddRectFilled(barMin, ImVec2(right, barMin.y + barHeight), ToU32(theme.Get(Token::Surface2)), barHeight);
			const float fraction = static_cast<float>(-ranked[index].first / top);
			drawList->AddRectFilled(barMin, ImVec2(barMin.x + barWidth * fraction, barMin.y + barHeight),
				ToU32(index == 0 ? theme.Get(Token::Accent) : Mix(theme.Get(Token::Accent), theme.Get(Token::Warning), 0.6f)), barHeight);
			ImGui::PopID();
		}
	}

	void GUI_RedSquirrelAtlas::DrawModuleDashboard(const RedSquirrelTheme& theme, const AtlasPage& page, float width)
	{
		const AtlasModuleTile* own = page.moduleMap.empty() ? nullptr : &page.moduleMap.front();
		const AtlasSection* usedBy = nullptr;
		const AtlasSection* uses = nullptr;
		const AtlasSection* files = nullptr;
		for (const AtlasSection& section : page.sections)
		{
			if (section.id == "used_by")
				usedBy = &section;
			else if (section.id == "uses")
				uses = &section;
			else if (section.id == "files")
				files = &section;
		}
		std::vector<StatTile> tiles;
		tiles.push_back({ "Files", files == nullptr ? "0" : Grouped(static_cast<int>(files->rows.size())), Token::Text, "with code" });
		if (own != nullptr && own->classes > 0)   // "0 classes" says less than leaving the tile out
			tiles.push_back({ "Classes", Grouped(own->classes), Token::Text, "" });
		if (usedBy != nullptr && !usedBy->rows.empty())   // "0" says less than leaving the tile out
			tiles.push_back({ "Used by modules", std::to_string(usedBy->rows.size()), Token::Text, "" });
		if (uses != nullptr && !uses->rows.empty())
			tiles.push_back({ "Uses modules", std::to_string(uses->rows.size()), Token::Text, "" });
		if (page.history.commits > 0 || !page.history.recent.empty())
			tiles.push_back({ "Changed, 30 days", (page.history.capped ? "\xE2\x89\xA5" : "") + std::to_string(page.history.lastThirtyDays), Token::Text, "",
				&page.history.weekly });
		else
			tiles.push_back({ "Changed, 30 days", "-", Token::TextMuted, "no git history" });
		ImGui::Spacing();
		StatTiles(theme, tiles, width);
		ImGui::Dummy(ImVec2(0.0f, theme.metrics.Space(2)));

		const float gap = theme.metrics.Space(3);
		const bool twoColumns = width > theme.metrics.Scaled(760.0f);
		const float leftWidth = (std::max)(1.0f, twoColumns ? std::floor((width - gap) * 0.6f) : width);
		const float rightWidth = (std::max)(1.0f, twoColumns ? width - leftWidth - gap : width);
		ImGui::BeginGroup();
		if (BeginSizedCard(theme, "##connects", "How it connects", leftWidth, "from the includes"))
		{
			DrawConnections(theme, page.name, usedBy, uses);
		}
		EndSizedCard();
		ImGui::EndGroup();
		if (twoColumns)
			ImGui::SameLine(0.0f, gap);
		ImGui::BeginGroup();
		if (BeginSizedCard(theme, "##mainClasses", "Main classes", rightWidth, ""))
		{
			std::vector<std::string> classes;
			if (own != nullptr)
				for (const std::string& name : own->keyClasses)
					if (!name.empty() && std::find(classes.begin(), classes.end(), name) == classes.end())
						classes.push_back(name);
			if (classes.empty())
				TextDisabledWrapped("No class the rest of the code calls often.");
			else
			{
				PushCode();
				for (std::size_t index = 0; index < classes.size() && index < 8; ++index)
				{
					const std::string& name = classes[index];
					const std::string label = name.substr(name.rfind("::") == std::string::npos ? 0 : name.rfind("::") + 2);
					if (index > 0)
						ImGui::SameLine();
					if (ImGui::GetContentRegionAvail().x < ImGui::CalcTextSize(label.c_str()).x + theme.metrics.Scaled(28.0f))
						ImGui::NewLine();
					ImGui::PushID(static_cast<int>(index));
					PillStyle style = TintedPill(theme, Token::Warning, 0.14f);
					style.tag = true;
					if (DrawPill(theme, (label + "##mainClass").c_str(), style))
						Navigate(Key("symbol", name));
					ImGui::PopID();
				}
				PopCode();
			}
		}
		EndSizedCard();
		ImGui::Dummy(ImVec2(0.0f, gap - ImGui::GetStyle().ItemSpacing.y));
		if (BeginSizedCard(theme, "##oneLine", "In one line", rightWidth, ""))
		{
			// The index's own words; a model's summary, when there is one, follows the dashboard as before.
			for (const std::string& sentence : page.sentences)
				ImGui::TextWrapped("%s", sentence.c_str());
			TextDisabledWrapped("built from the index each time it is opened");
		}
		EndSizedCard();
		ImGui::EndGroup();
		ImGui::Dummy(ImVec2(0.0f, theme.metrics.Space(2)));
	}

	void GUI_RedSquirrelAtlas::DrawConnections(const RedSquirrelTheme& theme, const std::string& module, const AtlasSection* usedBy, const AtlasSection* uses)
	{
		// Users on the left, the module in the middle, what it uses on the right; each box opens its module.
		constexpr std::size_t kSide = 5;
		const float width = ImGui::GetContentRegionAvail().x;
		const float boxHeight = ImGui::GetFrameHeight() + theme.metrics.Scaled(4.0f);
		const float boxWidth = (std::max)(1.0f, (std::min)(theme.metrics.Scaled(170.0f), width * 0.3f));
		const float rowGap = theme.metrics.Scaled(12.0f);
		const auto sideRows = [&](const AtlasSection* section) {
			return (section == nullptr ? std::size_t(0) : (std::min)(section->rows.size(), kSide) + (section->rows.size() > kSide ? 1 : 0));
		};
		const std::size_t leftCount = sideRows(usedBy);
		const std::size_t rightCount = sideRows(uses);
		const std::size_t rows = (std::max)(std::size_t(1), (std::max)(leftCount, rightCount));
		const float labelHeight = ImGui::GetTextLineHeight() + theme.metrics.Scaled(6.0f);
		const float height = labelHeight + static_cast<float>(rows) * (boxHeight + rowGap);
		const ImVec2 origin = ImGui::GetCursorScreenPos();
		ImDrawList* drawList = ImGui::GetWindowDrawList();
		const ImU32 line = ToU32(theme.Get(Token::TextMuted));
		const float rounding = theme.metrics.Scaled(6.0f);
		DrawLoggedText(drawList, ImVec2(origin.x, origin.y), ToU32(theme.Get(Token::TextMuted)), "USED BY");
		DrawLoggedText(drawList, ImVec2(origin.x + width - boxWidth, origin.y), ToU32(theme.Get(Token::TextMuted)), "USES");
		const float top = origin.y + labelHeight;
		const float middleY = top + (static_cast<float>(rows) * (boxHeight + rowGap) - rowGap) * 0.5f;
		const ImVec2 centreMin(origin.x + (width - boxWidth) * 0.5f, middleY - boxHeight * 0.5f);
		const ImVec2 centreMax(centreMin.x + boxWidth, centreMin.y + boxHeight);

		const auto box = [&](const std::string& label, const std::string& id, ImVec2 min, bool accent, bool clickable) {
			const ImVec2 max(min.x + boxWidth, min.y + boxHeight);
			ImGui::SetCursorScreenPos(min);
			bool clicked = false;
			bool hovered = false;
			if (clickable)
			{
				clicked = ImGui::InvisibleButton((label + id).c_str(), ImVec2(boxWidth, boxHeight));
				hovered = ImGui::IsItemHovered();
			}
			const Rgba fill = accent ? Mix(theme.Get(Token::Surface1), theme.Get(Token::Accent), 0.22f) : theme.Get(hovered ? Token::Surface2 : Token::Surface0);
			drawList->AddRectFilled(min, max, ToU32(fill), rounding);
			drawList->AddRect(min, max, ToU32(accent ? theme.Get(Token::Accent) : theme.Get(Token::Border)), rounding);
			FittedStyle centred;
			centred.align = TextAlign::Centre;
			centred.middle = true;
			DrawFittedText(drawList, ImVec2(min.x + theme.metrics.Scaled(6.0f), min.y), ImVec2(max.x - theme.metrics.Scaled(6.0f), max.y), label,
				ToU32(accent ? theme.Get(Token::Accent) : theme.Get(Token::Text)), centred);
			if (hovered)
				ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
			return clicked;
		};
		const auto side = [&](const AtlasSection* section, std::size_t count, bool left) {
			if (section == nullptr || count == 0)
				return;
			const float columnX = left ? origin.x : origin.x + width - boxWidth;
			const float busX = left ? (columnX + boxWidth + centreMin.x) * 0.5f : (centreMax.x + columnX) * 0.5f;
			const float firstY = top + (static_cast<float>(rows - count) * (boxHeight + rowGap)) * 0.5f;
			float lowest = middleY;
			float highest = middleY;
			for (std::size_t index = 0; index < count; ++index)
			{
				const bool more = index == kSide;
				const ImVec2 min(columnX, firstY + static_cast<float>(index) * (boxHeight + rowGap));
				const float rowMiddle = min.y + boxHeight * 0.5f;
				lowest = (std::min)(lowest, rowMiddle);
				highest = (std::max)(highest, rowMiddle);
				drawList->AddLine(ImVec2(left ? min.x + boxWidth : busX, rowMiddle), ImVec2(left ? busX : min.x, rowMiddle), line);
				if (!left)
					drawList->AddTriangleFilled(ImVec2(min.x, rowMiddle), ImVec2(min.x - 6.0f, rowMiddle - 4.0f), ImVec2(min.x - 6.0f, rowMiddle + 4.0f), line);
				ImGui::PushID(left ? 300 + static_cast<int>(index) : 400 + static_cast<int>(index));
				if (more)
					box("+ " + std::to_string(section->rows.size() - kSide) + " more", "##more", min, false, false);
				else if (box(section->rows[index].label, left ? "##usedByBox" : "##usesBox", min, false, true))
					Follow(section->rows[index]);
				ImGui::PopID();
			}
			drawList->AddLine(ImVec2(busX, lowest), ImVec2(busX, highest), line);
			drawList->AddLine(ImVec2(busX, middleY), ImVec2(left ? centreMin.x : centreMax.x, middleY), line);
			if (left)
				drawList->AddTriangleFilled(ImVec2(centreMin.x, middleY), ImVec2(centreMin.x - 6.0f, middleY - 4.0f), ImVec2(centreMin.x - 6.0f, middleY + 4.0f), line);
		};
		side(usedBy, leftCount, true);
		side(uses, rightCount, false);
		box(module, "##centre", centreMin, true, false);
		if (leftCount == 0 && rightCount == 0)
			DrawFittedText(drawList, ImVec2(origin.x, centreMax.y + rowGap), ImVec2(origin.x + width, centreMax.y + rowGap + labelHeight),
				"No other module includes it, and it includes none.", ToU32(theme.Get(Token::TextMuted)));
		ImGui::SetCursorScreenPos(ImVec2(origin.x, origin.y + height + (leftCount == 0 && rightCount == 0 ? labelHeight : 0.0f)));
		ImGui::Dummy(ImVec2(width, 0.0f));
	}
}

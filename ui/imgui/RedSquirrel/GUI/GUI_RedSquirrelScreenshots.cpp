#include "GUI_RedSquirrelScreenshots.h"
#include "GUI_RedSquirrelPictureFile.h"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <ctime>
#include <fstream>

#include "imgui_internal.h"
#include "GUI_RedSquirrelThemeRuntime.h"
#include "GUI_RedSquirrelWidgets.h"
#include "IconsFontAwesome7.h"
#include "RedSquirrelCapabilities.h"
#include "RedSquirrelPaths.h"

namespace redsquirrel
{
	namespace
	{
		const char* const kPanels[] = { "Window", "Atlas", "Chat", "PR", "Memory", "Chains" };

		const char* WindowOf(const std::string& panel)
		{
			if (panel == "atlas") return "###RedSquirrel/Atlas";
			if (panel == "chat") return "###RedSquirrel/Chat";
			if (panel == "pr") return "###RedSquirrel/PR";
			if (panel == "memory") return "###RedSquirrel/Memory";
			if (panel == "flows") return "###RedSquirrel/Flows";
			return nullptr;
		}

		std::string Lower(std::string text)
		{
			std::transform(text.begin(), text.end(), text.begin(), [](unsigned char letter) { return static_cast<char>(std::tolower(letter)); });
			return text;
		}

		// The key of a panel as the code knows it: the Chains page is still "flows" inside.
		std::string PanelKey(const char* shown)
		{
			const std::string key = Lower(shown);
			return (key == "chains" ? std::string("flows") : key);
		}

		// The Markdown line that shows a shot anywhere: in a note, a chat, an exported page.
		std::string MarkdownFor(const std::filesystem::path& file)
		{
			return ("![" + file.stem().string() + "](" + file.generic_string() + ")");
		}
	}

	std::string GUI_RedSquirrelScreenshots::NewestShot()
	{
		static std::string newest;
		static double lookedAt = -10.0;
		if (ImGui::GetTime() - lookedAt < 1.0)
			return newest;
		lookedAt = ImGui::GetTime();
		newest.clear();
		std::error_code error;
		for (const auto& entry : std::filesystem::directory_iterator(Folder(), error))
			if (entry.path().extension() == ".png" && entry.path().filename().string() > std::filesystem::path(newest).filename().string())
				newest = entry.path().generic_string();
		return newest;
	}

	std::filesystem::path GUI_RedSquirrelScreenshots::Folder()
	{
		return (DefaultDataFolder() / "Screenshots");
	}

	bool GUI_RedSquirrelScreenshots::CopyOn()
	{
		return (RedSquirrelCapabilities::Setting("screenshot_copy") == "on");
	}

	std::filesystem::path GUI_RedSquirrelScreenshots::NewFile(const std::string& panel)
	{
		const std::time_t now = std::chrono::system_clock::to_time_t(std::chrono::system_clock::now());
		std::tm local{};
#ifdef _WIN32
		localtime_s(&local, &now);
#else
		localtime_r(&now, &local);
#endif
		char stamp[32];
		std::strftime(stamp, sizeof(stamp), "%Y%m%d-%H%M%S", &local);
		std::filesystem::path file = Folder() / ("RedSquirrel-" + std::string(stamp) + "-" + (panel.empty() ? "window" : panel) + ".png");
		for (int extra = 2; std::filesystem::exists(file); ++extra)
			file = Folder() / ("RedSquirrel-" + std::string(stamp) + "-" + (panel.empty() ? "window" : panel) + "-" + std::to_string(extra) + ".png");
		return file;
	}

	void GUI_RedSquirrelScreenshots::Ask(const std::string& panel, const std::string& when, std::filesystem::path file)
	{
		if (!canCapture)
			return;
		if (RedSquirrelCapabilities::Setting("screenshots") == "off")
		{   // the person turned shots off: none from the lens, the shortcut, a timer or an agent
			lastMessage = "Screenshots are off (the camera's panel turns them on).";
			return;
		}
		const std::string chosen = Lower(panel.empty() ? "window" : panel);
		Pending shot{ file.empty() ? NewFile(chosen) : std::move(file), chosen, 0.0, {} };
		if (when.rfind("event:", 0) == 0)
			shot.event = when.substr(6);
		else
		{
			// "now" still waits a moment: the menu that asked closes first, and a page just opened settles.
			const double delay = when.rfind("delay:", 0) == 0 ? std::atof(when.c_str() + 6) : 0.35;
			shot.due = ImGui::GetTime() + (std::max)(delay, 0.35);
		}
		pending.push_back(std::move(shot));
	}

	void GUI_RedSquirrelScreenshots::Tick(bool answerBusy, bool indexBusy, int place)
	{
		// Events turn a waiting shot into one due a moment later, so what finished is drawn first.
		const bool answerDone = lastAnswerBusy && !answerBusy;
		const bool indexDone = lastIndexBusy && !indexBusy;
		const bool placeChanged = lastPlace >= 0 && place != lastPlace;
		lastAnswerBusy = answerBusy;
		lastIndexBusy = indexBusy;
		lastPlace = place;
		currentPanel = place == 0 ? "atlas" : place == 1 ? "pr" : place == 2 ? "memory" : place == 5 ? "flows" : "window";
		// The shortcut: this place, or with Alt the whole window.
		if (canCapture && ImGui::IsKeyChordPressed(ImGuiMod_Ctrl | ImGuiMod_Shift | ImGuiMod_Alt | ImGuiKey_S))
			Ask("window", "now");
		else if (canCapture && ImGui::IsKeyChordPressed(ImGuiMod_Ctrl | ImGuiMod_Shift | ImGuiKey_S))
			Ask(currentPanel, "now");
		const double now = ImGui::GetTime();
		for (Pending& shot : pending)
			if (shot.due <= 0.0 && ((shot.event == "answer_done" && answerDone) || (shot.event == "index_done" && indexDone)
				|| (shot.event == "place_changed" && placeChanged)))
				shot.due = now + 0.6;
		if (ready)
			return;
		const auto due = std::find_if(pending.begin(), pending.end(), [&](const Pending& shot) { return shot.due > 0.0 && shot.due <= now; });
		if (due == pending.end())
			return;
		Request request{ due->file, {} };
		if (const char* name = WindowOf(due->panel))
			if (const ImGuiWindow* window = ImGui::FindWindowByName(name); window != nullptr && window->WasActive)
			{
				const ImVec2 scale = ImGui::GetIO().DisplayFramebufferScale;
				const ImVec2 origin = ImGui::GetMainViewport()->Pos;
				request.crop = ImVec4((window->Pos.x - origin.x) * scale.x, (window->Pos.y - origin.y) * scale.y,
					(window->Pos.x - origin.x + window->Size.x) * scale.x, (window->Pos.y - origin.y + window->Size.y) * scale.y);
			}
		std::error_code error;
		std::filesystem::create_directories(request.file.parent_path(), error);
		if (CopyOn())
			ImGui::SetClipboardText(MarkdownFor(request.file).c_str());
		lastMessage = "Saved " + request.file.filename().string() + (CopyOn() ? ", copied as Markdown" : "");
		flashUntil = now + 0.5;
		recentRead = -100.0;
		ready = request;
		pending.erase(due);
	}

	std::optional<GUI_RedSquirrelScreenshots::Request> GUI_RedSquirrelScreenshots::TakeRequest()
	{
		std::optional<Request> request = std::move(ready);
		ready.reset();
		return request;
	}

	const GUI_RedSquirrelScreenshots::Thumbnail& GUI_RedSquirrelScreenshots::Load(const std::filesystem::path& file)
	{
		const std::string key = file.generic_string();
		const auto known = thumbnails.find(key);
		if (known != thumbnails.end() && (known->second.texture != nullptr || known->second.missing))
			return known->second;
		Thumbnail& thumbnail = thumbnails[key];
		// The .thumb beside the PNG: "RST1", width and height as 32-bit numbers, then RGB rows.
		std::filesystem::path thumbFile = file;
		thumbFile.replace_extension(".thumb");
		std::ifstream stream(thumbFile, std::ios::binary);
		char magic[4] = {};
		std::uint32_t width = 0;
		std::uint32_t height = 0;
		if (!stream.read(magic, 4) || std::string(magic, 4) != "RST1" || !stream.read(reinterpret_cast<char*>(&width), 4)
			|| !stream.read(reinterpret_cast<char*>(&height), 4) || width == 0 || height == 0 || width > 2048 || height > 2048)
		{
			// Not a screenshot with its thumbnail: any picture a document points at, read from the file itself.
			std::vector<unsigned char> rgba;
			int pictureWidth = 0;
			int pictureHeight = 0;
			if (!ReadPictureFile(file, 1280, rgba, pictureWidth, pictureHeight))
			{
				thumbnail.missing = true;
				return thumbnail;
			}
			ImTextureData* texture = IM_NEW(ImTextureData)();
			texture->Create(ImTextureFormat_RGBA32, pictureWidth, pictureHeight);
			std::copy(rgba.begin(), rgba.end(), texture->Pixels);
			texture->UseColors = true;
			ImGui::RegisterUserTexture(texture);
			thumbnail.texture = texture;
			thumbnail.width = pictureWidth;
			thumbnail.height = pictureHeight;
			thumbnail.picture = true;
			return thumbnail;
		}
		std::vector<unsigned char> rgb(static_cast<std::size_t>(width) * height * 3);
		if (!stream.read(reinterpret_cast<char*>(rgb.data()), static_cast<std::streamsize>(rgb.size())))
		{
			thumbnail.missing = true;
			return thumbnail;
		}
		ImTextureData* texture = IM_NEW(ImTextureData)();
		texture->Create(ImTextureFormat_RGBA32, static_cast<int>(width), static_cast<int>(height));
		for (std::size_t pixel = 0; pixel < static_cast<std::size_t>(width) * height; ++pixel)
		{
			unsigned char* target = texture->Pixels + pixel * 4;
			target[0] = rgb[pixel * 3];
			target[1] = rgb[pixel * 3 + 1];
			target[2] = rgb[pixel * 3 + 2];
			target[3] = 255;
		}
		texture->UseColors = true;
		ImGui::RegisterUserTexture(texture);
		thumbnail.texture = texture;
		thumbnail.width = static_cast<int>(width);
		thumbnail.height = static_cast<int>(height);
		return thumbnail;
	}

	bool GUI_RedSquirrelScreenshots::DrawThumbnail(const std::string& path, ImVec2 largest)
	{
		const Thumbnail& thumbnail = Load(path);
		if (thumbnail.texture == nullptr || thumbnail.width <= 0 || thumbnail.height <= 0)
			return false;
		const float scale = (std::min)(largest.x / static_cast<float>(thumbnail.width), largest.y / static_cast<float>(thumbnail.height));
		const ImVec2 size(static_cast<float>(thumbnail.width) * scale, static_cast<float>(thumbnail.height) * scale);
		ImGui::Image(thumbnail.texture->GetTexRef(), size);
		return true;
	}

	bool GUI_RedSquirrelScreenshots::DrawImage(const RedSquirrelTheme& theme, const std::string& path, const std::string& alt, float width)
	{
		const Thumbnail& thumbnail = Load(path);
		if (thumbnail.texture == nullptr)
			return false;
		// A picture card: the shot at the card's width (never wider than it was taken), its name and when, underneath.
		const float padding = theme.metrics.Scaled(8.0f);
		const float shown = (std::min)(width - padding * 2.0f, static_cast<float>(thumbnail.width) * 1.5f);
		const float height = shown * static_cast<float>(thumbnail.height) / static_cast<float>(thumbnail.width);
		const ImVec2 min = ImGui::GetCursorScreenPos();
		const ImVec2 max(min.x + shown + padding * 2.0f, min.y + height + padding * 2.0f + ImGui::GetTextLineHeight() + theme.metrics.Scaled(4.0f));
		const float rounding = theme.metrics.Scaled(theme.metrics.radiusMedium);
		ImDrawList* drawList = ImGui::GetWindowDrawList();
		drawList->AddRectFilled(min, max, ToU32(theme.Get(Token::Surface1)), rounding);
		drawList->AddRect(min, max, ToU32(theme.Get(Token::Border)), rounding, 1.0f);
		ImGui::SetCursorScreenPos(ImVec2(min.x + padding, min.y + padding));
		ImGui::Image(thumbnail.texture->GetTexRef(), ImVec2(shown, height));
		if (ImGui::IsItemHovered())
			ImGui::SetTooltip("%s\nClick to copy the path", path.c_str());
		if (ImGui::IsItemClicked())
			ImGui::SetClipboardText(path.c_str());
		ImGui::SetCursorScreenPos(ImVec2(min.x + padding, min.y + padding + height + theme.metrics.Scaled(4.0f)));
		ImGui::TextDisabled("%s  %s", thumbnail.picture ? ICON_FA_IMAGE : ICON_FA_CAMERA, alt.empty() ? std::filesystem::path(path).stem().string().c_str() : alt.c_str());
		ImGui::SetCursorScreenPos(ImVec2(min.x, max.y + theme.metrics.Scaled(6.0f)));
		ImGui::Dummy(ImVec2(0.0f, 0.0f));
		return true;
	}

	void GUI_RedSquirrelScreenshots::DrawButton(const RedSquirrelTheme& theme, const RedSquirrelTheme& placeTheme, float size)
	{
		if (!canCapture)
			return;
		ImGui::PushID("##camera");
		const double now = ImGui::GetTime();
		const bool flashing = now < flashUntil;
		const bool waiting = !pending.empty();
		// A round lens: the accent ring when a shot waits, filled for a moment when one is taken.
		const ImVec2 min = ImGui::GetCursorScreenPos();
		const bool clicked = ImGui::InvisibleButton("##lens", ImVec2(size, size));
		// Hovered even while a text box keeps the keyboard: the camera is often wanted mid-typing.
		const bool hovered = ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenBlockedByActiveItem);
		const ImVec2 centre(min.x + size * 0.5f, min.y + size * 0.5f);
		ImDrawList* drawList = ImGui::GetWindowDrawList();
		const float flash = flashing ? static_cast<float>((flashUntil - now) / 0.5) : 0.0f;
		// The lens wears the place's accent: see-through glass with a ring, the icon lit from behind by a soft glow that
		// grows on hover and flares for a moment when a shot is taken.
		const Rgba accent = placeTheme.Get(Token::Accent);
		const auto tint = [&](float alpha) { Rgba colour = accent; colour.alpha = alpha; return ToU32(colour); };
		const float radius = size * 0.5f;
		drawList->AddCircleFilled(centre, radius, tint((hovered ? 0.26f : 0.16f) + flash * 0.5f));
		const float glow = (hovered ? 1.0f : 0.7f) + flash;
		for (int ring = 4; ring >= 1; --ring)   // the glow: wide and faint outside, small and brighter at the icon
			drawList->AddCircleFilled(centre, radius * (0.28f + 0.11f * static_cast<float>(ring)), tint(0.07f * glow));
		drawList->AddCircle(centre, radius - 0.75f, tint(hovered ? 0.95f : 0.7f), 0, 1.5f);
		if (waiting)
		{
			const float turn = static_cast<float>(std::fmod(now * 2.0, 6.2831853));
			drawList->PathArcTo(centre, size * 0.5f - 1.5f, turn, turn + 4.2f, 24);
			drawList->PathStroke(ToU32(theme.Get(Token::Accent)), ImDrawFlags_None, 2.0f);
		}
		const ImVec2 icon = ImGui::CalcTextSize(ICON_FA_CAMERA);
		DrawLoggedText(drawList, ImVec2(centre.x - icon.x * 0.5f, centre.y - icon.y * 0.5f), ToU32(Mix(accent, Rgba{ 1.0f, 1.0f, 1.0f, 1.0f }, hovered ? 0.75f : 0.55f)), ICON_FA_CAMERA);
		// The lens takes a shot; while shots wait (a timer, an event) it cancels them instead.
		if (clicked && waiting)
		{
			pending.clear();
			lastMessage = "Waiting shots cancelled.";
		}
		else if (clicked)
			Ask(currentPanel, "now");
		if (hovered && waiting)
			ImGui::SetTooltip("%zu shot%s waiting. Click to cancel %s.", pending.size(), pending.size() == 1 ? "" : "s", pending.size() == 1 ? "it" : "them");
		if (BeginHoverPanel("##cameraPanel", theme.metrics.Scaled(660.0f), false, true, theme.metrics.Scaled(6.0f)))
		{
			// The panel starts on the place in front, so Now takes what is being looked at.
			if (ImGui::IsWindowAppearing())
				for (int index = 0; index < 6; ++index)
					if (PanelKey(kPanels[index]) == currentPanel)
						panelChoice = index;
			DrawPanel(theme, placeTheme);
			EndHoverPanel();
		}
		ImGui::PopID();
	}

	void GUI_RedSquirrelScreenshots::DrawPanel(const RedSquirrelTheme& theme, const RedSquirrelTheme& placeTheme)
	{
		ImGui::TextUnformatted(ICON_FA_CAMERA "  Screenshot");
		ImGui::SameLine();
		std::string shown = "the window";
		for (const char* name : kPanels)
			if (PanelKey(name) == currentPanel && currentPanel != "window")
				shown = std::string("the ") + name;
		ImGui::TextDisabled("the lens takes %s  ·  Ctrl+Shift+S, with Alt the whole window", shown.c_str());
		// The panel picker runs the full width; the row under it fills the same width, edge to edge.
		const float width = ImGui::GetContentRegionAvail().x;
		SegmentedControl(placeTheme, "##panel", kPanels, 6, &panelChoice, width);
		const std::string panel = PanelKey(kPanels[panelChoice]);
		const std::vector<float> widths = RowWidths(theme, { ICON_FA_CAMERA "  Now", "In 3 s", "When the answer is done", "When indexing ends" }, width);
		const char* const whens[] = { "now", "delay:3", "event:answer_done", "event:index_done" };
		const char* const labels[] = { ICON_FA_CAMERA "  Now", "In 3 s", "When the answer is done", "When indexing ends" };
		for (int index = 0; index < 4; ++index)
		{
			if (index > 0)
				ImGui::SameLine();
			const bool clicked = index == 0 ? PillButton(theme, labels[index], placeTheme.Get(Token::Accent), widths[0])
				: ImGui::Button(labels[index], ImVec2(widths[static_cast<std::size_t>(index)], 0.0f));
			if (clicked)
			{
				Ask(panel, whens[index]);
				ImGui::CloseCurrentPopup();
			}
		}
		bool shotsOn = RedSquirrelCapabilities::Setting("screenshots") != "off";
		if (Switch(theme, "##shotsOn", &shotsOn))
		{
			RedSquirrelCapabilities::SetSetting("screenshots", shotsOn ? "on" : "off");
			if (!shotsOn)
				pending.clear();
		}
		ImGui::SameLine();
		ImGui::AlignTextToFramePadding();
		ImGui::TextUnformatted("Screenshots on");
		if (ImGui::IsItemHovered())
			ImGui::SetTooltip("Off: no shots at all, from the lens, Ctrl+Shift+S, a timer, an event or an agent. Waiting ones are dropped.");
		ImGui::SameLine(0.0f, theme.metrics.Space(5));
		bool copy = CopyOn();
		if (Switch(theme, "##copy", &copy))
			RedSquirrelCapabilities::SetSetting("screenshot_copy", copy ? "on" : "off");
		ImGui::SameLine();
		ImGui::AlignTextToFramePadding();
		ImGui::TextUnformatted("Copy the screenshot");
		if (ImGui::IsItemHovered())
			ImGui::SetTooltip("Each shot goes on the clipboard as a Markdown picture line, ready for a note, a page or a chat.\n"
				"Agents take shots too (ui/screenshot) and can turn this on or off for theirs.");
		if (!pending.empty())
		{
			ImGui::TextDisabled("%zu waiting", pending.size());
			ImGui::SameLine();
			if (ChipButton(theme, "Cancel"))
				pending.clear();
		}
		if (!lastMessage.empty())
			TextColoredWrapped(ToVec4(theme.Get(Token::Success)), "%s", lastMessage.c_str());

		// The newest shots as small cards: a click copies the Markdown line.
		if (ImGui::GetTime() - recentRead > 2.0)
		{
			recentRead = ImGui::GetTime();
			recent.clear();
			std::error_code error;
			for (const auto& entry : std::filesystem::directory_iterator(Folder(), error))
				if (entry.path().extension() == ".png")
					recent.push_back(entry.path());
			std::sort(recent.begin(), recent.end(), [](const auto& left, const auto& right) { return left.filename().string() > right.filename().string(); });
			if (recent.size() > 4)
				recent.resize(4);
		}
		if (recent.empty())
			return;
		ImGui::Separator();
		// Four tiles fill the row, the same width as the controls above.
		const float tile = std::floor((ImGui::GetContentRegionAvail().x - ImGui::GetStyle().ItemSpacing.x * 3.0f) / 4.0f) - ImGui::GetStyle().FramePadding.x * 2.0f;
		for (std::size_t index = 0; index < recent.size(); ++index)
		{
			if (index > 0)
				ImGui::SameLine();
			ImGui::BeginGroup();
			ImGui::PushID(static_cast<int>(index));
			const Thumbnail& thumbnail = Load(recent[index]);
			if (thumbnail.texture != nullptr)
			{
				const float height = tile * static_cast<float>(thumbnail.height) / static_cast<float>(thumbnail.width);
				if (ImGui::ImageButton("##shot", thumbnail.texture->GetTexRef(), ImVec2(tile, height)))
					ImGui::SetClipboardText(MarkdownFor(recent[index]).c_str());
			}
			else if (ImGui::Button(recent[index].stem().string().c_str(), ImVec2(tile, 0.0f)))
				ImGui::SetClipboardText(MarkdownFor(recent[index]).c_str());
			if (ImGui::IsItemHovered())
				ImGui::SetTooltip("%s\nClick to copy it as Markdown", recent[index].filename().string().c_str());
			ImGui::PopID();
			ImGui::EndGroup();
		}
	}
}

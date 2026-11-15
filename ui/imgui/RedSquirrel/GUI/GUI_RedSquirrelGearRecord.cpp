#include "GUI_RedSquirrelGearRecord.h"

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <deque>
#include <fstream>
#include <sstream>

#include "GUI_RedSquirrelWidgets.h"
#include "IconsFontAwesome7.h"
#include "RedSquirrelGearWalk.h"
#include "RedSquirrelLog.h"
#include "RedSquirrelPaths.h"

namespace redsquirrel
{
	namespace
	{
		constexpr const char* kRecordId = "gearRecord";
		constexpr const char* kStopId = "gearStop";
		constexpr const char* kChipId = "gearChip";

		std::string AppVersion()
		{
			return (std::string("RedSquirrel, built ") + __DATE__ + " " + __TIME__);
		}

		std::string ElapsedText(double seconds)
		{
			const int whole = (std::max)(0, static_cast<int>(seconds));
			char text[16];
			std::snprintf(text, sizeof(text), "%d:%02d", whole / 60, whole % 60);
			return text;
		}

		std::vector<std::string> SplitLines(const std::string& text)
		{
			std::vector<std::string> lines;
			std::istringstream stream(text);
			for (std::string line; std::getline(stream, line);)
				lines.push_back(line);
			return lines;
		}

		// "![Step 1](shots/001.png)" -> "shots/001.png"; empty for any other line.
		std::string PictureOfLine(const std::string& line)
		{
			const std::size_t first = line.find_first_not_of(" \t");
			if (first == std::string::npos || line.compare(first, 2, "![") != 0)
				return {};
			const std::size_t open = line.find("](", first);
			const std::size_t close = line.rfind(')');
			if (open == std::string::npos || close == std::string::npos || close < open + 2)
				return {};
			return line.substr(open + 2, close - open - 2);
		}

		std::string WithoutMarks(std::string line)
		{
			for (std::size_t at; (at = line.find("**")) != std::string::npos;)
				line.erase(at, 2);
			return line;
		}
	}

	GUI_RedSquirrelGearRecord::GUI_RedSquirrelGearRecord()
		: recorder(DefaultDataFolder() / "Recordings", [] { GearOptions options; options.shotGapSeconds = 0.25; return options; }())
	{
		recorder.IgnoreItems({ kRecordId, kStopId, kChipId });   // the controls are not steps
	}

	GUI_RedSquirrelGearRecord::~GUI_RedSquirrelGearRecord()
	{
		logging = false;
		SetLogTap(nullptr);   // the tap points at this object
	}

	void GUI_RedSquirrelGearRecord::Start()
	{
		recorder.Install();
		// The app's log lines join the walk while it records. AddLog only queues the line (the walk is written on the UI
		// thread at the next frame), so a logging thread never waits on the disk.
		SetLogTap([this](LogLevel level, std::string_view message)
		{
			if (!logging.load() || level == LogLevel::Debug)
				return;
			recorder.AddLog(level == LogLevel::Error ? "error" : level == LogLevel::Warning ? "warning" : "info", std::string(message));
		});
	}

	std::string GUI_RedSquirrelGearRecord::StartRecording(const std::string& startedBy)
	{
		if (recorder.Recording())
			return recorder.Name();
		cardOpen = false;
		view = View::None;
		viewLines.clear();
		savedSteps.clear();
		const std::string name = recorder.Start(startedBy, { { "client", "ui" }, { "version", AppVersion() } });
		if (!recorder.Recording())
			return name;   // "not recording: <why>"
		lastFolder = recorder.Root() / name;
		logging = true;
		startedAt = ImGui::GetTime();
		return name;
	}

	std::string GUI_RedSquirrelGearRecord::StopRecording()
	{
		logging = false;   // before the walk closes, so no line is queued into a finished writer
		const std::string name = recorder.Stop();
		if (name.empty())
			return name;
		savedSteps.clear();
		readyThumbnails.clear();
		for (const WalkEvent& step : WalkPersonSteps(ReadWalk(lastFolder)))
			savedSteps.push_back({ WalkStepTitle(step), step.shot.empty() ? std::filesystem::path() : lastFolder / step.shot });
		cardOpen = true;
		view = View::None;
		viewLines.clear();
		return name;
	}

	void GUI_RedSquirrelGearRecord::DrawHeaderControls(const RedSquirrelTheme& theme)
	{
		if (!recorder.Recording())
		{
			const std::string label = std::string(ICON_FA_CIRCLE_DOT "  Record##") + kRecordId;
			if (StatusChip(theme, label.c_str(), Token::TextSecondary))
				StartRecording("person");
			if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenBlockedByActiveItem))   // also while a text box keeps the keyboard, like the pill itself
				ImGui::SetTooltip("Record what you do");
			return;
		}
		// ### keeps the chip's id while its words change every second.
		const std::string chip = std::string(ICON_FA_CIRCLE "  Recording  ") + ElapsedText(ImGui::GetTime() - startedAt) + "###" + kChipId;
		StatusChip(theme, chip.c_str(), Token::Error);
		if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenBlockedByActiveItem))   // also while a text box keeps the keyboard, like the pill itself
			ImGui::SetTooltip("Your clicks and key presses are saved on this PC, with a picture of each click.");
		ImGui::SameLine(0.0f, theme.metrics.Scaled(6.0f));
		const std::string stop = std::string(ICON_FA_STOP "  Stop##") + kStopId;
		if (StatusChip(theme, stop.c_str(), Token::Error))
			StopRecording();
		if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenBlockedByActiveItem))   // also while a text box keeps the keyboard, like the pill itself
			ImGui::SetTooltip("Save the recording");
	}

	std::optional<std::filesystem::path> GUI_RedSquirrelGearRecord::AfterFrame(const std::vector<GearItem>& items)
	{
		if (!recorder.Recording())
			return std::nullopt;
		recorder.Observe(items);
		recorder.DrawMarker();
		return recorder.AfterFrame();
	}

	Json GUI_RedSquirrelGearRecord::StateJson() const
	{
		return { { "gear_recording", recorder.Recording() ? "yes" : "no" }, { "gear_steps", recorder.Steps() },
			{ "gear_folder", ToUtf8(lastFolder.empty() ? recorder.Root() : lastFolder) }, { "gear_sent", "no" } };
	}

	std::vector<std::string> GUI_RedSquirrelGearRecord::LastLogLines(std::size_t count)
	{
		std::vector<std::string> lines;
		std::ifstream stream(DefaultDataFolder() / "redsquirrel.log", std::ios::binary);
		if (!stream)
			return lines;
		stream.seekg(0, std::ios::end);
		const std::streamoff size = stream.tellg();
		stream.seekg((std::max)(std::streamoff(0), size - 16384), std::ios::beg);
		std::deque<std::string> tail;
		for (std::string line; std::getline(stream, line);)
		{
			if (!line.empty() && line.back() == '\r')
				line.pop_back();
			tail.push_back(line.substr(0, 240));
			if (tail.size() > count)
				tail.pop_front();
		}
		lines.assign(tail.begin(), tail.end());
		return lines;
	}

	void GUI_RedSquirrelGearRecord::Open(View wanted)
	{
		view = wanted;
		const WalkSummary summary = SummarizeWalk(lastFolder);
		const std::vector<WalkEvent> events = ReadWalk(lastFolder);
		std::string text;
		if (wanted == View::Draft)
			text = WalkToRsui(summary, events);
		else if (wanted == View::Walkthrough)
			text = WalkToWalkthrough(summary, events, true);
		else
		{
			WalkReportContext context;
			context.appVersion = AppVersion();
			context.lastLogLines = LastLogLines(12);
			text = WalkToReport(summary, events, context);
		}
		viewLines = SplitLines(text);
	}

	bool GUI_RedSquirrelGearRecord::ThumbnailReady(const std::filesystem::path& shot)
	{
		const std::string key = shot.generic_string();
		if (readyThumbnails.contains(key))
			return true;
		// The picture is written by a worker thread: ready when its thumbnail is whole (12 bytes of header, then RGB rows).
		std::filesystem::path thumbnailFile = shot;
		thumbnailFile.replace_extension(".thumb");
		std::ifstream stream(thumbnailFile, std::ios::binary);
		char magic[4] = {};
		std::uint32_t width = 0;
		std::uint32_t height = 0;
		if (!stream.read(magic, 4) || std::string(magic, 4) != "RST1" || !stream.read(reinterpret_cast<char*>(&width), 4)
			|| !stream.read(reinterpret_cast<char*>(&height), 4))
			return false;
		std::error_code ignored;
		if (std::filesystem::file_size(thumbnailFile, ignored) != 12u + static_cast<std::uintmax_t>(width) * height * 3u)
			return false;
		readyThumbnails.insert(key);
		return true;
	}

	void GUI_RedSquirrelGearRecord::DrawViewLines(const RedSquirrelTheme& theme, const std::function<bool(const std::string&, ImVec2)>& drawThumbnail)
	{
		const ImVec4 muted = ToVec4(theme.Get(Token::TextMuted));
		ImGui::PushTextWrapPos(0.0f);
		for (const std::string& line : viewLines)
		{
			if (const std::string picture = PictureOfLine(line); !picture.empty())
			{
				const std::filesystem::path file = lastFolder / picture;
				if (ThumbnailReady(file))
				{
					ImGui::Indent(theme.metrics.Scaled(16.0f));
					drawThumbnail(file.generic_string(), ImVec2(theme.metrics.Scaled(190.0f), theme.metrics.Scaled(104.0f)));
					ImGui::Unindent(theme.metrics.Scaled(16.0f));
				}
				continue;
			}
			if (view != View::Draft && line.rfind("#", 0) == 0)
			{
				const std::size_t words = line.find_first_not_of("# ");
				ImGui::Spacing();
				TitleText(theme, words == std::string::npos ? "" : line.substr(words).c_str());
			}
			else if (line.empty())
				ImGui::Spacing();
			else if (view == View::Draft && line.rfind("#", 0) == 0)
				TextColoredWrapped(muted, "%s", line.c_str());
			else
				ImGui::TextUnformatted(WithoutMarks(line).c_str());
		}
		ImGui::PopTextWrapPos();
	}

	void GUI_RedSquirrelGearRecord::DrawSavedCard(const RedSquirrelTheme& theme, const std::function<bool(const std::string&, ImVec2)>& drawThumbnail)
	{
		if (!cardOpen || recorder.Recording())
			return;
		const ImGuiViewport* viewport = ImGui::GetMainViewport();
		const ImVec2 size((std::min)(viewport->WorkSize.x - theme.metrics.Scaled(80.0f), theme.metrics.Scaled(1000.0f)),
			(std::min)(viewport->WorkSize.y - theme.metrics.Scaled(120.0f), theme.metrics.Scaled(660.0f)));
		ImGui::SetNextWindowPos(ImVec2(viewport->WorkPos.x + (viewport->WorkSize.x - size.x) * 0.5f, viewport->WorkPos.y + (viewport->WorkSize.y - size.y) * 0.5f), ImGuiCond_Always);
		ImGui::SetNextWindowSize(size, ImGuiCond_Always);
		ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(theme.metrics.Scaled(16.0f), theme.metrics.Scaled(14.0f)));
		ImGui::PushStyleColor(ImGuiCol_WindowBg, ToVec4(theme.Get(Token::Surface1)));
		const ImGuiWindowFlags flags = ImGuiWindowFlags_NoDocking | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoCollapse
			| ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoTitleBar;
		if (ImGui::Begin("###RedSquirrel/RecordingSaved", nullptr, flags))
		{
			const StyleScope style(theme);
			if (!ImGui::IsPopupOpen("", ImGuiPopupFlags_AnyPopupId))
				ImGui::BringWindowToDisplayFront(ImGui::GetCurrentWindow());
			TitleText(theme, "Recording saved");
			ImGui::SameLine(ImGui::GetContentRegionMax().x - ImGui::GetFrameHeight());
			if (IconOnlyButton(ICON_FA_XMARK "##gearClose", ImVec2(ImGui::GetFrameHeight(), ImGui::GetFrameHeight())))
			{
				cardOpen = false;
				view = View::None;
			}
			TextDisabledWrapped("Saved on this PC, in the app data folder. Nothing was sent anywhere.");
			ImGui::Spacing();

			// Left: the steps, each with the picture of the click. Right: the output asked for.
			const float listWidth = theme.metrics.Scaled(330.0f);
			if (ImGui::BeginChild("##gearSteps", ImVec2(listWidth, 0.0f), ImGuiChildFlags_None))
			{
				if (savedSteps.empty())
					TextDisabledWrapped("Nothing was clicked or typed in this recording.");
				for (std::size_t index = 0; index < savedSteps.size(); ++index)
				{
					ImGui::PushID(static_cast<int>(index));
					const float thumbnailHeight = theme.metrics.Scaled(54.0f);
					bool drawn = false;
					if (!savedSteps[index].shot.empty() && ThumbnailReady(savedSteps[index].shot))
						drawn = drawThumbnail(savedSteps[index].shot.generic_string(), ImVec2(theme.metrics.Scaled(96.0f), thumbnailHeight));
					if (!drawn)
						ImGui::Dummy(ImVec2(theme.metrics.Scaled(96.0f), thumbnailHeight));
					ImGui::SameLine(0.0f, theme.metrics.Scaled(10.0f));
					// Label next to the picture: a Dummy lowers it to the middle, so the cursor only moves through real items.
					ImGui::BeginGroup();
					ImGui::Dummy(ImVec2(1.0f, (thumbnailHeight - ImGui::GetTextLineHeight()) * 0.5f));
					ImGui::PushTextWrapPos(0.0f);
					ImGui::TextUnformatted(savedSteps[index].title.c_str());
					ImGui::PopTextWrapPos();
					ImGui::EndGroup();
					ImGui::Dummy(ImVec2(1.0f, theme.metrics.Scaled(8.0f)));
					ImGui::PopID();
				}
			}
			ImGui::EndChild();
			ImGui::SameLine();
			if (ImGui::BeginChild("##gearOutputs", ImVec2(0.0f, 0.0f), ImGuiChildFlags_None))
			{
				if (ChipButton(theme, ICON_FA_FILE_LINES "  Draft UI test##gearDraft"))
					Open(View::Draft);
				ImGui::SameLine();
				if (ChipButton(theme, ICON_FA_TRIANGLE_EXCLAMATION "  Fault report##gearReport"))
					Open(View::Report);
				ImGui::SameLine();
				if (ChipButton(theme, ICON_FA_LIST_OL "  Walkthrough##gearWalkthrough"))
					Open(View::Walkthrough);
				if (view != View::None)
				{
					ImGui::SameLine();
					if (ChipButton(theme, ICON_FA_COPY "  Copy##gearCopy"))
					{
						std::string all;
						for (const std::string& line : viewLines)
							all += line + "\n";
						ImGui::SetClipboardText(all.c_str());
					}
				}
				ImGui::Spacing();
				if (view == View::None)
					TextDisabledWrapped("Pick what to make from this recording.");
				else
				{
					if (view == View::Draft)
						TitleText(theme, "Draft UI test");
					if (ImGui::BeginChild("##gearView", ImVec2(0.0f, 0.0f), ImGuiChildFlags_Borders))
						DrawViewLines(theme, drawThumbnail);
					ImGui::EndChild();
				}
			}
			ImGui::EndChild();
		}
		ImGui::End();
		ImGui::PopStyleColor();
		ImGui::PopStyleVar();
	}
}

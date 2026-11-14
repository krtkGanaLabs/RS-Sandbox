#include "RedSquirrelGearRecorder.h"

#include <algorithm>
#include <cstdio>
#include <ctime>

namespace redsquirrel
{
	namespace
	{
		std::string LocalStamp()
		{
			const std::time_t now = std::time(nullptr);
			std::tm local{};
#ifdef _WIN32
			localtime_s(&local, &now);
#else
			localtime_r(&now, &local);
#endif
			char text[32];
			std::strftime(text, sizeof(text), "%Y%m%d-%H%M%S", &local);
			return text;
		}

		std::string Lower(std::string text)
		{
			std::transform(text.begin(), text.end(), text.begin(), [](unsigned char letter) { return static_cast<char>(std::tolower(letter)); });
			return text;
		}

		void AppendUtf8(std::string& text, unsigned int code)
		{
			if (code < 0x80)
				text += static_cast<char>(code);
			else if (code < 0x800)
			{
				text += static_cast<char>(0xC0 | (code >> 6));
				text += static_cast<char>(0x80 | (code & 0x3F));
			}
			else
			{
				text += static_cast<char>(0xE0 | (code >> 12));
				text += static_cast<char>(0x80 | ((code >> 6) & 0x3F));
				text += static_cast<char>(0x80 | (code & 0x3F));
			}
		}
	}

	RedSquirrelGearRecorder::RedSquirrelGearRecorder(std::filesystem::path root, GearOptions options)
		: root(std::move(root)), options(options)
	{
	}

	RedSquirrelGearRecorder::~RedSquirrelGearRecorder()
	{
		Stop();
		if (hookedContext != nullptr && hookId != 0 && ImGui::GetCurrentContext() == hookedContext)
			ImGui::RemoveContextHook(hookedContext, hookId);
	}

	void RedSquirrelGearRecorder::Install()
	{
		ImGuiContext* context = ImGui::GetCurrentContext();
		if (context == nullptr || hookId != 0)
			return;
		ImGuiContextHook hook;
		hook.Type = ImGuiContextHookType_NewFramePost;
		hook.UserData = this;
		hook.Callback = [](ImGuiContext* ctx, ImGuiContextHook* self)
		{
			auto* recorder = static_cast<RedSquirrelGearRecorder*>(self->UserData);
			recorder->frameCharacters.clear();
			if (recorder->writer)
				for (int index = 0; index < ctx->IO.InputQueueCharacters.Size; ++index)
					recorder->frameCharacters.push_back(ctx->IO.InputQueueCharacters[index]);
		};
		hookId = ImGui::AddContextHook(context, &hook);
		hookedContext = context;
	}

	double RedSquirrelGearRecorder::Now() const
	{
		if (testClock)
			return testClock();
		return (std::chrono::duration<double>(std::chrono::steady_clock::now() - started).count());
	}

	long long RedSquirrelGearRecorder::Ms() const
	{
		return (static_cast<long long>(Now() * 1000.0));
	}

	std::string RedSquirrelGearRecorder::Start(const std::string& startedBy, Json about)
	{
		if (writer)
			return name;
		std::string candidate = LocalStamp();
		for (int suffix = 2; std::filesystem::exists(root / candidate); ++suffix)
			candidate = LocalStamp() + "-" + std::to_string(suffix);
		about["startedBy"] = startedBy;
		writer = std::make_unique<WalkWriter>(root, candidate, about);
		if (!writer->Ok())
		{
			problem = writer->Problem();
			writer.reset();
			return ("not recording: " + problem);
		}
		name = candidate;
		acceptingLogs = true;   // log lines may come from any thread from here on
		problem.clear();
		allowText = false;
		steps = 0;
		shots = 0;
		lastShot = -100.0;
		place.clear();
		rings.clear();
		typingId = 0;
		started = std::chrono::steady_clock::now();
		WalkEvent start;
		start.kind = "start";
		start.text = startedBy;
		Write(start);
		return name;
	}

	std::string RedSquirrelGearRecorder::Stop()
	{
		if (!writer)
			return {};
		acceptingLogs = false;
		FlushTyping();
		Flush();
		{
			std::scoped_lock lock(queueMutex);
			for (WalkEvent& event : queued)
				writer->Write(event);
			queued.clear();
		}
		WalkEvent stop;
		stop.ms = Ms();
		stop.kind = "stop";
		writer->Write(stop);
		writer.reset();
		return name;
	}

	bool RedSquirrelGearRecorder::Recording() const
	{
		return (writer != nullptr);
	}

	std::string RedSquirrelGearRecorder::Name() const
	{
		return (writer ? name : std::string());
	}

	std::string RedSquirrelGearRecorder::Problem() const
	{
		return problem;
	}

	void RedSquirrelGearRecorder::AllowText(bool allowed)
	{
		allowText = allowed;
	}

	std::string RedSquirrelGearRecorder::Mark(const std::string& note)
	{
		if (!writer)
			return "nothing is being recorded";
		FlushTyping();
		WalkEvent mark;
		mark.kind = "mark";
		mark.place = place;
		mark.text = note;
		Hold(mark, Now());
		shotNow = true;
		return ("marked at " + std::to_string(Ms() / 1000) + " s");
	}

	// ---- events from other threads ------------------------------------------------------------------

	void RedSquirrelGearRecorder::AddLog(const std::string& level, const std::string& text)
	{
		if (!acceptingLogs)   // any thread: never reads the writer itself
			return;
		WalkEvent event;
		event.kind = "log";
		event.outcome = Lower(level);
		event.text = text.substr(0, 400);
		event.keywords = { event.outcome };
		std::scoped_lock lock(queueMutex);
		event.ms = Ms();
		queued.push_back(std::move(event));
	}

	void RedSquirrelGearRecorder::AddCommand(const std::string& command, const std::string& area, const std::string& client, const std::string& outcome)
	{
		if (!writer)
			return;
		WalkEvent event;
		event.kind = "command";
		event.item = command;
		event.text = client;
		event.outcome = outcome.empty() ? "ok" : outcome.substr(0, 300);
		if (!area.empty())
			event.keywords = { area };
		std::scoped_lock lock(queueMutex);
		event.ms = Ms();
		queued.push_back(std::move(event));
	}

	void RedSquirrelGearRecorder::AddTask(const std::string& what, const std::string& detail)
	{
		if (!writer)
			return;
		WalkEvent event;
		event.kind = "task";
		event.item = what;
		event.text = detail.substr(0, 300);
		std::scoped_lock lock(queueMutex);
		event.ms = Ms();
		queued.push_back(std::move(event));
	}

	// ---- writing in order ---------------------------------------------------------------------------------

	void RedSquirrelGearRecorder::Write(WalkEvent event)
	{
		if (!writer)
			return;
		if (event.ms == 0 && event.kind != "start")
			event.ms = Ms();
		if (!place.empty() && std::find(event.keywords.begin(), event.keywords.end(), Lower(place)) == event.keywords.end() && event.kind != "start")
			event.keywords.push_back(Lower(place));
		if (!writer->Write(event))
		{
			problem = writer->Problem();   // the disk: the walk ends here, complete up to this line
			acceptingLogs = false;
			writer.reset();
		}
	}

	void RedSquirrelGearRecorder::Hold(WalkEvent event, double shotAt)
	{
		Flush();
		event.ms = Ms();
		held = std::move(event);
		heldShotAt = shotAt;
	}

	void RedSquirrelGearRecorder::Flush()
	{
		if (!held)
			return;
		WalkEvent event = std::move(*held);
		held.reset();
		shotNow = false;
		Write(std::move(event));
	}

	void RedSquirrelGearRecorder::FlushTyping()
	{
		if (typingId == 0)
			return;
		if (!typingSecret && typedCount > 0)
		{
			WalkEvent event;
			event.kind = "type";
			event.place = typingWindow;
			event.item = typingLabel;
			event.raw = typingRaw;
			event.step = ++steps;
			if (allowText)
				event.text = typed;
			else
			{
				event.text = std::to_string(typedCount) + (typedCount == 1 ? " character" : " characters");
				event.outcome = "masked";
			}
			Flush();
			Write(std::move(event));
		}
		typingId = 0;
		typed.clear();
		typedCount = 0;
		typingSecret = false;
	}

	// ---- what the person did this frame ------------------------------------------------------------------

	void RedSquirrelGearRecorder::SetPlace(const std::string& now)
	{
		if (!writer || now == place)
			return;
		FlushTyping();
		Flush();
		place = now;
		WalkEvent event;
		event.kind = "place";
		event.place = now;
		Write(std::move(event));
	}

	const GearItem* RedSquirrelGearRecorder::ItemAt(const std::vector<GearItem>& items, const ImVec2& point) const
	{
		const GearItem* found = nullptr;
		for (const GearItem& item : items)
			if (item.rect.Contains(point) && (found == nullptr || item.order > found->order))
				found = &item;
		return found;
	}

	bool RedSquirrelGearRecorder::Ignored(const GearItem* item) const
	{
		if (item == nullptr)
			return false;
		return (std::any_of(ignoredWords.begin(), ignoredWords.end(), [item](const std::string& word) { return item->raw.find(word) != std::string::npos; }));
	}

	void RedSquirrelGearRecorder::Observe(const std::vector<GearItem>& items)
	{
		if (!writer)
			return;
		ImGuiContext& g = *ImGui::GetCurrentContext();
		const ImGuiIO& io = g.IO;

		// Events from other threads first, in the order they came.
		std::vector<WalkEvent> waiting;
		{
			std::scoped_lock lock(queueMutex);
			waiting.swap(queued);
		}
		for (WalkEvent& event : waiting)
		{
			const bool error = event.kind == "log" && event.outcome == "error";
			const bool failed = event.kind == "command" && event.outcome != "ok";
			if (error || failed)
			{
				Hold(std::move(event), Now());   // an error gets its picture at once
				shotNow = true;
			}
			else
			{
				Flush();
				Write(std::move(event));
			}
		}

		// Typing into the active field: counted (or kept, when allowed); a password field not at all.
		const bool editing = g.ActiveId != 0 && g.InputTextState.ID == g.ActiveId;
		if (editing && g.ActiveId != typingId)
		{
			FlushTyping();
			typingId = g.ActiveId;
			typingSecret = (g.InputTextState.Flags & ImGuiInputTextFlags_Password) != 0;
			for (const GearItem& item : items)
				if (item.id == g.ActiveId)
				{
					typingLabel = item.label;
					typingRaw = item.raw;
					typingWindow = item.window;
				}
		}
		if (!editing && typingId != 0)
			FlushTyping();
		if (editing && !typingSecret)
		{
			for (const unsigned int character : frameCharacters)
			{
				++typedCount;
				if (allowText)
					AppendUtf8(typed, character);
			}
			if (allowText && ImGui::IsKeyPressed(ImGuiKey_Backspace) && !typed.empty())
			{
				do
					typed.pop_back();
				while (!typed.empty() && (static_cast<unsigned char>(typed.back()) & 0xC0) == 0x80);
			}
		}

		// Keys that move things on.
		for (const auto& [key, keyName] : { std::pair{ ImGuiKey_Enter, "Enter" }, std::pair{ ImGuiKey_KeypadEnter, "Enter" },
			std::pair{ ImGuiKey_Escape, "Escape" }, std::pair{ ImGuiKey_Tab, "Tab" } })
		{
			if (!ImGui::IsKeyPressed(key, false))
				continue;
			FlushTyping();
			WalkEvent event;
			event.kind = "key";
			event.place = place;
			event.text = keyName;
			event.step = ++steps;
			Flush();
			Write(std::move(event));
		}

		// Clicks: the item under the pointer, the one in front.
		for (int button = 0; button < 3; ++button)
		{
			if (!io.MouseClicked[button])
				continue;
			const GearItem* item = ItemAt(items, io.MousePos);
			if (Ignored(item))
				continue;
			WalkEvent event;
			event.kind = button == 1 ? "rclick" : (io.MouseClickedCount[button] == 2 ? "dblclick" : "click");
			event.place = item != nullptr ? item->window : place;
			event.item = item != nullptr ? item->label : std::string();
			event.raw = item != nullptr ? item->raw : std::string();
			event.x = io.MousePos.x;
			event.y = io.MousePos.y;
			event.step = ++steps;
			rings.push_back({ io.MousePos, Now(), event.step });
			const bool picture = Now() - lastShot >= options.shotGapSeconds;
			if (picture)
				Hold(std::move(event), Now() + options.shotDelaySeconds);
			else
			{
				Flush();
				Write(std::move(event));
			}
		}

		// Scrolling: one step per item and burst, not one per wheel notch.
		if (io.MouseWheel != 0.0f || io.MouseWheelH != 0.0f)
		{
			const GearItem* item = ItemAt(items, io.MousePos);
			const std::string over = item != nullptr ? item->window + "/" + item->label : place;
			if (over != lastScrollItem || Ms() - lastScrollMs > 1000)
			{
				WalkEvent event;
				event.kind = "scroll";
				event.place = item != nullptr ? item->window : place;
				event.item = item != nullptr ? item->label : std::string();
				event.step = ++steps;
				Flush();
				Write(std::move(event));
			}
			lastScrollItem = over;
			lastScrollMs = Ms();
		}
	}

	void RedSquirrelGearRecorder::DrawMarker()
	{
		const double now = Now();
		while (!rings.empty() && now - rings.front().since > options.markerSeconds)
			rings.pop_front();
		// The live ring only when wanted; always on the frame about to be saved, so the picture shows the click.
		const bool saving = held.has_value() && (shotNow || now >= heldShotAt);
		if (rings.empty() || (!options.liveMarker && !saving))
			return;
		ImDrawList* draw = ImGui::GetForegroundDrawList();
		for (const Ring& ring : rings)
		{
			const float age = static_cast<float>((now - ring.since) / options.markerSeconds);
			const float alpha = saving ? 1.0f : 1.0f - age;
			const ImU32 colour = ImGui::GetColorU32(ImVec4(0.93f, 0.26f, 0.21f, alpha));
			draw->AddCircle(ring.at, 14.0f + 10.0f * age, colour, 0, 3.0f);
			const std::string number = std::to_string(ring.step);
			const ImVec2 label = ImVec2(ring.at.x + 18.0f, ring.at.y - 26.0f);
			draw->AddRectFilled(ImVec2(label.x - 4.0f, label.y - 2.0f), ImVec2(label.x + 8.0f * static_cast<float>(number.size()) + 6.0f, label.y + 16.0f),
				ImGui::GetColorU32(ImVec4(0.93f, 0.26f, 0.21f, alpha)), 4.0f);
			draw->AddText(label, ImGui::GetColorU32(ImVec4(1.0f, 1.0f, 1.0f, alpha)), number.c_str());
		}
	}

	std::optional<std::filesystem::path> RedSquirrelGearRecorder::AfterFrame()
	{
		if (!writer || !held || (!shotNow && Now() < heldShotAt))
			return std::nullopt;
		const std::filesystem::path file = writer->ShotPath(++shots);
		held->shot = "shots/" + file.filename().string();
		lastShot = Now();
		Flush();
		return file;
	}
}

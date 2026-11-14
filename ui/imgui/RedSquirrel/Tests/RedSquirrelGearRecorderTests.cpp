#include <gtest/gtest.h>

#include <filesystem>
#include <string>
#include <vector>

#include "imgui.h"
#include "imgui_internal.h"
#include "RedSquirrelGearRecorder.h"

using namespace redsquirrel;

namespace
{
	// An ImGui frame without a window or a renderer: a button, a field and a password field, their items collected the way
	// the test-engine hooks do in the app.
	class GearRecorderTest : public ::testing::Test
	{
	protected:
		void SetUp() override
		{
			root = std::filesystem::temp_directory_path() / "redsquirrel_gear_recorder";
			std::filesystem::remove_all(root);
			IMGUI_CHECKVERSION();
			context = ImGui::CreateContext();
			ImGuiIO& io = ImGui::GetIO();
			io.DisplaySize = ImVec2(800, 600);
			io.DeltaTime = 1.0f / 60.0f;
			io.IniFilename = nullptr;
			io.BackendFlags |= ImGuiBackendFlags_RendererHasTextures;
			recorder = std::make_unique<RedSquirrelGearRecorder>(root);
			recorder->SetClockForTests([this] { return clock; });
			recorder->Install();
			Frame();   // the window gets its place
		}

		void TearDown() override
		{
			recorder.reset();
			ImGui::DestroyContext(context);
		}

		void Item(const char* label)
		{
			GearItem item;
			item.id = ImGui::GetItemID();
			item.raw = label;
			const std::string shown = label;
			item.label = shown.rfind("##", 0) == 0 ? std::string() : shown.substr(0, shown.find("##"));
			item.window = "Ask";
			item.rect = ImRect(ImGui::GetItemRectMin(), ImGui::GetItemRectMax());
			item.order = static_cast<int>(items.size());
			items.push_back(item);
		}

		// One frame; returns the file the recorder wants this frame saved as.
		std::optional<std::filesystem::path> Frame(double seconds = 0.05)
		{
			clock += seconds;
			ImGui::GetIO().DeltaTime = static_cast<float>(seconds);   // ImGui's own time moves with the test clock, so clicks seconds apart are never a double-click
			ImGui::NewFrame();
			items.clear();
			ImGui::SetNextWindowPos(ImVec2(0, 0));
			ImGui::SetNextWindowSize(ImVec2(400, 300));
			ImGui::Begin("Ask");
			if (ImGui::Button("Send"))
				++sends;
			Item("Send");
			ImGui::InputText("##question", question, sizeof(question));
			Item("##question");
			ImGui::InputText("Key", secret, sizeof(secret), ImGuiInputTextFlags_Password);
			Item("Key");
			if (ImGui::Button("Record##gearRecord"))
				++recordPresses;
			Item("Record##gearRecord");
			ImGui::End();
			recorder->Observe(items);
			recorder->DrawMarker();
			const auto shot = recorder->AfterFrame();
			ImGui::Render();
			return shot;
		}

		ImVec2 Middle(const std::string& raw) const
		{
			for (const GearItem& item : items)
				if (item.raw == raw)
					return item.rect.GetCenter();
			return ImVec2(-1, -1);
		}

		std::optional<std::filesystem::path> Click(const std::string& raw)
		{
			ImGuiIO& io = ImGui::GetIO();
			io.AddMousePosEvent(Middle(raw).x, Middle(raw).y);
			Frame();
			io.AddMouseButtonEvent(0, true);
			auto shot = Frame();
			io.AddMouseButtonEvent(0, false);
			auto after = Frame();
			return shot ? shot : after;
		}

		void Type(const char* text)
		{
			for (const char* letter = text; *letter != '\0'; ++letter)
			{
				ImGui::GetIO().AddInputCharacter(static_cast<unsigned int>(*letter));
				Frame();
			}
		}

		void Press(ImGuiKey key)
		{
			ImGui::GetIO().AddKeyEvent(key, true);
			Frame();
			ImGui::GetIO().AddKeyEvent(key, false);
			Frame();
		}

		std::filesystem::path root;
		ImGuiContext* context = nullptr;
		std::unique_ptr<RedSquirrelGearRecorder> recorder;
		std::vector<GearItem> items;
		char question[128] = {};
		char secret[64] = {};
		int sends = 0;
		int recordPresses = 0;
		double clock = 0.0;
	};
}

TEST_F(GearRecorderTest, NothingIsRecordedUntilStarted)
{
	Click("Send");
	EXPECT_EQ(sends, 1);
	EXPECT_FALSE(recorder->Recording());
	EXPECT_FALSE(std::filesystem::exists(root));
}

TEST_F(GearRecorderTest, ClicksKeysAndMaskedTypingBecomeNumberedSteps)
{
	const std::string name = recorder->Start("person", { { "version", "test" } });
	ASSERT_TRUE(recorder->Recording()) << name;
	recorder->SetPlace("Ask");

	Click("##question");
	Type("who calls main");
	Press(ImGuiKey_Enter);
	Click("Key");
	Type("sk-secret");
	Press(ImGuiKey_Tab);
	Click("Send");
	recorder->AddCommand("ask", "code", "ui", "");
	recorder->AddLog("ERROR", "A request failed: DatabaseError");
	const auto errorShot = Frame();
	EXPECT_TRUE(errorShot.has_value()) << "an error gets its picture at once";
	EXPECT_EQ(recorder->Stop(), name);

	const std::vector<WalkEvent> events = ReadWalk(root / name);
	std::vector<std::string> kinds;
	for (const WalkEvent& event : events)
		kinds.push_back(event.kind + (event.item.empty() ? "" : ":" + event.item));
	const std::vector<std::string> expected = { "start", "place", "click", "type", "key", "click:Key", "key", "click:Send", "command:ask", "log", "stop" };
	EXPECT_EQ(kinds, expected);

	const WalkEvent& typed = events[3];
	EXPECT_EQ(typed.text, "14 characters");
	EXPECT_EQ(typed.outcome, "masked");
	EXPECT_EQ(typed.raw, "##question");
	EXPECT_EQ(typed.step, 2);
	for (const WalkEvent& event : events)
	{
		EXPECT_EQ(event.text.find("secret"), std::string::npos) << "the password field leaves no trace";
		EXPECT_EQ(event.text.find("9 characters"), std::string::npos) << "not even its length";
	}
	EXPECT_EQ(events[4].text, "Enter");
	EXPECT_EQ(events[2].shot, "shots/001.png") << "the first click got its picture";
	EXPECT_EQ(events[9].shot.empty(), false) << "so did the error";
	EXPECT_EQ(events[2].place, "Ask");
	EXPECT_NE(std::find(events[8].keywords.begin(), events[8].keywords.end(), "code"), events[8].keywords.end());
	EXPECT_TRUE(SummarizeWalk(root / name).complete);
}

TEST_F(GearRecorderTest, TextIsKeptOnlyWhenThePersonAllowsIt)
{
	const std::string name = recorder->Start("person");
	recorder->AllowText(true);
	Click("##question");
	Type("main");
	ImGui::GetIO().AddKeyEvent(ImGuiKey_Backspace, true);
	Frame();
	ImGui::GetIO().AddKeyEvent(ImGuiKey_Backspace, false);
	Frame();
	Press(ImGuiKey_Enter);
	recorder->Stop();
	const std::vector<WalkEvent> events = ReadWalk(root / name);
	const auto typed = std::find_if(events.begin(), events.end(), [](const WalkEvent& event) { return event.kind == "type"; });
	ASSERT_NE(typed, events.end());
	EXPECT_EQ(typed->text, "mai") << "a backspace takes the last letter back";
	EXPECT_TRUE(typed->outcome.empty());

	// A new recording starts masked again.
	const std::string second = recorder->Start("person");
	Click("##question");
	Type("x");
	Press(ImGuiKey_Enter);
	recorder->Stop();
	const std::vector<WalkEvent> again = ReadWalk(root / second);
	const auto masked = std::find_if(again.begin(), again.end(), [](const WalkEvent& event) { return event.kind == "type"; });
	ASSERT_NE(masked, again.end());
	EXPECT_EQ(masked->outcome, "masked");
}

TEST_F(GearRecorderTest, PicturesComeAfterTheClickAtMostOneASecondAndMarksAtOnce)
{
	const std::string name = recorder->Start("command");
	// The picture is taken shortly after the click (0.3 s), so its result shows.
	ImGuiIO& io = ImGui::GetIO();
	io.AddMousePosEvent(Middle("Send").x, Middle("Send").y);
	Frame();
	io.AddMouseButtonEvent(0, true);
	EXPECT_FALSE(Frame().has_value()) << "not in the click's own frame";
	io.AddMouseButtonEvent(0, false);
	EXPECT_FALSE(Frame(0.1).has_value());
	EXPECT_TRUE(Frame(0.25).has_value()) << "0.35 s after the click";
	// A second click within a second: no picture of its own.
	EXPECT_FALSE(Click("Send").has_value());
	// A mark: a picture at once, whatever the gap.
	recorder->Mark("the list stays empty");
	EXPECT_TRUE(Frame().has_value());
	recorder->Stop();
	const WalkSummary summary = SummarizeWalk(root / name);
	EXPECT_EQ(summary.shots, 2);
	EXPECT_EQ(summary.marks, 1);
	EXPECT_EQ(summary.steps, 2);
	const std::string draft = WalkToRsui(summary, ReadWalk(root / name));
	EXPECT_NE(draft.find("click \"Send\" in \"Ask\""), std::string::npos) << draft;
}

TEST_F(GearRecorderTest, TheRecordAndStopPressesAreNotStepsAndEachClickGetsItsOwnPicture)
{
	recorder->IgnoreItems({ "gearRecord", "gearStop" });
	const std::string name = recorder->Start("person");
	// The press that started the recording is seen in its own frame, and is not a step.
	Click("Record##gearRecord");
	EXPECT_EQ(recordPresses, 1);
	EXPECT_EQ(recorder->Steps(), 0);

	for (int click = 0; click < 3; ++click)
	{
		Click("Send");
		EXPECT_TRUE(Frame(1.2).has_value() || recorder->Steps() == click + 1) << "the click's picture is taken once its result shows";
		Frame(1.2);
	}
	Click("Record##gearRecord");   // the Stop button of the app sits where the Record button was
	EXPECT_EQ(recorder->Steps(), 3);
	EXPECT_EQ(recorder->Stop(), name);
	EXPECT_EQ(recorder->Steps(), 3) << "the count stays after Stop, for the saved card";

	const std::vector<WalkEvent> events = ReadWalk(root / name);
	const std::vector<WalkEvent> steps = WalkPersonSteps(events);
	ASSERT_EQ(steps.size(), 3u);
	for (std::size_t index = 0; index < steps.size(); ++index)
	{
		EXPECT_EQ(WalkStepTitle(steps[index]), "Clicked Send") << "the label as shown, without the ##id";
		EXPECT_EQ(steps[index].step, static_cast<int>(index) + 1);
		EXPECT_FALSE(steps[index].shot.empty()) << "one picture per click";
		EXPECT_GT(steps[index].x, 0.0f) << "and the place it was pressed";
	}
	for (const WalkEvent& event : events)
		EXPECT_EQ(event.raw.find("gearRecord"), std::string::npos) << "the control itself leaves no trace";
	const WalkSummary summary = SummarizeWalk(root / name);
	EXPECT_EQ(summary.steps, 3);
	EXPECT_EQ(summary.shots, 3);
}

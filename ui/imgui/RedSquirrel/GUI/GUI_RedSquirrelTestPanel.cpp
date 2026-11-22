#include "GUI_RedSquirrelTestPanel.h"

#include <cctype>
#include <fstream>
#include <map>
#include <sstream>

#include "GUI_RedSquirrelThemeRuntime.h"
#include "GUI_RedSquirrelBlocks.h"
#include "GUI_RedSquirrelWidgets.h"
#include "IconsFontAwesome7.h"
#include "RSCore.h"
#include "imgui.h"

namespace redsquirrel
{
	namespace
	{
		Token TrustTone(const std::string& trust)
		{
			return (trust == "approved" ? Token::Success : trust == "changed" ? Token::Warning : Token::TextMuted);
		}

		Token StatusTone(const std::string& status)
		{
			return (status == "passed" ? Token::Success : status == "failed" ? Token::Error : status == "soft-failed" ? Token::Warning : Token::TextMuted);
		}

		const char* StatusIcon(const std::string& status)
		{
			return (status == "passed" ? ICON_FA_CIRCLE_CHECK : status == "failed" ? ICON_FA_CIRCLE_XMARK : status == "soft-failed" ? ICON_FA_TRIANGLE_EXCLAMATION
				: ICON_FA_CIRCLE_MINUS);
		}

		const Json& ArrayOf(const Json& object, const char* key)
		{
			static const Json none = Json::array();
			return (object.is_object() && object.contains(key) && object.at(key).is_array() ? object.at(key) : none);
		}
	}

	void GUI_RedSquirrelTestPanel::Refresh()
	{
		loaded = true;
		bridge.RunCommand("test_list", Json::object(), "tests:list");
		bridge.RunCommand("test_stats", Json::object(), "tests:stats");
		bridge.RunCommand("test_history", { { "last", 50 } }, "tests:history");
		// The bench's settings, shown as they are: TestBench reads them, nothing here writes them.
		std::ifstream file(RSCore::Instance().Settings().storage.databaseFile.parent_path() / "TestBench" / "bench.json", std::ios::binary);
		std::stringstream text;
		text << file.rdbuf();
		const Json bench = Json::parse(text.str(), nullptr, false);
		environment = bench.is_object() ? bench.value("environment", std::string("simulation")) + (bench.contains("host") ? " · " + bench.value("host", std::string()) : "")
			: "simulation (no bench.json)";
	}

	void GUI_RedSquirrelTestPanel::SetRepository(const std::string& id)
	{
		if (id == repoId)
			return;
		repoId = id;
		suites = Json::array();
		statistics = Json::array();
		history = Json::array();
		lastRun = Json();
		chosen.clear();
		running.clear();
		message.clear();
		loaded = false;   // read again for this repository when drawn
	}

	void GUI_RedSquirrelTestPanel::OnEvent(const Event& event)
	{
		if (event.type != EventType::CommandRun || event.ctxStr.rfind("tests:", 0) != 0)
			return;
		if (!repoId.empty() && event.ctxRepo != repoId)
			return;   // the answer to a question asked for the repository shown before
		const std::string what = event.ctxStr.substr(6);
		if (!event.ok)
		{
			message = event.error;
			if (what == "run")
				running.clear();
			return;
		}
		if (what == "list")
		{
			suites = event.payload.is_array() ? event.payload : Json::array();
			if (chosen.empty() && !suites.empty())
				chosen = suites.front().value("name", std::string());   // open on a suite, not on an empty page
		}
		else if (what == "stats")
			statistics = event.payload.is_array() ? event.payload : Json::array();
		else if (what == "history")
			history = event.payload.is_array() ? event.payload : Json::array();
		else if (what == "run")
		{
			lastRun = event.payload;
			running.clear();
			message = lastRun.value("suite", std::string()) + ": " + lastRun.value("status", std::string());
			Refresh();   // history and statistics now include it
		}
		else if (what == "approve" || what == "changed")
		{
			message = event.text.substr(0, event.text.find('\n'));
			Refresh();
		}
	}

	void GUI_RedSquirrelTestPanel::Draw(const RedSquirrelTheme& theme, bool* open)
	{
		if (open != nullptr && !*open)
			return;
		if (!loaded)
			Refresh();
		ImGui::SetNextWindowSize(ImVec2(theme.metrics.Scaled(980.0f), theme.metrics.Scaled(680.0f)), ImGuiCond_FirstUseEver);
		if (BeginFloatingWindow(theme, ICON_FA_FLASK "  Tests###RedSquirrel/Tests", open, ImGuiWindowFlags_NoCollapse))
		{
			if (IconButton("##testsRefresh", ICON_FA_ROTATE, "Read the suites, history and statistics again"))
				Refresh();
			ImGui::SameLine();
			if (MotionButton(ICON_FA_BOX_OPEN "  Add samples"))
				bridge.RunPersonCommand("test_samples", Json::object(), "tests:changed");
			if (ImGui::IsItemHovered())
				ImGui::SetTooltip("Shared checks for any C++ repository (index, googletest), RedSquirrel's own tests and this repository's starters.\n"
					"Saved for every repository as drafts, each with its playbook under Playbooks > Tests.");
			ImGui::SameLine();
			if (MotionButton(ICON_FA_PASTE "  Import from clipboard"))
			{
				// A suite an agent wrote (test_schema tells it the format): saved as a draft with its flow.
				const char* clipboard = ImGui::GetClipboardText();
				const Json suite = Json::parse(clipboard != nullptr ? clipboard : "", nullptr, false);
				std::string fileName;
				for (const char letter : suite.is_object() ? suite.value("name", std::string()) : std::string())
					if (std::isalnum(static_cast<unsigned char>(letter)) != 0 || letter == '-' || letter == '_')
						fileName += letter;
				if (fileName.empty())
					message = "The clipboard holds no test suite (rs-testsuite/1 JSON with a name).";
				else
					bridge.RunPersonCommand("test_import", { { "name", fileName.substr(0, 64) }, { "suite", clipboard } }, "tests:changed");
			}
			ImGui::SameLine();
			StatusChip(theme, (ICON_FA_SERVER "  " + environment).c_str(), Token::Info);
			if (ImGui::IsItemHovered())
				ImGui::SetTooltip("This bench, from bench.json in the TestBench data folder. Shown only: a suite never changes it.");
			if (!message.empty())
			{
				ImGui::SameLine();
				TextDisabledWrapped("%s", message.c_str());
			}
			ImGui::Separator();

			const float listWidth = theme.metrics.Scaled(300.0f);
			if (ImGui::BeginChild("##testSuites", ImVec2(listWidth, 0.0f), ImGuiChildFlags_None))
			{
				// Sessions, then their suites.
				std::map<std::string, std::vector<const Json*>> sessions;
				for (const Json& suite : suites)
					sessions[suite.value("session", std::string("Other"))].push_back(&suite);
				if (sessions.empty())
					TextDisabledWrapped("No suites yet. Team suites go in .redsquirrel/tests; an agent can draft one with test_import.");
				for (const auto& [session, inSession] : sessions)
				{
					ImGui::SetNextItemOpen(true, ImGuiCond_FirstUseEver);
					if (!ImGui::CollapsingHeader(session.c_str()))
						continue;
					for (const Json* suite : inSession)
					{
						const std::string name = suite->value("name", std::string());
						ImGui::PushID(name.c_str());
						if (MotionSelectable(name.c_str(), chosen == name))
						{
							chosen = name;
							lastRun = Json();
							nightly = false;
						}
						if (ImGui::IsItemHovered())
							ImGui::SetTooltip("%s", name.c_str());   // the list is narrow: a long suite name is read whole here
						const std::string trust = suite->value("trust", std::string());
						const std::size_t testCount = ArrayOf(*suite, "tests").size();
						TextColoredWrapped(ToVec4(theme.Get(TrustTone(trust))), "%s · %zu %s · %s%s", trust.c_str(), testCount, testCount == 1 ? "test" : "tests",
							suite->value("owner", std::string()).c_str(), suite->value("usesApace", false) ? " · APACE" : "");
						ImGui::PopID();
					}
				}
			}
			ImGui::EndChild();
			ImGui::SameLine();
			if (ImGui::BeginChild("##testSuite", ImVec2(0.0f, 0.0f), ImGuiChildFlags_None))
			{
				const Json* suite = nullptr;
				for (const Json& candidate : suites)
					if (candidate.value("name", std::string()) == chosen)
						suite = &candidate;
				if (suite == nullptr)
					TextDisabledWrapped("Pick a suite on the left.");
				else
					DrawSuite(theme, *suite);
			}
			ImGui::EndChild();
		}
		ImGui::End();
	}

	void GUI_RedSquirrelTestPanel::DrawSuite(const RedSquirrelTheme& theme, const Json& suite)
	{
		const std::string name = suite.value("name", std::string());
		const std::string trust = suite.value("trust", std::string());
		PageHeader(theme, ICON_FA_FLASK, name.c_str(), suite.value("description", std::string()).c_str());
		StateChip(theme, trust.c_str(), trust == "approved" ? ChipState::Ok : trust == "draft" ? ChipState::Warn : ChipState::Neutral);
		ImGui::SameLine();
		std::string environments;
		for (const Json& suiteEnvironment : ArrayOf(suite, "environments"))
			environments += (environments.empty() ? "" : ", ") + suiteEnvironment.get<std::string>();
		TextDisabledWrapped("runs on %s%s", environments.c_str(), suite.value("usesApace", false) ? " · APACE lines go through RS Guard" : "");
		ImGui::Dummy(ImVec2(0.0f, theme.metrics.Space(1)));

		// A person's actions: approve the suite as it is now, then run it.
		if (trust != "approved")
		{
			if (PrimaryButton(theme, ICON_FA_STAMP "  Approve as it is"))
				bridge.RunPersonCommand("test_approve", { { "suite", name } }, "tests:approve");
			if (ImGui::IsItemHovered())
				ImGui::SetTooltip("Pins the suite by its SHA-256. A later change makes it a draft again.");
			ImGui::SameLine();
		}
		ImGui::BeginDisabled(trust != "approved" || !running.empty());
		if (PrimaryButton(theme, running == name ? ICON_FA_SPINNER "  Running..." : ICON_FA_PLAY "  Run", trust == "approved" && running.empty()))
		{
			running = name;
			message.clear();
			bridge.RunPersonCommand("test_run", { { "suite", name } }, "tests:run");
		}
		ImGui::EndDisabled();
		ImGui::SameLine();
		if (SecondaryButton(theme, ICON_FA_DIAGRAM_PROJECT "  Update from its playbook"))
			bridge.RunPersonCommand("test_from_flow", { { "suite", name } }, "tests:changed");
		if (ImGui::IsItemHovered())
			ImGui::SetTooltip("Its playbook \"Test · %s\" is under Playbooks > Tests: one node per test. Edit the nodes there, then make the suite from it "
				"(a draft again, so approve it once more).", name.c_str());
		ImGui::SameLine();
		Switch(theme, "##nightly", &nightly);
		ImGui::SameLine();
		TextDisabledWrapped("Nightly");
		if (nightly)
		{
			// The line to give Windows' Task Scheduler; RedSquirrel does not schedule anything itself.
			const std::string line = "rstest schedule \"" + name + "\" --at 02:00";
			if (BeginSectionCard(theme, "##schedule", "Nightly run"))
			{
				TextDisabledWrapped("Run this once on the bench PC; it prints the Task Scheduler line that runs the suite every night:");
				ImGui::TextUnformatted(line.c_str());
				ImGui::SameLine();
				if (ImGui::SmallButton(ICON_FA_COPY "  Copy"))
					ImGui::SetClipboardText(line.c_str());
			}
			EndSectionCard();
		}

		ImGui::Dummy(ImVec2(0.0f, theme.metrics.Space(2)));
		if (BeginSectionCard(theme, "##suiteTests", "Tests", { HeaderChip{ std::to_string(ArrayOf(suite, "tests").size()), ChipState::Info } }))
		{
			for (const Json& test : ArrayOf(suite, "tests"))
			{
				std::string tags;
				for (const Json& tag : ArrayOf(test, "tags"))
					tags += "  #" + tag.get<std::string>();
				ImGui::BulletText("%s", test.value("name", std::string()).c_str());
				ImGui::SameLine();
				const int steps = test.value("steps", 0);
				TextDisabledWrapped("%d %s%s", steps, steps == 1 ? "step" : "steps", tags.c_str());
			}
		}
		EndSectionCard();
		ImGui::Dummy(ImVec2(0.0f, theme.metrics.Space(2)));

		// The run shown: the one just started here, else this suite's newest in the history.
		const Json* run = lastRun.is_object() && lastRun.value("suite", std::string()) == name ? &lastRun : nullptr;
		if (run == nullptr)
			for (const Json& entry : history)
				if (entry.value("suite", std::string()) == name)
					run = &entry;
		if (run != nullptr)
			DrawRun(theme, *run);
		DrawStatistics(theme, name);
	}

	void GUI_RedSquirrelTestPanel::DrawRun(const RedSquirrelTheme& theme, const Json& run)
	{
		const std::string status = run.value("status", std::string());
		if (!BeginSectionCard(theme, "##lastRun", "Last run",
			{ HeaderChip{ status, status == "passed" ? ChipState::Ok : status == "failed" ? ChipState::Bad : ChipState::Warn } }))
		{
			EndSectionCard();
			return;
		}
		const long long milliseconds = run.contains("durationMs") ? run.value("durationMs", 0LL) : run.value("ms", 0LL);
		TextDisabledWrapped("%s · %s · %lld s · %s%s", run.value("started", run.value("startedUtc", std::string())).c_str(),
			run.value("commit", std::string()).substr(0, 9).c_str(), milliseconds / 1000, run.value("trigger", std::string()).c_str(),
			run.value("reason", std::string()).empty() ? "" : (" · " + run.value("reason", std::string())).c_str());
		for (const Json& test : ArrayOf(run, "tests"))
		{
			const std::string testStatus = test.value("status", std::string());
			ImGui::PushID(test.value("name", std::string()).c_str());
			ImGui::TextColored(ToVec4(theme.Get(StatusTone(testStatus))), "%s", StatusIcon(testStatus));
			ImGui::SameLine();
			// The step log of each test; a run started here has every step, the history only the result.
			const Json& steps = ArrayOf(test, "steps");
			if (!steps.empty() && ImGui::TreeNode(test.value("name", std::string()).c_str()))
			{
				for (const Json& step : steps)
				{
					const std::string stepStatus = step.value("status", std::string());
					ImGui::TextColored(ToVec4(theme.Get(StatusTone(stepStatus))), "%s", StatusIcon(stepStatus));
					ImGui::SameLine();
					TextColoredWrapped(ToVec4(theme.Get(Token::Text)), "%s  ·  %lld ms", step.value("title", std::string()).c_str(), step.value("ms", 0LL));
					if (const std::string detail = step.value("detail", std::string()); !detail.empty())
						TextDisabledWrapped("%s", detail.c_str());
					if (const std::string artifact = step.value("artifact", std::string()); !artifact.empty())
						TextColoredWrapped(ToVec4(theme.Get(Token::Info)), ICON_FA_IMAGE "  %s", artifact.c_str());
				}
				ImGui::TreePop();
			}
			else if (steps.empty())
				ImGui::TextUnformatted(test.value("name", std::string()).c_str());
			if (const std::string failure = test.value("failure", std::string()); !failure.empty())
				TextColoredWrapped(ToVec4(theme.Get(Token::Error)), "%s", failure.c_str());
			ImGui::PopID();
		}
		if (const std::string folder = run.value("folder", std::string()); !folder.empty())
		{
			TextDisabledWrapped("Report, JUnit and screenshots: %s", folder.c_str());
			ImGui::SameLine();
			if (ImGui::SmallButton(ICON_FA_COPY "##copyFolder"))
				ImGui::SetClipboardText(folder.c_str());
			if (ImGui::IsItemHovered())
				ImGui::SetTooltip("Copy the folder path");
		}
		EndSectionCard();
		ImGui::Dummy(ImVec2(0.0f, theme.metrics.Space(2)));
	}

	void GUI_RedSquirrelTestPanel::DrawStatistics(const RedSquirrelTheme& theme, const std::string& suite)
	{
		std::vector<const Json*> rows;
		for (const Json& row : statistics)
			if (row.value("suite", std::string()) == suite)
				rows.push_back(&row);
		if (rows.empty())
			return;
		if (BeginSectionCard(theme, "##statistics", "Statistics (last 20 runs)"))
		{
			if (ImGui::BeginTable("##statTable", 6, ImGuiTableFlags_SizingStretchProp | ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersInnerH))
			{
				ImGui::TableSetupColumn("Test", ImGuiTableColumnFlags_WidthStretch, 3.0f);
				for (const char* heading : { "Runs", "Pass rate", "Flaky", "New failure", "p95" })
					ImGui::TableSetupColumn(heading, ImGuiTableColumnFlags_WidthStretch, 1.0f);
				ImGui::TableHeadersRow();
				for (const Json* row : rows)
				{
					ImGui::TableNextRow();
					ImGui::TableNextColumn();
					ImGui::TextUnformatted(row->value("test", std::string()).c_str());
					ImGui::TableNextColumn();
					ImGui::Text("%d", row->value("runs", 0));
					ImGui::TableNextColumn();
					const double rate = row->value("passRate", 0.0);
					ImGui::TextColored(ToVec4(theme.Get(rate >= 0.999 ? Token::Success : rate >= 0.8 ? Token::Warning : Token::Error)), "%.0f%%", rate * 100.0);
					ImGui::TableNextColumn();
					if (row->value("flaky", false))
						ImGui::TextColored(ToVec4(theme.Get(Token::Warning)), ICON_FA_SHUFFLE "  flaky");
					ImGui::TableNextColumn();
					if (row->value("newFailure", false))
						ImGui::TextColored(ToVec4(theme.Get(Token::Error)), ICON_FA_BOLT "  new");
					ImGui::TableNextColumn();
					ImGui::Text("%.1f s", static_cast<double>(row->value("p95Ms", 0LL)) / 1000.0);
				}
				ImGui::EndTable();
			}
		}
		EndSectionCard();
	}
}

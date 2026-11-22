#include "GUI_RedSquirrelTestProcesses.h"

#include <filesystem>
#include <fstream>

#include "GUI_RedSquirrelThemeRuntime.h"
#include "GUI_RedSquirrelBlocks.h"
#include "GUI_RedSquirrelWidgets.h"
#include "IconsFontAwesome7.h"
#include "RedSquirrelPaths.h"
#include "RedSquirrelTestCommands.h"
#include "imgui.h"
#include "nlohmann/json.hpp"

#ifdef REDSQUIRREL_WITH_TESTBENCH
#include "TestBench/ApaceLink.h"
#include "TestBench/ProcessCatalog.h"
#include "TestBench/TestSuite.h"
#endif

namespace redsquirrel
{
#ifdef REDSQUIRREL_WITH_TESTBENCH
	namespace
	{
		// Examples shown while no process folder is set; a build without the demo data shows none.
		std::vector<testbench::ApaceProcess> StandInProcesses()
		{
#ifdef REDSQUIRREL_DEMO_DATA
			return { { "Calibrate Head", {}, 12, "Moves the head to the calibration marks and stores the offsets" },
				{ "Home All Axes", {}, 6, "Homes X, Y, Z and the rotary axis in order" },
				{ "Pick And Place", {}, 24, "Picks a die from the wafer and places it on the substrate" } };
#else
			return {};
#endif
		}
	}

	void GUI_RedSquirrelTestProcesses::Read()
	{
		read = true;
		rows.clear();
		problems.clear();
		const std::filesystem::path testData = TestDataFolder(DefaultDataFolder());
		std::string problem;
		const testbench::BenchSettings bench = testbench::LoadBenchSettings(testData / "bench.json", problem);
		startApace = bench.programs.contains("apace");
		std::vector<testbench::ApaceProcess> catalog = testbench::LoadProcessCatalog(bench.processes.folder, problems);
		standIn = catalog.empty();
		source = standIn ? "Stand-in data: no process folder is set in bench.json (processes.folder), so these are examples."
			: "From " + ToUtf8(bench.processes.folder);
		if (standIn)
			catalog = StandInProcesses();
		for (const testbench::ApaceProcess& process : catalog)
			rows.push_back({ process.name, process.description, ToUtf8(process.file), static_cast<int>(process.nodes) });
	}

	void GUI_RedSquirrelTestProcesses::Draft()
	{
		std::vector<testbench::ApaceProcess> catalog;
		for (const Row& row : rows)
			catalog.push_back({ row.name, FromUtf8(row.file), static_cast<std::size_t>(row.nodes), row.description });
		const std::string text = testbench::DraftProcessSuite(catalog, startApace);
		const int tests = static_cast<int>(nlohmann::json::parse(text, nullptr, false).value("tests", nlohmann::json::array()).size());
		if (standIn)
		{
			preview = text;
			notice = "Drafted " + std::to_string(tests) + (tests == 1 ? " test" : " tests") + " from the stand-in list. Nothing was saved: set processes.folder in bench.json to draft your own.";
			return;
		}
		std::filesystem::path file = TestDataFolder(DefaultDataFolder()) / "suites" / "apace-processes.json";
		std::error_code error;
		std::filesystem::create_directories(file.parent_path(), error);
		if (std::filesystem::exists(file, error))
			file = file.parent_path() / "apace-processes.new.json";   // a suite a person may have edited is kept
		std::ofstream(file, std::ios::binary) << text;
		preview = text;
		notice = "Drafted " + std::to_string(tests) + (tests == 1 ? " test" : " tests") + " into " + ToUtf8(file) + ". It is a draft: a person approves it before it runs.";
	}

	void GUI_RedSquirrelTestProcesses::Draw(const RedSquirrelTheme& theme)
	{
		if (!read)
			Read();
		PageHeader(theme, ICON_FA_DIAGRAM_PROJECT, "APACE processes", "The processes that exist, read from their files. Draft tests writes one test per process as a draft; only an approved suite "
			"runs, and a process is never created, edited or deleted here.");
		KeyLabel(theme, "Source");
		StateChip(theme, source.c_str(), standIn ? ChipState::Warn : ChipState::Neutral);
		ImGui::NewLine();
		for (const std::string& problem : problems)
			InfoBanner(theme, ChipState::Warn, problem.c_str());
		if (PrimaryButton(theme, ICON_FA_FILE_CIRCLE_PLUS "  Draft tests"))
			Draft();
		ImGui::SameLine();
		if (SecondaryButton(theme, ICON_FA_ROTATE "  Refresh"))
		{
			read = false;
			notice.clear();
			preview.clear();
		}
		if (!notice.empty())
			TextDisabledWrapped("%s", notice.c_str());
		ImGui::Dummy(ImVec2(0.0f, theme.metrics.Space(2)));
		if (BeginSectionCard(theme, "##processList", "Processes", { HeaderChip{ std::to_string(rows.size()), rows.empty() ? ChipState::Neutral : ChipState::Info } }))
		{
			if (rows.empty())
				EmptyState(theme, ICON_FA_DIAGRAM_PROJECT, "No processes found.");
			for (std::size_t index = 0; index < rows.size(); ++index)
			{
				if (index > 0)
					GroupSeparator(theme, true);
				ImGui::PushID(static_cast<int>(index));
				ImGui::TextUnformatted(rows[index].name.c_str());
				ImGui::SameLine(ImGui::GetContentRegionMax().x - theme.metrics.Scaled(110.0f));
				ImGui::TextDisabled("%d %s", rows[index].nodes, (rows[index].nodes == 1 ? "node" : "nodes"));
				if (!rows[index].description.empty())
					TextDisabledWrapped("%s", rows[index].description.c_str());
				ImGui::PopID();
			}
		}
		EndSectionCard();
		if (!preview.empty())
		{
			ImGui::Dummy(ImVec2(0.0f, theme.metrics.Space(2)));
			if (BeginSectionCard(theme, "##draftPreviewCard", "Drafted suite"))
			{
				if (ImGui::BeginChild("##draftPreview", ImVec2(0.0f, theme.metrics.Scaled(220.0f)), ImGuiChildFlags_Borders))
					ImGui::TextUnformatted(preview.c_str());
				ImGui::EndChild();
			}
			EndSectionCard();
		}
	}
#else
	void GUI_RedSquirrelTestProcesses::Read() {}
	void GUI_RedSquirrelTestProcesses::Draft() {}
	void GUI_RedSquirrelTestProcesses::Draw(const RedSquirrelTheme& theme)
	{
		TextDisabledWrapped("TestBench is not part of this build.");
		(void)theme;
	}
#endif
}

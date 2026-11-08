#include <gtest/gtest.h>

#include <fstream>

#include "RedSquirrelSolution.h"

using namespace redsquirrel;

TEST(RedSquirrelSolution, ProjectsFoldersFiltersAndPathsOutsideAreReadAsSolutionExplorerShowsThem)
{
	const std::filesystem::path root = std::filesystem::temp_directory_path() / "redsquirrel_solution";
	std::filesystem::remove_all(root);
	std::filesystem::create_directories(root / "APACE" / "Plugins" / "Basler");
	std::filesystem::create_directories(root / "build" / "deep");
	const auto write = [&](const std::string& relPath, const std::string& text) { std::ofstream(root / relPath, std::ios::binary) << text; };
	write("APACE/APACE.sln",
		"\xEF\xBB\xBF\r\nMicrosoft Visual Studio Solution File, Format Version 12.00\r\n"
		"Project(\"{8BC9CEB8-8B4A-11D0-8D11-00A0C91BC942}\") = \"Basler\", \"Plugins\\Basler\\Basler.vcxproj\", \"{11111111-1111-1111-1111-111111111111}\"\r\nEndProject\r\n"
		"Project(\"{2150E333-8FDC-42A3-9474-1A3956D46DE8}\") = \"Cameras\", \"Cameras\", \"{22222222-2222-2222-2222-222222222222}\"\r\nEndProject\r\n"
		"Project(\"{2150E333-8FDC-42A3-9474-1A3956D46DE8}\") = \"Plugins\", \"Plugins\", \"{33333333-3333-3333-3333-333333333333}\"\r\nEndProject\r\n"
		"Project(\"{8BC9CEB8-8B4A-11D0-8D11-00A0C91BC942}\") = \"Outside\", \"..\\..\\Outside.vcxproj\", \"{44444444-4444-4444-4444-444444444444}\"\r\nEndProject\r\n"
		"Global\r\n\tGlobalSection(NestedProjects) = preSolution\r\n"
		"\t\t{11111111-1111-1111-1111-111111111111} = {22222222-2222-2222-2222-222222222222}\r\n"
		"\t\t{22222222-2222-2222-2222-222222222222} = {33333333-3333-3333-3333-333333333333}\r\n"
		"\tEndGlobalSection\r\nEndGlobal\r\n");
	write("APACE/Plugins/Basler/Basler.vcxproj",
		"<?xml version=\"1.0\" encoding=\"utf-8\"?>\n<Project xmlns=\"http://schemas.microsoft.com/developer/msbuild/2003\">\n"
		"<ItemGroup><ClCompile Include=\"Camera.cpp\" /><ClCompile Include=\"..\\..\\Shared\\Log.cpp\" /><ClCompile Include=\"$(Gen)\\x.cpp\" />"
		"<ClInclude Include=\"Camera.h\" /><ClCompile Include=\"Camera.cpp\" /><ClCompile Include=\"..\\..\\..\\..\\escape.cpp\" /></ItemGroup>\n</Project>\n");
	write("APACE/Plugins/Basler/Basler.vcxproj.filters",
		"<?xml version=\"1.0\" encoding=\"utf-8\"?>\n<Project xmlns=\"http://schemas.microsoft.com/developer/msbuild/2003\">\n"
		"<ItemGroup><ClCompile Include=\"Camera.cpp\"><Filter>Source Files\\Grab</Filter></ClCompile></ItemGroup>\n</Project>\n");
	write("build/deep/Generated.sln", "");

	EXPECT_EQ(FindSolutions(root), (std::vector<std::string>{ "APACE/APACE.sln" }));   // build/ is skipped
	const std::vector<Solution> solutions = ReadSolutions(root);
	ASSERT_EQ(solutions.size(), 1u);
	EXPECT_EQ(solutions[0].name, "APACE");
	ASSERT_EQ(solutions[0].projects.size(), 1u);   // the folder entries and the project outside are not projects
	const SolutionProject& basler = solutions[0].projects[0];
	EXPECT_EQ(basler.relPath, "APACE/Plugins/Basler/Basler.vcxproj");
	EXPECT_EQ(basler.solutionFolder, "Plugins/Cameras");
	EXPECT_EQ(basler.error, "");
	ASSERT_EQ(basler.files.size(), 3u);
	EXPECT_EQ(basler.files[0].relPath, "APACE/Plugins/Basler/Camera.cpp");
	EXPECT_EQ(basler.files[0].filter, "Source Files/Grab");
	EXPECT_EQ(basler.files[1].relPath, "APACE/Shared/Log.cpp");
	EXPECT_EQ(basler.files[2].relPath, "APACE/Plugins/Basler/Camera.h");
	EXPECT_EQ(basler.files[2].filter, "");
	std::filesystem::remove_all(root);
}

TEST(RedSquirrelSolution, ItemsInAnImportedPropertySheetAreListedWithTheirPropertiesExpanded)
{
	// APACE's shape: the executable project imports APACE.common.props, which lists the sources.
	const std::filesystem::path root = std::filesystem::temp_directory_path() / "redsquirrel_solution_props";
	std::filesystem::remove_all(root);
	std::filesystem::create_directories(root / "APACE");
	const auto write = [&](const std::string& relPath, const std::string& text) { std::ofstream(root / relPath, std::ios::binary) << text; };
	write("APACE/APACE.vcxproj",
		"<Project><PropertyGroup Label=\"Globals\"><ApaceDir>$(ProjectDir)..\\</ApaceDir></PropertyGroup>"
		"<Import Project=\"$(VCTargetsPath)\\Microsoft.Cpp.Default.props\" />"
		"<ImportGroup Label=\"PropertySheets\"><Import Project=\"$(ApaceDir)APACE.common.props\" /></ImportGroup></Project>");
	write("APACE.common.props",
		"<Project><PropertyGroup><ApaceSourceDir>$(MSBuildThisFileDirectory)APACEApp\\</ApaceSourceDir></PropertyGroup>"
		"<ItemGroup><ClCompile Include=\"$(ApaceSourceDir)src\\Main.cpp\" /><ClCompile Include=\"$(ApaceSourceDir)src\\*.cpp\" />"
		"<ClCompile Include=\"$(SomethingElse)x.cpp\" /></ItemGroup></Project>");

	std::string error;
	const std::vector<SolutionFile> files = ReadProject(root, "APACE/APACE.vcxproj", error);
	EXPECT_TRUE(error.empty());
	ASSERT_EQ(files.size(), 1u);   // the wildcard and the unknown property are left out
	EXPECT_EQ(files[0].relPath, "APACEApp/src/Main.cpp");
}

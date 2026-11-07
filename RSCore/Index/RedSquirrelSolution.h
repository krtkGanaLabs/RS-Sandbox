#pragma once

#include <filesystem>
#include <string>
#include <vector>

namespace redsquirrel
{
	// Visual Studio solutions as the person sees them in Solution Explorer, read from .sln
	// (projects, solution folders), .vcxproj (a project's files) and .vcxproj.filters (the folders
	// those files show in). Nothing is built or run. Paths are repository-relative with '/';
	// anything pointing outside the repository is left out.
	struct SolutionFile
	{
		std::string relPath;
		std::string filter;   // "Source Files/Motion"; empty at the project root
	};

	struct SolutionProject
	{
		std::string name;
		std::string relPath;
		std::string solutionFolder;   // "Plugins/Cameras"; empty at the solution root
		std::vector<SolutionFile> files;
		std::string error;            // set when the project file could not be read
	};

	struct Solution
	{
		std::string name;
		std::string relPath;
		std::vector<SolutionProject> projects;
	};

	// The .sln files of the repository, shallowest first, at most this many folders deep.
	std::vector<std::string> FindSolutions(const std::filesystem::path& root, int maxDepth = 4);
	Solution ReadSolution(const std::filesystem::path& root, const std::string& relPath);
	std::vector<SolutionFile> ReadProject(const std::filesystem::path& root, const std::string& relPath, std::string& error);
	// Every solution with its projects and their files.
	std::vector<Solution> ReadSolutions(const std::filesystem::path& root);
}
